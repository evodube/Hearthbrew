// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include <map>
#include <set>
#include <string>

// Data\SKSE\Plugins\Hearthbrew.ini
namespace Ini
{
	class File;
}

namespace Config
{
	// Hearthbrew.ini itself, read and written as a file (see Ini.h): the settings and the mesh picks all go through it
	Ini::File& IniFile();

	// the sounds that can be turned up or down one by one: their names (a file's name without its take number) and
	// what the settings page calls them
	inline constexpr const char* kSoundNames[] = { "grind", "pour", "clink", "drip", "knob", "cork", "plop", "egg", "squish", "loop_flame", "loop_simmer",
		"loop_boil", "done", "fizzle", "bellows", "coal", "ignite", "chop", "light", "stopper", "pourliq", "mash" };
	inline constexpr const char* kSoundLabels[] = { "Pestle in the mortar", "Pouring powder", "Glass and stone set down", "Drops off the spout",
		"The brazier's ratchet", "The cork", "Powder into the water", "An egg cracking", "Berries squeezed", "The coals' fire", "Simmering", "Boiling", "Done chime", "Failed brew",
		"The bellows", "Charcoal onto the grate", "The coals catching", "The knife chopping", "The taper catching", "The flask's stopper",
		"A liquid poured in", "Mashing to a paste" };

	struct Values
	{
		bool  enabled = true;       // off: the alchemy lab is the game's own, as if we weren't here
		bool  ask = true;           // ask Quick Brew or Brew by Hand after each potion (off: always by hand)

		// The potions
		float maxBonus = 20.0f;      // percent a Master potion adds to the game's (strength, duration, price)
		float xpBonus = 25.0f;       // percent more Alchemy experience for a potion brewed by hand
		float levelXp = 10.0f;       // character level experience for each Master potion brewed by hand (less by rank)
		float failedPenalty = 5.0f;  // percent a Failed one loses
		std::string names[5]{ "Failed {name}", "Apprentice {name}", "Adept {name}", "Expert {name}", "Master {name}" };

		// The lab on screen
		float tiltDeg = 40.0f;      // how far you look down on it
		float zoom = 1.0f;          // > 1 closer, < 1 further back

		// Play
		float mouseSpeed = 1.0f;
		float uiScale = 1.0f;
		float fontScale = 1.0f;  // the text on its own, on top of the interface size
		float renderScale = 1.0f;  // the lab drawn at this share of the screen's size (0.5 - 1): less is faster
		int   antialias = 4;       // smoothing of the lab's edges: 4, 2 or 1 (off): less is faster
		bool  freezeWorld = true;  // the world behind the lab drawn once, as a still, while it's open
		bool  sound = true;         // all of the lab's sounds
		float volume = 0.5f;        // the lab: the pestle, the pouring, the drops
		float ambience = 0.16f;      // the loops: the flame, the simmer, the boil
		float effectsVolume = 0.8f; // menu clicks
		static constexpr float kSoundDefault = 0.8f;  // each sound on its own, until it's set
		// each sound on its own (by its file's name, without the take number): 1 as it is, 0 off, up to 2
		std::map<std::string, float> soundLevels;
		bool  hints = true;         // the line at the bottom saying what to do next
		bool  tempMeter = true;     // the flask's temperature gauge beside it
		bool  grindMeter = true;    // the meters over the mortars and the board: how fine it is
		bool  vialFromPotion = true;  // the vial is the brewed potion's own bottle (its mesh, whatever replaced it), not ours
		bool  tips = true;          // a short tip the first time each step comes up
		int   padStyle = 0;         // the controller's button names: 0 Xbox, 1 PlayStation

		// Diagnostics
		bool debugOverlay = false;  // draws where the mouse can grab things
		bool logInput = false;
	};

	const Values& Get();
	Values&       Edit();  // the in-game settings page changes these live
	void          Load();
	void          Save();  // writes them back to the INI
	// The first-time tips already shown (kept in the INI under [Tips], apart from the settings)
	bool          TipSeen(const char* a_name);
	void          MarkTipSeen(const char* a_name);
	void          ResetTips();
}
