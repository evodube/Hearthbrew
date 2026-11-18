// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Potions.h"

#include "Config.h"

namespace Potions
{
	namespace
	{
		std::mutex g_mtx;

		// the potion the game just brewed, and the ingredients that left the player's pack for it
		RE::AlchemyItem*                 g_waiting = nullptr;
		bool                             g_fromPack = false;  // (the potion that reached the pack: the crafting event's can be the menu's "Unknown Potion")
		std::vector<RE::IngredientItem*> g_used;

		// the potions that are ours: their created form, their rank, and the game's name for them
		struct Ours
		{
			std::uint8_t rank = 0;
			std::string  base;
		};
		std::map<RE::FormID, Ours> g_ours;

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
					if (auto* potion = form->As<RE::AlchemyItem>(); potion && potion->IsDynamicForm() && !potion->IsFood() && !g_ours.count(potion->GetFormID())) {
						Brewed(potion, true);
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		void Colour(RE::AlchemyItem* a_p, float (&a_out)[3])
		{
			auto set = [&](float r, float g, float b) {
				a_out[0] = r, a_out[1] = g, a_out[2] = b;
			};
			set(0.78f, 0.52f, 0.16f);  // amber
			auto*             e = a_p ? a_p->GetCostliestEffectItem() : nullptr;
			const std::string n = Lower(e && e->baseEffect && e->baseEffect->GetName() ? e->baseEffect->GetName() : "");
			if (a_p && a_p->IsPoison()) {
				set(0.36f, 0.52f, 0.14f);
			}
			if (Has(n, { "health", "heal" })) {
				set(0.74f, 0.1f, 0.08f);
			} else if (Has(n, { "magicka" })) {
				set(0.14f, 0.3f, 0.82f);
			} else if (Has(n, { "stamina" })) {
				set(0.24f, 0.66f, 0.2f);
			} else if (Has(n, { "fire", "flame" })) {
				set(0.92f, 0.42f, 0.08f);
			} else if (Has(n, { "frost", "cold" })) {
				set(0.62f, 0.82f, 0.94f);
			} else if (Has(n, { "shock", "lightning" })) {
				set(0.5f, 0.42f, 0.9f);
			} else if (Has(n, { "invisib" })) {
				set(0.82f, 0.86f, 0.88f);
			} else if (Has(n, { "paraly" })) {
				set(0.62f, 0.6f, 0.2f);
			}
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
		if (word({ "dust", "salts", "salt", "powder", "meal", "sand", "pollen", "ashes" }) || n.find("bone meal") != std::string::npos) {
			return Prep::Powder;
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

	void OnDataLoaded()
	{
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
			// (a liquid mixes in at once, a powder nearly so: they go in last)
			i.hardness = i.prep == Prep::Liquid ? 0.05 : i.prep == Prep::Powder ? 0.12 : Hardness(i.name);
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
		auto* mgr = RE::BGSCreatedObjectManager::GetSingleton();
		if (!plain || !pc || !mgr) {
			return plain;
		}
		const auto&  cfg = Config::Get();
		const double b = hb::RankBonus(a_rank, cfg.maxBonus / 100.0, cfg.failedPenalty / 100.0);
		const float  k = static_cast<float>(1.0 + b);
		const int    rank = static_cast<int>(a_rank);

		// the same effects, as much stronger and longer as the rank earned (and a hair's difference of their own in
		// the magnitude, too small to show, so the game never takes one for its own potion of the same strength)
		RE::BSTArray<RE::Effect> effects;
		for (auto* e : plain->effects) {
			if (!e || !e->baseEffect) {
				continue;
			}
			// (built field by field, without the conditions: a copy of those would be freed twice)
			effects.push_back(RE::Effect());
			auto& n = effects[effects.size() - 1];
			n.effectItem = e->effectItem;
			n.baseEffect = e->baseEffect;
			n.effectItem.magnitude = e->effectItem.magnitude * k + 0.0001f * static_cast<float>(rank + 1);
			if (e->effectItem.duration > 0) {
				n.effectItem.duration = static_cast<std::uint32_t>((std::max)(1L, std::lround(e->effectItem.duration * k)));
			}
			n.cost = e->cost * k;
		}
		if (effects.empty()) {
			return plain;
		}
		// The game's own potion and poison makers (BGSCreatedObjectManager::AddPotion / AddPoison). They hand back the
		// potion in a smart pointer holding one reference of the created-object manager's; it's held here as a plain
		// pointer and given back (DecrementRef) once the potion is in the pack, which holds its own.
		struct Held
		{
			RE::AlchemyItem* p = nullptr;
		};
		using AddFn = RE::AlchemyItem* (*)(RE::BGSCreatedObjectManager*, Held&, RE::BSTArray<RE::Effect>&);
		static REL::Relocation<AddFn> addPotion{ RELOCATION_ID(35265, 36167) };
		static REL::Relocation<AddFn> addPoison{ RELOCATION_ID(35266, 36168) };
		Held             held;
		RE::AlchemyItem* made = nullptr;
		if (plain->IsPoison()) {
			made = addPoison(mgr, held, effects);
		} else {
			addPotion(mgr, held, effects);
		}
		if (held.p) {
			made = held.p;
		}
		if (!made || made == plain) {
			if (held.p) {
				mgr->DecrementRef(held.p);
			}
			spdlog::warn("Couldn't make the hand-brewed {}: the game's own is kept", a_brew.name);
			return plain;
		}
		a_name = Named(rank, a_brew.name);
		made->fullName = a_name.c_str();
		{
			std::lock_guard lk(g_mtx);
			g_ours[made->GetFormID()] = { static_cast<std::uint8_t>(rank), a_brew.name };
		}
		pc->RemoveItem(plain, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		pc->AddObjectToContainer(made, nullptr, 1, nullptr);
		if (held.p) {
			mgr->DecrementRef(held.p);
		}
		spdlog::info("Gave {} ({:08X}): {} {:+.0f}%, worth {}", a_name, made->GetFormID(), hb::RankName(a_rank), b * 100.0, made->GetGoldValue());
		return made;
	}

	void Save(SKSE::SerializationInterface* a_intfc)
	{
		std::lock_guard lk(g_mtx);
		if (!a_intfc->OpenRecord('HBPT', 1)) {
			return;
		}
		const auto n = static_cast<std::uint32_t>(g_ours.size());
		a_intfc->WriteRecordData(n);
		for (const auto& [id, o] : g_ours) {
			a_intfc->WriteRecordData(id);
			a_intfc->WriteRecordData(o.rank);
			const auto len = static_cast<std::uint16_t>((std::min)(o.base.size(), std::size_t{ 512 }));
			a_intfc->WriteRecordData(len);
			a_intfc->WriteRecordData(o.base.data(), len);
		}
	}

	void Load(SKSE::SerializationInterface* a_intfc)
	{
		std::lock_guard lk(g_mtx);
		g_ours.clear();
		std::uint32_t type = 0, version = 0, length = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type != 'HBPT') {
				continue;
			}
			std::uint32_t n = 0;
			a_intfc->ReadRecordData(n);
			for (std::uint32_t i = 0; i < n; ++i) {
				RE::FormID   id = 0, fixed = 0;
				std::uint8_t rank = 0;
				std::uint16_t len = 0;
				a_intfc->ReadRecordData(id);
				a_intfc->ReadRecordData(rank);
				a_intfc->ReadRecordData(len);
				std::string base(len, '\0');
				if (len) {
					a_intfc->ReadRecordData(base.data(), len);
				}
				if (!a_intfc->ResolveFormID(id, fixed)) {
					continue;
				}
				auto* p = RE::TESForm::LookupByID<RE::AlchemyItem>(fixed);
				if (!p) {
					continue;  // (gone: drunk, sold, dropped)
				}
				const auto name = Named(rank, base);
				p->fullName = name.c_str();
				g_ours[fixed] = { rank, base };
			}
		}
		spdlog::info("Hand-brewed potions in this save: {}", g_ours.size());
	}

	void Revert()
	{
		std::lock_guard lk(g_mtx);
		g_ours.clear();
		g_waiting = nullptr;
		g_used.clear();
	}
}
