// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Kit.h"

#include <filesystem>
#include <set>

namespace Kit
{
	namespace
	{
		constexpr const char* kIni = "Data\\SKSE\\Plugins\\Hearthbrew.ini";
		constexpr const char* kNames[] = { "Table", "Mortar", "Pestle", "Dish", "Burner", "Flask", "Slop", "Vial", "Knife", "Board" };
		constexpr const char* kOurs[] = { "Worktop", "Mortar", "Pestle", "Dish", "Burner", "Flask", "Slop", "Vial", "Knife", "Board" };

		std::array<Mesh, static_cast<int>(Role::Count)> g_mesh;
		std::vector<std::string>                       g_decor;
		struct Seen
		{
			std::string shown, key, file;  // the path, the form's name squeezed (letters only, lower case), its file name lowered
			char        type;
		};
		std::vector<Seen> g_all;  // every mesh the game's things have, for an ingredient's

		struct Form
		{
			std::string path, file, name;  // the mesh's path, its file name and the form's name, lowered
			std::string shown;             // the path as it is
			char        type = 'M';        // M misc, S static, F furniture, L light, A potion, I ingredient
			std::string plugin;
		};

		std::string Lower(std::string a_s)
		{
			std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_s;
		}
		bool In(const std::string& a_s, const char* a_w) { return a_s.find(a_w) != std::string::npos; }
		bool Any(const std::string& a_s, std::initializer_list<const char*> a_ws)
		{
			for (const char* w : a_ws) {
				if (In(a_s, w)) {
					return true;
				}
			}
			return false;
		}
		bool Official(const Form& f)
		{
			const auto p = Lower(f.plugin);
			return p == "skyrim.esm" || p == "update.esm" || p == "dawnguard.esm" || p == "hearthfires.esm" || p == "dragonborn.esm";
		}

		const char* TypeName(char a_t)
		{
			switch (a_t) {
			case 'F':
				return "furniture";
			case 'S':
				return "static";
			case 'L':
				return "light";
			default:
				return "item";
			}
		}

		std::vector<Form> Gather()
		{
			std::vector<Form> out;
			auto*             dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return out;
			}
			auto add = [&](RE::TESForm* a_f, char a_type) {
				auto*       m = a_f ? a_f->As<RE::TESModel>() : nullptr;
				const char* p = m ? m->GetModel() : nullptr;
				if (!p || !*p) {
					return;
				}
				Form f;
				f.shown = p;
				f.path = Lower(p);
				const auto slash = f.path.find_last_of("\\/");
				f.file = slash == std::string::npos ? f.path : f.path.substr(slash + 1);
				f.name = Lower(a_f->GetName() ? a_f->GetName() : "");
				f.type = a_type;
				if (auto* file = a_f->GetFile(0)) {
					f.plugin = file->GetFilename();
				}
				out.push_back(std::move(f));
			};
			for (auto* f : dh->GetFormArray<RE::TESObjectMISC>()) {
				add(f, 'M');
			}
			for (auto* f : dh->GetFormArray<RE::TESObjectSTAT>()) {
				add(f, 'S');
			}
			for (auto* f : dh->GetFormArray<RE::TESFurniture>()) {
				add(f, 'F');
			}
			for (auto* f : dh->GetFormArray<RE::TESObjectLIGH>()) {
				add(f, 'L');
			}
			for (auto* f : dh->GetFormArray<RE::IngredientItem>()) {
				add(f, 'I');
			}
			for (auto* f : dh->GetFormArray<RE::TESFlora>()) {
				add(f, 'P');  // (the plant an ingredient's picked from)
			}
			for (auto* f : dh->GetFormArray<RE::TESObjectTREE>()) {
				add(f, 'P');
			}
			return out;
		}

