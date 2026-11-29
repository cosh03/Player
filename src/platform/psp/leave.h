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

#ifndef EP_PLATFORM_PSP_LEAVE_H
#define EP_PLATFORM_PSP_LEAVE_H

// platform/psp/main.cpp

/**
 * The one way out of the program, for every exit (title Shutdown, game end, HOME, Output::Error, out of
 * memory, exit/abort/terminate). Writes exit=<reason> and leave= to lastrun.log, then chain-loads the
 * return EBOOT (argv[2] from the PSPURP launcher, which gets argv[1] = "pspurp-return=<reason>"), or exits
 * to the XMB when there is none or the chain-load fails.
 *
 * @param reason quit | error | home | oom
 */
[[noreturn]] void psp_leave(const char* reason);

/** Size of the libc heap in KB (~23 MB on a PSP-1000, ~51 MB with the 64 MB models' extra memory). */
unsigned psp_heap_kb();

/** True when the console gave the extended memory of the PSP-2000/3000/Street. */
inline bool psp_large_memory() { return psp_heap_kb() > 32 * 1024; }

/** Once per displayed frame: lastrun.log first_frame milestone and stats lines. */
void psp_lastrun_frame();

#endif
