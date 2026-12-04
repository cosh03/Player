/*
 * This file is part of EasyRPG Player.
 *
 * EasyRPG Player is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * EasyRPG Player is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with EasyRPG Player. If not, see <http://www.gnu.org/licenses/>.
 */

// Headers
#include "ui.h"
#include <cstdlib>
#include <new>
#include "audio_secache.h"
#include "cache.h"
#include "bitmap.h"
#include "color.h"
#include "game_config.h"
#include "keys.h"
#include "output.h"
#include "player.h"
#include <cstring>
#include "lastrun.h"
#include "leave.h"
#include "input_buttons.h"
#include "pspurp_controls.h"
#include <bitset>
#include <string>
#include <vector>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <psppower.h>

#ifdef SUPPORT_AUDIO
#include "audio.h"
AudioInterface& PspUi::GetAudio() {
	return *audio_;
}
#endif

namespace {
	// Native resolution of the PSP screen
	constexpr int SCREEN_WIDTH = 480;
	constexpr int SCREEN_HEIGHT = 272;
	// Row length of the framebuffers in pixels (VRAM is laid out in 512 pixel lines)
	constexpr int LINE_SIZE = 512;

	// VRAM lives at physical 0x04000000, 0x44000000 is the same memory uncached
	constexpr uintptr_t VRAM_CACHED = 0x04000000;
	constexpr uintptr_t VRAM_UNCACHED = 0x44000000;
	constexpr uintptr_t FRAMEBUFFER_SIZE = LINE_SIZE * SCREEN_HEIGHT * 4;
	constexpr uintptr_t FRAMEBUFFER_OFFSET[2] = { 0, FRAMEBUFFER_SIZE };

	uint32_t* VramUncached(int index) {
		return reinterpret_cast<uint32_t*>(VRAM_UNCACHED + FRAMEBUFFER_OFFSET[index]);
	}

	void* VramCached(int index) {
		return reinterpret_cast<void*>(VRAM_CACHED + FRAMEBUFFER_OFFSET[index]);
	}
}

PspUi::PspUi(int width, int height, const Game_Config& cfg) : BaseUi(cfg),
	frame_width(width), frame_height(height)
{
	SetIsFullscreen(true);

	current_display_mode.width = width;
	current_display_mode.height = height;
	current_display_mode.bpp = 32;

	// Pixels are stored as 0xAABBGGRR, which is the layout of the PSP's 8888 framebuffer
	const DynamicFormat format(
		32,
		0x000000FF,
		0x0000FF00,
		0x00FF0000,
		0xFF000000,
		PF::Alpha);
	Bitmap::SetFormat(Bitmap::ChooseFormat(format));

	frame_pixels.assign(static_cast<size_t>(width) * height, 0);
	main_surface = Bitmap::Create(frame_pixels.data(), width, height, width * 4, format);

	// Clear both framebuffers so the letterbox border is black
	for (int i = 0; i < 2; ++i) {
		std::memset(VramUncached(i), 0, FRAMEBUFFER_SIZE);
	}
	// Buffer 0 is shown first, so frames are drawn into buffer 1 (back_buffer)
	sceDisplaySetFrameBuf(VramCached(0), LINE_SIZE, PSP_DISPLAY_PIXEL_FORMAT_8888,
		PSP_DISPLAY_SETBUF_IMMEDIATE);

	#ifdef SUPPORT_AUDIO
	audio_ = std::make_unique<PspAudio>(cfg.audio);
	#endif

	// Run the CPU at its maximum speed
	scePowerSetClockFrequency(333, 333, 166);

	sceCtrlSetSamplingCycle(0);
	sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
}

PspUi::~PspUi() {
	// Stop the audio thread before the frame it reads from goes away
#ifdef SUPPORT_AUDIO
	audio_.reset();
#endif
	main_surface = nullptr;
}

extern volatile bool psp_exit_requested;
extern volatile int psp_audio_error;
extern volatile bool psp_memory_reserve_used;
void psp_arm_memory_reserve();

