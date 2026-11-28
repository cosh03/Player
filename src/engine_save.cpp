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

#include "engine_save.h"

#include <ctime>
#include <lcf/lsd/reader.h>
#include "filefinder.h"
#include "game_constants.h"
#include "main_data.h"
#include "output.h"
#include "player.h"
#include "scene.h"
#include "scene_map.h"
#include "scene_save.h"

namespace {
	// Logical frames (60 per second)
	constexpr int kAutosaveInterval = 5 * 60 * 60; // free play without any other trigger
	constexpr int kAutosaveMinGap = 15 * 60; // a trigger waits until this long after the last autosave

	struct SlotInfo {
		bool exists = false;
		double timestamp = 0.0;
	};

	bool cache_valid = false;
	SlotInfo slots[EngineSave::kSpecialSlotCount];
	int next_autosave = 0;

	bool autosave_pending = false;
	int frames_at_rest = 0; // free play since the last engine save
	int frames_since_autosave = kAutosaveMinGap;

	std::string SlotFilename(const FilesystemView& fs, int slot) {
		return Scene_Save::GetSaveFilename(fs, slot);
	}

	void FillCache() {
		if (cache_valid) {
			return;
		}
		cache_valid = true;

		auto fs = FileFinder::Save();
		double oldest = 0.0;
		next_autosave = 0;
		for (int i = 0; i < EngineSave::kSpecialSlotCount; ++i) {
			slots[i] = {};
			if (!fs) {
				continue;
			}
			std::string file = fs.FindFile(fmt::format("Save{:02d}.lsd", EngineSave::FirstSpecialSlot() + i));
			if (file.empty()) {
				continue;
			}
			slots[i].exists = true;
			auto is = fs.OpenInputStream(file);
			if (is) {
				auto save = lcf::LSD_Reader::Load(is, Player::encoding);
				if (save) {
					slots[i].timestamp = save->title.timestamp;
				}
			}
		}

		// Rotation continues with a missing autosave or else the oldest one
		for (int i = 0; i < EngineSave::kAutosaveCount; ++i) {
			const auto& s = slots[1 + i];
			if (!s.exists) {
				next_autosave = i;
				break;
			}
			if (i == 0 || s.timestamp < oldest) {
				oldest = s.timestamp;
				next_autosave = i;
			}
		}
	}

	bool WriteSlot(int index) {
		auto fs = FileFinder::Save();
		if (!fs) {
			return false;
		}
		const int slot = EngineSave::FirstSpecialSlot() + index;
		// Not counted as a game save: the save count and last slot the game sees stay unchanged
		bool ok = Scene_Save::Save(fs, slot, true, false);
		if (ok) {
			slots[index].exists = true;
			slots[index].timestamp = lcf::LSD_Reader::GenerateTimestamp();
		}
		frames_at_rest = 0;
		return ok;
	}
}

int EngineSave::QuickSlot() {
	return FirstSpecialSlot();
}

int EngineSave::AutosaveSlot(int i) {
	return FirstSpecialSlot() + 1 + i;
}

int EngineSave::FirstSpecialSlot() {
	int max_files = Main_Data::game_constants ? Main_Data::game_constants->MaxSaveFiles() : 15;
	return max_files + 1;
}

std::string EngineSave::SlotLabel(int slot) {
	int i = slot - FirstSpecialSlot();
	if (i == 0) {
		return "Quick save";
	}
	if (i > 0 && i <= kAutosaveCount) {
		return fmt::format("Autosave {}", i);
	}
	return {};
}

bool EngineSave::IsAutosaveEnabled() {
	return Player::player_config.autosave.Get();
}

bool EngineSave::HasAny() {
	FillCache();
	for (const auto& s: slots) {
		if (s.exists) {
			return true;
		}
	}
	return false;
}

bool EngineSave::HasQuickSave() {
	FillCache();
	return slots[0].exists;
}

std::string EngineSave::QuickSaveAge() {
	FillCache();
	if (!slots[0].exists) {
		return {};
	}
	return FormatAge(slots[0].timestamp);
}

std::string EngineSave::FormatAge(double timestamp) {
	if (timestamp <= 0.0) {
		return {};
	}
	const long long diff = static_cast<long long>(std::time(nullptr)) -
		static_cast<long long>(lcf::LSD_Reader::ToUnixTimestamp(timestamp));
	if (diff < 60) {
		return "just now";
	}
	if (diff < 60 * 60) {
		return fmt::format("{} min ago", diff / 60);
	}
	if (diff < 24 * 60 * 60) {
		return fmt::format("{} h ago", diff / (60 * 60));
	}
	const long long days = diff / (24 * 60 * 60);
	return fmt::format("{} day{} ago", days, days == 1 ? "" : "s");
}

bool EngineSave::SaveQuick() {
	FillCache();
	bool ok = WriteSlot(0);
	Output::Debug("Quick save to slot {}: {}", QuickSlot(), ok ? "ok" : "failed");
	return ok;
}

bool EngineSave::SaveAuto() {
	FillCache();
	const int i = next_autosave;
	bool ok = WriteSlot(1 + i);
	Output::Debug("Autosave to slot {}: {}", AutosaveSlot(i), ok ? "ok" : "failed");
	next_autosave = (i + 1) % kAutosaveCount;
	autosave_pending = false;
	frames_since_autosave = 0;
	return ok;
}

bool EngineSave::LoadQuick() {
	auto fs = FileFinder::Save();
	if (!fs) {
		return false;
	}
	std::string file = fs.FindFile(fmt::format("Save{:02d}.lsd", QuickSlot()));
	if (file.empty()) {
		return false;
	}
	Player::LoadSavegame(file, QuickSlot());
	return true;
}

void EngineSave::RequestAutosave() {
	autosave_pending = true;
}

bool EngineSave::TickAutosave(bool at_rest) {
	if (frames_since_autosave < kAutosaveMinGap) {
		++frames_since_autosave;
	}
	if (!at_rest) {
		return false;
	}
	++frames_at_rest;
	if (!IsAutosaveEnabled()) {
		return false;
	}
	if (autosave_pending && frames_since_autosave >= kAutosaveMinGap) {
		return true;
	}
	return frames_at_rest >= kAutosaveInterval;
}

void EngineSave::OnExitRequested() {
	if (!IsAutosaveEnabled() || !Scene::instance || Scene::instance->type != Scene::Map) {
		return;
	}
	auto* map = static_cast<Scene_Map*>(Scene::instance.get());
	if (!map->IsAtRest(false)) {
		return;
	}
	SaveAuto();
}

void EngineSave::OnGameStarted() {
	autosave_pending = false;
	frames_at_rest = 0;
	frames_since_autosave = 0;
}

void EngineSave::OnReset() {
	OnGameStarted();
	cache_valid = false;
}
