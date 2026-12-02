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

#include <algorithm>
#include <cstring>
#include <cerrno>
#include <ctime>
#include <cmath>

#include "baseui.h"
#include "input_source.h"
#include "player.h"
#include "output.h"
#include "game_system.h"
#include "main_data.h"
#include "version.h"

using namespace std::chrono_literals;

std::unique_ptr<Input::Source> Input::Source::Create(
		const Game_ConfigInput& cfg,
		Input::DirectionMappingArray directions,
		const std::string& replay_from_path)
{
	if (!replay_from_path.empty()) {
		auto path = replay_from_path.c_str();

		auto log_src = std::make_unique<Input::LogSource>(path, cfg, std::move(directions));

		if (*log_src) {
			return log_src;
		}
		Output::Error("Failed to open file for input replaying: {}", path);
	}

	return std::make_unique<Input::UiSource>(cfg, std::move(directions));
}

#ifdef PLAYER_PSP
// PSPURP per-game controls.cfg: buttons pressed through remapped PSP inputs (platform/psp/ui.cpp)
extern std::bitset<Input::BUTTON_COUNT> psp_ctl_buttons;
#endif

void Input::UiSource::DoUpdate(bool system_only) {
	keystates = DisplayUi->GetKeyStates();

	pressed_buttons = {};

	UpdateGamepad();
	UpdateTouch();

	// "Move with": which controls give the four directions. The bindings are not changed;
	// the analog stick always counts for directions unless "D-pad only" is chosen.
	const auto move_with = cfg.move_with.Get();
	auto is_direction = [](Input::InputButton b) {
		return b == Input::UP || b == Input::DOWN || b == Input::LEFT || b == Input::RIGHT;
	};
	auto is_dpad = [](Input::Keys::InputKey k) {
		return k == Input::Keys::JOY_DPAD_UP || k == Input::Keys::JOY_DPAD_DOWN
			|| k == Input::Keys::JOY_DPAD_LEFT || k == Input::Keys::JOY_DPAD_RIGHT;
	};
	auto is_stick = [](Input::Keys::InputKey k) {
		return k == Input::Keys::JOY_LSTICK_UP || k == Input::Keys::JOY_LSTICK_DOWN
			|| k == Input::Keys::JOY_LSTICK_LEFT || k == Input::Keys::JOY_LSTICK_RIGHT;
	};

	for (auto& bm: cfg.buttons) {
		if (keymask[bm.second]) {
			continue;
		}

		if (is_direction(bm.first)) {
			if ((move_with == ConfigEnum::MoveWith::StickOnly && is_dpad(bm.second))
					|| (move_with == ConfigEnum::MoveWith::DpadOnly && is_stick(bm.second))) {
				continue;
			}
		}

		if (!system_only || Input::IsSystemButton(bm.first)) {
			pressed_buttons[bm.first] = pressed_buttons[bm.first] || keystates[bm.second] || keystates_virtual[bm.second];
		}
	}

#ifdef PLAYER_PSP
	for (int i = 0; i < Input::BUTTON_COUNT; ++i) {
		if (psp_ctl_buttons[i] && (!system_only || Input::IsSystemButton(static_cast<Input::InputButton>(i)))) {
			pressed_buttons[i] = true;
		}
	}
#endif

#if defined(USE_JOYSTICK_AXIS) && defined(SUPPORT_JOYSTICK_AXIS)
	if (!system_only && move_with != ConfigEnum::MoveWith::DpadOnly) {
		pressed_buttons[Input::UP] = pressed_buttons[Input::UP] || keystates[Input::Keys::JOY_LSTICK_UP];
		pressed_buttons[Input::DOWN] = pressed_buttons[Input::DOWN] || keystates[Input::Keys::JOY_LSTICK_DOWN];
		pressed_buttons[Input::LEFT] = pressed_buttons[Input::LEFT] || keystates[Input::Keys::JOY_LSTICK_LEFT];
		pressed_buttons[Input::RIGHT] = pressed_buttons[Input::RIGHT] || keystates[Input::Keys::JOY_LSTICK_RIGHT];
	}
#endif
	keystates_virtual = {};

	Record();

	mouse_pos = DisplayUi->GetMousePosition();
}