// ---- PSPURP per-game controls.cfg (docs/CONTROLS.md in pspurp-launcher), loaded at the first poll.
// An input the file (or its preset) maps presses EasyRPG buttons directly (rpg:<button>) and its own
// JOY_* key stays up, so config.ini bindings are left alone. No file: everything as before.
// Stage 3: the HOME menu rewrites controls.cfg and signals (PSPURP_CTL event flag); the mapping is then
// rebuilt live. Buttons held across the swap stay silent until let go, so nothing sticks or fires twice.
std::bitset<Input::BUTTON_COUNT> psp_ctl_buttons;
extern std::string psp_project_path;
namespace {
	enum { STICK_DPAD, STICK_OFF, STICK_ANALOG };
	bool ctl_loaded, ctl_on;
	int ctl_stick = STICK_DPAD;
	bool ctl_mapped[PCTL_N];
	std::vector<Input::InputButton> ctl_act[PCTL_N];
	unsigned int ctl_mute; // PSP buttons held across a live reload: ignored until released

	// (re)builds the mapping; returns the preset id for the log
	const char* LoadControls() {
		ctl_loaded = true;
		ctl_on = false;
		ctl_stick = STICK_DPAD;
		for (int i = 0; i < PCTL_N; ++i) {
			ctl_mapped[i] = false;
			ctl_act[i].clear();
		}
		static pspurp_controls c;
		if (!pspurp_controls_load(&c, psp_project_path.c_str(), "easyrpg")) {
			return "built-in";
		}
		for (int i = 0; i < PCTL_N; ++i) {
			if (!c.act[i][0]) {
				continue; // not in the file or its preset: the PSP button keeps its JOY_* key
			}
			ctl_mapped[i] = true;
			const char* p = c.act[i];
			pspurp_action a;
			while (pspurp_action_next(&p, &a)) {
				if (!pctl_strieq(a.kind, "rpg")) {
					continue;
				}
				bool found = false;
				for (int b = 0; b < Input::BUTTON_COUNT; ++b) {
					if (pctl_strieq(a.arg, Input::kInputButtonNames.tag(static_cast<Input::InputButton>(b)))) {
						ctl_act[i].push_back(static_cast<Input::InputButton>(b));
						found = true;
						break;
					}
				}
				if (!found) {
					lr_line("note", (std::string("controls: unknown rpg:") + a.arg).c_str());
				}
			}
		}
		if (pctl_strieq(c.stick, "off")) {
			ctl_stick = STICK_OFF;
		} else if (pctl_strieq(c.stick, "analog") || pctl_strieq(c.stick, "mouse")) {
			ctl_stick = STICK_ANALOG;
		}
		ctl_on = true;
		lr_line("note", (std::string("controls: ") + (c.name[0] ? c.name : "game") + " (preset " +
			(c.preset[0] ? c.preset : "-") + ") CROSS=" + c.act[PCTL_CROSS] + " CIRCLE=" + c.act[PCTL_CIRCLE]).c_str());
		return c.preset[0] ? c.preset : "-";
	}
}

