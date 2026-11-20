// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The Steam overlay (Shift+Tab): told by Steam when it opens and closes, so the lab can hold still while it's up.
// Nothing on GOG or with the overlay off.
namespace SteamOverlay
{
	void Init();  // once Steam's up (data loaded)
	bool Open();
}
