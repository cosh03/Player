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

#ifndef EP_PLATFORM_PSP_CARD_WRITE_H
#define EP_PLATFORM_PSP_CARD_WRITE_H

#include <streambuf>
#include <string>

/*
 * Card-write safety (HW 2026-12-04, lastrun.h): every file the engine writes through its filesystem layer
 * (saves, config.ini, easyrpg_log.txt, screenshots) is collected in memory and written to the Memory Stick in
 * one go under lr_card_begin / lr_card_end: never beside another card write, never while the PSP sleeps, never
 * below the free memory floor. A write that is refused stays pending (path -> data, latest wins; appends are
 * joined) and psp_card_retry, called once per frame, writes it later. Nothing is dropped silently.
 */
class PspCardStreamBuf : public std::streambuf {
public:
	PspCardStreamBuf(std::string path, bool append);
	~PspCardStreamBuf() override;

protected:
	int_type overflow(int_type c) override;
	std::streamsize xsputn(const char* s, std::streamsize n) override;
	int sync() override;

private:
	std::string path;
	std::string data;
	bool append;
};

/** Once per frame (main thread): memory floor poll and pending writes. */
void psp_card_retry();

/** Before leaving: one last try for the pending writes (lastrun error line for what stays unwritten). */
void psp_card_flush_at_exit();

#endif