void Input::UiSource::Update() {
	DoUpdate(false);
}

void Input::UiSource::UpdateSystem() {
	DoUpdate(true);
}

Input::LogSource::LogSource(const char* log_path, const Game_ConfigInput& cfg, DirectionMappingArray directions)
	: Source(cfg, std::move(directions)),
	log_file(FileFinder::Root().OpenInputStream(log_path, std::ios::in))
{
	if (!log_file) {
		Output::Error("Error reading input logfile {}", log_path);
		return;
	}

	std::string header;
	Utils::ReadLine(log_file, header);
	if (StartsWith(header, "H EasyRPG")) {
		std::string ver;
		Utils::ReadLine(log_file, ver);
		if (StartsWith(ver, "V 2")) {
			version = 2;
		} else {
			Output::Error("Unsupported logfile version {}", ver);
		}
	} else {
		Output::Debug("Using legacy inputlog format");
	}
}

void Input::LogSource::Update() {
	if (version == 2) {
		if (!Main_Data::game_system) {
			return;
		}

		if (last_read_frame == -1) {
			pressed_buttons.reset();

			std::string line;
			while (Utils::ReadLine(log_file, line) && !StartsWith(line, "F ")) {
				// no-op
			}
			if (!line.empty()) {
				keys = Utils::Tokenize(line.substr(2), [](char32_t c) { return c == ','; });
				if (!keys.empty()) {
					last_read_frame = atoi(keys[0].c_str());
				}
			}
		}
		if (Main_Data::game_system->GetFrameCounter() == last_read_frame) {
			for (const auto& key : keys) {
				Input::InputButton btn;
				if (Input::kInputButtonNames.etag(key.c_str(), btn)) {
					pressed_buttons[(int)btn] = true;
				}
			}
			last_read_frame = -1;
		}
	} else {
		log_file >> pressed_buttons;
	}

	if (!log_file) {
		Player::exit_flag = true;
	}

	Record();
}


bool Input::Source::InitRecording(const std::string& record_to_path) {
	if (!record_to_path.empty()) {
		auto path = record_to_path.c_str();

		record_log = std::make_unique<Filesystem_Stream::OutputStream>(FileFinder::Root().OpenOutputStream(path, std::ios::out | std::ios::trunc));

		if (!record_log) {
			Output::Error("Failed to open file {} for input recording : {}", path, strerror(errno));
			return false;
		}

		*record_log << "H EasyRPG Player Recording\n";
		*record_log << "V 2 " << Version::STRING << "\n";

		std::time_t t = std::time(nullptr);
		// trigraph ?-escapes
		std::string date = R"(????-??-?? ??:??:??)";
		char timestr[100];
		if (std::strftime(timestr, sizeof(timestr), "%Y-%m-%d %H:%M:%S", std::localtime(&t))) {
			date = std::string(timestr);
		}

		*record_log << "D " << date << '\n';
	}
	return true;
}

void Input::Source::Record() {
	if (record_log) {
		const auto& buttons = GetPressedNonSystemButtons();
		if (buttons.any()) {
			if (!Main_Data::game_system) {
				return;
			}
			int cur_frame = Main_Data::game_system->GetFrameCounter();
			if (cur_frame == last_written_frame) {
				return;
			}
			last_written_frame = cur_frame;

			*record_log << "F " << cur_frame;

			for (size_t i = 0; i < buttons.size(); ++i) {
				if (!buttons[i]) {
					continue;
				}

				*record_log << ',' << Input::kInputButtonNames[i];
			}

			*record_log << '\n';
		}
	}
}

