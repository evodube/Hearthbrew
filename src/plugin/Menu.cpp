// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// The settings page in SKSE Menu Framework (if it's installed): every INI setting, changed live, saved to the INI.
#include "Menu.h"
#include "Config.h"

#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#include "SKSEMenuFramework.h"

namespace Menu
{
	namespace
	{
		namespace UI = ImGuiMCP;

		bool g_dirty = false;

		void Hint(const char* a_text)
		{
			UI::TextDisabled("%s", a_text);
			UI::Spacing();
		}
		void Changed(bool a_changed) { g_dirty |= a_changed; }

		void __stdcall Settings()
		{
			auto& v = Config::Edit();
			UI::SeparatorText("Hearthbrew");
			Changed(UI::Checkbox("Brew by hand at alchemy labs", &v.enabled));
			Hint("Off: the alchemy lab is the game's own.");
			Changed(UI::Checkbox("Ask each time", &v.ask));
			Hint("After each potion: Quick Brew (the game's own) or Brew by Hand. Off: always by hand.");
			UI::SeparatorText("The potions");
			Changed(UI::SliderFloat("Master bonus", &v.maxBonus, 0.0f, 100.0f, "+%.0f%%"));
			Hint("What a Master potion adds to the game's: strength, duration, price. Apprentice, Adept and Expert are steps of it.");
			Changed(UI::SliderFloat("Failed penalty", &v.failedPenalty, 0.0f, 50.0f, "-%.0f%%"));
			Hint("What a Failed potion loses against the game's. 0: as strong as the game's own.");
			UI::SeparatorText("The lab");
			Changed(UI::SliderFloat("Tilt", &v.tiltDeg, 25.0f, 80.0f, "%.0f degrees"));
			Hint("How far you look down on the bench.");
			Changed(UI::SliderFloat("Zoom", &v.zoom, 0.6f, 1.6f, "%.2f"));
			UI::SeparatorText("Controls and sound");
			Changed(UI::SliderFloat("Mouse speed", &v.mouseSpeed, 0.2f, 3.0f, "%.2f"));
			Changed(UI::SliderFloat("Interface size", &v.uiScale, 0.6f, 1.6f, "%.2f"));
			Changed(UI::Checkbox("Sound", &v.sound));
			Changed(UI::SliderFloat("Lab sounds", &v.volume, 0.0f, 2.0f, "%.2f"));
			Changed(UI::SliderFloat("Flame and simmer", &v.ambience, 0.0f, 2.0f, "%.2f"));
			Changed(UI::SliderFloat("Menu clicks", &v.effectsVolume, 0.0f, 2.0f, "%.2f"));
			if (UI::CollapsingHeader("Each sound on its own")) {
				Hint("1 is as it comes, 0 is off. On top of the sliders above.");
				for (std::size_t k = 0; k < std::size(Config::kSoundNames); ++k) {
					const std::string name = Config::kSoundNames[k];
					float lv = v.soundLevels.count(name) ? v.soundLevels[name] : Config::Values::kSoundDefault;
					if (UI::SliderFloat(Config::kSoundLabels[k], &lv, 0.0f, 2.0f, "%.2f")) {
						v.soundLevels[name] = lv;
						g_dirty = true;
					}
				}
			}
			Changed(UI::Checkbox("Show what to do next", &v.hints));
			Changed(UI::Checkbox("Fill the potion's own bottle (as your potion mods make it)", &v.vialFromPotion));
			UI::SeparatorText("Meters (off: harder, judge it by eye)");
			Changed(UI::Checkbox("Heat gauge by the flask", &v.tempMeter));
			Changed(UI::Checkbox("Fineness meters over the mortars and the cutting board", &v.grindMeter));
			{
				const char* styles[] = { "Xbox", "PlayStation" };
				if (UI::BeginCombo("Controller buttons", styles[v.padStyle == 1 ? 1 : 0])) {
					for (int k = 0; k < 2; ++k) {
						if (UI::Selectable(styles[k], v.padStyle == k)) {
							v.padStyle = k;
							g_dirty = true;
						}
					}
					UI::EndCombo();
				}
			}
			Changed(UI::Checkbox("Debug: mark what the mouse can grab", &v.debugOverlay));
			UI::Spacing();
			UI::Separator();
			if (UI::Button("Save to Hearthbrew.ini")) {
				Config::Save();
				g_dirty = false;
			}
			UI::SameLine();
			if (UI::Button("Undo changes")) {
				Config::Load();
				g_dirty = false;
			}
			if (g_dirty) {
				UI::SameLine();
				UI::TextDisabled("(not saved yet: changes last until you quit)");
			}
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			spdlog::info("SKSE Menu Framework not installed: settings are in Hearthbrew.ini");
			return;
		}
		SKSEMenuFramework::SetSection("Hearthbrew");
		SKSEMenuFramework::AddSectionItem("Settings", Settings);
		spdlog::info("Settings page added to SKSE Menu Framework");
	}
}
