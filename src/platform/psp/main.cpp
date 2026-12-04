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

#include <pspkernel.h>
#include <pspthreadman.h>
#include <psppower.h>
#include <pspsdk.h>
#include <pspsysmem.h>
#include <malloc.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <vector>
#include "player.h"
#include "lastrun.h"
#include "leave.h"
#include "pspurp_launch.h"
#include "card_write.h"

#ifndef PLAYER_PSP_VERSION
#  define PLAYER_PSP_VERSION "unknown"
#endif

#include <cerrno>
#include <sys/types.h>

// newlib for the PSP has no chown and ftruncate. Libraries need them for features the Player does
// not use (setting the owner when extracting LZH archives, writing sound files), so a stub that
// fails cleanly is enough to link them.
extern "C" {
int chown(const char* /* path */, uid_t /* owner */, gid_t /* group */) {
	errno = ENOSYS;
	return -1;
}

int ftruncate(int /* fd */, off_t /* length */) {
	errno = ENOSYS;
	return -1;
}
}

PSP_MODULE_INFO("EasyRPG Player", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
// Size <= 0 = the largest free block minus PSP_HEAP_THRESHOLD_SIZE_KB, so the heap follows what the console
// gives: ~21 MB on a PSP-1000, ~49 MB on a PSP-2000/3000/Street (EBOOT MEMSIZE=1, CMakeLists.txt)
PSP_HEAP_SIZE_KB(-1024);
PSP_HEAP_THRESHOLD_SIZE_KB(3072);   // this PSPSDK ignores a negative heap size: the heap is the largest free block minus
                                    // this threshold (default 512 KB). 3 MB stay outside it: thread stacks, audio and the
                                    // PSPURP HOME menu's 272 KB overlay (without it HOME fell through to the XMB dialog)

// Size of the libc heap block, measured when libcglue's _sbrk sets it up (linked with --wrap=_sbrk):
// the heap size is not exported, and probing it by allocating until it fails crashes real hardware.
namespace {
	volatile unsigned heap_bytes = 0;
}

extern "C" {
void* __real__sbrk(ptrdiff_t incr);
void* __wrap__sbrk(ptrdiff_t incr) {
	if (heap_bytes != 0) {
		return __real__sbrk(incr);
	}
	// The first call allocates the whole heap block from the user partition
	const SceSize before = sceKernelMaxFreeMemSize();
	void* res = __real__sbrk(incr);
	const SceSize after = sceKernelMaxFreeMemSize();
	if (before > after) {
		heap_bytes = before - after;
	}
	return res;
}
}

unsigned psp_heap_kb() {
	if (heap_bytes == 0) {
		std::free(std::malloc(16));
	}
	return heap_bytes / 1024;
}

// Game folder (also where the PSPURP controls.cfg is read from, ui.cpp)
std::string psp_project_path;

// Path of this EBOOT (argv[0]): kernel_functions.prx is looked for next to it when returning
std::string psp_eboot_path;

// PSPURP launcher (argv[2]): EBOOT started when the game quits instead of the XMB; empty = XMB
std::string psp_return_eboot;

// Folder for config.ini and the log when started by the PSPURP launcher (the engine EBOOT's
// folder); empty = the shared ms0:/PSP/GAME/EasyRPG of standalone EBOOTs (game_config.cpp)
std::string psp_config_dir;

// Set by the HOME button callback, checked by PspUi::ProcessEvents
volatile bool psp_exit_requested = false;

// Out of memory: a failed allocation releases this reserve and is retried; the main loop then frees
// the caches at a safe point (PspUi::ProcessEvents) and calls psp_arm_memory_reserve again.
volatile bool psp_memory_reserve_used = false;

namespace {
	void* memory_reserve = nullptr;

	void OutOfMemoryHandler() {
		if (memory_reserve) {
			// Logged by PspUi::ProcessEvents (this may run on an audio thread)
			std::free(memory_reserve);
			memory_reserve = nullptr;
			psp_memory_reserve_used = true;
			return;
		}
		// Nothing left to give back. Throwing std::bad_alloc would end in abort() (no exceptions in
		// the engine): leave the same way as every other exit instead.
		lr_line("oom", "operator new failed, the 1 MB reserve was already used");
		psp_leave("oom");
	}
}

void psp_arm_memory_reserve() {
	if (!memory_reserve) {
		memory_reserve = std::malloc(1024 * 1024);
	}
	std::set_new_handler(OutOfMemoryHandler);
}

namespace {
	volatile bool return_started = false;
}

// The one way out of the program (leave.h): chain-loads the return EBOOT when the PSPURP launcher started
// the game, else the XMB. lastrun.log gets exit= (first caller only) and leave= right before.
void psp_leave(const char* reason) {
	// HOME -> "Quit game? Yes" goes to the XMB like every PSP game (exit=home + leave=xmb, sceKernelExitGame), never to
	// the launcher: the system stays in its exiting state after a HOME quit, so a chain-loaded launcher would get the
	// leftover request and hang on "Please wait" at its own HOME.
	if (psp_exit_requested || !strcmp(reason, "home")) {
		lr_home_exit_game();
	}
	psp_card_flush_at_exit();
	lr_exit(reason);
	if (!return_started && !psp_return_eboot.empty()) {
		return_started = true;
		lr_leave(psp_return_eboot.c_str());
		// Only returns when the chain-load failed
		pspurp_return_to(psp_return_eboot.c_str(), psp_eboot_path.c_str(), reason);
		lr_line("note", "chain-load failed");
	}
	lr_leave(nullptr);
	sceKernelExitGame();
	for (;;) {
		sceKernelDelayThread(1000 * 1000);
	}
}

// libc and libstdc++ ways out (linked with --wrap, CMakeLists.txt): exit(), _exit(), abort() (also the end of
// std::terminate and assert) would go to the XMB through libcglue. They take the shared way out instead.
extern "C" {
[[noreturn]] void __wrap_exit(int code) {
	if (code != 0) {
		lr_printf("note", "exit(%d) called", code);
	}
	psp_leave(code == 0 ? "quit" : "error");
}

[[noreturn]] void __wrap__exit(int code) {
	if (code != 0) {
		lr_printf("note", "_exit(%d) called", code);
	}
	psp_leave(code == 0 ? "quit" : "error");
}

[[noreturn]] void __wrap_abort() {
	lr_line("error", "abort() called (internal error)");
	psp_leave("error");
}

[[noreturn]] void __wrap___assert_func(const char* file, int line, const char* func, const char* expr) {
	lr_printf("error", "assertion failed: %s\n%s:%d %s", expr ? expr : "?", file ? file : "?", line,
		func ? func : "");
	psp_leave("error");
}
}

namespace {
	[[noreturn]] void TerminateHandler() {
		lr_line("error", "std::terminate (uncaught exception)");
		psp_leave("error");
	}
}

namespace {
	// Used when argv[0] does not contain the location of the EBOOT
	constexpr const char* DEFAULT_PROJECT_PATH = "ms0:/PSP/GAME/EasyRPG";

	// HOME -> Yes fallback: the program is left 3 s after the request when the main loop did not get there
	[[noreturn]] void HomeFallback() {
		sceKernelDelayThread(3 * 1000 * 1000);
		if (return_started) {
			// The main thread is already starting the launcher
			sceKernelDelayThread(3 * 1000 * 1000);
		}
		psp_leave("home");
	}

	int HomeFallbackThread(SceSize /* args */, void* /* argp */) {
		HomeFallback();
	}

	// The HOME button ends the program: the main loop sees the flag and shuts down cleanly (a save
	// or config write in progress finishes). The callback itself returns at once; a thread leaves
	// after a few seconds if the main loop does not.
	int ExitCallback(int /* arg1 */, int /* arg2 */, void* /* common */) {
		if (psp_exit_requested) {
			return 0;
		}
		psp_exit_requested = true;
		int thid = sceKernelCreateThread("Exit Fallback", HomeFallbackThread, 0x11, 0x4000, PSP_THREAD_ATTR_USER, nullptr);
		if (thid < 0 || sceKernelStartThread(thid, 0, nullptr) < 0) {
			// No thread: wait here
			HomeFallback();
		}
		return 0;
	}

	// Sleep / standby: no card write may run across a suspend (HW 2026-12-04: the card's whole free space
	// became one lost cluster chain). lr_suspend takes the card locks, waits for a write in flight and keeps
	// them while asleep; card writes refused meanwhile stay pending (card_write.cpp).
	int PowerCallback(int /* unknown */, int flags, void* /* common */) {
		if (flags & (PSP_POWER_CB_SUSPENDING | PSP_POWER_CB_STANDBY)) {
			lr_suspend(1);
		} else if (flags & PSP_POWER_CB_RESUME_COMPLETE) {
			lr_suspend(0);
		}
		return 0;
	}

	int CallbackThread(SceSize /* args */, void* /* argp */) {
		int cbid = sceKernelCreateCallback("Exit Callback", ExitCallback, nullptr);
		sceKernelRegisterExitCallback(cbid);
		int pcb = sceKernelCreateCallback("Power Callback", PowerCallback, nullptr);
		if (pcb >= 0 && scePowerRegisterCallback(-1, pcb) < 0) {
			for (int slot = 0; slot < 16; ++slot) {
				if (scePowerRegisterCallback(slot, pcb) >= 0) {
					break;
				}
			}
		}
		sceKernelSleepThreadCB();
		return 0;
	}

	void SetupCallbacks() {
		int thid = sceKernelCreateThread("Callback Thread", CallbackThread, 0x11, 0xFA0, 0, nullptr);
		if (thid >= 0) {
			sceKernelStartThread(thid, 0, nullptr);
		}
	}

	std::string ParentDir(const std::string& path) {
		auto pos = path.find_last_of('/');
		return pos == std::string::npos ? std::string() : path.substr(0, pos);
	}

	std::string GetProjectPath(const char* exe_path) {
		// The EBOOT lives in the game folder, so the game data next to it is found
		if (exe_path == nullptr) {
			return DEFAULT_PROJECT_PATH;
		}
		std::string exe = exe_path;
		auto pos = exe.find_last_of('/');
		if (pos == std::string::npos) {
			return DEFAULT_PROJECT_PATH;
		}
		return exe.substr(0, pos);
	}
}

extern volatile unsigned psp_audio_underruns;

namespace {
	// Free memory for the game: the part of the heap block malloc has not taken yet, what malloc holds
	// free, and the rest of the user partition (mallinfo walks the free lists, it does not allocate)
	unsigned FreeMemKb() {
		const struct mallinfo mi = mallinfo();
		const unsigned heap = psp_heap_kb() * 1024u;
		const unsigned untouched = heap > static_cast<unsigned>(mi.arena) ? heap - mi.arena : 0;
		return (untouched + mi.fordblks + sceKernelTotalFreeMemSize()) / 1024;
	}

	void WriteMemLine(const char* key) {
		const unsigned free_kb = sceKernelTotalFreeMemSize() / 1024;
		const unsigned heap_kb = psp_heap_kb();
		lr_printf(key, "free_kb=%u max_kb=%u total_kb=%u heap_kb=%u", free_kb,
			static_cast<unsigned>(sceKernelMaxFreeMemSize() / 1024), heap_kb + free_kb, heap_kb);
	}
}

// Called by PspUi::UpdateDisplay once per frame: first_frame milestone, stats line every 30 s
void psp_lastrun_frame() {
	static uint64_t period_start = 0, last = 0;
	static unsigned frames = 0, worst_us = 0;
	psp_card_retry();
	const uint64_t now = sceKernelGetSystemTimeWide();
	if (last == 0) {
		lr_milestone("first_frame");
		lr_printf("mem", "after_init free_kb=%u max_kb=%u (the HOME menu overlay needs a 272 KB block)", (unsigned)sceKernelTotalFreeMemSize() / 1024, (unsigned)sceKernelMaxFreeMemSize() / 1024);
		period_start = last = now;
		return;
	}
	const unsigned dt = static_cast<unsigned>(now - last);
	last = now;
	if (dt > worst_us) {
		worst_us = dt;
	}
	++frames;
	const uint64_t span = now - period_start;
	if (span >= 30 * 1000 * 1000) {
		// fps in tenths, integer math only (no float printf)
		const unsigned fps10 = static_cast<unsigned>(static_cast<uint64_t>(frames) * 10000000ULL / span);
		char pairs[128];
		std::snprintf(pairs, sizeof pairs, "fps=%u.%u worst_ms=%u underruns=%u mem_kb=%u", fps10 / 10,
			fps10 % 10, (worst_us + 500) / 1000, psp_audio_underruns, FreeMemKb());
		lr_stats(pairs);
		period_start = now;
		frames = 0;
		worst_us = 0;
	}
}

#ifdef PLAYER_PSP_AUDIO_STATS
// Diagnostic only: how much memory is left for the game, found by allocating until it fails
static void LogHeapSize() {
	static void* blocks[2048];
	size_t count = 0;
	while (count < 2048 && (blocks[count] = std::malloc(64 * 1024)) != nullptr) {
		++count;
	}
	for (size_t i = 0; i < count; ++i) {
		std::free(blocks[i]);
	}
	if (!lr_card_ok()) {
		return;
	}
	if (FILE* f = std::fopen("ms0:/PSP/GAME/EasyRPG/memory.txt", "w")) {
		std::fprintf(f, "heap_kb=%u\n", static_cast<unsigned>(count * 64));
		std::fclose(f);
	}
}
#endif

int main(int argc, char* argv[]) {
	// Full speed before anything is loaded (also set again by PspUi)
	scePowerSetClockFrequency(333, 333, 166);
	// Invalid float operations give NaN/Inf instead of killing the program
	pspSdkDisableFPUExceptions();
	SetupCallbacks();
	std::set_terminate(TerminateHandler);
#ifdef PLAYER_PSP_AUDIO_STATS
	LogHeapSize();
#endif

	psp_arm_memory_reserve();

	if (argc > 0 && argv[0]) {
		psp_eboot_path = argv[0];
	}
	std::vector<std::string> args = { psp_eboot_path };

	std::string project_path;
	if (argc > 1 && argv[1] && argv[1][0] && argv[1][0] != '-') {
		// PSPURP launcher: argv[1] = game folder, argv[2] = EBOOT to return to ("none" = XMB).
		// Saves stay in the game folder, config.ini and the log go next to this EBOOT.
		project_path = argv[1];
		while (project_path.size() > 1 && project_path.back() == '/') {
			project_path.pop_back();
		}
		if (argc > 2 && argv[2] && argv[2][0] && std::string(argv[2]) != "none") {
			psp_return_eboot = argv[2];
		}
		psp_config_dir = ParentDir(psp_eboot_path);
	} else {
		// Standalone: the EBOOT lives in the game folder (or in the folder of the game browser)
		project_path = GetProjectPath(argc > 0 ? argv[0] : nullptr);
	}
	args.push_back("--project-path");
	args.push_back(project_path);

	// lastrun.log in the game folder (format: pspurp-launcher/DESIGN.md, lastrun.log)
	{
		std::string name = project_path;
		auto slash = name.find_last_of('/');
		if (slash != std::string::npos) {
			name = name.substr(slash + 1);
		}
		lr_start((project_path + "/lastrun.log").c_str(), "easyrpg", PLAYER_PSP_VERSION, name.c_str(),
			project_path.c_str(), psp_return_eboot.empty() ? "none" : psp_return_eboot.c_str());
		WriteMemLine("mem");
	}

	psp_project_path = project_path;
#ifdef PLAYER_PSP_EMU_DEBUG
	// Emulator test builds only (crashes real hardware): extra command line options, e.g.
	// --new-game --start-map-id 11 --start-position 12 11
	if (FILE* extra = std::fopen((project_path + "/psp-args.txt").c_str(), "r")) {
		char word[256];
		while (std::fscanf(extra, "%255s", word) == 1) {
			args.push_back(word);
		}
		std::fclose(extra);
	}
#endif

	// Run Player
	Player::Init(std::move(args));
	lr_milestone("booted");
	Player::Run();

	// Back to the launcher or the XMB (returning alone is not guaranteed to do that)
	if (Player::exit_code != EXIT_SUCCESS) {
		psp_leave("error");
	}
	psp_leave(psp_exit_requested ? "home" : "quit");
}