bool PspUi::ProcessEvents() {
	if (psp_exit_requested) {
		return false;
	}
	if (psp_memory_reserve_used) {
		// An allocation ran out of memory and used the reserve: free what can be loaded again
		psp_memory_reserve_used = false;
		Cache::Clear();
		AudioSeCache::Clear();
		psp_arm_memory_reserve();
		lr_line("oom", "1 MB reserve released, caches cleared");
		Output::Warning("PSP: memory ran low, caches were cleared");
	}
	if (psp_audio_error != 0) {
		Output::Warning("PSP: no sound, the audio channel could not be reserved ({:#x})", psp_audio_error);
		psp_audio_error = 0;
	}

	SceCtrlData pad = {};
	sceCtrlPeekBufferPositive(&pad, 1);
	bool reloaded = false;
	if (!ctl_loaded) {
		LoadControls();
		pspurp_controls_watch(psp_project_path.c_str());
	} else if (pspurp_controls_changed()) {
		lr_line("note", (std::string("controls: reloaded (preset ") + LoadControls() + ")").c_str());
		reloaded = true;
	}
	unsigned int buttons = pad.Buttons;
	if (ctl_on && ctl_stick == STICK_DPAD) {
		// the stick acts as the d-pad inputs (so remapped UP/DOWN/LEFT/RIGHT follow it too)
		const int sx = static_cast<int>(pad.Lx) - 128, sy = static_cast<int>(pad.Ly) - 128;
		if (sx < -64) buttons |= PSP_CTRL_LEFT;
		if (sx > 64) buttons |= PSP_CTRL_RIGHT;
		if (sy < -64) buttons |= PSP_CTRL_UP;
		if (sy > 64) buttons |= PSP_CTRL_DOWN;
		pad.Lx = pad.Ly = 128;
	} else if (ctl_on && ctl_stick == STICK_OFF) {
		pad.Lx = pad.Ly = 128;
	}
	if (reloaded) {
		ctl_mute = buttons;
	}
	ctl_mute &= buttons;
	buttons &= ~ctl_mute;

	auto pressed = [buttons](unsigned int button) {
		return (buttons & button) != 0;
	};

	// Face buttons; the default mappings in psp_input_buttons.cpp use these names
	keys[Input::Keys::JOY_A] = pressed(PSP_CTRL_CROSS);
	keys[Input::Keys::JOY_B] = pressed(PSP_CTRL_CIRCLE);
	keys[Input::Keys::JOY_X] = pressed(PSP_CTRL_SQUARE);
	keys[Input::Keys::JOY_Y] = pressed(PSP_CTRL_TRIANGLE);

	keys[Input::Keys::JOY_BACK] = pressed(PSP_CTRL_SELECT);
	keys[Input::Keys::JOY_START] = pressed(PSP_CTRL_START);

	keys[Input::Keys::JOY_DPAD_UP] = pressed(PSP_CTRL_UP);
	keys[Input::Keys::JOY_DPAD_DOWN] = pressed(PSP_CTRL_DOWN);
	keys[Input::Keys::JOY_DPAD_LEFT] = pressed(PSP_CTRL_LEFT);
	keys[Input::Keys::JOY_DPAD_RIGHT] = pressed(PSP_CTRL_RIGHT);

	keys[Input::Keys::JOY_SHOULDER_LEFT] = pressed(PSP_CTRL_LTRIGGER);

	// Select + R is its own key (default: quick save menu). R pressed while Select is held stays
	// hidden from the game until it is released, so games reading R (N2 by default) don't see it.
	const bool select = pressed(PSP_CTRL_SELECT);
	const bool r = pressed(PSP_CTRL_RTRIGGER);
	if (!r) {
		r_in_combo = false;
	} else if (select && !r_for_game) {
		r_in_combo = true;
	}
	r_for_game = r && !r_in_combo;
	keys[Input::Keys::JOY_OTHER_0] = r_in_combo;
	keys[Input::Keys::JOY_SHOULDER_RIGHT] = r_for_game;

	psp_ctl_buttons.reset();
	if (ctl_on) {
		static const Input::Keys::InputKey joy[PCTL_N] = {
			Input::Keys::JOY_DPAD_UP, Input::Keys::JOY_DPAD_DOWN, Input::Keys::JOY_DPAD_LEFT,
			Input::Keys::JOY_DPAD_RIGHT, Input::Keys::JOY_A, Input::Keys::JOY_B, Input::Keys::JOY_X,
			Input::Keys::JOY_Y, Input::Keys::JOY_SHOULDER_LEFT, Input::Keys::JOY_SHOULDER_RIGHT,
			Input::Keys::JOY_START, Input::Keys::JOY_BACK };
		for (int i = 0; i < PCTL_N; ++i) {
			if (!ctl_mapped[i]) {
				continue;
			}
			// R pressed with Select stays the reserved quick save menu (JOY_OTHER_0 above)
			const bool down = i == PCTL_R ? r_for_game : pressed(pspurp_ctl_masks[i]);
			keys[joy[i]] = false;
			if (down) {
				for (auto b : ctl_act[i]) {
					psp_ctl_buttons[b] = true;
				}
			}
		}
	}
#ifdef PCTL_RELOAD_SELFTEST
	{ // PPSSPP test builds: log what each newly pressed PSP button does
		static unsigned int prev;
		const unsigned int edge = buttons & ~prev;
		prev = buttons;
		for (int i = 0; i < PCTL_N; ++i) {
			if (!(edge & pspurp_ctl_masks[i])) {
				continue;
			}
			std::string line = std::string("ctl: ") + pspurp_ctl_names[i] + " ->";
			if (ctl_on && ctl_mapped[i]) {
				for (auto b : ctl_act[i]) {
					line += std::string(" rpg:") + Input::kInputButtonNames.tag(b);
				}
			} else {
				line += " default";
			}
			lr_line("note", line.c_str());
		}
	}
#endif

	// The PSP only has one analog stick
	auto normalize = [](unsigned char value) {
		return static_cast<float>(static_cast<int>(value) - 127) / 128.f;
	};
	analog_input.primary.x = normalize(pad.Lx);
	analog_input.primary.y = normalize(pad.Ly);
	analog_input.secondary.x = 0.f;
	analog_input.secondary.y = 0.f;

	return true;
}

