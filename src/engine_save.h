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

#ifndef EP_ENGINE_SAVE_H
#define EP_ENGINE_SAVE_H

#include <string>

/**
 * Engine-managed savegames: one quick save slot and one autosave slot.
 *
 * They are ordinary SaveNN.lsd files placed directly after the game's regular slots
 * (MaxSaveFiles + 1 is the quick save, MaxSaveFiles + 2 the autosave), so they never
 * overwrite a slot the player can pick and any EasyRPG Player can load them.
 * Writing them does not touch game-visible state (save count, last save slot).
 * The autosave is overwritten every time. Earlier builds rotated three autosaves
 * (MaxSaveFiles + 2..4); the extra files are ignored now.
 *
 * Saving only happens on the main thread, from Scene_Map, when the map is "at rest"
 * (see Scene_Map::IsAtRest).
 */
namespace EngineSave {
	constexpr int kAutosaveCount = 1;
	constexpr int kSpecialSlotCount = 1 + kAutosaveCount;

	/** @return 1-based slot id of the quick save */
	int QuickSlot();

	/** @return 1-based slot id of the autosave */
	int AutosaveSlot();

	/** @return 1-based id of the first engine slot (== QuickSlot) */
	int FirstSpecialSlot();

	/** @return "Quick save" / "Autosave" for an engine slot, empty for a regular slot */
	std::string SlotLabel(int slot);

	/** @return true when the autosave option is enabled */
	bool IsAutosaveEnabled();

	/** @return true when any engine save file exists for the current game */
	bool HasAny();

	/** @return true when the quick save file exists */
	bool HasQuickSave();

	/** @return age of the quick save ("5 min ago"), empty when there is none */
	std::string QuickSaveAge();

	/** @return relative age of a savegame timestamp (TDateTime) */
	std::string FormatAge(double timestamp);

	/** Writes the quick save. Caller guarantees the map is at rest. */
	bool SaveQuick();

	/** Overwrites the autosave. Caller guarantees the map is at rest. */
	bool SaveAuto();

	/** Loads the quick save (from Scene_Map). */
	bool LoadQuick();

	/** An event worth an autosave happened (map changed, battle won) */
	void RequestAutosave();

	/**
	 * Called once per map frame by Scene_Map.
	 *
	 * @param at_rest whether the player has control right now
	 * @return true when an autosave should be written now
	 */
	bool TickAutosave(bool at_rest);

	/** The program is closing (HOME, window closed): autosave when the map is at rest */
	void OnExitRequested();

	/** A game was started or loaded: forget pending triggers and restart the timers */
	void OnGameStarted();

	/** New game session (title screen, game browser): also forget the cached slot info */
	void OnReset();
}

#endif