		// How well a form suits a role (0: not at all)
		int Score(Role a_r, const Form& f)
		{
			const auto& n = f.name;
			const auto& x = f.file;
			if (In(x, "marker")) {
				return 0;
			}
			switch (a_r) {
			case Role::Table:
				if ((f.type != 'S' && f.type != 'F') || !In(x, "table") ||
					Any(x, { "alchemy", "enchant", "workbench", "tanning", "smith", "throne", "end", "night", "map", "dwe", "ruin", "broken", "chair", "bench" })) {
					return 0;
				}
				return In(x, "commontable") ? 10 : In(x, "kitchen") ? 9 : In(x, "uppertable") || In(x, "noble") ? 7 : 3;
			case Role::Mortar:
			case Role::Pestle:
				// ours: the game's is one mesh, its pestle welded into its bowl, and can't be ground with. The INI can
				// still name one (split by its pieces then).
				return 0;
			case Role::Dish:
				if (Any(x, { "salt", "silver", "gold", "soup", "stew", "mammoth", "cheese", "dwe", "pot" }) || Any(n, { "bowl of", "soup", "stew" })) {
					return 0;
				}
				return n == "wooden bowl" ? 10 : In(x, "woodenbowl") ? 9 : In(x, "woodbowl") ? 8 : (f.type == 'M' && In(x, "bowl")) ? 3 : 0;
			case Role::Burner:
				// the game's silver candlestick (a candle in a dish of its melted wax), the short one first; else ours (an iron
				// candlestick with two candles). The INI can still name another of the game's candles or lamps.
				return In(x, "silvercandlestick03") ? 10 : In(x, "silvercandlestick01") ? 9 : In(x, "silvercandlestick") ? 5 : 0;
				if (Any(x, { "street", "post", "hanging", "chandelier", "lantern", "dwe", "fx", "off" })) {
					return 0;
				}
				if (In(x, "candle") && !Any(x, { "stick", "horn", "lots", "group", "cluster", "chandel" })) {
					return 10;
				}
				if (Any(x, { "oillamp", "oil_lamp" }) || n == "oil lamp") {
					return 6;
				}
				return (f.type == 'L' || f.type == 'M' || f.type == 'S') && In(x, "lamp") ? 3 : 0;
			case Role::Flask:
				// ours: the game has no round alchemist's flask (what it calls flasks are dark bottles), and the water
				// and the alembic are made to fit ours. The INI can still name one.
				return 0;
			case Role::Slop:
				// a plain wooden bowl under the spout (a bucket comes with milk in it)
				return Score(Role::Dish, f);
			case Role::Vial:
				// ours: the game has no empty potion bottle (its potions come corked and full). The INI can name one.
				return 0;
			case Role::Knife:
				// a cook's knife (as Hearthcooking finds it): called a knife, a loose item or the game's own static
				if (Any(x, { "dagger", "sheath", "rack", "dwe", "silver", "gold", "ebony", "glass", "elven", "daedric", "draw", "cleaver", "ruins", "morrowglass", "mwgknife" }) ||
					In(n, "draw") || In(n, "dwemer") || In(n, "embalm")) {
					return 0;
				}
				if (!(In(n, "knife") || In(x, "knife")) || (f.type != 'M' && !Official(f))) {
					return 0;
				}
				return Any(x, { "kitchen", "butcher", "carving" }) ? 10 : In(n, "knife") ? 9 : 7;
			case Role::Board:
				return 0;  // (Hearthcooking's: ours, in the table's own wood)
			default:
				return 0;
			}
		}