#ifdef PLAYER_PSP_EMU_DEBUG
#include <malloc.h>
#include <cstdio>
#include "game_player.h"
#include "main_data.h"
extern std::string psp_project_path;
namespace {
	// Emulator test builds only (this crashed real hardware): memory.txt gets every new heap peak
	void TrackMemory() {
		static int frame = 0;
		static size_t peak = 0;
		if (frame++ % 30 != 0) {
			return;
		}
		const struct mallinfo mi = mallinfo();
		const size_t used = mi.uordblks;
		if (used >= peak + 256 * 1024) {
			peak = used;
			if (!lr_card_ok()) {
				return;   // card-write safety (lastrun.h): asleep or below the memory floor
			}
			if (FILE* f = std::fopen((psp_project_path + "/memory.txt").c_str(), "a")) {
				std::fprintf(f, "peak_used_kb=%u heap_kb=%u map=%d\n", static_cast<unsigned>(used / 1024),
					static_cast<unsigned>(mi.arena / 1024),
					Main_Data::game_player ? Main_Data::game_player->GetMapId() : 0);
				std::fclose(f);
			}
		}
	}
}
#endif

void PspUi::UpdateDisplay() {
#ifdef PLAYER_PSP_EMU_DEBUG
	TrackMemory();
#endif
	// Wait for vblank: this makes the buffer we are about to write no longer scanned out
	sceDisplayWaitVblankStart();

	const int x_off = (SCREEN_WIDTH - frame_width) / 2;
	const int y_off = (SCREEN_HEIGHT - frame_height) / 2;

	uint32_t* dst = VramUncached(back_buffer) + y_off * LINE_SIZE + x_off;
	const uint32_t* src = frame_pixels.data();
	const size_t row_bytes = static_cast<size_t>(frame_width) * 4;

	for (int y = 0; y < frame_height; ++y) {
		std::memcpy(dst, src, row_bytes);
		dst += LINE_SIZE;
		src += frame_width;
	}

	// Show the freshly drawn buffer on the next vblank and draw into the other one next time
	sceDisplaySetFrameBuf(VramCached(back_buffer), LINE_SIZE, PSP_DISPLAY_PIXEL_FORMAT_8888,
		PSP_DISPLAY_SETBUF_NEXTFRAME);
	back_buffer ^= 1;

	psp_lastrun_frame();
}

void PspUi::SetScalingMode(ConfigEnum::ScalingMode) {
	// Only 1:1 is supported, the frame is always centered
}

void PspUi::ToggleStretch() {
	// Not supported
}

void PspUi::ToggleTouchUi() {
	// The PSP has no touchscreen
}

void PspUi::ToggleVsync() {
	// Frames are always synchronized with vblank
}

void PspUi::vGetConfig(Game_ConfigVideo& cfg) const {
	cfg.renderer.Lock("PSP (Software)");

	cfg.fps_limit.SetOptionVisible(true);
	cfg.vsync.SetOptionVisible(false);
	cfg.scaling_mode.SetOptionVisible(false);
	cfg.stretch.SetOptionVisible(false);
	cfg.touch_ui.SetOptionVisible(false);
}
