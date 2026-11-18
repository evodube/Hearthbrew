// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The brewing: when the game brews a potion at an alchemy lab, Hearthbrew asks Quick Brew (the game's potion, as it
// is) or Brew by Hand, which opens the lab over the paused game: the potion's ingredients ground in the mortar, the
// flask brought to a simmer on the burner, the powders measured in, steeped, and distilled into the vial. The potion
// that comes out is ranked Failed to Master and takes the place of the game's.
namespace Brew
{
	void OnDataLoaded();
	void OnGameLoaded();
	void Tick(float a_dt);  // every frame while the lab is open, from its menu (main thread, game paused)
	void Abort();           // something failed: close the lab (the game's potion is kept)
	void SetupUi(float a_screenH);
	void DrawUi();          // ImGui, inside Present

	// SKSE co-save
	void Save(SKSE::SerializationInterface* a_intfc);
	void Load(SKSE::SerializationInterface* a_intfc);
	void Revert(SKSE::SerializationInterface* a_intfc);
}