void Input::Source::UpdateGamepad() {
	// Configuration
	if (cfg.gamepad_swap_analog.Get()) {
		std::swap(analog_input.primary, analog_input.secondary);
	}

	auto bit_swap = [&](Input::Keys::InputKey first, Input::Keys::InputKey second) {
		// No std::swap support for std::bitset
		bool tmp = keystates[first];
		keystates[first] = keystates[second];
		keystates[second] = tmp;
	};

#if defined(USE_JOYSTICK) && defined(SUPPORT_JOYSTICK)
	if (cfg.gamepad_swap_dpad_with_buttons.Get()) {
		bit_swap(Input::Keys::JOY_DPAD_UP, Input::Keys::JOY_Y);
		bit_swap(Input::Keys::JOY_DPAD_DOWN, Input::Keys::JOY_A);
		bit_swap(Input::Keys::JOY_DPAD_LEFT, Input::Keys::JOY_X);
		bit_swap(Input::Keys::JOY_DPAD_RIGHT, Input::Keys::JOY_B);
	}

	if (cfg.gamepad_swap_ab_and_xy.Get()) {
		bit_swap(Input::Keys::JOY_A, Input::Keys::JOY_B);
		bit_swap(Input::Keys::JOY_X, Input::Keys::JOY_Y);
	}
#endif

#if defined(USE_JOYSTICK_AXIS) && defined(SUPPORT_JOYSTICK_AXIS)
	// Primary Analog Stick (For directions, does not support diagonals)
	// Only the dominant axis counts, so a slightly diagonal push does not alternate between two
	// directions. Hysteresis: a direction is released below 80% of the dead zone and the axis only
	// changes when the other one is clearly larger.
	{
		const float x = analog_input.primary.x;
		const float y = analog_input.primary.y;
		const float ax = std::fabs(x);
		const float ay = std::fabs(y);
		const float dead_zone = static_cast<float>(cfg.stick_dead_zone.Get()) / 100.0f;
		const float release = dead_zone * 0.8f;
		if (stick_axis == 0) {
			if (ax >= dead_zone || ay >= dead_zone) {
				stick_axis = (ax >= ay) ? 1 : 2;
			}
		} else if (ax < release && ay < release) {
			stick_axis = 0;
		} else if (stick_axis == 1 && ay > ax * 1.3f) {
			stick_axis = 2;
		} else if (stick_axis == 2 && ax > ay * 1.3f) {
			stick_axis = 1;
		}
		keystates[Input::Keys::JOY_LSTICK_RIGHT] = stick_axis == 1 && x > 0.0f;
		keystates[Input::Keys::JOY_LSTICK_LEFT] = stick_axis == 1 && x < 0.0f;
		keystates[Input::Keys::JOY_LSTICK_UP] = stick_axis == 2 && y < 0.0f;
		keystates[Input::Keys::JOY_LSTICK_DOWN] = stick_axis == 2 && y > 0.0f;
	}

	// Secondary Analog Stick (For other things, supports diagonals)
	if (analog_input.secondary.x > JOYSTICK_STICK_SENSIBILITY || analog_input.secondary.x < -JOYSTICK_STICK_SENSIBILITY ||
		analog_input.secondary.y > JOYSTICK_STICK_SENSIBILITY || analog_input.secondary.y < -JOYSTICK_STICK_SENSIBILITY) {

		auto angle = static_cast<int>(std::atan2(analog_input.secondary.y, analog_input.secondary.x) * 180.0f / M_PI);
		if (angle >= -22 && angle <= 22) {
			keystates[Input::Keys::JOY_RSTICK_RIGHT] = true;
		} else if (angle >= 23 && angle <= 67) {
			keystates[Input::Keys::JOY_RSTICK_DOWN_RIGHT] = true;
		} else if (angle >= 68 && angle <= 112) {
			keystates[Input::Keys::JOY_RSTICK_DOWN] = true;
		} else if (angle >= 113 && angle <= 157) {
			keystates[Input::Keys::JOY_RSTICK_DOWN_LEFT] = true;
		} else if (angle >= 158 || angle <= -158) {
			keystates[Input::Keys::JOY_RSTICK_LEFT] = true;
		} else if (angle >= -157 && angle <= -113) {
			keystates[Input::Keys::JOY_RSTICK_UP_LEFT] = true;
		} else if (angle >= -112 && angle <= -68) {
			keystates[Input::Keys::JOY_RSTICK_UP] = true;
		} else if (angle >= -67 && angle <= -23) {
			keystates[Input::Keys::JOY_RSTICK_UP_RIGHT] = true;
		}
	}

	// Trigger
	analog_input = DisplayUi->GetAnalogInput();
	keystates[Input::Keys::JOY_LTRIGGER_FULL] = (analog_input.trigger_left > AnalogInput::kMaxValue * 0.9);
	keystates[Input::Keys::JOY_LTRIGGER_SOFT] =
			(analog_input.trigger_left > JOYSTICK_TRIGGER_SENSIBILITY) &&
			!keystates[Input::Keys::JOY_LTRIGGER_FULL];
	keystates[Input::Keys::JOY_RTRIGGER_FULL] = (analog_input.trigger_right > AnalogInput::kMaxValue * 0.9);
	keystates[Input::Keys::JOY_RTRIGGER_SOFT] =
			(analog_input.trigger_right > JOYSTICK_TRIGGER_SENSIBILITY) &&
			!keystates[Input::Keys::JOY_RTRIGGER_FULL];
#endif
}

