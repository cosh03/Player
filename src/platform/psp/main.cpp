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
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>
#include "player.h"
#include "rpgp_launch.h"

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
// Leave 1 MB of the user memory for the kernel
PSP_HEAP_SIZE_KB(-1024);

#ifdef PLAYER_PSP_EMU_DEBUG
std::string psp_project_path;
#endif

// Path of this EBOOT (argv[0]): RetroArch cores started for ROM games come back here
std::string psp_eboot_path;

// TUPRP launcher (argv[2]): EBOOT started when the game quits instead of the XMB; empty = XMB
std::string psp_return_eboot;

// Folder for config.ini and the log when started by the TUPRP launcher (the engine EBOOT's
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
			std::free(memory_reserve);
			memory_reserve = nullptr;
			psp_memory_reserve_used = true;
			return;
		}
		// Nothing left to give back: the allocation fails (abort without exceptions)
		std::set_new_handler(nullptr);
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

// Leaves the program: chain-loads the return EBOOT when there is one (only returns when that
// fails), else the XMB. Called once the game has shut down (audio threads stopped, files closed):
// at the end of main, and by Output::Error (libcglue's exit() skips atexit handlers).
void psp_leave_game() {
	if (!return_started && !psp_return_eboot.empty()) {
		return_started = true;
		rpgp_return_to(psp_return_eboot.c_str(), psp_eboot_path.c_str());
	}
	sceKernelExitGame();
}

namespace {
	// Used when argv[0] does not contain the location of the EBOOT
	constexpr const char* DEFAULT_PROJECT_PATH = "ms0:/PSP/GAME/EasyRPG";

	// The HOME button ends the program: the main loop sees the flag and shuts down cleanly (a save
	// or config write in progress finishes). Killed after a few seconds if it does not.
	int ExitCallback(int /* arg1 */, int /* arg2 */, void* /* common */) {
		psp_exit_requested = true;
		sceKernelDelayThread(3 * 1000 * 1000);
		if (return_started) {
			// The main thread is already starting the launcher
			sceKernelDelayThread(3 * 1000 * 1000);
		}
		psp_leave_game();
		return 0;
	}

	int CallbackThread(SceSize /* args */, void* /* argp */) {
		int cbid = sceKernelCreateCallback("Exit Callback", ExitCallback, nullptr);
		sceKernelRegisterExitCallback(cbid);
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
		// TUPRP launcher: argv[1] = game folder, argv[2] = EBOOT to return to ("none" = XMB).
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

#ifdef PLAYER_PSP_EMU_DEBUG
	// Emulator test builds only (crashes real hardware): extra command line options, e.g.
	// --new-game --start-map-id 11 --start-position 12 11
	psp_project_path = project_path;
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
	Player::Run();

	// Back to the launcher or the XMB (returning alone is not guaranteed to do that)
	psp_leave_game();
	return Player::exit_code;
}
