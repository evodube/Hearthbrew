// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Potions.h"
#include "Lang.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "Config.h"
#include "EspIds.h"

namespace Potions
{
	namespace
	{
		std::mutex g_mtx;

		// the potion the game just brewed, and the ingredients that left the player's pack for it
		RE::AlchemyItem*                 g_waiting = nullptr;
		bool                             g_fromPack = false;  // (the potion that reached the pack: the crafting event's can be the menu's "Unknown Potion")
		std::vector<RE::TESBoundObject*> g_used;  // (ingredients, and whatever else a mod's recipe takes: water, oil, salt ...)
		// what's ticked in the alchemy menu as it brews: the ingredients when they don't leave the pack the usual way
		// (a mod that brews from nearby chests, or takes them some other way)
		std::vector<RE::TESBoundObject*> g_picked;
		// ingredients taken for a batch's extra potions while the alchemy menu's open: its list still counts them
		// (it isn't told), so the game would let them be brewed again, from nothing
		std::unordered_map<RE::TESBoundObject*, int> g_owed;
		bool                                         g_taking = false;  // (our own taking: not the game brewing)
		// the brew just taken: its crafting and pack events can come a few frames apart, and the second isn't a new brew
		RE::AlchemyItem*                      g_lastTaken = nullptr;
		std::chrono::steady_clock::time_point g_lastTakenAt{};

		// the hand-brewed potions: our empty potions (Hearthbrew.esp), each made into one, and what it is (kept in the
		// co-save whole: the game's brewed potion it was made from comes and goes)
		struct Fx
		{
			RE::FormID    effect = 0;  // the magic effect
			float         magnitude = 0.0f, cost = 0.0f;
			std::uint32_t area = 0, duration = 0;
		};
		struct Slot
		{
			bool                     used = false;
			std::uint8_t             rank = 0;
			bool                     poison = false;
			std::string              base, model;  // the game's name for it, its bottle
			float                    weight = 0.5f;
			std::int32_t             value = 1;
			std::uint32_t            flags = 0;  // ENIT's (medicine, poison ...), as the game's potion had them
			RE::FormID               sound = 0;  // its drinking sound
			std::vector<Fx>          fx;
			std::vector<RE::Effect*> ours;  // the effects made for it
			std::vector<RE::BGSKeyword*> keywords;
		};
		std::array<Slot, EspIds::kPotionSlots> g_slots;

		RE::AlchemyItem* SlotForm(int a_k)
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh ? dh->LookupForm<RE::AlchemyItem>(EspIds::kFirstPotion + static_cast<RE::FormID>(a_k), EspIds::kPlugin) : nullptr;
		}

		std::string Lower(std::string a_s)
		{
			std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_s;
		}
		bool Has(const std::string& a_s, std::initializer_list<const char*> a_ws)
		{
			for (const char* w : a_ws) {
				if (a_s.find(w) != std::string::npos) {
					return true;
				}
			}
			return false;
		}

		bool AtAlchemyLab()
		{
			auto* ui = RE::UI::GetSingleton();
			auto  menu = ui ? ui->GetMenu<RE::CraftingMenu>() : RE::GPtr<RE::CraftingMenu>();
			auto* sub = menu ? menu->GetCraftingSubMenu() : nullptr;
			auto* f = sub ? sub->furniture : nullptr;
			if (!f) {
				return false;
			}
			const auto bench = f->workBenchData.benchType.get();
			return bench == RE::TESFurniture::WorkBenchData::BenchType::kAlchemy || bench == RE::TESFurniture::WorkBenchData::BenchType::kAlchemyExperiment;
		}

		std::function<void()> g_onBrewed;

		using AlchemySub = RE::CraftingSubMenus::CraftingSubMenus::AlchemyMenu;  // (the header nests its namespace twice)

