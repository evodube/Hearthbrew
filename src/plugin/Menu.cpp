// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// The settings page in SKSE Menu Framework (if it's installed): every INI setting, changed live, saved to the INI.
#include "Menu.h"
#include "Config.h"
#include "Lang.h"

#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#include "SKSEMenuFramework.h"

namespace Menu
{
	namespace
	{
		namespace UI = ImGuiMCP;

		bool g_dirty = false;

		void Hint(const char* a_english)
		{
			UI::TextDisabled("%s", Tr(a_english).c_str());
			UI::Spacing();
		}
		void Changed(bool a_changed) { g_dirty |= a_changed; }
		// a label in the player's language, the English kept as its id (so a translation doesn't move its setting)
		std::string L(const char* a_english) { return Tr(a_english) + "##" + a_english; }

		void __stdcall Settings()
		{
			auto& v = Config::Edit();
			UI::SeparatorText("Hearthbrew");
			Changed(UI::Checkbox(L("Hearthbrew on").c_str(), &v.enabled));
			Hint("Off: Hearthbrew stays out of the way and the alchemy lab is the game's own (vanilla). Potions already brewed by hand keep working.");
			Changed(UI::Checkbox(L("Ask each time").c_str(), &v.ask));
			Hint("After each potion: Quick Brew (the game's own) or Brew by Hand. Off: always by hand.");
			UI::SeparatorText(L("The potions").c_str());
			Changed(UI::SliderFloat(L("Master bonus").c_str(), &v.maxBonus, 0.0f, 100.0f, "+%.0f%%"));
			Changed(UI::SliderFloat(L("Experience bonus").c_str(), &v.xpBonus, 0.0f, 100.0f, "+%.0f%%"));
			Hint("How much more Alchemy experience a potion brewed by hand earns than the game's own.");
			Changed(UI::SliderFloat(L("Level experience").c_str(), &v.levelXp, 0.0f, 50.0f, "%.0f"));
			Hint("Character level experience for each Master potion brewed by hand (Expert three quarters, Adept half, Apprentice a quarter, Failed none). A skill going up a level gives as much as its new level.");
			Hint("What a Master potion adds to the game's: strength, duration, price. Apprentice, Adept and Expert are steps of it.");
			Changed(UI::SliderFloat(L("Failed penalty").c_str(), &v.failedPenalty, 0.0f, 50.0f, "-%.0f%%"));
			Hint("What a Failed potion loses against the game's. 0: as strong as the game's own.");
			UI::SeparatorText(L("The lab").c_str());
			Changed(UI::SliderFloat(L("Tilt").c_str(), &v.tiltDeg, 25.0f, 80.0f, Tr("%.0f degrees").c_str()));
			Hint("How far you look down on the bench.");
			Changed(UI::SliderFloat(L("Zoom").c_str(), &v.zoom, 0.6f, 1.6f, "%.2f"));
			UI::SeparatorText(L("Performance").c_str());
			Changed(UI::Checkbox(L("Freeze the world behind the lab").c_str(), &v.freezeWorld));
			Hint("The game is paused while you brew, but still redraws the world behind the lab every frame. On: it's drawn once, as a still picture, and the graphics card is left to the lab. Takes effect the next time the lab opens.");
			Changed(UI::SliderFloat(L("Render scale").c_str(), &v.renderScale, 0.5f, 1.0f, "%.2f"));
			Hint("The lab drawn at this share of your screen's resolution, then stretched to fit. Lower is faster (0.75 at 4K is hard to tell apart); the interface stays sharp.");
			{
				const char* aaNames[] = { N_("Off"), "2x", "4x" };
				int         idx = v.antialias >= 4 ? 2 : v.antialias >= 2 ? 1 : 0;
				if (UI::BeginCombo(L("Edge smoothing").c_str(), Tr(aaNames[idx]).c_str())) {
					for (int i = 0; i < 3; ++i) {
						if (UI::Selectable(Tr(aaNames[i]).c_str(), i == idx)) {
							v.antialias = i == 2 ? 4 : i == 1 ? 2 : 1;
							Changed(true);
						}
					}
					UI::EndCombo();
				}
				Hint("Smooths the edges of the lab's things (MSAA). Lower is faster.");
			}
			UI::SeparatorText(L("Controls and sound").c_str());
			Changed(UI::SliderFloat(L("Mouse speed").c_str(), &v.mouseSpeed, 0.2f, 3.0f, "%.2f"));
			Changed(UI::SliderFloat(L("Interface size").c_str(), &v.uiScale, 0.5f, 2.0f, "%.2f"));
			Hint("Everything on screen in the lab: the cards, buttons, gauges and text together.");
			Changed(UI::SliderFloat(L("Text size").c_str(), &v.fontScale, 0.7f, 1.5f, "%.2f"));
			Hint("The text alone, bigger or smaller than the rest of the interface.");
			Changed(UI::Checkbox(L("Sound").c_str(), &v.sound));
			Changed(UI::SliderFloat(L("Lab sounds").c_str(), &v.volume, 0.0f, 2.0f, "%.2f"));
			Changed(UI::SliderFloat(L("Flame and simmer").c_str(), &v.ambience, 0.0f, 2.0f, "%.2f"));
			Changed(UI::SliderFloat(L("Menu clicks").c_str(), &v.effectsVolume, 0.0f, 2.0f, "%.2f"));
			if (UI::CollapsingHeader(L("Each sound on its own").c_str())) {
				Hint("1 is as it comes, 0 is off. On top of the sliders above.");
				for (std::size_t k = 0; k < std::size(Config::kSoundNames); ++k) {
					const std::string name = Config::kSoundNames[k];
					float lv = v.soundLevels.count(name) ? v.soundLevels[name] : Config::Values::kSoundDefault;
					if (UI::SliderFloat(L(Config::kSoundLabels[k]).c_str(), &lv, 0.0f, 2.0f, "%.2f")) {
						v.soundLevels[name] = lv;
						g_dirty = true;
					}
				}
			}
			Changed(UI::Checkbox(L("Show what to do next").c_str(), &v.hints));
			Changed(UI::Checkbox(L("Fill the potion's own bottle (as your potion mods make it)").c_str(), &v.vialFromPotion));
			UI::SeparatorText(L("Meters (off: harder, judge it by eye)").c_str());
			Changed(UI::Checkbox(L("Heat gauge by the flask").c_str(), &v.tempMeter));
			Changed(UI::Checkbox(L("Fineness meters over the mortars and the cutting board").c_str(), &v.grindMeter));
			{
				const char* styles[] = { "Xbox", "PlayStation" };
				if (UI::BeginCombo(L("Controller buttons").c_str(), styles[v.padStyle == 1 ? 1 : 0])) {
					for (int k = 0; k < 2; ++k) {
						if (UI::Selectable(styles[k], v.padStyle == k)) {
							v.padStyle = k;
							g_dirty = true;
						}
					}
					UI::EndCombo();
				}
			}
			UI::SeparatorText(L("Language").c_str());
			{
				const auto file = Lang::File();
				UI::TextDisabled("%s", (file.empty() ? TrF("{}: no translation file, the lab speaks English", Lang::Language())
				                                     : TrF("{}: {} lines from {}", Lang::Language(), Lang::Count(), file)).c_str());
				if (UI::Button(L("Reload the translation").c_str())) {
					Lang::Load();
				}
				Hint("Translations go in Data\\SKSE\\Plugins\\Hearthbrew\\Translations (Hearthbrew_ENGLISH.txt there is the template). Hearthbrew.log lists the lines not translated yet.");
			}
			UI::Separator();
			Changed(UI::Checkbox(L("Debug: mark what the mouse can grab").c_str(), &v.debugOverlay));
			UI::Spacing();
			UI::Separator();
			if (UI::Button(L("Save to Hearthbrew.ini").c_str())) {
				Config::Save();
				g_dirty = false;
			}
			UI::SameLine();
			if (UI::Button(L("Undo changes").c_str())) {
				Config::Load();
				g_dirty = false;
			}
			if (g_dirty) {
				UI::SameLine();
				UI::TextDisabled("%s", Tr("(not saved yet: changes last until you quit)").c_str());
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
