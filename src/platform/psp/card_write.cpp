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

#include "card_write.h"
#include <pspiofilemgr.h>
#include <pspthreadman.h>
#include <cstdint>
#include <utility>
#include <vector>
#include "lastrun.h"

namespace {
	// An append-mode file (easyrpg_log.txt) is written out once this much is collected, or on flush
	constexpr size_t append_chunk = 16 * 1024;
	// A pending append (the log while the card is off) keeps at most this much: older text is cut, and said so
	constexpr size_t append_pending_cap = 128 * 1024;
	// A write the card refuses outright (open/write error) is tried this often before it is given up (logged)
	constexpr unsigned max_failures = 3;

	// The streams are written on the main thread (static initialisation runs there)
	const SceUID card_main_thread = sceKernelGetThreadId();

	struct Pending {
		std::string path;
		std::string data;
		bool append;
		unsigned failures;
		size_t cut;              // bytes of a pending append cut at append_pending_cap
		uint64_t since;          // first deferral (sceKernelGetSystemTimeWide)
	};
	std::vector<Pending> pending;
	uint64_t last_retry = 0;

	const char* BaseName(const std::string& path) {
		const auto pos = path.find_last_of('/');
		return path.c_str() + (pos == std::string::npos ? 0 : pos + 1);
	}

	bool WriteAll(SceUID fd, const std::string& data) {
		size_t done = 0;
		while (done < data.size()) {
			const int n = sceIoWrite(fd, data.data() + done, data.size() - done);
			if (n <= 0) {
				return false;
			}
			done += static_cast<size_t>(n);
		}
		return true;
	}

	// 1 = written, 0 = not now (asleep, low memory, lock busy), -1 = the card refused it
	int Commit(const std::string& path, const std::string& data, bool append) {
		if (!lr_card_begin(BaseName(path), 500000)) {
			return 0;
		}
		bool ok;
		if (append) {
			const SceUID fd = sceIoOpen(path.c_str(), PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
			ok = fd >= 0;
			if (ok) {
				sceIoLseek32(fd, 0, PSP_SEEK_END);
				ok = WriteAll(fd, data);
				sceIoClose(fd);
			}
		} else {
			// Written to <path>.tmp, then renamed over the file: a power loss never leaves a half-written save
			const std::string tmp = path + ".tmp";
			const SceUID fd = sceIoOpen(tmp.c_str(), PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
			ok = fd >= 0;
			if (ok) {
				ok = WriteAll(fd, data);
				sceIoClose(fd);
				if (ok) {
					sceIoRemove(path.c_str());   // FAT: rename does not replace an existing file
					ok = sceIoRename(tmp.c_str(), path.c_str()) >= 0;
				} else {
					sceIoRemove(tmp.c_str());
				}
			}
		}
		lr_card_end();
		return ok ? 1 : -1;
	}

	void AddPending(const std::string& path, std::string data, bool append, bool failed) {
		for (auto& p : pending) {
			if (p.path != path) {
				continue;
			}
			if (append) {
				p.data += data;         // joined to what waits (a waiting full write stays a full write)
			} else {
				p.data = std::move(data);   // latest wins
				p.append = false;
				p.cut = 0;
			}
			if (failed) {
				++p.failures;
			}
			if (p.append && p.data.size() > append_pending_cap) {
				const size_t cut = p.data.size() - append_pending_cap;
				p.data.erase(0, cut);
				p.cut += cut;
			}
			return;
		}
		lr_tty_line("card write pending: ", BaseName(path));
		pending.push_back({ path, std::move(data), append, failed ? 1u : 0u, 0, static_cast<uint64_t>(sceKernelGetSystemTimeWide()) });
	}

	void Write(const std::string& path, std::string data, bool append) {
		if (sceKernelGetThreadId() != card_main_thread) {
			// Not expected (all engine file writes run on the main thread): written directly under the lock
			if (Commit(path, data, append) == 1) {
				return;
			}
			lr_tty_line("card write from another thread not written: ", BaseName(path));
			return;
		}
		bool waiting = false;
		for (auto& p : pending) {
			waiting = waiting || p.path == path;
		}
		// Behind a pending write of the same file: queued after it, never written before it
		const int r = waiting ? 0 : Commit(path, data, append);
		if (r != 1) {
			AddPending(path, std::move(data), append, r < 0);
		}
	}

	// Writes what waits; the lastrun lines are written after the card lock is given back
	void RetryPending(bool at_exit) {
		for (size_t i = 0; i < pending.size();) {
			if (!at_exit && !lr_card_ok()) {
				return;          // asleep or below the floor: nothing to try (no stdout line per frame)
			}
			Pending& p = pending[i];
			const int r = Commit(p.path, p.data, p.append);
			if (r == 0) {
				return;          // lock busy: next time
			}
			const unsigned ms = static_cast<unsigned>((sceKernelGetSystemTimeWide() - p.since) / 1000);
			if (r == 1) {
				if (p.cut) {
					lr_printf("warn", "card write %s: %u bytes of the waiting log text cut while the card was off",
						BaseName(p.path), static_cast<unsigned>(p.cut));
				}
				lr_printf("cardwrite", "%s written after %u ms deferred (%u bytes)", BaseName(p.path), ms,
					static_cast<unsigned>(p.data.size()));
			} else if (++p.failures < max_failures) {
				++i;
				continue;
			} else {
				lr_printf("error", "card write failed %u times, given up: %s (%u bytes)", p.failures, p.path.c_str(),
					static_cast<unsigned>(p.data.size()));
			}
			pending.erase(pending.begin() + i);
		}
	}
}

PspCardStreamBuf::PspCardStreamBuf(std::string path, bool append) : path(std::move(path)), append(append) {
	setp(nullptr, nullptr);   // every character goes through overflow / xsputn into data
}

PspCardStreamBuf::~PspCardStreamBuf() {
	if (!append || !data.empty()) {
		Write(path, std::move(data), append);
	}
}

PspCardStreamBuf::int_type PspCardStreamBuf::overflow(int_type c) {
	if (traits_type::eq_int_type(c, traits_type::eof())) {
		return traits_type::not_eof(c);
	}
	data.push_back(traits_type::to_char_type(c));
	if (append && data.size() >= append_chunk) {
		sync();
	}
	return c;
}

std::streamsize PspCardStreamBuf::xsputn(const char* s, std::streamsize n) {
	data.append(s, static_cast<size_t>(n));
	if (append && data.size() >= append_chunk) {
		sync();
	}
	return n;
}

int PspCardStreamBuf::sync() {
	// A full write (save, config) goes to the card once, when the stream is closed
	if (append && !data.empty()) {
		std::string chunk;
		chunk.swap(data);
		Write(path, std::move(chunk), true);
	}
	return 0;
}

void psp_card_retry() {
	lr_mem_low();   // detects the memory floor transitions even when nothing is written (cached, 250 ms)
	if (pending.empty()) {
		return;
	}
	const uint64_t now = sceKernelGetSystemTimeWide();
	if (now - last_retry < 250000) {
		return;
	}
	last_retry = now;
	RetryPending(false);
}

void psp_card_flush_at_exit() {
	if (pending.empty() || sceKernelGetThreadId() != card_main_thread) {
		return;
	}
	RetryPending(true);
	for (const auto& p : pending) {
		lr_printf("error", "card write not done at exit: %s (%u bytes)", p.path.c_str(),
			static_cast<unsigned>(p.data.size()));
	}
}