		// The alchemy menu isn't told when a batch takes its extra ingredients: its counts (and the list the player sees)
		// put right from the pack, and the list redrawn
		void RefreshAlchemyList(const std::vector<RE::TESBoundObject*>& a_taken)
		{
			auto* ui = RE::UI::GetSingleton();
			auto  menu = ui ? ui->GetMenu<RE::CraftingMenu>() : RE::GPtr<RE::CraftingMenu>();
			auto* sub = menu ? menu->GetCraftingSubMenu() : nullptr;
			auto* alch = sub ? skyrim_cast<AlchemySub*>(sub) : nullptr;
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!alch || !pc) {
				spdlog::info("  alchemy list: not refreshed ({})", !menu ? "the crafting menu isn't open" : !alch ? "not the alchemy menu" : "no player");
				return;
			}
			const auto counts = pc->GetInventoryCounts();
			auto&      list = alch->entryList;
			const bool gfx = list.IsArray();
			const auto n = gfx ? list.GetArraySize() : 0u;
			int        fixed = 0;
			spdlog::info("  alchemy list: {} ingredient entries, the list shown has {} lines{}", alch->ingredientEntries.size(), n, gfx ? "" : " (not an array: the list can't be redrawn)");
			for (std::uint32_t i = 0; i < alch->ingredientEntries.size(); ++i) {
				auto* data = alch->ingredientEntries[i].ingredient;
				auto* obj = data ? data->object : nullptr;
				if (!obj || std::find(a_taken.begin(), a_taken.end(), obj) == a_taken.end()) {
					continue;
				}
				const auto it = counts.find(obj);
				const int  have = it == counts.end() ? 0 : (std::max)(0, it->second);
				const int  was = data->countDelta;
				data->countDelta = have;
				// its line in the list: the same place, checked by its name (else looked for)
				const char* name = obj->GetName() ? obj->GetName() : "";
				auto        named = [&](std::uint32_t a_i) {
                    RE::GFxValue e, t;
                    if (!list.GetElement(a_i, &e) || !e.IsObject() || !e.GetMember("text", &t) || !t.IsString()) {
                        return false;
                    }
                    return std::string_view(t.GetString()).starts_with(name);
				};
				std::uint32_t at = i < n && named(i) ? i : n;
				for (std::uint32_t j = 0; at == n && j < n; ++j) {
					if (named(j)) {
						at = j;
					}
				}
				std::string shown = "no line found";
				if (at < n) {
					RE::GFxValue e, c, t;
					list.GetElement(at, &e);
					const std::string text = e.GetMember("text", &t) && t.IsString() ? t.GetString() : "?";
					const std::string before = e.GetMember("count", &c) && c.IsNumber() ? fmt::format("{}", c.GetNumber()) : "none";
					const bool        set = e.SetMember("count", RE::GFxValue(static_cast<double>(have)));
					shown = fmt::format("line {} '{}': count {} -> {}{}", at, text, before, have, set ? "" : " (couldn't set)");
					if (set) {
						++fixed;
					}
				}
				spdlog::info("    {}: in the pack {}, the menu had {}; {}", name, have, was, shown);
			}
			bool redrawn = false;
			if (fixed > 0) {
				redrawn = alch->itemList.IsObject() && alch->itemList.Invoke("InvalidateData");
			}
			spdlog::info("  alchemy list: counts put right for {} of {} ingredient(s), {}", fixed, a_taken.size(), redrawn ? "redrawn" : fixed > 0 ? "NOT redrawn (the list has no InvalidateData)" : "nothing to redraw");
		}

		void NotePicked()
		{
			auto* ui = RE::UI::GetSingleton();
			auto  menu = ui ? ui->GetMenu<RE::CraftingMenu>() : RE::GPtr<RE::CraftingMenu>();
			auto* sub = menu ? menu->GetCraftingSubMenu() : nullptr;
			auto* alch = sub ? skyrim_cast<AlchemySub*>(sub) : nullptr;
			if (!alch) {
				return;
			}
			std::vector<RE::TESBoundObject*> picked;
			auto add = [&](const AlchemySub::MenuIngredientEntry& a_e) {
				auto* obj = a_e.ingredient ? a_e.ingredient->object : nullptr;
				if (obj && std::find(picked.begin(), picked.end(), obj) == picked.end()) {
					picked.push_back(obj);
				}
			};
			for (const auto idx : alch->selectedIndexes) {
				if (idx < alch->ingredientEntries.size()) {
					add(alch->ingredientEntries[idx]);
				}
			}
			if (picked.size() < 2) {
				for (const auto& e : alch->ingredientEntries) {
					if (e.isSelected) {
						add(e);
					}
				}
			}
			if (picked.size() >= 2) {
				std::lock_guard lk(g_mtx);
				g_picked = std::move(picked);
			}
		}

		// What a brew can be made of: an ingredient; or, for a mod's recipe at the lab, a drink (water, wine, oil) or a
		// misc item (salt, a dust) - but not the bottle or jar it all goes into
		RE::TESBoundObject* Usable(RE::TESForm* a_form)
		{
			if (auto* ing = a_form->As<RE::IngredientItem>()) {
				return ing;
			}
			auto* bound = a_form->As<RE::TESBoundObject>();
			if (!bound || !(a_form->Is(RE::FormType::AlchemyItem) || a_form->Is(RE::FormType::Misc))) {
				return nullptr;
			}
			if (auto* potion = a_form->As<RE::AlchemyItem>(); potion && potion->IsDynamicForm()) {
				return nullptr;  // (a brewed potion isn't a part)
			}
			const char* nm = a_form->GetName();
			if (!nm || !*nm) {
				return nullptr;
			}
			const auto n = Lower(nm);
			if (n == "gold" || Has(n, { "empty", "bottle", "vial", "flask", " jar", "jug", "kettle", "cauldron", "mortar", "pestle", "septim", "lockpick" }) ||
				n.rfind("jar", 0) == 0) {
				return nullptr;
			}
			// an empty bottle that a mod takes for each potion (Alchemy Requires Bottles and the like): a misc item
			// shaped like a potion or a bottle is the vessel, not a part of the brew, whatever it's called in the
			// game's language
			if (a_form->Is(RE::FormType::Misc)) {
				if (auto* model = a_form->As<RE::TESModel>(); model && model->GetModel()) {
					const auto m = Lower(model->GetModel());
					if (Has(m, { "potion", "poison", "bottle", "vial", "flask", "philter", "draught" })) {
						return nullptr;
					}
				}
			}
			return bound;
		}

		// Ingredients set by hand (Data\SKSE\Plugins\Hearthbrew\Ingredients\*.ini): by form or by name
		struct Override
		{
			int   prep = -1;  // a Prep, or -1 (left as guessed)
			bool  paste = false;
			float hard = -1.0f;
			float colour[3]{ -1, 0, 0 };
			float powder[3]{ -1, 0, 0 };
		};
		std::unordered_map<RE::FormID, Override>  g_byForm;
		std::unordered_map<std::string, Override> g_byName;

		std::string Trim(std::string a_s)
		{
			const auto b = a_s.find_first_not_of(" \t\r\n");
			const auto e = a_s.find_last_not_of(" \t\r\n");
			return b == std::string::npos ? std::string() : a_s.substr(b, e - b + 1);
		}

		bool ParseOverride(const std::string& a_value, Override& a_out)
		{
			std::stringstream ss(a_value);
			std::string       part;
			bool              any = false;
			while (std::getline(ss, part, ',')) {
				std::stringstream ps(Lower(Trim(part)));
				std::string       w;
				ps >> w;
				if (w.empty()) {
					continue;
				}
				if (w == "grind") {
					a_out.prep = static_cast<int>(Prep::Grind);
				} else if (w == "paste") {
					a_out.prep = static_cast<int>(Prep::Grind);
					a_out.paste = true;
				} else if (w == "powder") {
					float r = -1, g = 0, b = 0;
					if (ps >> r >> g >> b) {
						a_out.powder[0] = r, a_out.powder[1] = g, a_out.powder[2] = b;  // (the colour it grinds to)
					} else {
						a_out.prep = static_cast<int>(Prep::Powder);
					}
				} else if (w == "chop") {
					a_out.prep = static_cast<int>(Prep::Chop);
				} else if (w == "liquid" || w == "pour") {
					a_out.prep = static_cast<int>(Prep::Liquid);
				} else if (w == "juice" || w == "squeeze") {
					a_out.prep = static_cast<int>(Prep::Juice);
				} else if (w == "hard" || w == "hardness") {
					ps >> a_out.hard;
				} else if (w == "colour" || w == "color") {
					ps >> a_out.colour[0] >> a_out.colour[1] >> a_out.colour[2];
				} else {
					spdlog::warn("Ingredients: '{}' isn't something I know (grind, powder, chop, paste, liquid, juice, hard N, colour R G B, powder R G B)", w);
					continue;
				}
				any = true;
			}
			return any;
		}

		void LoadOverrides()
		{
			namespace fs = std::filesystem;
			const fs::path dir = "Data/SKSE/Plugins/Hearthbrew/Ingredients";
			std::error_code ec;
			if (!fs::is_directory(dir, ec)) {
				return;
			}
			auto* dh = RE::TESDataHandler::GetSingleton();
			int   forms = 0, names = 0, missing = 0;
			for (const auto& e : fs::directory_iterator(dir, ec)) {
				if (!e.is_regular_file() || Lower(e.path().extension().string()) != ".ini") {
					continue;
				}
				std::ifstream f(e.path());
				std::string   line;
				int           no = 0;
				while (std::getline(f, line)) {
					++no;
					line = Trim(line);
					if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') {
						continue;
					}
					const auto eq = line.find('=');
					if (eq == std::string::npos) {
						continue;
					}
					const std::string key = Trim(line.substr(0, eq));
					Override          o;
					if (!ParseOverride(line.substr(eq + 1), o)) {
						continue;
					}
					if (Lower(key).rfind("name:", 0) == 0) {
						g_byName[Lower(Trim(key.substr(5)))] = o;
						++names;
						continue;
					}
					const auto bar = key.find('|');
					if (bar == std::string::npos || !dh) {
						spdlog::warn("Ingredients: {} line {}: '{}' wants Plugin.esp|0xID or name: Its Name", e.path().filename().string(), no, key);
						continue;
					}
					const std::string plugin = Trim(key.substr(0, bar));
					RE::FormID        id = 0;
					try {
						id = static_cast<RE::FormID>(std::stoul(Trim(key.substr(bar + 1)), nullptr, 16));
					} catch (...) {
						continue;
					}
					if (!dh->LookupModByName(plugin)) {
						++missing;  // (a mod not in this load order: its lines just wait)
						continue;
					}
					if (auto* form = dh->LookupForm(id & 0x00FFFFFF, plugin)) {
						g_byForm[form->GetFormID()] = o;
						++forms;
					} else {
						spdlog::warn("Ingredients: {} line {}: nothing at {:X} in {}", e.path().filename().string(), no, id, plugin);
					}
				}
			}
			spdlog::info("Ingredients set by hand: {} by form, {} by name ({} for mods not loaded)", forms, names, missing);
		}

		void Brewed(RE::AlchemyItem* a_potion, bool a_inPack)
		{
			Dress(a_potion);  // (its kind's bottle, whatever happens next: Quick Brew, or the lab)
			{
				std::lock_guard lk(g_mtx);
				if (a_potion == g_lastTaken && std::chrono::steady_clock::now() - g_lastTakenAt < std::chrono::seconds(2)) {
					return;  // (the same brew's other event, late)
				}
				if (g_waiting == a_potion || (g_waiting && g_fromPack && !a_inPack)) {
					return;  // (the crafting event and the pack's both say so; the pack's is the one)
				}
				const bool was = g_waiting != nullptr;
				g_waiting = a_potion;
				g_fromPack = a_inPack;
				if (was) {
					return;  // (already on its way)
				}
			}
			spdlog::info("Brewed {} ({:08X})", a_potion->GetName() ? a_potion->GetName() : "?", a_potion->GetFormID());
			// a frame later: every ingredient's taken from the pack by then
			SKSE::GetTaskInterface()->AddTask([] {
				if (g_onBrewed) {
					g_onBrewed();
				}
			});
		}

		class CraftWatch final : public RE::BSTEventSink<RE::ItemCrafted::Event>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::ItemCrafted::Event* a_e, RE::BSTEventSource<RE::ItemCrafted::Event>*) override
			{
				auto* potion = a_e && a_e->item ? a_e->item->As<RE::AlchemyItem>() : nullptr;
				if (potion && !potion->IsFood() && Config::Get().enabled && AtAlchemyLab()) {
					NotePicked();
					Brewed(potion, false);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class PackWatch final : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_e, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				constexpr RE::FormID kPlayer = 0x14;
				if (!a_e || !Config::Get().enabled || (a_e->oldContainer != kPlayer && a_e->newContainer != kPlayer)) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* form = RE::TESForm::LookupByID(a_e->baseObj);
				if (!form || !AtAlchemyLab()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (a_e->oldContainer == kPlayer && a_e->newContainer == 0) {
					if (g_taking) {
						return RE::BSEventNotifyControl::kContinue;
					}
					NotePicked();
					if (auto* used = Usable(form)) {
						std::lock_guard lk(g_mtx);
						if (std::find(g_used.begin(), g_used.end(), used) == g_used.end()) {
							g_used.push_back(used);
						}
					}
				} else if (a_e->newContainer == kPlayer && a_e->oldContainer == 0) {
					// a potion that appears in the pack at the lab: brewed (in case the crafting event didn't come)
					if (auto* potion = form->As<RE::AlchemyItem>(); potion && potion->IsDynamicForm() && !potion->IsFood()) {
						Brewed(potion, true);
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// The finished potion's colour, by what it is: poisons sickly greens, resists their element's colour, restores
		// red / blue / green for health / magicka / stamina, fortifies gold
		void Colour(RE::AlchemyItem* a_p, float (&a_out)[3])
		{
			auto set = [&](float r, float g, float b) {
				a_out[0] = r, a_out[1] = g, a_out[2] = b;
			};
			auto*             e = a_p ? a_p->GetCostliestEffectItem() : nullptr;
			const std::string n = Lower(e && e->baseEffect && e->baseEffect->GetName() ? e->baseEffect->GetName() : "");
			if (a_p && a_p->IsPoison()) {
				// poisons: sickly greens, darker the deadlier
				if (Has(n, { "paraly" })) {
					set(0.58f, 0.6f, 0.14f);
				} else if (Has(n, { "slow", "fear", "frenzy" })) {
					set(0.36f, 0.42f, 0.2f);
				} else if (Has(n, { "magicka" })) {
					set(0.26f, 0.42f, 0.36f);
				} else {
					set(0.3f, 0.48f, 0.1f);
				}
				return;
			}
			if (Has(n, { "resist" })) {
				// a resist: its element
				if (Has(n, { "fire" })) {
					set(0.9f, 0.38f, 0.12f);
				} else if (Has(n, { "frost", "cold" })) {
					set(0.58f, 0.78f, 0.94f);
				} else if (Has(n, { "shock" })) {
					set(0.56f, 0.44f, 0.9f);
				} else {
					set(0.22f, 0.64f, 0.64f);  // poison, disease, magic: teal
				}
				return;
			}
			if (Has(n, { "fortify" })) {
				set(0.86f, 0.64f, 0.18f);  // gold
			} else if (Has(n, { "health", "heal" })) {
				set(0.74f, 0.1f, 0.08f);
			} else if (Has(n, { "magicka" })) {
				set(0.14f, 0.3f, 0.82f);
			} else if (Has(n, { "stamina" })) {
				set(0.24f, 0.66f, 0.2f);
			} else if (Has(n, { "invisib" })) {
				set(0.82f, 0.86f, 0.88f);
			} else if (Has(n, { "waterbreath" })) {
				set(0.2f, 0.6f, 0.72f);
			} else if (Has(n, { "night eye", "detect" })) {
				set(0.48f, 0.34f, 0.72f);
			} else {
				set(0.78f, 0.52f, 0.16f);  // amber
			}
		}

		std::string Named(int a_rank, const std::string& a_base);

		// Makes slot k the potion it's set to be (its name, bottle, effects, value, the merchants' keyword)
		bool Bind(int a_k)
		{
			auto* f = SlotForm(a_k);
			auto& sl = g_slots[a_k];
			if (!f) {
				return false;
			}
			const auto name = Named(sl.rank, sl.base);
			f->fullName = name.c_str();
			if (!sl.model.empty()) {
				f->SetModel(sl.model.c_str());
			}
			f->weight = sl.weight;
			f->data.costOverride = (std::max)(1, sl.value);
			f->data.flags = REX::EnumSet<RE::AlchemyItem::AlchemyFlag, std::uint32_t>(static_cast<RE::AlchemyItem::AlchemyFlag>(sl.flags));
			f->data.flags.set(RE::AlchemyItem::AlchemyFlag::kCostOverride);
			if (sl.poison) {
				f->data.flags.set(RE::AlchemyItem::AlchemyFlag::kPoison);
			}
			f->data.flags.reset(RE::AlchemyItem::AlchemyFlag::kFoodItem);
			f->data.consumptionSound = sl.sound ? RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(sl.sound) : nullptr;
			f->data.addictionItem = nullptr;
			f->data.addictionChance = 0.0f;
			f->effects.clear();
			for (auto* e : sl.ours) {
				delete e;
			}
			sl.ours.clear();
			RE::Effect* costliest = nullptr;
			std::uint32_t hostile = 0;
			for (const auto& x : sl.fx) {
				auto* mgef = RE::TESForm::LookupByID<RE::EffectSetting>(x.effect);
				if (!mgef) {
					continue;
				}
				auto* e = new RE::Effect();
				e->baseEffect = mgef;
				e->effectItem.magnitude = x.magnitude;
				e->effectItem.area = x.area;
				e->effectItem.duration = x.duration;
				e->cost = x.cost;
				f->effects.push_back(e);
				sl.ours.push_back(e);
				hostile += mgef->IsHostile() ? 1 : 0;
				if (!costliest || e->cost > costliest->cost) {
					costliest = e;
				}
			}
			f->hostileCount = hostile;
			f->avEffectSetting = costliest ? costliest->baseEffect : nullptr;
			// the merchants' keyword: potions to the apothecary as potions, poisons as poisons
			if (!sl.keywords.empty()) {
				f->RemoveKeywords(sl.keywords);
				sl.keywords.clear();
			}
			if (auto* kw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>(sl.poison ? "VendorItemPoison" : "VendorItemPotion"); kw && !f->HasKeyword(kw)) {
				f->AddKeyword(kw);
				sl.keywords.push_back(kw);
			}
			sl.used = true;
			return true;
		}

		std::string Named(int a_rank, const std::string& a_base)
		{
			// the ini's name, or (left as it comes) the English one in the player's language
			static const char* kEnglish[5] = { N_("Failed {name}"), N_("Apprentice {name}"), N_("Adept {name}"), N_("Expert {name}"), N_("Master {name}") };
			const int   k = std::clamp(a_rank, 0, 4);
			std::string fmt = Config::Get().names[k];
			if (fmt == kEnglish[k]) {
				fmt = Tr(kEnglish[k]);
				if (fmt.find("{name}") == std::string::npos) {
					fmt = kEnglish[k];  // (a translation that lost the gap)
				}
			}
			if (const auto at = fmt.find("{name}"); at != std::string::npos) {
				fmt.replace(at, 6, a_base);
			}
			return fmt;
		}
	}

	Prep PrepOf(const std::string& a_name, float (&a_colour)[3])
	{
		bool known = false;
		return PrepOf(a_name, a_colour, known);
	}

	Prep PrepOf(const std::string& a_name, float (&a_colour)[3], bool& a_known)
	{
		a_known = true;
		// by whole words ("oil", not the "oil" in "boil"; "ash" is left alone: Ash Creep Cluster is no powder)
		std::vector<std::string> words;
		{
			std::string w;
			for (char c : Lower(a_name) + " ") {
				if (std::isalpha(static_cast<unsigned char>(c))) {
					w += c;
				} else if (!w.empty()) {
					words.push_back(w);
					w.clear();
				}
			}
		}
		auto word = [&](std::initializer_list<const char*> a_ws) {
			for (const auto& w : words) {
				for (const char* x : a_ws) {
					if (w == x) {
						return true;
					}
				}
			}
			return false;
		};
		auto set = [&](float r, float g, float b) {
			a_colour[0] = r, a_colour[1] = g, a_colour[2] = b;
		};
		const auto n = Lower(a_name);
		// berries and grapes are squeezed for their juice, in its own colour
		if (n.find("berr") != std::string::npos || word({ "grape", "grapes", "jazbay" })) {
			if (n.find("snow") != std::string::npos) {
				set(0.82f, 0.22f, 0.28f);
			} else if (n.find("juniper") != std::string::npos) {
				set(0.3f, 0.2f, 0.44f);
			} else if (n.find("jazbay") != std::string::npos || n.find("grape") != std::string::npos) {
				set(0.42f, 0.1f, 0.34f);
			} else {
				set(0.66f, 0.1f, 0.18f);
			}
			return Prep::Juice;
		}
		if (word({ "egg", "eggs", "roe" })) {
			set(0.95f, 0.72f, 0.18f);  // the yolk
			return Prep::Liquid;
		}
		if (word({ "blood" })) {
			set(0.45f, 0.04f, 0.05f);
			return Prep::Liquid;
		}
		if (word({ "venom", "ichor", "slime", "bile" })) {
			set(0.42f, 0.62f, 0.16f);
			return Prep::Liquid;
		}
		if (word({ "ectoplasm" })) {
			set(0.62f, 0.82f, 0.92f);
			return Prep::Liquid;
		}
		if (word({ "jelly" })) {
			set(0.55f, 0.75f, 0.78f);
			return Prep::Liquid;
		}
		if (word({ "oil", "fat", "tallow", "wax" })) {
			set(0.86f, 0.74f, 0.42f);
			return Prep::Liquid;
		}
		if (word({ "honey", "nectar", "sap", "syrup", "milk", "water", "mead", "wine", "juice" })) {
			set(0.82f, 0.56f, 0.12f);
			return Prep::Liquid;
		}
		if (word({ "dust", "salts", "salt", "powder", "powdered", "meal", "sand", "pollen", "ashes", "sugar" }) || n.find("bone meal") != std::string::npos ||
			n.find("spawn ash") != std::string::npos) {
			return Prep::Powder;
		}
		// chopped with a knife: mushrooms and fungus, and the soft parts of creatures (hearts, flesh, ears, tails ...)
		if (word({ "mushroom", "mushrooms", "amanita", "stool", "lichen", "tapinella", "pholiota", "fungus", "fungal", "shroom", "puffball",
				"blisterwort", "rot" }) ||
			n.find("parasol") != std::string::npos || n.find("white cap") != std::string::npos || n.find("bleeding crown") != std::string::npos) {
			return Prep::Chop;
		}
		// fish, and the soft-bodied creatures: chopped
		if (word({ "fish", "longfin", "spadetail", "histcarp", "betty", "perch", "salmon", "trout", "carp", "bee", "thorax", "antennae", "antenna" })) {
			return Prep::Chop;
		}
		if (word({ "heart", "flesh", "meat", "tail", "toe", "eye", "hide", "liver", "tongue" }) && !word({ "dragon" })) {
			return Prep::Chop;
		}
		if (word({ "ear" }) && !word({ "elves", "elf" })) {
			return Prep::Chop;
		}
		// plainly ground, by its name: the hard, the dry, the leafy
		a_known = word({ "root", "roots", "bark", "seed", "seeds", "husk", "pod", "nut", "petal", "petals", "flower", "flowers", "leaf", "leaves",
					  "blossom", "wing", "wings", "feather", "feathers", "scale", "scales", "shell", "claw", "claws", "tooth", "teeth", "horn",
					  "tusk", "fang", "bone", "pearl", "gem", "crystal", "stone", "thistle", "lavender", "moss", "grass", "cotton", "beak" }) ||
		          n.find("wort") != std::string::npos || n.find("nirnroot") != std::string::npos;
		return Prep::Grind;
	}

	Prep PrepOfModel(const std::string& a_model, float (&a_colour)[3], bool& a_known)
	{
		// its mesh's file name, letters only ("Clutter\Ingredients\SpiderEggSack01.nif": "spidereggsack"): the same
		// in every language. Only the plain cases (a word inside a run of letters can mislead)
		std::string stem = Lower(a_model);
		if (const auto sl = stem.find_last_of("\\/"); sl != std::string::npos) {
			stem = stem.substr(sl + 1);
		}
		std::string letters;
		for (char c : stem) {
			if (c == '.') {
				break;
			}
			if (std::isalpha(static_cast<unsigned char>(c))) {
				letters += c;
			}
		}
		a_known = true;
		if (Has(letters, { "berr", "grape" })) {
			a_colour[0] = 0.66f, a_colour[1] = 0.1f, a_colour[2] = 0.18f;
			return Prep::Juice;
		}
		if (Has(letters, { "blood" })) {
			a_colour[0] = 0.45f, a_colour[1] = 0.04f, a_colour[2] = 0.05f;
			return Prep::Liquid;
		}
		if (Has(letters, { "venom", "ichor", "slime" })) {
			a_colour[0] = 0.42f, a_colour[1] = 0.62f, a_colour[2] = 0.16f;
			return Prep::Liquid;
		}
		if (Has(letters, { "dust", "salts", "powder" })) {
			return Prep::Powder;
		}
		if (Has(letters, { "mushroom", "fung", "shroom", "amanita", "puffball", "toadstool" }) ||
			(Has(letters, { "heart", "flesh", "liver", "tongue" }) && !Has(letters, { "dragon" }))) {
			return Prep::Chop;
		}
		a_known = Has(letters, { "root", "bark", "seed", "husk", "petal", "flower", "leaf", "leaves", "blossom", "wing", "feather", "scale",
			"shell", "claw", "tooth", "teeth", "horn", "tusk", "fang", "bone", "pearl", "crystal", "thistle", "lavender", "moss", "wort" });
		return Prep::Grind;
	}

	double HardnessOfModel(const std::string& a_model)
	{
		std::string letters;
		for (char c : Lower(a_model.substr(a_model.find_last_of("\\/") == std::string::npos ? 0 : a_model.find_last_of("\\/") + 1))) {
			if (c == '.') {
				break;
			}
			if (std::isalpha(static_cast<unsigned char>(c))) {
				letters += c;
			}
		}
		if (Has(letters, { "pearl", "crystal", "diamond", "stone" })) {
			return 1.0;
		}
		if (Has(letters, { "tooth", "teeth", "claw", "talon", "tusk", "horn", "fang", "bone" })) {
			return 0.9;
		}
		if (Has(letters, { "scale", "shell", "carapace", "chitin" })) {
			return 0.8;
		}
		if (Has(letters, { "root", "bark", "husk", "seed", "beak" })) {
			return 0.7;
		}
		if (Has(letters, { "mushroom", "fung", "spore", "shroom", "moss", "lichen", "jelly" })) {
			return 0.35;
		}
		if (Has(letters, { "petal", "flower", "blossom", "leaf", "leaves", "thistle", "wort", "bloom", "berr", "grape", "wing", "feather", "rose",
				"lily", "orchid" })) {
			return 0.15;
		}
		return -1.0;  // (nothing to go by)
	}

	bool PasteOf(const std::string& a_name)
	{
		// crushed in the mortar to a paste, not a powder: the soft and the fibrous, the roots
		static const char* const kPaste[] = { "garlic", "hanging moss", "honeycomb", "dragon's tongue", "elves ear", "beehive husk", "canis root",
			"crimson nirnroot", "grass pod", "ashen grass pod", "jarrin root", "nirnroot", "taproot", "trama root", "creep cluster", "ash creep cluster" };
		const auto n = Lower(a_name);
		for (const char* k : kPaste) {
			if (n == k) {
				return true;
			}
		}
		return false;
	}

	bool PowderColour(const std::string& a_name, float (&a_out)[3])
	{
		const auto n = Lower(a_name);
		struct Known
		{
			const char* word;
			float       r, g, b;
		};
		// what each grinds to (the first match wins: the more particular first)
		static constexpr Known kKnown[] = {
			{ "garlic", 0.93f, 0.89f, 0.78f },              // ivory
			{ "fire salts", 0.86f, 0.38f, 0.16f },
			{ "frost salts", 0.78f, 0.88f, 0.95f },
			{ "void salts", 0.3f, 0.2f, 0.36f },
			{ "salt", 0.95f, 0.94f, 0.92f },
			{ "bone meal", 0.9f, 0.87f, 0.8f },
			{ "bone", 0.9f, 0.87f, 0.8f },
			{ "vampire dust", 0.58f, 0.56f, 0.6f },
			{ "glow dust", 0.62f, 0.78f, 0.9f },
			{ "dust", 0.6f, 0.56f, 0.52f },
			{ "deathbell", 0.38f, 0.28f, 0.44f },
			{ "nightshade", 0.32f, 0.24f, 0.42f },
			{ "lavender", 0.68f, 0.6f, 0.8f },
			{ "blue mountain flower", 0.46f, 0.58f, 0.86f },
			{ "red mountain flower", 0.76f, 0.3f, 0.3f },
			{ "purple mountain flower", 0.6f, 0.44f, 0.72f },
			{ "blue dartwing", 0.36f, 0.52f, 0.72f },
			{ "orange dartwing", 0.86f, 0.52f, 0.24f },
			{ "dragon's tongue", 0.9f, 0.46f, 0.18f },
			{ "nirnroot", 0.66f, 0.76f, 0.58f },
			{ "tundra cotton", 0.94f, 0.92f, 0.88f },
			{ "wheat", 0.86f, 0.76f, 0.5f },
			{ "snowberr", 0.92f, 0.86f, 0.88f },
			{ "juniper", 0.42f, 0.4f, 0.56f },
			{ "jazbay", 0.44f, 0.28f, 0.4f },
			{ "elves ear", 0.82f, 0.74f, 0.52f },
			{ "frost mirriam", 0.72f, 0.82f, 0.74f },
			{ "thistle", 0.62f, 0.52f, 0.68f },
			{ "lady's smock", 0.86f, 0.8f, 0.86f },
			{ "mora tapinella", 0.72f, 0.62f, 0.44f },
			{ "fly amanita", 0.86f, 0.58f, 0.44f },
			{ "glowing mushroom", 0.6f, 0.76f, 0.82f },
			{ "bleeding crown", 0.62f, 0.34f, 0.3f },
			{ "blisterwort", 0.7f, 0.42f, 0.34f },
			{ "white cap", 0.9f, 0.88f, 0.82f },
			{ "imp stool", 0.62f, 0.52f, 0.4f },
			{ "namira's rot", 0.6f, 0.58f, 0.4f },
			{ "cap", 0.68f, 0.58f, 0.44f },
			{ "mushroom", 0.68f, 0.58f, 0.44f },
			{ "moss", 0.5f, 0.6f, 0.38f },
			{ "lichen", 0.66f, 0.7f, 0.56f },
			{ "root", 0.66f, 0.54f, 0.38f },
			{ "bark", 0.52f, 0.4f, 0.3f },
			{ "pearl", 0.94f, 0.92f, 0.9f },
			{ "crystal", 0.84f, 0.86f, 0.9f },
			{ "horn", 0.78f, 0.72f, 0.6f },
			{ "claw", 0.72f, 0.66f, 0.56f },
			{ "tooth", 0.9f, 0.87f, 0.8f },
			{ "teeth", 0.9f, 0.87f, 0.8f },
			{ "tusk", 0.9f, 0.87f, 0.8f },
			{ "shell", 0.82f, 0.78f, 0.7f },
			{ "scale", 0.6f, 0.64f, 0.62f },
			{ "feather", 0.5f, 0.48f, 0.46f },
			{ "wing", 0.56f, 0.52f, 0.44f },
			{ "heart", 0.48f, 0.18f, 0.16f },
			{ "flesh", 0.62f, 0.38f, 0.34f },
			{ "hide", 0.54f, 0.44f, 0.34f },
			{ "eye", 0.6f, 0.54f, 0.5f },
			{ "tongue", 0.62f, 0.38f, 0.36f },
			{ "honeycomb", 0.86f, 0.7f, 0.36f },
			{ "berr", 0.6f, 0.3f, 0.36f },
			{ "grape", 0.44f, 0.28f, 0.4f },
			{ "leaf", 0.52f, 0.62f, 0.38f },
			{ "leaves", 0.52f, 0.62f, 0.38f },
			{ "petal", 0.78f, 0.62f, 0.66f },
			{ "flower", 0.78f, 0.64f, 0.6f },
		};
		for (const auto& k : kKnown) {
			if (n.find(k.word) != std::string::npos) {
				a_out[0] = k.r, a_out[1] = k.g, a_out[2] = k.b;
				return true;
			}
		}
		return false;
	}

	double Hardness(const std::string& a_name)
	{
		bool known = false;
		return Hardness(a_name, known);
	}

	double Hardness(const std::string& a_name, bool& a_known)
	{
		a_known = true;
		const auto n = Lower(a_name);
		// already a powder, or near enough
		if (Has(n, { "dust", "bone meal", "ash", "salt", "powder", "sand", "pollen", "ectoplasm", "oil" })) {
			return Has(n, { "salt" }) ? 0.45 : 0.15;
		}
		// the hardest: stones, gems, pearls, teeth, claws, horns, shells
		if (Has(n, { "pearl", "gem", "crystal", "ore", "stone", "diamond" })) {
			return 1.0;
		}
		if (Has(n, { "tooth", "teeth", "claw", "talon", "tusk", "horn", "fang", "bone" })) {
			return 0.9;
		}
		if (Has(n, { "scale", "shell", "carapace", "chitin", "plate" })) {
			return 0.8;
		}
		if (Has(n, { "root", "bark", "husk", "pod", "seed", "nut", "beak" })) {
			return 0.7;
		}
		// flesh, hide, guts
		if (Has(n, { "heart", "hide", "skin", "flesh", "tongue", "gland", "eye", "liver", "egg", "tail", "ear", "pelt", "fin" })) {
			return 0.5;
		}
		// mushrooms and the soft middle
		if (Has(n, { "cap", "mushroom", "fung", "spore", "shroom", "mora", "grass", "moss", "lichen", "cotton", "honeycomb", "jelly", "sac" })) {
			return 0.35;
		}
		// petals, leaves, berries, wings: a coarse grind
		if (Has(n, { "petal", "flower", "blossom", "leaf", "leaves", "lavender", "thistle", "wort", "bloom", "berr", "grape", "wing", "feather",
				"rose", "lily", "nightshade", "nirnroot", "spiddal", "stick", "wisp", "thorn", "orchid", "violet" })) {
			return 0.15;
		}
		a_known = false;
		return 0.5;
	}

	bool EspLoaded()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		return dh && dh->LookupModByName(EspIds::kPlugin) && SlotForm(0);
	}

	namespace
	{
		// The game's "potion made" sound: it plays the moment the game brews, before the lab's even open. Hushed while
		// the crafting menu's open (Hearthbrew on), and played by us when the potion really is made
		// (Skyrim.esm's UIAlchemyCreatePotion and UIAlchemyCreatePoison: editor IDs aren't kept in the game, so by ID)
		struct CraftSound
		{
			RE::FormID                 id = 0;
			RE::BGSSoundDescriptorForm* form = nullptr;
			RE::BGSStandardSoundDef*   def = nullptr;
			std::uint16_t              att = 0;
		};
		CraftSound              g_craft[2] = { { 0x0C8C74 }, { 0x0C8C6F } };  // potion, poison
		std::atomic<bool>       g_craftHushed = false;
		std::atomic<int>        g_craftGen = 0;
		constexpr std::uint16_t kHushed = 10000;  // (100 dB down)

		void FindCraftSound()
		{
			for (auto& c : g_craft) {
				c.form = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(c.id);
				c.def = c.form ? skyrim_cast<RE::BGSStandardSoundDef*>(c.form->soundDescriptor) : nullptr;
				if (c.def) {
					c.att = c.def->soundCharacteristics.staticAttenuation;
				}
			}
			spdlog::info("The potion-made sounds (held back until the lab's done): potion {}, poison {}", g_craft[0].def ? "found" : "not found", g_craft[1].def ? "found" : "not found");
		}
		void SetHushed(bool a_on)
		{
			for (auto& c : g_craft) {
				if (c.def) {
					c.def->soundCharacteristics.staticAttenuation = a_on ? kHushed : c.att;
				}
			}
		}
	}

	void HushCraftSound(bool a_on)
	{
		{
			std::lock_guard lk(g_mtx);
			g_owed.clear();  // (the menu opening or closing: its list made afresh from the pack)
		}
		a_on = a_on && Config::Get().enabled;
		g_craftHushed = a_on;
		++g_craftGen;
		SetHushed(a_on);
	}

	void PlayCraftSound(bool a_poison)
	{
		auto& c = g_craft[a_poison ? 1 : 0];
		if (!c.form || !c.def) {
			return;
		}
		SetHushed(false);
		if (auto* am = RE::BSAudioManager::GetSingleton()) {
			am->Play(c.form->GetFormID());
		}
		if (g_craftHushed) {
			// hushed again once it's had time to start (it's read as it starts)
			const int gen = ++g_craftGen;
			std::thread([gen] {
				std::this_thread::sleep_for(std::chrono::milliseconds(1500));
				SKSE::GetTaskInterface()->AddTask([gen] {
					if (g_craftGen == gen && g_craftHushed) {
						SetHushed(true);
					}
				});
			}).detach();
		}
	}

	void OnDataLoaded()
	{
		FindCraftSound();
		if (!EspLoaded()) {
			spdlog::critical("{} isn't in the load order: potions brewed by hand keep the game's name and strength. Enable it (it's a light plugin).", EspIds::kPlugin);
		}
		static CraftWatch s_craft;
		static PackWatch  s_pack;
		if (auto* src = RE::ItemCrafted::GetEventSource()) {
			src->AddEventSink(&s_craft);
		}
		if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
			holder->AddEventSink<RE::TESContainerChangedEvent>(&s_pack);
		}
		spdlog::info("Watching the alchemy lab");
		LoadOverrides();
	}

	void SetOnBrewed(std::function<void()> a_fn) { g_onBrewed = std::move(a_fn); }

	bool TakeWaiting(Brew& a_out)
	{
		std::lock_guard lk(g_mtx);
		if (!g_waiting) {
			g_used.clear();
			g_picked.clear();
			return false;
		}
		// brewed from ingredients a batch already used up (the menu still listed them): nothing was taken for it, so
		// the potion goes back
		if (!g_owed.empty()) {
			auto*      pc = RE::PlayerCharacter::GetSingleton();
			const auto counts = pc ? pc->GetInventoryCounts() : RE::TESObjectREFR::InventoryCountMap{};
			std::string gone;
			for (auto* p : g_picked) {
				if (!p || !p->Is(RE::FormType::Ingredient) || !g_owed.contains(p) || std::find(g_used.begin(), g_used.end(), p) != g_used.end()) {
					continue;
				}
				const auto it = counts.find(p);
				if (it == counts.end() || it->second <= 0) {
					gone = p->GetName() ? p->GetName() : "an ingredient";
					break;
				}
			}
			{
				std::string owed;
				for (const auto& [f, k] : g_owed) {
					const auto c = counts.find(f);
					owed += fmt::format(" {} (batch took {}, {} in the pack{})", f->GetName() ? f->GetName() : "?", k, c == counts.end() ? 0 : c->second,
						std::find(g_used.begin(), g_used.end(), f) != g_used.end() ? ", taken for this brew" : "");
				}
				spdlog::info("  after a batch, brewing again:{}", owed);
			}
			if (!gone.empty()) {
				auto* potion = g_waiting;
				g_waiting = nullptr;
				g_used.clear();
				g_picked.clear();
				if (auto* player = RE::PlayerCharacter::GetSingleton(); player && potion) {
					player->RemoveItem(potion, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
				}
				spdlog::info("Brewed {} from {} the last batch already used up: taken back", potion && potion->GetName() ? potion->GetName() : "a potion", gone);
				RE::SendHUDMessage::ShowHUDMessage(TrF("Out of {}: the last batch used it up", gone).c_str());
				return false;
			}
		}
		if (g_used.size() < 2 && g_picked.size() >= 2) {
			spdlog::info("  (the ingredients didn't leave the pack the usual way: taken from what was ticked in the alchemy menu)");
			g_used.clear();
			for (auto* p : g_picked) {
				if (auto* u = Usable(p)) {
					g_used.push_back(u);
				}
			}
		} else if (g_picked.size() >= 2) {
			// what was ticked is the recipe: an ingredient that left the pack but wasn't ticked was taken by something
			// else at the same moment (another mod, as effects are learned), and isn't in the brew; a mod's recipe
			// extras (water, oil, salt: not ingredients) stay
			std::vector<RE::TESBoundObject*> kept;
			for (auto* u : g_used) {
				const bool ingredient = u->Is(RE::FormType::Ingredient);
				if (!ingredient || std::find(g_picked.begin(), g_picked.end(), u) != g_picked.end()) {
					kept.push_back(u);
				} else {
					spdlog::info("  {} left the pack too, but wasn't ticked: not in the brew", u->GetName());
				}
			}
			for (auto* p : g_picked) {
				if (std::find(kept.begin(), kept.end(), p) == kept.end()) {
					if (auto* u = Usable(p)) {
						kept.push_back(u);
					}
				}
			}
			g_used = std::move(kept);
		}
		a_out = Brew{};
		a_out.potion = g_waiting;
		g_lastTaken = g_waiting;
		g_lastTakenAt = std::chrono::steady_clock::now();
		a_out.name = g_waiting->GetName() ? g_waiting->GetName() : "Potion";
		a_out.poison = g_waiting->IsPoison();
		Colour(g_waiting, a_out.colour);
		for (auto* used : g_used) {
			if (static_cast<int>(a_out.ings.size()) >= hb::Flask::kMax) {
				break;
			}
			Ingredient i;
			i.form = used;
			i.name = used->GetName() ? used->GetName() : "Ingredient";
			auto* m = used->As<RE::TESModel>();
			i.model = m && m->GetModel() ? m->GetModel() : "";
			// by its name; failing that, by its mesh's name; a drink from a mod's recipe is poured
			bool known = false;
			i.prep = PrepOf(i.name, i.colour, known);
			const char* how = "its name";
			if (!known && !i.model.empty()) {
				const auto byModel = PrepOfModel(i.model, i.colour, known);
				if (known) {
					i.prep = byModel;
					how = "its mesh";
				}
			}
			if (!known && used->Is(RE::FormType::AlchemyItem)) {
				i.prep = Prep::Liquid;
				i.colour[0] = 0.75f, i.colour[1] = 0.8f, i.colour[2] = 0.85f;
				known = true;
				how = "a drink";
			}
			i.powderKnown = PowderColour(i.name, i.powder);
			{
				const auto n = Lower(i.name);
				i.bulb = n.find("garlic") != std::string::npos;
				i.paste = i.prep == Prep::Grind && (i.bulb || PasteOf(i.name));
			}
			bool hardKnown = false;
			double hard = Hardness(i.name, hardKnown);
			if (!hardKnown && !i.model.empty()) {
				if (const double hm = HardnessOfModel(i.model); hm >= 0.0) {
					hard = hm;
					hardKnown = true;
				}
			}
			// (a liquid mixes in at once, a powder nearly so: they go in last; a paste wants crushing smooth)
			i.hardness = i.prep == Prep::Liquid || i.prep == Prep::Juice ? 0.05 : i.prep == Prep::Powder ? 0.12 : i.bulb ? 0.9 : hard;
			// set by hand: wins over every guess
			const Override* o = nullptr;
			if (auto it = g_byForm.find(used->GetFormID()); it != g_byForm.end()) {
				o = &it->second;
			} else if (auto jt = g_byName.find(Lower(i.name)); jt != g_byName.end()) {
				o = &jt->second;
			}
			if (o) {
				if (o->prep >= 0) {
					i.prep = static_cast<Prep>(o->prep);
					i.paste = o->paste;
					i.hardness = i.prep == Prep::Liquid || i.prep == Prep::Juice ? 0.05 : i.prep == Prep::Powder ? 0.12 : i.hardness;
				}
				if (o->hard >= 0.0f) {
					i.hardness = std::clamp(static_cast<double>(o->hard), 0.0, 1.0);
				}
				if (o->colour[0] >= 0.0f) {
					std::copy(std::begin(o->colour), std::end(o->colour), i.colour);
				}
				if (o->powder[0] >= 0.0f) {
					std::copy(std::begin(o->powder), std::end(o->powder), i.powder);
					i.powderKnown = true;
				}
				spdlog::info("  {} ({:08X}): set by hand", i.name, used->GetFormID());
			} else if (!known || (!hardKnown && i.prep != Prep::Liquid && i.prep != Prep::Juice && i.prep != Prep::Powder)) {
				const auto* file = used->GetFile(0);
				spdlog::info("  {} ({:08X}, {}): {} - a guess. To set it: in Data\\SKSE\\Plugins\\Hearthbrew\\Ingredients\\*.ini, {}|0x{:X} = grind/chop/paste/powder/liquid/juice, hard 0..1",
					i.name, used->GetFormID(), i.model, !known ? "nothing in its name or mesh to go by: ground, middling hard" : "its hardness", file ? file->GetFilename() : "Plugin.esp",
					file && file->IsLight() ? (used->GetFormID() & 0xFFF) : (used->GetFormID() & 0xFFFFFF));
			} else {
				spdlog::info("  {}: by {}", i.name, how);
			}
			a_out.ings.push_back(std::move(i));
		}
		g_waiting = nullptr;
		g_fromPack = false;
		g_used.clear();
		g_picked.clear();
		spdlog::info("Brewing {} ({:08X}) from {} ingredients", a_out.name, a_out.potion->GetFormID(), a_out.ings.size());
		return true;
	}

	int MaxBatch(const Brew& a_brew)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !a_brew.potion || a_brew.ings.empty()) {
			return 1;
		}
		const auto counts = pc->GetInventoryCounts();
		int        extra = kMaxBatch - 1;
		for (const auto& in : a_brew.ings) {
			if (!in.form) {
				continue;
			}
			const auto it = counts.find(in.form);
			extra = (std::min)(extra, it == counts.end() ? 0 : (std::max)(0, it->second));
		}
		return 1 + (std::max)(0, extra);
	}

	void TakeBatch(const Brew& a_brew, int a_extra)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || a_extra <= 0) {
			return;
		}
		g_taking = true;
		for (const auto& in : a_brew.ings) {
			if (in.form) {
				pc->RemoveItem(in.form, a_extra, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
			}
		}
		g_taking = false;
		{
			std::vector<RE::TESBoundObject*> taken;
			for (const auto& in : a_brew.ings) {
				if (in.form) {
					taken.push_back(in.form);
				}
			}
			RefreshAlchemyList(taken);
		}
		std::lock_guard lk(g_mtx);
		for (const auto& in : a_brew.ings) {
			if (in.form) {
				g_owed[in.form] += a_extra;
				std::erase(g_used, in.form);
			}
		}
		spdlog::info("Brewing {} more at once: the ingredients for them taken", a_extra);
	}

	void GiveExtraPlain(const Brew& a_brew, int a_extra)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (pc && a_brew.potion && a_extra > 0) {
			pc->AddObjectToContainer(a_brew.potion, nullptr, a_extra, nullptr);
		}
	}

	void AwardXp(const Brew& a_brew, double a_share)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !a_brew.potion || a_share <= 0.0) {
			return;
		}
		// (the game advances Alchemy by the potion's worth for each one brewed: the same, scaled)
		const float use = static_cast<float>(a_brew.potion->GetGoldValue() * a_share);
		if (use > 0.0f) {
			pc->AddSkillExperience(RE::ActorValue::kAlchemy, use);
			spdlog::info("Alchemy experience: {:.0f}% more of a brew's ({:.1f})", a_share * 100.0, use);
		}
	}

	namespace
	{
		// A potion's or a poison's bottle, by its model's path (not a drink's: a wine bottle, a mead jug)
		bool PotionBottle(const char* a_model)
		{
			std::string m = a_model ? a_model : "";
			std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			for (const char* no : { "wine", "mead", "beer", "ale\\", "ale0", "skooma", "food", "drink", "milk", "tea0", "jug", "tankard", "mug" }) {
				if (m.find(no) != std::string::npos) {
					return false;
				}
			}
			for (const char* yes : { "potion", "poison", "philter", "philtre", "elixir", "draught", "tonic", "vial", "flask" }) {
				if (m.find(yes) != std::string::npos) {
					return true;
				}
			}
			return false;
		}
	}

	std::string BottleFor(const RE::AlchemyItem* a_potion)
	{
		if (!a_potion) {
			return {};
		}
		const std::string own = a_potion->GetModel() ? a_potion->GetModel() : "";
		// (each effect's kind of potion, and poison: the bottle of the cheapest potion made with it as its strongest)
		static std::unordered_map<std::uint64_t, std::pair<std::string, int>> s_byEffect;
		static bool                                                         s_built = false;
		auto key = [](const RE::EffectSetting* a_e, bool a_poison) { return (static_cast<std::uint64_t>(a_e->GetFormID()) << 1) | (a_poison ? 1u : 0u); };
		if (!s_built) {
			s_built = true;
			if (auto* dh = RE::TESDataHandler::GetSingleton()) {
				for (auto* p : dh->GetFormArray<RE::AlchemyItem>()) {
					if (!p || p->IsDynamicForm() || p->IsFood() || !p->GetModel() || !*p->GetModel() || !p->GetPlayable()) {
						continue;
					}
					const char* nm = p->GetName();
					if (!nm || !*nm) {
						continue;
					}
					if (auto* file = p->GetFile(0); file && _stricmp(file->GetFilename().data(), "Hearthbrew.esp") == 0) {
						continue;  // (our own: brewed ones)
					}
					if (!PotionBottle(p->GetModel())) {
						continue;  // (a drink not marked as food: wine, mead, skooma ... in its own bottle)
					}
					auto* top = const_cast<RE::AlchemyItem*>(p)->GetCostliestEffectItem();
					if (!top || !top->baseEffect) {
						continue;
					}
					const int  value = p->GetGoldValue();
					const auto k = key(top->baseEffect, p->IsPoison());
					auto       it = s_byEffect.find(k);
					if (it == s_byEffect.end() || (value > 0 && value < it->second.second)) {
						s_byEffect[k] = { p->GetModel(), value > 0 ? value : 1 << 30 };
					}
				}
			}
			spdlog::info("Bottles: {} kinds of potion and poison with their own", s_byEffect.size());
		}
		auto* top = const_cast<RE::AlchemyItem*>(a_potion)->GetCostliestEffectItem();
		if (top && top->baseEffect) {
			if (auto it = s_byEffect.find(key(top->baseEffect, a_potion->IsPoison())); it != s_byEffect.end() && !it->second.first.empty()) {
				return it->second.first;
			}
		}
		return own;
	}

	void Dress(RE::AlchemyItem* a_potion)
	{
		if (!a_potion || !a_potion->IsDynamicForm() || a_potion->IsFood()) {
			return;
		}
		const auto want = BottleFor(a_potion);
		const char* now = a_potion->GetModel();
		if (!want.empty() && (!now || _stricmp(now, want.c_str()) != 0)) {
			a_potion->SetModel(want.c_str());
		}
	}

	void DressPack()
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) {
			return;
		}
		int n = 0;
		for (const auto& [obj, data] : pc->GetInventory()) {
			if (auto* p = obj ? obj->As<RE::AlchemyItem>() : nullptr; p && p->IsDynamicForm() && !p->IsFood()) {
				Dress(p);
				++n;
			}
		}
		if (n) {
			spdlog::info("Bottles: {} brewed potions in the pack put in their kind's bottle", n);
		}
	}

	void AwardLevelXp(float a_points)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* skills = pc ? pc->GetInfoRuntimeData().skills : nullptr;
		if (!skills || !skills->data || a_points <= 0.0f) {
			return;
		}
		auto&      d = *skills->data;
		const bool could = d.xp >= d.levelThreshold;
		d.xp += a_points;
		spdlog::info("Level experience: +{:.1f} ({:.0f} of {:.0f})", a_points, d.xp, d.levelThreshold);
		if (!could && d.xp >= d.levelThreshold) {
			RE::SendHUDMessage::ShowHUDMessage(Tr("You can level up.").c_str());
		}
	}

	RE::AlchemyItem* Give(const Brew& a_brew, hb::Rank a_rank, std::string& a_name, int a_count)
	{
		a_count = std::clamp(a_count, 1, kMaxBatch);
		a_name = a_brew.name;
		auto* plain = a_brew.potion;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!plain || !pc) {
			return plain;
		}
		const auto&  cfg = Config::Get();
		const double b = hb::RankBonus(a_rank, cfg.maxBonus / 100.0, cfg.failedPenalty / 100.0);
		const double k = 1.0 + b;
		const int    rank = static_cast<int>(a_rank);

		// what it is: the same effects, as much stronger and longer as the rank earned
		Slot want;
		want.rank = static_cast<std::uint8_t>(rank);
		want.poison = plain->IsPoison();
		want.base = a_brew.name;
		want.model = BottleFor(plain);
		want.weight = plain->weight;
		want.value = (std::max)(1, static_cast<int>(std::lround(plain->GetGoldValue() * k)));
		want.flags = plain->data.flags.underlying();
		want.sound = plain->data.consumptionSound ? plain->data.consumptionSound->GetFormID() : 0;
		for (auto* e : plain->effects) {
			if (!e || !e->baseEffect) {
				continue;
			}
			Fx x;
			x.effect = e->baseEffect->GetFormID();
			x.magnitude = static_cast<float>(e->effectItem.magnitude * k);
			x.area = e->effectItem.area;
			x.duration = e->effectItem.duration > 0 ? static_cast<std::uint32_t>((std::max)(1L, std::lround(e->effectItem.duration * k))) : 0;
			x.cost = static_cast<float>(e->cost * k);
			want.fx.push_back(x);
		}
		if (want.fx.empty()) {
			GiveExtraPlain(a_brew, a_count - 1);
			return plain;
		}
		// the same one made before (same rank, same effects within a hair), or the next empty potion
		int slot = -1;
		{
			std::lock_guard lk(g_mtx);
			auto same = [&](const Slot& a_s) {
				if (!a_s.used || a_s.rank != want.rank || a_s.poison != want.poison || a_s.fx.size() != want.fx.size() || a_s.base != want.base) {
					return false;
				}
				for (std::size_t i = 0; i < a_s.fx.size(); ++i) {
					const auto &x = a_s.fx[i], &y = want.fx[i];
					if (x.effect != y.effect || x.area != y.area || x.duration != y.duration || std::abs(x.magnitude - y.magnitude) > 0.01f) {
						return false;
					}
				}
				return true;
			};
			for (int i = 0; i < EspIds::kPotionSlots && slot < 0; ++i) {
				if (same(g_slots[i])) {
					slot = i;
				}
			}
			if (slot < 0) {
				for (int i = 0; i < EspIds::kPotionSlots && slot < 0; ++i) {
					if (!g_slots[i].used) {
						slot = i;
						g_slots[i] = std::move(want);
						if (!Bind(i)) {
							g_slots[i] = Slot{};
							slot = -1;
							break;
						}
					}
				}
			}
		}
		auto* made = slot >= 0 ? SlotForm(slot) : nullptr;
		if (!made) {
			spdlog::warn("Couldn't make the hand-brewed {} (is Hearthbrew.esp enabled? all {} potions used?): the game's own is kept", a_brew.name, EspIds::kPotionSlots);
			GiveExtraPlain(a_brew, a_count - 1);
			return plain;
		}
		a_name = made->GetName() ? made->GetName() : a_brew.name;
		pc->RemoveItem(plain, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		pc->AddObjectToContainer(made, nullptr, a_count, nullptr);
		spdlog::info("Gave {} x{} (potion {:03}, {:08X}): {} {:+.0f}%, worth {}", a_name, a_count, slot, made->GetFormID(), hb::RankName(a_rank), b * 100.0, made->GetGoldValue());
		return made;
	}

	void Save(SKSE::SerializationInterface* a_intfc)
	{
		std::lock_guard lk(g_mtx);
		if (!a_intfc->OpenRecord('HBPS', 1)) {
			return;
		}
		std::uint32_t n = 0;
		for (const auto& sl : g_slots) {
			n += sl.used;
		}
		a_intfc->WriteRecordData(n);
		auto str = [&](const std::string& a_s) {
			const auto len = static_cast<std::uint16_t>((std::min)(a_s.size(), std::size_t{ 1024 }));
			a_intfc->WriteRecordData(len);
			if (len) {
				a_intfc->WriteRecordData(a_s.data(), len);
			}
		};
		for (int i = 0; i < EspIds::kPotionSlots; ++i) {
			const auto& sl = g_slots[i];
			if (!sl.used) {
				continue;
			}
			const auto idx = static_cast<std::uint16_t>(i);
			const std::uint8_t poison = sl.poison ? 1 : 0;
			a_intfc->WriteRecordData(idx);
			a_intfc->WriteRecordData(sl.rank);
			a_intfc->WriteRecordData(poison);
			str(sl.base);
			str(sl.model);
			a_intfc->WriteRecordData(sl.weight);
			a_intfc->WriteRecordData(sl.value);
			a_intfc->WriteRecordData(sl.flags);
			a_intfc->WriteRecordData(sl.sound);
			const auto nfx = static_cast<std::uint8_t>((std::min)(sl.fx.size(), std::size_t{ 16 }));
			a_intfc->WriteRecordData(nfx);
			for (std::uint8_t j = 0; j < nfx; ++j) {
				const auto& x = sl.fx[j];
				a_intfc->WriteRecordData(x.effect);
				a_intfc->WriteRecordData(x.magnitude);
				a_intfc->WriteRecordData(x.area);
				a_intfc->WriteRecordData(x.duration);
				a_intfc->WriteRecordData(x.cost);
			}
		}
	}

	void Load(SKSE::SerializationInterface* a_intfc)
	{
		Revert();
		std::lock_guard lk(g_mtx);
		std::uint32_t type = 0, version = 0, length = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type != 'HBPS') {
				continue;
			}
			auto str = [&]() {
				std::uint16_t len = 0;
				a_intfc->ReadRecordData(len);
				std::string out(len, '\0');
				if (len) {
					a_intfc->ReadRecordData(out.data(), len);
				}
				return out;
			};
			std::uint32_t n = 0;
			a_intfc->ReadRecordData(n);
			int bound = 0;
			for (std::uint32_t i = 0; i < n; ++i) {
				std::uint16_t idx = 0;
				Slot          sl;
				std::uint8_t  poison = 0;
				a_intfc->ReadRecordData(idx);
				a_intfc->ReadRecordData(sl.rank);
				a_intfc->ReadRecordData(poison);
				sl.poison = poison != 0;
				sl.base = str();
				sl.model = str();
				a_intfc->ReadRecordData(sl.weight);
				a_intfc->ReadRecordData(sl.value);
				a_intfc->ReadRecordData(sl.flags);
				RE::FormID sound = 0;
				a_intfc->ReadRecordData(sound);
				if (sound && !a_intfc->ResolveFormID(sound, sl.sound)) {
					sl.sound = 0;
				}
				std::uint8_t nfx = 0;
				a_intfc->ReadRecordData(nfx);
				for (std::uint8_t j = 0; j < nfx; ++j) {
					Fx         x;
					RE::FormID id = 0;
					a_intfc->ReadRecordData(id);
					a_intfc->ReadRecordData(x.magnitude);
					a_intfc->ReadRecordData(x.area);
					a_intfc->ReadRecordData(x.duration);
					a_intfc->ReadRecordData(x.cost);
					if (a_intfc->ResolveFormID(id, x.effect)) {
						sl.fx.push_back(x);
					}
				}
				if (idx >= EspIds::kPotionSlots) {
					continue;
				}
				g_slots[idx] = std::move(sl);
				g_slots[idx].used = true;
				bound += Bind(idx) ? 1 : 0;
			}
			spdlog::info("Hand-brewed potions in this save: {}", bound);
		}
	}

	void Revert()
	{
		std::lock_guard lk(g_mtx);
		for (int i = 0; i < EspIds::kPotionSlots; ++i) {
			auto& sl = g_slots[i];
			if (!sl.used) {
				continue;
			}
			if (auto* f = SlotForm(i)) {
				f->fullName = "Hearthbrew Potion";
				f->effects.clear();
				if (!sl.keywords.empty()) {
					f->RemoveKeywords(sl.keywords);
				}
			}
			for (auto* e : sl.ours) {
				delete e;
			}
			sl = Slot{};
		}
		g_waiting = nullptr;
		g_used.clear();
		g_picked.clear();
	}
}
