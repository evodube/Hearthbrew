// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Potions.h"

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
		std::vector<RE::IngredientItem*> g_used;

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

		void Brewed(RE::AlchemyItem* a_potion, bool a_inPack)
		{
			{
				std::lock_guard lk(g_mtx);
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
					if (auto* ing = form->As<RE::IngredientItem>()) {
						std::lock_guard lk(g_mtx);
						if (std::find(g_used.begin(), g_used.end(), ing) == g_used.end()) {
							g_used.push_back(ing);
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
			std::string fmt = Config::Get().names[std::clamp(a_rank, 0, 4)];
			if (const auto at = fmt.find("{name}"); at != std::string::npos) {
				fmt.replace(at, 6, a_base);
			}
			return fmt;
		}
	}

	Prep PrepOf(const std::string& a_name, float (&a_colour)[3])
	{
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
		if (word({ "dust", "salts", "salt", "powder", "powdered", "meal", "sand", "pollen", "ashes", "sugar" }) || n.find("bone meal") != std::string::npos) {
			return Prep::Powder;
		}
		// chopped with a knife: mushrooms and fungus, and the soft parts of creatures (hearts, flesh, ears, tails ...)
		if (word({ "mushroom", "mushrooms", "amanita", "stool", "lichen", "tapinella", "pholiota", "fungus", "fungal", "shroom", "puffball",
				"blisterwort", "rot" }) ||
			n.find("parasol") != std::string::npos || n.find("white cap") != std::string::npos || n.find("bleeding crown") != std::string::npos ||
			n.find("spawn ash") != std::string::npos) {
			return Prep::Chop;
		}
		if (word({ "heart", "flesh", "meat", "tail", "toe", "eye", "hide", "liver", "tongue" }) && !word({ "dragon" })) {
			return Prep::Chop;
		}
		if (word({ "ear" }) && !word({ "elves", "elf" })) {
			return Prep::Chop;
		}
		return Prep::Grind;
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
		return 0.5;
	}

	bool EspLoaded()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		return dh && dh->LookupModByName(EspIds::kPlugin) && SlotForm(0);
	}

	void OnDataLoaded()
	{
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
	}

	void SetOnBrewed(std::function<void()> a_fn) { g_onBrewed = std::move(a_fn); }

	bool TakeWaiting(Brew& a_out)
	{
		std::lock_guard lk(g_mtx);
		if (!g_waiting) {
			g_used.clear();
			return false;
		}
		a_out = Brew{};
		a_out.potion = g_waiting;
		a_out.name = g_waiting->GetName() ? g_waiting->GetName() : "Potion";
		a_out.poison = g_waiting->IsPoison();
		Colour(g_waiting, a_out.colour);
		for (auto* ing : g_used) {
			if (static_cast<int>(a_out.ings.size()) >= hb::Flask::kMax) {
				break;
			}
			Ingredient i;
			i.form = ing;
			i.name = ing->GetName() ? ing->GetName() : "Ingredient";
			auto* m = ing->As<RE::TESModel>();
			i.model = m && m->GetModel() ? m->GetModel() : "";
			i.prep = PrepOf(i.name, i.colour);
			i.powderKnown = PowderColour(i.name, i.powder);
			{
				const auto n = Lower(i.name);
				i.bulb = n.find("garlic") != std::string::npos;
				i.paste = i.bulb;
				if (i.paste) {
					i.hardness = 0.9;  // (a paste wants crushing smooth: a long while at the pestle)
				}
			}
			// (a liquid mixes in at once, a powder nearly so: they go in last)
			i.hardness = i.prep == Prep::Liquid || i.prep == Prep::Juice ? 0.05 : i.prep == Prep::Powder ? 0.12 : Hardness(i.name);
			a_out.ings.push_back(std::move(i));
		}
		g_waiting = nullptr;
		g_fromPack = false;
		g_used.clear();
		spdlog::info("Brewing {} ({:08X}) from {} ingredients", a_out.name, a_out.potion->GetFormID(), a_out.ings.size());
		return true;
	}

	RE::AlchemyItem* Give(const Brew& a_brew, hb::Rank a_rank, std::string& a_name)
	{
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
		want.model = plain->GetModel() ? plain->GetModel() : "";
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
			return plain;
		}
		a_name = made->GetName() ? made->GetName() : a_brew.name;
		pc->RemoveItem(plain, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		pc->AddObjectToContainer(made, nullptr, 1, nullptr);
		spdlog::info("Gave {} (potion {:03}, {:08X}): {} {:+.0f}%, worth {}", a_name, slot, made->GetFormID(), hb::RankName(a_rank), b * 100.0, made->GetGoldValue());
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
	}
}