void Input::Source::UpdateTouch() {
#if !defined(_MSC_VER) || _MSC_VER >= 1930
#if defined(USE_TOUCH) && defined(SUPPORT_TOUCH)
	// process touch input
	// only the exact finger count is true, e.g. when "3 fingers" then "2" and "1" are false
	keystates[Input::Keys::ONE_FINGER] = false;
	keystates[Input::Keys::TWO_FINGERS] = false;
	keystates[Input::Keys::THREE_FINGERS] = false;
	keystates[Input::Keys::FOUR_FINGERS] = false;
	keystates[Input::Keys::FIVE_FINGERS] = false;

	auto& touch = DisplayUi->GetTouchInput();

	for (auto& finger: touch) {
		if (!finger.prev_frame_pressed && finger.pressed) {
			// Touch just started
			finger.prev_frame_pressed = true;
			finger.touch_begin = Game_Clock::now();
		}

		if (finger.prev_frame_pressed && !finger.pressed) {
			// Touch just ended
			finger.prev_frame_pressed = false;
			finger.touch_end = Game_Clock::now();
		}
	}

	// How many fingers pressed is evaluated after all fingers left the screen
	// While they are on screen it is handled like motion / mouse
	if (!std::any_of(touch.begin(), touch.end(), [](auto& finger) { return finger.pressed; })) {
		auto now = Game_Clock::now();
		// The time limits are arbitrary.

		// The fingers do not leave the touchpad at the exact same millisecond
		// To prevent wrong detections (e.g. one finger when two fingers left) wait, until one finger left for 50ms
		if (std::count_if(touch.begin(), touch.end(), [now](auto& finger) {
			return now - finger.touch_end >= 50ms;
		}) >= 1) {
			// Count every finger that recently left and wasn't a long press
			int fingers = std::count_if(touch.begin(), touch.end(), [now](auto& finger) {
				return now - finger.touch_end <= 200ms && finger.touch_end - finger.touch_begin <= 500ms;
			});

			if (fingers > 0) {
				keystates[Input::Keys::ONE_FINGER + fingers - 1] = true;
			}
		}
	}
#endif
#endif
}

void Input::Source::AddRecordingData(Input::RecordingData type, std::string_view data) {
	if (record_log) {
		*record_log << static_cast<char>(type) << " " << data << "\n";
	}
}

void Input::Source::SimulateKeyPress(Input::Keys::InputKey key) {
	keystates_virtual[key] = true;
}

void Input::LogSource::UpdateSystem() {
	// input log does not record actions outside of logical frames.
}

void Input::TouchInput::Down(int64_t id, int x, int y) {
	this->id = id;
	this->position = { x, y };
	this->pressed = true;
}

void Input::TouchInput::Up() {
	id = -1;
	pressed = false;
}