		std::string Ini(const char* a_key)
		{
			char buf[512]{};
			::GetPrivateProfileStringA("Meshes", a_key, "", buf, sizeof(buf), kIni);
			std::string s = buf;
			if (const auto c = s.find_first_of(";#"); c != std::string::npos) {
				s.resize(c);
			}
			while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
				s.pop_back();
			}
			while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
				s.erase(s.begin());
			}
			// knives that don't work on the board (a weapon's mesh, its parts cut wrongly: Heart of the Mountain's
			// Morrowglass knife): a saved choice of one is dropped, back to the usual knife
			if (std::string_view(a_key) == "Knife") {
				const std::string low = Lower(s);
				if (low.find("morrowglass") != std::string::npos || low.find("mwgknife") != std::string::npos) {
					spdlog::info("Lab: the saved knife {} isn't used (it doesn't cut right); back to the usual one", s);
					return {};
				}
			}
			return s;
		}
		double IniNum(const char* a_key, double a_def)
		{
			const auto s = Ini(a_key);
			try {
				return s.empty() ? a_def : std::stod(s);
			} catch (...) {
				return a_def;
			}
		}
	}

	const char* Name(Role a_role) { return kNames[static_cast<int>(a_role)]; }

	const Mesh& Get(Role a_role) { return g_mesh[static_cast<int>(a_role)]; }

	std::string Ours(Role a_role) { return std::string("Hearthbrew\\") + kOurs[static_cast<int>(a_role)] + ".nif"; }

	bool OursMissing()
	{
		static const bool missing = [] {
			RE::BSResourceNiBinaryStream stream("meshes\\Hearthbrew\\Mortar.nif");
			return !stream.good();
		}();
		return missing;
	}

	const std::vector<std::string>& Decor() { return g_decor; }

	namespace
	{
		std::string Squeeze(const std::string& a_s)
		{
			std::string o;
			for (char c : a_s) {
				if (std::isalpha(static_cast<unsigned char>(c))) {
					o += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				}
			}
			return o;
		}
	}

	std::vector<std::string> IngredientMeshes(const std::string& a_name, const std::string& a_own)
	{
		std::vector<std::string> out;
		std::set<std::string>    seen;
		auto put = [&](const std::string& a_p) {
			if (!a_p.empty() && seen.insert(Lower(a_p)).second) {
				out.push_back(a_p);
			}
		};
		char buf[512]{};
		::GetPrivateProfileStringA("Ingredients", a_name.c_str(), "", buf, sizeof(buf), kIni);
		put(buf);
		put(a_own);
		// others carrying its name: its own kind first (an ingredient's or an item's mesh), then statics, then the plant
		const auto key = Squeeze(a_name);
		if (key.size() < 3) {
			return out;
		}
		for (const char want : { 'I', 'M', 'S', 'P' }) {
			for (const auto& f : g_all) {
				if (f.type == want && (f.key == key || Squeeze(f.file).find(key) != std::string::npos)) {
					put(f.shown);
				}
			}
		}
		return out;
	}

	void KeepIngredientMesh(const std::string& a_name, const std::string& a_path)
	{
		::WritePrivateProfileStringA("Ingredients", a_name.c_str(), a_path.c_str(), kIni);
		spdlog::info("Lab: the {} is drawn from {} (kept in [Ingredients])", a_name, a_path);
	}

	void Resolve()
	{
		// picks kept by an older Hearthbrew that it now makes differently (the flask is ours, the slop a bowl): let go
		// once, so they're found again
		if (const int v = ::GetPrivateProfileIntA("Meshes", "Version", 0, kIni); v < 9) {
			for (const char* k : { "Flask", "Slop", "Vial", "Mortar", "Pestle", "Burner", "Board" }) {
				const std::string_view key = k;
				if (v < 2 || (v < 3 && key == "Vial") || (v < 4 && (key == "Mortar" || key == "Pestle")) || key == "Burner" || key == "Board") {
					::WritePrivateProfileStringA("Meshes", k, nullptr, kIni);
				}
			}
			::WritePrivateProfileStringA("Meshes", "Version", "9", kIni);
		}
		const auto forms = Gather();
		g_all.clear();
		for (const auto& f : forms) {
			g_all.push_back({ f.shown, Squeeze(f.name), f.file, f.type });
		}
		spdlog::info("Lab: looking through {} meshes for the lab's things", forms.size());
		{
			// is it on the disk, and can the game see it? (the two differ when something stands between the game and its loose files)
			std::error_code ec;
			const auto      file = std::filesystem::current_path(ec) / "Data" / "meshes" / "Hearthbrew" / "Mortar.nif";
			const bool      onDisk = std::filesystem::exists(file, ec);
			const auto      size = onDisk ? std::filesystem::file_size(file, ec) : 0;
			spdlog::info("Lab: our meshes: the game {} meshes\\Hearthbrew\\Mortar.nif; on disk at {}: {}", OursMissing() ? "can't find" : "finds",
				file.string(), onDisk ? fmt::format("there ({} bytes)", size) : std::string("not there"));
			if (OursMissing() && onDisk) {
				spdlog::error("Hearthbrew's meshes are on the disk but the game can't load them: something is keeping the game from loose files "
				              "(a mod that changes how files or archives are loaded, or the files' permissions)");
			} else if (OursMissing()) {
				spdlog::error("Hearthbrew's meshes aren't installed: reinstall Hearthbrew with its whole Data folder (meshes, textures and SKSE)");
			}
		}
		for (int k = 0; k < static_cast<int>(Role::Count); ++k) {
			const auto  role = static_cast<Role>(k);
			auto&       m = g_mesh[k];
			const Form* best = nullptr;
			int         bestScore = 0;
			for (const auto& f : forms) {
				const int s = Score(role, f);
				if (s > bestScore || (s == bestScore && s > 0 && best && f.path.size() < best->path.size())) {
					best = &f;
					bestScore = s;
				}
			}
			m = Mesh{};
			if (best) {
				m.path = best->shown;
				m.vanilla = true;
			}
			// the others it could have been, best first, so one can be named in the INI instead
			{
				std::vector<std::pair<int, const Form*>> all;
				for (const auto& f : forms) {
					if (const int sc = Score(role, f); sc > 0 && &f != best) {
						all.emplace_back(sc, &f);
					}
				}
				std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
				for (int i = 0; i < static_cast<int>(all.size()) && i < 10; ++i) {
					const auto* f = all[i].second;
					spdlog::info("Lab:   or {:<7} {} ({}, \"{}\", from {})", kNames[k], f->shown, TypeName(f->type), f->name, f->plugin);
				}
			}
			// what the INI says ("ours" for Hearthbrew's own)
			const std::string key = kNames[k];
			const auto        set = Ini(key.c_str());
			if (Lower(set) == "ours") {
				m = Mesh{};
			} else if (!set.empty()) {
				m.path = set;
				m.vanilla = true;
			}
			m.turn = IniNum((key + "Turn").c_str(), 0.0);
			m.tilt = IniNum((key + "Tilt").c_str(), 0.0);
			if (role == Role::Pestle || role == Role::Mortar) {
				const auto words = Lower(Ini("PestleShapes"));
				if (!words.empty()) {
					m.pestleShapes.clear();
					std::string w;
					for (char c : words + ",") {
						if (c == ',') {
							if (!w.empty()) {
								m.pestleShapes.push_back(w);
							}
							w.clear();
						} else if (c != ' ') {
							w += c;
						}
					}
				}
			}
			if (!m.vanilla) {
				m.path = Ours(role);
			}
			// kept: once found, a thing stays the same from one game to the next (until it's changed in the INI)
			if (set.empty()) {
				::WritePrivateProfileStringA("Meshes", key.c_str(), m.vanilla ? m.path.c_str() : "ours", kIni);
			}
			spdlog::info("Lab: {:<7} {} {}{}", key, m.vanilla ? "the game's" : "ours      ", m.path,
				best && m.vanilla && m.path == best->shown ? fmt::format(" ({}, \"{}\", from {})", TypeName(best->type), best->name, best->plugin) : "");
		}
		// no clutter: only what's used (the INI can still set some)
		g_decor.clear();
		for (int k = 1; k <= 6; ++k) {
			const auto v = Ini(fmt::format("Clutter{}", k).c_str());
			if (k == 1 && !v.empty()) {
				g_decor.clear();
			}
			if (!v.empty() && Lower(v) != "none") {
				g_decor.push_back(v);
			}
		}
	}
}
