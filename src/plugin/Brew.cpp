// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "SteamOverlay.h"
#include "Brew.h"

#include "Audio.h"
#include "Config.h"
#include "Kit.h"
#include "Lang.h"
#include "Overlay.h"
#include "Potions.h"
#include "Scene.h"
#include "Ui.h"

#include "../sim/Lab.h"

namespace Brew
{
	namespace
	{
		using hb::Quat;
		using hb::Vec3;
		namespace L = hb::layout;
		using namespace Ui;

		constexpr double kPi = 3.14159265358979;
		constexpr double kCarryZ = 7.0;      // how high things are carried
		constexpr double kDishFull = 1.5;    // a dish holds this many doses of its powder
		constexpr double kPourRate = 0.55;   // doses a second, tipped over the flask
		constexpr double kVialLift = 0.7;    // the vial stands this far up off the bench (about a centimetre)
		constexpr double kPourZ = L::kNeckTop + 3.0;  // a dish is carried this high, to pour into the neck

		// ---------------------------------------------------------------- small helpers
		double Clamp(double v, double a, double b) { return v < a ? a : v > b ? b : v; }
		double Smooth(double t)
		{
			t = Clamp(t, 0.0, 1.0);
			return t * t * (3.0 - 2.0 * t);
		}
		float Rand01() { return static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX); }
		float Hash(int a_k, int a_salt = 0)
		{
			unsigned h = static_cast<unsigned>(a_k) * 0x9E3779B1u + static_cast<unsigned>(a_salt) * 0x85EBCA77u;
			h ^= h >> 15;
			h *= 0x2C1B3C6Du;
			h ^= h >> 12;
			return (h & 0xFFFFFF) / 16777216.0f;
		}
		Quat RotX(double a) { return Quat::FromAxisAngle({ 1, 0, 0 }, a); }
		Quat RotY(double a) { return Quat::FromAxisAngle({ 0, 1, 0 }, a); }
		Quat RotZ(double a) { return Quat::FromAxisAngle({ 0, 0, 1 }, a); }

		// The rotation taking a to b (both unit)
		Quat FromTo(const Vec3& a_a, const Vec3& a_b)
		{
			const Vec3   a = a_a.Normalized(), b = a_b.Normalized();
			const double d = a.Dot(b);
			if (d > 0.99999) {
				return {};
			}
			if (d < -0.99999) {
				const Vec3 ax = std::abs(a.x) < 0.9 ? Vec3{ 1, 0, 0 }.Cross(a) : Vec3{ 0, 1, 0 }.Cross(a);
				return Quat::FromAxisAngle(ax, kPi);
			}
			return Quat::FromAxisAngle(a.Cross(b), std::acos(Clamp(d, -1.0, 1.0)));
		}

		// A rotation from its matrix (rows)
		Quat FromRows(const double m[3][3])
		{
			Quat         q;
			const double tr = m[0][0] + m[1][1] + m[2][2];
			if (tr > 0) {
				const double s = std::sqrt(tr + 1.0) * 2;
				q = { 0.25 * s, (m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s };
			} else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
				const double s = std::sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2;
				q = { (m[2][1] - m[1][2]) / s, 0.25 * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s };
			} else if (m[1][1] > m[2][2]) {
				const double s = std::sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2;
				q = { (m[0][2] - m[2][0]) / s, (m[0][1] + m[1][0]) / s, 0.25 * s, (m[1][2] + m[2][1]) / s };
			} else {
				const double s = std::sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2;
				q = { (m[1][0] - m[0][1]) / s, (m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25 * s };
			}
			q.Normalize();
			return q;
		}

		// ---------------------------------------------------------------- state
		enum class Phase
		{
			Idle,
			Ask,      // Quick Brew or Brew by Hand
			Brewing,
			Result
		};

		enum class Hold
		{
			None,
			Ingredient,  // carried from the rack to the mortar
			Pestle,      // grinding
			Mortar,      // carried to a dish, to tip the powder out
			Knife,       // chopping on the board
			Board,       // the cutting board, carried to the paste mortar to tip what's chopped in
			Mash,        // the paste mortar's pestle, mashing what's chopped to a paste
			Paster,      // the paste mortar, carried to a dish to scrape the paste in
			Dish,        // carried over the flask, pouring
			Coal,        // a lump of charcoal, carried from the dish to the brazier's pan
			Taper,       // the taper: lit at the candle, carried to the coals
			Pan,         // the brazier's pan, wound up or down its post by its handle
			Bellows,     // pumping the bellows
			Vial,        // slid under the spout or away
			Squeeze,     // (unused)
			Muddle,      // the green mortar's pestle, crushing berries
			Juicer,      // the green mortar, carried to a dish to tip the juice in
			Cork,        // carried to the vial's mouth to stopper it
			Stopper      // the flask's stopper, carried up to its mouth to seal it (or taken out)
		};

		struct Ing
		{
			std::string         name, model;
			RE::TESBoundObject* form = nullptr;
			Scene::Id           whole = -1;   // its own mesh
			Scene::Id           powder = -1;  // its powder (in the mortar, then in its dish)
			Scene::Id           pool = -1;    // a liquid's pool, in its dish
			double              hardness = 0.5;  // 0 a petal .. 1 a gem
			Scene::Id           chunks[6]{ -1, -1, -1, -1, -1, -1 };  // a hard one's small chunks, not yet ground, in its powder
			Scene::Id           standIn = -1;  // shown in place of its own mesh, if none ever shows
			double              waited = 0.0;  // how long the mesh being tried has taken to show
			std::vector<std::string> meshes;   // the meshes to try, best first (Kit::IngredientMeshes)
			int                 tried = 0;     // the one being tried
			bool                kept = false;  // it showed (and was kept in the INI)
			bool                relaxed = false;  // the mesh being tried has been tried with the renderer's rules relaxed
			// an egg: cracked on its dish's rim into two halves of shell (its own mesh, each cut at the middle), the
			// yolk and white dropping in
			bool                egg = false;
			bool                paste = false;  // crushed to a paste (garlic)
			bool                bulb = false;   // a head broken into its cloves at the first knocks (garlic)
			Scene::Id           cloves = -1;
			Scene::Id           contents = -1;  // a ready bowl's contents, drawn apart from its bowl (they go as it's poured)
			bool                ready = false;  // it comes in a bowl of its own (bone meal): set out as its dish, ready to pour
			double              crackT = -1.0;  // time since it was cracked (-1: not yet)
			Scene::Id           shellA = -1, shellB = -1, yolk = -1, white = -1;
			// chopped: its pieces (each its own mesh, cut between two of the knife's strokes) and where the strokes fell,
			// along it from its middle
			std::vector<Scene::Id> bits, cores;  // (each piece's solid inside, its cut faces drawn: Hearthcooking's)
			std::vector<double>    cuts;
			int                    chops = 0;
			// what's inside it, by the kind of egg: a bird's yolk and white; a spider's or a chaurus's goo (in its own
			// shell's texture, tinted)
			float               yolkCol[3]{ 1.0f, 0.62f, 0.08f };
			float               whiteCol[3]{ 0.97f, 0.95f, 0.86f };
			float               whiteAlpha = 0.6f;
			float               yolkSize = 0.62f;  // (0: none, all of it the one goo)
			bool                eggSkin = false;   // its insides wear its shell's own texture
			Potions::Prep       prep = Potions::Prep::Grind;
			float               colour[3]{ 0.8f, 0.6f, 0.25f };
			bool                powderKnown = false;
			float               dust[3]{ 0.86f, 0.82f, 0.72f };  // the colour it grinds to
			bool Grinds() const { return prep == Potions::Prep::Grind; }
			bool Chops() const { return prep == Potions::Prep::Chop; }
			bool Liquid() const { return prep == Potions::Prep::Liquid || prep == Potions::Prep::Juice; }  // (poured as a liquid)
			bool Juice() const { return prep == Potions::Prep::Juice; }
			double squeezed = 0.0;  // berries: how much of their juice is out (0..1)
			enum class At
			{
				Rack,
				Held,
				Mortar,
				Board,   // on the cutting board, being chopped
				Paster,  // in the paste mortar, being mashed
				Juicer,  // in the green mortar, being crushed
				Dish
			} at = At::Rack;
			int    dish = -1;
			double left = 0.0;  // doses still in its dish
		};

		void EggLook(Ing& a_in, const std::string& a_n);

		struct Props
		{
			Scene::Id juicer = -1, muddler = -1;
			Scene::Id board = -1, knife = -1;  // the cutting board and its knife (when anything's chopped)
			Scene::Id paster = -1, masher = -1;  // the paste mortar and its pestle
			// the game's distiller (its alchemy workbench's, without its table): the glass, burner, hose and stands; the
			// water in the flask (and the bulb); the distillate in the retort; the coals' glow in the burner. Our plinth
			// under it, the flask's stopper, the burner's air vent
			Scene::Id app = -1, appWater = -1, appDrip = -1, appGlow = -1, plinth = -1, stopper = -1, damper = -1;
			Scene::Id glassTeal = -1, glassGreen = -1, crate = -1, baseTop = -1, grate = -1, grateGlow = -1;  // (our fine glass in the game's coarse glass's place)
			Scene::Id table = -1, mortar = -1, pestle = -1, burner = -1, stand = -1, flask = -1, liquid = -1, alembic = -1,
					  slop = -1, vial = -1, vialCollar = -1, vialLiquid = -1, cork = -1, result = -1;
			// The vial as the very potion being brewed: its own mesh (whatever mod replaced it), twice - the empty
			// glass above the level, and the potion itself filled up to it
			Scene::Id potGlass = -1, potFill = -1;
			bool      vialPotion = false;
			bool      potRelaxed = false;  // (its bottle's parts came hidden: drawn with its hidden parts too)
			double    potWait = 0.0;
			bool      potCorked = false;  // its own cork was found (a part named for it): hidden; the finished potion has it
			int       potState = 0;       // 0 being measured, 1 its liquid drawn apart from its glass, 2 one piece (no liquid apart)
			std::string potModel;
			double    potLiqLo = 0.0, potLiqHi = 1.0;  // its liquid's bottom and top (its own space, z)
			float     potScale = 1.0f;    // as it was fitted (the finished potion stands at the same size)
			int vialLevel = 0;  // which of the vial's fill levels is showing (0: none)
			// the brazier: its pan and post, the coals in the pan (one per lump), the charcoal waiting in its dish and
			// the lump being carried; the bellows (three parts) and the taper. The candle is the "burner" (Kit's)
			Scene::Id pan = -1, post = -1, coalDish = -1, coalCarry = -1, taper = -1, bellowsBase = -1, bellowsTop = -1, bellowsLeather = -1;
			std::vector<Scene::Id> coals, coalHeap;
			bool coalsGame = false;  // the lumps are the game's own charcoal
			std::vector<Scene::Id> dishes;
			std::vector<bool>      readyDish;  // the dish is an ingredient that comes in its own bowl
			std::vector<std::pair<Scene::Id, int>> decor;
			std::array<bool, static_cast<int>(Kit::Role::Count)> game{};  // the game's own mesh (fitted), not ours
			bool pestleOurs = true;                                        // the pestle is ours (not split from the game's)
			bool splitting = false;                                        // the game's mortar being split into bowl and pestle
		};

		// Something of the game's, fitted into the space the lab gives it
		struct Fitting
		{
			Scene::Id id = -1;
			Kit::Role role = Kit::Role::Count;
			Vec3      at;
			Vec3      size;
			double    rotZ = 0;
			bool      stretch = false;
			double    scale = 0.0;  // uniform at this size (0: as big as fits)
		};

		struct Grain
		{
			Vec3   p, v;
			double life = 1.0, age = 0.0, floor = 0.05;
			float  col[4]{ 1, 1, 1, 1 };
			float  size = 0.12f;
			Render3D::Sprite::Kind kind = Render3D::Sprite::Kind::Grain;
			bool   gravity = true;
		};

		std::recursive_mutex g_mtx;
		Phase                g_phase = Phase::Idle;
		double               g_clock = 0.0;
		std::string          g_toast;
		double               g_toastAt = -10.0;
		bool                 g_help = false, g_confirm = false, g_soundBox = false;  // (g_soundBox: M's panel of sliders)

		Potions::Brew          g_brew;
		std::vector<Ing>       g_ings;
		std::unique_ptr<hb::Flask> g_flask;
		hb::Brazier            g_brazier;
		// the fire: the taper (lit at the candle; how long its end has been in the candle's flame), the bellows' last
		// pump, a fire spell cast at the coals (when; -1 none), the notch the pan was grabbed at
		bool        g_taperLit = false;
		double      g_taperHeld = 0.0;
		double      g_pumpT = -10.0;
		double      g_castT = -10.0;
		bool        g_castLit = false;
		int         g_grabNotch = 0;
		RE::SpellItem* g_fireSpell = nullptr;  // the player's cheapest fire spell to light the coals with (none: the taper)
		float       g_fireCost = 0.0f;
		Props                  P;
		std::vector<Fitting>   g_fits;
		std::vector<Grain>     g_grains;

		// hands
		Hold   g_hold = Hold::None;
		int    g_held = -1;     // the ingredient or dish held
		Vec3   g_carry;         // where the held thing is
		int    g_inMortar = -1;  // the ingredient in the mortar
		int    g_onBoard = -1;   // the ingredient on the cutting board
		int    g_inPaster = -1;  // in the paste mortar
		bool   g_overPaster = false;  // the board's held over it
		Vec3   g_mashTip;        // its pestle's end
		double g_knifeX = 0.0;   // the knife over the board (along it)
		double g_lastCut = 1e9;  // (unused)
		double g_chopAt = -10.0; // when it last came down
		// the knife (Hearthcooking's): over the board it follows the mouse; a click brings it down, the cut landing a
		// moment after
		bool   g_knifeOn = false, g_knifeCut = false;
		double g_knifeAnim = -1.0;
		double g_fallT = 10.0;   // since what was chopped was tipped into the paste mortar (falling in)
		constexpr double kBoardCarryZ = 9.0;  // the board's held this high: above the mortars, its right end over one
		constexpr double kChopLen = 4.4;  // what's chopped, laid along the board
		constexpr int    kMaxBits = 8;    // pieces drawn (more strokes mince them smaller)
		int    g_inJuicer = -1;  // the berries in the green mortar
		Vec3   g_muddleTip;      // the green mortar's pestle's end
		Vec3   g_pestleTip;
		double g_travel = 0.0;   // pestle travel since the last grinding sound
		double g_grabY = 0.0;
		double g_head = 0.0;     // the alembic's head: 0 lifted .. 1 seated (eased)
		bool   g_vialUnder = false;
		Vec3   g_vialAt{ L::kVialAsideX, L::kVialAsideY, kVialLift };
		double g_pourT = 0.0, g_tipT = 0.0;  // the held dish's tip (0..1, eased), the mortar's
		double g_pourSound = 0.0;
		double g_corkIn = -1.0;  // when the cork went into the vial (-1: not yet)
		int    g_overDish = -1;  // the dish the carried mortar is over
		bool   g_overFlask = false;

		// the result
		hb::Result       g_result;
		RE::AlchemyItem* g_given = nullptr;

		// The game's note for the potion it just brewed ("Potion of Restore Health") would come up before the lab is
		// even done: held back while the lab is open, and given when the potion really is (Quick Brew, stopped, served)
		void HoldCraftNote(const std::string& a_name)
		{
			auto* ui = RE::UI::GetSingleton();
			auto  hud = ui ? ui->GetMenu<RE::HUDMenu>() : RE::GPtr<RE::HUDMenu>();
			if (!hud || a_name.empty()) {
				return;
			}
			for (auto* obj : hud->GetRuntimeData().objects) {
				auto* notes = obj ? skyrim_cast<RE::HUDNotifications*>(obj) : nullptr;
				if (!notes) {
					continue;
				}
				for (auto it = notes->queue.begin(); it != notes->queue.end();) {
					const char* t = it->text.c_str();
					if (t && std::string_view(t).find(a_name) != std::string_view::npos) {
						it = notes->queue.erase(it);
					} else {
						++it;
					}
				}
			}
		}
		void GiveCraftNote(const std::string& a_name, int a_count)
		{
			if (!a_name.empty()) {
				RE::SendHUDMessage::ShowHUDMessage((a_count > 1 ? fmt::format("{} ({})", a_name, a_count) : a_name).c_str());
			}
		}
		int              g_batch = 1;     // how many brewed at once (the same recipe, the same rank)
		int              g_batchMax = 1;  // as many as the pack holds the ingredients for (up to Potions::kMaxBatch)
		std::string      g_givenName;
		double           g_servedAt = 0.0;
		bool             g_unranked = false;  // it couldn't be made into the ranked potion: the game's own was kept

		// UI -> lab
		enum class Act
		{
			ByHand,
			Quick,
			Abandon,
			AbandonYes,
			AbandonNo,
			Stopper,
			CastFire,
			Done,
			Help,
			Mute
		};
		std::vector<Act> g_acts;
		std::mutex       g_actMtx;
		void Post(Act a_act)
		{
			std::lock_guard lk(g_actMtx);
			g_acts.push_back(a_act);
		}

		void Toast(std::string a_text)
		{
			g_toast = std::move(a_text);
			g_toastAt = g_clock;
		}

		RE::GPtr<RE::CraftingMenu> Crafting()
		{
			auto* ui = RE::UI::GetSingleton();
			return ui ? ui->GetMenu<RE::CraftingMenu>() : RE::GPtr<RE::CraftingMenu>();
		}

		void ShowCrafting(bool a_show)
		{
			if (auto m = Crafting(); m && m->uiMovie) {
				m->uiMovie->SetVisible(a_show);
			}
		}

		// ---------------------------------------------------------------- where things are
		Vec3   MortarAt() { return { L::kMortarX, L::kMortarY, 0.0 }; }
		Vec3   JuicerAt() { return { L::kJuicerX, L::kJuicerY, 0.0 }; }
		double JuicerK() { return L::kJuicerR / L::kMortarR; }                // the juicing mortar: ours, this much the size
		double JuicerFloor() { return (L::kMortarFloor + 0.2) * JuicerK(); }  // its floor, inside
		Vec3   BoardAt() { return { L::kBoardX, L::kBoardY, 0.0 }; }
		Vec3   KnifeRestAt() { return { L::kKnifeX, L::kKnifeY, 0.0 }; }
		// the board's left end: where it's picked up (Hearthcooking's), the knife over the rest of it
		Vec3   BoardHandleAt() { return { L::kBoardX - L::kBoardW * 0.5 + 0.8, L::kBoardY, L::kBoardH }; }
		Vec3   PasterAt() { return { L::kPasteX, L::kPasteY, 0.0 }; }
		double PasteFloor() { return (L::kMortarFloor + 0.25) * L::kPasteK; }
		Vec3   DishAt(int a_k) { return { L::kDishX0 + a_k * L::kDishStep, L::kDishY, 0.0 }; }
		Vec3   RackAt(int a_k) { return { L::kRackX, L::kRackY0 + a_k * L::kRackStep, 0.0 }; }
		Vec3   MouthAt() { return { L::kFlaskX, L::kFlaskY, L::kNeckTop }; }
		Vec3   SpoutAt() { return { L::kSpoutX, L::kSpoutY, L::kSpoutZ - 0.4 }; }
		Vec3   VialUnderAt() { return { L::kSpoutX, L::kSpoutY, 0.0 }; }
		// the slop bowl: under the beak too, nudged out a little from the base (clear of it; the drips still land in it)
		Vec3   SlopAt()
		{
			const double dx = L::kSpoutX - L::kBaseX, dy = L::kSpoutY - L::kBaseY, d = std::hypot(dx, dy);
			return { L::kSpoutX + dx / d * 0.35, L::kSpoutY + dy / d * 0.35, 0.0 };
		}
		double PanZ() { return L::kPanLow + (L::kPanHigh - L::kPanLow) * g_brazier.Height(); }
		Vec3   PanAt() { return { L::kBurnerX, L::kBurnerY, PanZ() }; }
		Vec3   CoalTopAt() { return PanAt() + Vec3{ 0, 0, L::kCoalZ }; }
		// the burner's air vent: a brass slide on the front of its pot, moved along it (open: more heat)
		// (on the pot's front right, clear of the grate the bellows blow into: slid round it)
		constexpr double kGrateT = 0.08;     // the coals' grate: its thickness (the coals lie on its top, at PanAt)
		constexpr double kDamperA = 0.6435;  // its turn about the burner: facing (0.6, -0.8)
		Vec3   HandleAt()
		{
			const double sl = -0.9 + 1.8 * g_brazier.Height();
			return { L::kBurnerX + 0.6 * 3.05 + 0.8 * sl, L::kBurnerY - 0.8 * 3.05 + 0.6 * sl, L::kDamperZ };
		}
		Vec3   CoalsAt() { return { L::kCoalsX, L::kCoalsY, 0.0 }; }
		Vec3   CandleAt() { return { L::kCandleX, L::kCandleY, 0.0 }; }
		Vec3   CandleFlameAt();
		Vec3   CandleBox()
		{
			std::string m = Kit::Get(Kit::Role::Burner).path;
			std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return { 0.0, 0.0, m.find("silvercandlestick") != std::string::npos ? L::kCandleStickH : L::kCandleH };
		}
		std::vector<Vec3> CandleFlames();  // every wick's flame (ours has two candles)
		Vec3   BellowsAt() { return { L::kBellowsX, L::kBellowsY, L::kBellowsZ }; }
		double BellowsYaw() { return std::atan2(L::kBurnerY - L::kBellowsY, L::kBurnerX - L::kBellowsX); }
		Vec3   BellowsBodyAt() { return BellowsAt() + RotZ(BellowsYaw()).Rotate(Vec3{ -3.6, 0, 0.5 }); }
		Vec3   TaperRestTip() { return { L::kTaperX + 4.8, L::kTaperY + 1.4, 0.15 }; }
		constexpr double kTaperLen = 5.0;
		constexpr double kTaperGrip = 3.6;  // held this far back from its tip (the mouse at your fingers, the tip out ahead, in sight)
		Quat             TaperHeldQ() { return RotZ(1.25) * RotY(0.8); }  // held from the front, its end down toward what it's lighting
		double TaperZ();  // the carried taper's end: at the height of the candle's flame (where you'd light it)
		Vec3   ResultAt() { return { L::kVialAsideX, L::kVialAsideY, 0.0 }; }  // the finished potion: where the vial stands aside
		Vec3   CorkAt() { return { L::kVialAsideX + 3.2, L::kVialAsideY - 1.5, 0.45 }; }
		double FloorZ() { return L::kMortarFloor + 0.25; }
		double LiquidZ() { return L::kLiquidZ - (g_flask ? g_flask->Run() * 1.3 : 0.0); }

		// ---- the game's meshes: how one lies (longest side along x, shortest up) and fitting one into a space
		struct Lie
		{
			Quat   q;
			Vec3   c;
			double d[3]{ 1, 1, 1 };  // long, middle, short
		};

		bool LieOf(Scene::Id a_id, Lie& a_out)
		{
			Vec3 mn, mx;
			if (a_id < 0 || !Scene::Bounds(a_id, mn, mx)) {
				return false;
			}
			const double e[3] = { mx.x - mn.x, mx.y - mn.y, mx.z - mn.z };
			int          ord[3] = { 0, 1, 2 };
			std::sort(ord, ord + 3, [&](int a, int b) { return e[a] > e[b]; });
			double m[3][3]{};
			for (int r = 0; r < 3; ++r) {
				m[r][ord[r]] = 1.0;
			}
			const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
			                   m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
			if (det < 0) {
				for (auto& v : m[1]) {
					v = -v;
				}
			}
			a_out.q = FromRows(m);
			a_out.c = { (mn.x + mx.x) * 0.5, (mn.y + mx.y) * 0.5, (mn.z + mx.z) * 0.5 };
			for (int k = 0; k < 3; ++k) {
				a_out.d[k] = (std::max)(0.05, e[ord[k]]);
			}
			return true;
		}

		struct Pose
		{
			Vec3  pos;
			Quat  q;
			float s = 1.0f;
			float w[3]{ 1, 1, 1 };
		};

		// Fits a mesh's bounds into a box: its base's middle at a_at, a_size across (x, y) and high (z), turned a_rotZ
		// (and the INI's turn and tilt for it). Uniform: as big as fits. Stretched: exactly the box.
		bool FitBox(Scene::Id a_id, const Kit::Mesh& a_m, const Vec3& a_at, const Vec3& a_size, double a_rotZ, bool a_stretch, Pose& a_out, double a_scale = 0.0)
		{
			Vec3 mn, mx;
			if (a_id < 0 || !Scene::Bounds(a_id, mn, mx)) {
				return false;
			}
			const Quat q = RotZ(a_rotZ + a_m.turn * kPi / 180.0) * RotX(a_m.tilt * kPi / 180.0);
			Vec3       lo{ 1e9, 1e9, 1e9 }, hi{ -1e9, -1e9, -1e9 };
			for (int c = 0; c < 8; ++c) {
				const Vec3 v = q.Rotate({ (c & 1) ? mx.x : mn.x, (c & 2) ? mx.y : mn.y, (c & 4) ? mx.z : mn.z });
				lo = { (std::min)(lo.x, v.x), (std::min)(lo.y, v.y), (std::min)(lo.z, v.z) };
				hi = { (std::max)(hi.x, v.x), (std::max)(hi.y, v.y), (std::max)(hi.z, v.z) };
			}
			const double e[3] = { (std::max)(0.01, hi.x - lo.x), (std::max)(0.01, hi.y - lo.y), (std::max)(0.01, hi.z - lo.z) };
			const double want[3] = { a_size.x, a_size.y, a_size.z };
			double       r[3]{}, fit = 1e9, sum = 0;
			int          n = 0;
			for (int k = 0; k < 3; ++k) {
				if (want[k] > 0) {
					r[k] = want[k] / e[k];
					fit = (std::min)(fit, r[k]);
					sum += r[k];
					++n;
				}
			}
			if (n == 0) {
				fit = 1.0;
			}
			Pose p;
			p.q = q;
			if (a_stretch && n > 0) {
				p.s = 1.0f;
				for (int k = 0; k < 3; ++k) {
					p.w[k] = static_cast<float>(want[k] > 0 ? r[k] : sum / n);
				}
			} else {
				p.s = static_cast<float>(a_scale > 0.0 ? a_scale : fit);
			}
			const Vec3 bc{ (lo.x + hi.x) * 0.5 * p.s, (lo.y + hi.y) * 0.5 * p.s, lo.z * p.s };
			p.pos = a_at - Vec3{ bc.x * p.w[0], bc.y * p.w[1], bc.z * p.w[2] };
			a_out = p;
			return true;
		}

		void Apply(Scene::Id a_id, const Pose& a_p)
		{
			Scene::Place(a_id, a_p.pos, a_p.q, a_p.s);
			Scene::StretchWorld(a_id, a_p.w[0], a_p.w[1], a_p.w[2]);
			Scene::Hide(a_id, false);
		}

		bool Game(Kit::Role a_r) { return P.game[static_cast<int>(a_r)]; }

		Scene::Id Ours(const char* a_name)
		{
			const auto id = Scene::Add(std::string("Hearthbrew\\") + a_name + ".nif");
			if (id < 0) {
				spdlog::warn("Lab: {} didn't load", a_name);
			}
			return id;
		}

		// One of the lab's things: the game's mesh if there is one (and it loads), else ours
		Scene::Id KitAdd(Kit::Role a_r)
		{
			const auto& m = Kit::Get(a_r);
			P.game[static_cast<int>(a_r)] = false;
			if (m.vanilla && !m.path.empty()) {
				const auto id = Scene::Add(m.path);
				if (id >= 0) {
					P.game[static_cast<int>(a_r)] = true;
					Scene::Hide(id, true);  // until it's measured and fitted
					return id;
				}
				spdlog::warn("Lab: the game's {} ({}) didn't load; using ours", Kit::Name(a_r), m.path);
			}
			return Scene::Add(Kit::Ours(a_r));
		}

		// Places a fixed thing: ours exactly where it was made to go, the game's fitted into the same space
		void Settle(Scene::Id a_id, Kit::Role a_r, const Vec3& a_at, const Vec3& a_size, double a_rotZ, bool a_stretch, const Vec3& a_oursAt)
		{
			if (a_id < 0) {
				return;
			}
			if (Game(a_r)) {
				g_fits.push_back({ a_id, a_r, a_at, a_size, a_rotZ, a_stretch });
			} else {
				Scene::Place(a_id, a_oursAt, RotZ(a_rotZ), 1.0f);
			}
		}

		// A fitted thing taken away: its fitting goes too (its id is given to the next thing added)
		void DropFits(Scene::Id a_id)
		{
			std::erase_if(g_fits, [&](const Fitting& f) { return f.id == a_id; });
		}

		void Refit()
		{
			for (const auto& f : g_fits) {
				Pose p;
				if (FitBox(f.id, f.role == Kit::Role::Count ? Kit::Mesh{} : Kit::Get(f.role), f.at, f.size, f.rotZ, f.stretch, p, f.scale)) {
					Apply(f.id, p);
				}
			}
		}

		// A form's alternate textures, as the inventory shows it
		void Swaps(Scene::Id a_id, RE::TESForm* a_form)
		{
			auto* sw = a_id >= 0 && a_form ? a_form->As<RE::TESModelTextureSwap>() : nullptr;
			if (!sw || !sw->alternateTextures) {
				return;
			}
			for (std::uint32_t i = 0; i < sw->numAlternateTextures; ++i) {
				const auto& alt = sw->alternateTextures[i];
				if (!alt.textureSet) {
					continue;
				}
				const char* name = alt.name3D.c_str();
				Scene::SwapTextures(a_id, name ? name : "", static_cast<int>(alt.index3D), alt.textureSet->textures[0].textureName.c_str(),
					alt.textureSet->textures[1].textureName.c_str());
			}
		}

		// A long thing (the pestle, an ingredient) laid along a direction: its middle at a_mid, a_len long
		void LayAlong(Scene::Id a_id, const Vec3& a_mid, const Vec3& a_dir, double a_len, double a_spin = 0.0)
		{
			Lie lie;
			if (a_id < 0 || !LieOf(a_id, lie)) {
				if (a_id >= 0) {
					Scene::Hide(a_id, true);
				}
				return;
			}
			const double s = a_len / lie.d[0];
			const Quat   q = FromTo({ 1, 0, 0 }, a_dir) * RotX(a_spin) * lie.q;
			Scene::Place(a_id, a_mid - q.Rotate(lie.c) * s, q, static_cast<float>(s));
			Scene::StretchWorld(a_id, 1.0f, 1.0f, 1.0f);
			Scene::Hide(a_id, false);
		}

		// Its thickness laid flat (the shortest side), at a length
		double LieHeight(Scene::Id a_id, double a_len)
		{
			Lie lie;
			return a_id >= 0 && LieOf(a_id, lie) ? lie.d[2] * a_len / lie.d[0] : 1.0;
		}

		// ---- chopping: the board's top, the pieces of what's chopped
		double BoardTop()
		{
			Pose p;
			Vec3 mn, mx;
			if (Game(Kit::Role::Board) && Scene::Bounds(P.board, mn, mx) &&
				FitBox(P.board, Kit::Get(Kit::Role::Board), {}, { L::kBoardW, L::kBoardD, 0.0 }, 0.0, false, p)) {
				return (std::max)(0.2, (mx.z - mn.z) * p.s);
			}
			return L::kBoardH;
		}

		// What's inside it, where it's cut: a colour and a texture (a section across it, one along: Hearthcooking's way)
		ID3D11ShaderResourceView* FleshOf(const Ing& a_in, float (&a_rgb)[3])
		{
			std::string n = a_in.name;
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			auto has = [&](std::initializer_list<const char*> ws) {
				for (const char* w : ws) {
					if (n.find(w) != std::string::npos) {
						return true;
					}
				}
				return false;
			};
			const char* tex = "mushroom";
			float       c[3] = { 0.92f, 0.88f, 0.78f };
			if (has({ "longfin", "spadetail", "histcarp", "betty", "perch", "salmon", "trout", "carp", "fish" })) {
				tex = "ear", c[0] = 0.94f, c[1] = 0.8f, c[2] = 0.74f;  // (pale pink fish flesh)
			} else if (has({ "bee", "thorax", "antenna" })) {
				tex = "fungus", c[0] = 0.86f, c[1] = 0.74f, c[2] = 0.42f;  // (an insect's soft insides)
			} else if (has({ "heart" })) {
				tex = "heart", c[0] = 0.48f, c[1] = 0.08f, c[2] = 0.1f;
			} else if (has({ "eye" })) {
				tex = "eye", c[0] = 0.3f, c[1] = 0.26f, c[2] = 0.22f;
			} else if (has({ " ear", "ear " }) || n.rfind("ear") == n.size() - 3) {
				tex = "ear", c[0] = 0.86f, c[1] = 0.66f, c[2] = 0.62f;
			} else if (has({ "flesh", "meat", "tail", "toe", "hide", "liver", "tongue" })) {
				tex = "flesh", c[0] = 0.69f, c[1] = 0.26f, c[2] = 0.27f;
			} else if (has({ "glow" })) {
				tex = "glowcap", c[0] = 0.84f, c[1] = 0.92f, c[2] = 0.94f;
			} else if (has({ "lichen", "fungal", "fungus", "rot", "tapinella", "pholiota", "spawn" })) {
				tex = "fungus", c[0] = 0.88f, c[1] = 0.81f, c[2] = 0.67f;
			}
			std::memcpy(a_rgb, c, sizeof(c));
			return Scene::Texture(fmt::format("textures\\Hearthbrew\\flesh_{}.dds", tex).c_str());
		}

		// Its pieces: its own mesh, once for each piece (each drawn cut down to its piece), and each piece's solid
		void MakeBits(Ing& a_in)
		{
			if (!a_in.bits.empty() || a_in.whole < 0) {
				return;
			}
			const auto& m = a_in.tried < static_cast<int>(a_in.meshes.size()) ? a_in.meshes[a_in.tried] : a_in.model;
			for (int k = 0; k < kMaxBits; ++k) {
				const auto id = Scene::Add(m);
				if (id < 0) {
					break;
				}
				if (m == a_in.model) {
					Swaps(id, a_in.form);
				}
				if (a_in.relaxed) {
					Scene::Relax(id);
				}
				Scene::Hide(id, true);
				a_in.bits.push_back(id);
				const auto core = Ours("Hull");
				Scene::Hide(core, true);
				a_in.cores.push_back(core);
			}
			float rgb[3];
			FleshOf(a_in, rgb);
			std::memcpy(a_in.dust, rgb, sizeof(rgb));  // (its paste: the colour inside it)
		}

		// One piece: the whole's own mesh laid in the frame a_f (x along it) with the whole's middle at a_c and a_len
		// long, cut to [a_a, a_b] along it (+-1e9: not cut there); inside it its solid, whose cut faces are drawn
		// (Hearthcooking's PlacePiece)
		void PlaceBit(Ing& a_in, int a_k, const Vec3& a_c, const Quat& a_f, double a_len, double a_a, double a_b)
		{
			const auto id = a_in.bits[a_k], core = a_k < static_cast<int>(a_in.cores.size()) ? a_in.cores[a_k] : -1;
			Lie        lie;
			if (!LieOf(id, lie)) {
				Scene::Hide(id, true);
				Scene::Hide(core, true);
				return;
			}
			const double s = a_len / lie.d[0];
			const Quat   q = a_f * lie.q;
			Scene::Place(id, a_c - q.Rotate(lie.c) * s, q, static_cast<float>(s));
			Scene::StretchWorld(id, 1.0f, 1.0f, 1.0f);
			Scene::Hide(id, false);
			const bool cut = std::abs(a_a) < 1e6 || std::abs(a_b) < 1e6;
			const double box[6] = { a_a, a_b, -1e9, 1e9, -1e9, 1e9 };
			auto clipTo = [&](Scene::Look& lk, bool a_on) {
				for (int k = 0; k < 6; ++k) {
					const int    axis = k / 2;
					const bool   hi = (k & 1) != 0;
					const double v = box[k];
					const Vec3   n = a_f.Rotate({ axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0 }) * (hi ? 1.0 : -1.0);
					const bool   on = a_on && std::abs(v) < 1e6;
					lk.clips[k][0] = on ? static_cast<float>(n.x) : 0.0f;
					lk.clips[k][1] = on ? static_cast<float>(n.y) : 0.0f;
					lk.clips[k][2] = on ? static_cast<float>(n.z) : 0.0f;
					lk.clips[k][3] = static_cast<float>(n.Dot(a_c) + (hi ? v : -v));
				}
				std::memset(lk.shape, 0, sizeof(lk.shape));
			};
			float      fl[3];
			auto*      tex = FleshOf(a_in, fl);
			auto&      lk = Scene::LookOf(id);
			clipTo(lk, cut);
			std::copy(fl, fl + 3, lk.flesh);
			lk.flesh[3] = cut ? 3.0f : 0.0f;  // seen from inside, the skin shows its flesh
			lk.fleshTex = tex;
			if (core < 0) {
				return;
			}
			if (!cut) {
				Scene::Hide(core, true);
				return;
			}
			// the solid: a box round the piece, within the whole's size; its cut faces drawn where they're inside the mesh
			const double R[3] = { a_len * 0.5, (std::max)(0.05, lie.d[1] * s * 0.5), (std::max)(0.05, lie.d[2] * s * 0.5) };
			const double lo[3] = { (std::max)(a_a, -R[0]), -R[1], -R[2] }, hi[3] = { (std::min)(a_b, R[0]), R[1], R[2] };
			if (hi[0] <= lo[0]) {
				Scene::Hide(core, true);
				return;
			}
			const Vec3 mid{ (lo[0] + hi[0]) * 0.5, 0.0, 0.0 };
			Scene::Place(core, a_c + a_f.Rotate(mid), a_f, 1.0f);
			Scene::Stretch(core, static_cast<float>((hi[0] - lo[0]) * 1.04), static_cast<float>((hi[1] - lo[1]) * 1.04), static_cast<float>((hi[2] - lo[2]) * 1.04));
			Scene::Hide(core, false);
			auto& cl = Scene::LookOf(core);
			clipTo(cl, true);
			std::copy(fl, fl + 3, cl.flesh);
			cl.flesh[3] = 4.0f;
			cl.fleshTex = tex;
			cl.shadow = false;
			const Vec3 axv[3] = { a_f.Rotate({ 1, 0, 0 }) * (1.0 / (R[0] * 1.01)), a_f.Rotate({ 0, 1, 0 }) * (1.0 / (R[1] * 1.01)), a_f.Rotate({ 0, 0, 1 }) * (1.0 / (R[2] * 1.01)) };
			for (auto* look : { &cl, &lk }) {
				look->shape[0][0] = static_cast<float>(a_c.x);
				look->shape[0][1] = static_cast<float>(a_c.y);
				look->shape[0][2] = static_cast<float>(a_c.z);
				look->shape[0][3] = 2.0f;
				for (int j = 0; j < 3; ++j) {
					look->shape[j + 1][0] = static_cast<float>(axv[j].x);
					look->shape[j + 1][1] = static_cast<float>(axv[j].y);
					look->shape[j + 1][2] = static_cast<float>(axv[j].z);
				}
			}
		}

		// The pieces, each between two of the knife's strokes (a_len long in all): piece k's middle at a_at(k, n, a, b),
		// the piece lying along a_frameOf(k)'s x; only the first a_show drawn, each shrunk by a_shrink
		template <class At, class Frame>
		void DrawBits(Ing& a_in, double a_len, int a_show, At a_at, Frame a_frameOf, double a_shrink = 1.0)
		{
			std::vector<double> edges{ -a_len * 0.5 };
			std::vector<double> cuts = a_in.cuts;
			std::sort(cuts.begin(), cuts.end());
			for (double c : cuts) {
				edges.push_back(c * a_len / kChopLen);
			}
			edges.push_back(a_len * 0.5);
			const int n = static_cast<int>(edges.size()) - 1;
			for (int k = 0; k < static_cast<int>(a_in.bits.size()); ++k) {
				const auto core = k < static_cast<int>(a_in.cores.size()) ? a_in.cores[k] : -1;
				if (k >= n || k >= a_show || a_shrink < 0.05) {
					Scene::Hide(a_in.bits[k], true);
					Scene::Hide(core, true);
					continue;
				}
				const double a = edges[k] * a_shrink, b = edges[k + 1] * a_shrink, c = (a + b) * 0.5;
				const Quat   F = a_frameOf(k);
				const Vec3   P = a_at(k, n, a, b);
				const Vec3   M = P - F.Rotate(Vec3{ c, 0, 0 });  // (the whole's middle, so this piece's middle lands at P)
				PlaceBit(a_in, k, M, F, a_len * a_shrink, k > 0 ? a : -1e9, k < n - 1 ? b : 1e9);
			}
		}


		// ---------------------------------------------------------------- building the lab
		// The candle's flame: on its wick, at the top of the candle as it's fitted on the bench
		Vec3 CandleFlameAt()
		{
			Pose p;
			Vec3 mn, mx;
			if (Game(Kit::Role::Burner) && Scene::Bounds(P.burner, mn, mx) &&
				FitBox(P.burner, Kit::Get(Kit::Role::Burner), CandleAt(), CandleBox(), 0.0, false, p)) {
				Vec3 tp{ (mn.x + mx.x) * 0.5, (mn.y + mx.y) * 0.5, mx.z };
				// the wick: where the game hangs the candle's flame (its AddOnNode), else the very top of the tallest
				// candle (not the middle of the dish)
				if (Scene::NodeAt(P.burner, "AddOnNode49", tp)) {
					return p.q.Rotate(tp) * p.s + p.pos;
				}
				Scene::TopPoint(P.burner, tp);
				const Vec3 top = p.q.Rotate(tp) * p.s + p.pos;
				return top + Vec3{ 0, 0, 0.2 };
			}
			return CandleAt() + Vec3{ 0, 0, L::kCandleH + 0.12 };
		}

		// A lump of charcoal, lifted a little so it reads against a dark bowl, with a dull sheen
		void CoalLook(Scene::Id a_id)
		{
			if (a_id < 0) {
				return;
			}
			auto& lk = Scene::LookOf(a_id);
			lk.lift[0] = 0.5f, lk.lift[1] = 0.49f, lk.lift[2] = 0.47f;
			lk.lift[3] = 0.16f;
			lk.fx[3] = 0.35f;  // (glinting)
		}

		// ours: its two candles' wicks (tools/make_meshes.py L_TOPS)
		std::vector<Vec3> CandleFlames()
		{
			if (Game(Kit::Role::Burner)) {
				return { CandleFlameAt() };
			}
			return { CandleAt() + Vec3{ -0.42, 0.05, L::kCandleH + 0.12 }, CandleAt() + Vec3{ 0.48, -0.1, L::kCandleH - 0.55 + 0.12 } };
		}

		double TaperZ() { return CandleFlameAt().z; }

		// The game's charcoal (a misc item: a lump, 000BFB09; else the stick, 00033760; else one by its name): its mesh
		// for the lumps
		std::string CharcoalModel()
		{
			for (const RE::FormID id : { 0x000BFB09u, 0x00033760u }) {
				auto* f = RE::TESForm::LookupByID<RE::TESObjectMISC>(id);
				if (f && f->GetModel() && *f->GetModel()) {
					spdlog::info("Lab: the coals are the game's charcoal ({})", f->GetModel());
					return f->GetModel();
				}
			}
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return {};
			}
			for (auto* f : dh->GetFormArray<RE::TESObjectMISC>()) {
				const char* n = f ? f->GetName() : nullptr;
				if (n && _stricmp(n, "Charcoal") == 0 && f->GetModel() && *f->GetModel()) {
					return f->GetModel();
				}
			}
			return {};
		}


		// The vial is the potion the game brewed, by its own mesh: so it's the bottle you'll get, whatever replaced it.
		// Its cork (a part named for one) and what's modelled inside it (a part named for the liquid) are found by name.
		// The brew's colour from the potion's own liquid (its texture's colour, whatever mod made it): asked for once its
		// bottle's sorted, then in a frame or two; until then (and with no bottle of its own) the colour its effect suggests
		int g_liqAsk = 0;  // 0 not yet asked, 1 asked, 2 in

		void LiquidColour()
		{
			if (!P.vialPotion || P.potState == 0 || g_liqAsk == 2) {
				return;
			}
			if (g_liqAsk == 0) {
				if (auto* srv = Scene::Skin(P.potState == 1 ? P.potFill : P.potGlass)) {
					Render3D::RequestAverage(srv);
					g_liqAsk = 1;
				}
				return;
			}
			float c[4];
			if (!Render3D::AverageResult(c)) {
				return;
			}
			g_liqAsk = 2;
			const float mx = (std::max)({ c[0], c[1], c[2] });
			if (mx < 0.02f) {
				spdlog::info("Lab: the potion's liquid came out black; keeping the colour its effect suggests");
				return;
			}
			// as bright as the brews are drawn (its hue kept): a colourful one up to 0.85, a clear or grey one paler
			const float k = std::clamp((c[3] > 0.5f ? 0.85f : 0.8f) / mx, 0.5f, 5.0f);
			for (int i = 0; i < 3; ++i) {
				g_brew.colour[i] = std::clamp(c[i] * k, 0.0f, 1.0f);
			}
			spdlog::info("Lab: the brew's colour from the potion's own liquid: {:.2f} {:.2f} {:.2f}{}", g_brew.colour[0], g_brew.colour[1],
				g_brew.colour[2], c[3] > 0.5f ? "" : " (a clear one)");
		}

		void PotionVial()
		{
			g_liqAsk = 0;
			P.vialPotion = false;
			P.potRelaxed = false;
			P.potWait = 0.0;
			P.potCorked = false;
			P.potState = 0;
			P.potGlass = P.potFill = -1;
			P.potModel = Potions::BottleFor(g_brew.potion);  // (the bottle the finished potion will be in)
			if (P.potModel.empty() || !Config::Get().vialFromPotion) {
				return;
			}
			P.potGlass = Scene::Add(P.potModel);
			if (P.potGlass < 0) {
				spdlog::warn("Lab: the potion's own bottle ({}) didn't load; using ours", P.potModel);
				return;
			}
			Swaps(P.potGlass, g_brew.potion);
			Scene::Hide(P.potGlass, true);
			P.vialPotion = true;
		}

		// Once the potion's bottle is measured: its parts sorted into glass, cork and the liquid inside (by their names,
		// else by where they are: the cork a small part on top, the liquid a part inside the glass reaching its bottom).
		// With its liquid apart, the glass is drawn as it is and the liquid filled up inside it; else (one piece) the
		// bottle's drawn as empty glass above the level and as itself below.
		void SortPotionVial()
		{
			const auto boxes = Scene::ShapeBoxes(P.potGlass);
			if (boxes.empty()) {
				return;
			}
			Vec3 lo{ 1e9, 1e9, 1e9 }, hi{ -1e9, -1e9, -1e9 };
			for (const auto& b : boxes) {
				lo = { (std::min)(lo.x, b.lo.x), (std::min)(lo.y, b.lo.y), (std::min)(lo.z, b.lo.z) };
				hi = { (std::max)(hi.x, b.hi.x), (std::max)(hi.y, b.hi.y), (std::max)(hi.z, b.hi.z) };
			}
			const double H = (std::max)(0.01, hi.z - lo.z), W = (std::max)(0.01, (std::max)(hi.x - lo.x, hi.y - lo.y));
			static const char* kCork[] = { "cork", "stopper", "plug", "lid", "cap" };
			static const char* kLiquid[] = { "liquid", "fluid", "content", "inner", "water", "juice", "fill", "potion_l" };
			auto named = [](const std::string& n, const char* const* a_ws, int a_n) {
				for (int k = 0; k < a_n; ++k) {
					if (n.find(a_ws[k]) != std::string::npos) {
						return true;
					}
				}
				return false;
			};
			std::vector<std::string> cork, liquid;
			std::string              names;
			const Scene::ShapeBox*   liq = nullptr;
			for (const auto& b : boxes) {
				names += fmt::format("'{}' ({:.1f}..{:.1f}) ", b.name, b.lo.z, b.hi.z);
				const double w = (std::max)(b.hi.x - b.lo.x, b.hi.y - b.lo.y);
				if (named(b.name, kCork, 5) || (b.lo.z > lo.z + 0.82 * H && w < 0.6 * W)) {
					cork.push_back(b.name);
					continue;
				}
				bool inside = named(b.name, kLiquid, 8);
				if (!inside && b.lo.z < lo.z + 0.35 * H && w > 0.3 * W) {
					// held inside another part (the glass), a little in from it all round
					for (const auto& o : boxes) {
						const double e = 0.005 * W;
						if (&o != &b && o.lo.x <= b.lo.x + e && o.lo.y <= b.lo.y + e && o.lo.z <= b.lo.z + e && o.hi.x >= b.hi.x - e &&
							o.hi.y >= b.hi.y - e && o.hi.z >= b.hi.z - e && (o.hi.x - o.lo.x) > (b.hi.x - b.lo.x) * 1.01) {
							inside = true;
						}
					}
				}
				if (inside && !liq) {
					liq = &b;
					liquid.push_back(b.name);
				}
			}
			// names good to hide or keep by: not empty, and no other part's name holding them
			auto clean = [&](const std::vector<std::string>& a_ns) {
				for (const auto& n : a_ns) {
					if (n.empty()) {
						return false;
					}
					int holders = 0;
					for (const auto& b : boxes) {
						holders += b.name.find(n) != std::string::npos ? 1 : 0;
					}
					if (holders > 1) {
						return false;
					}
				}
				return true;
			};
			if (!clean(cork)) {
				cork.clear();
			}
			P.potCorked = !cork.empty();
			if (liq && clean(liquid)) {
				P.potState = 1;
				P.potLiqLo = liq->lo.z;
				P.potLiqHi = liq->hi.z;
				std::vector<std::string> hides = cork;
				hides.insert(hides.end(), liquid.begin(), liquid.end());
				Scene::HideShapes(P.potGlass, hides);
				P.potFill = Scene::Add(P.potModel);
				Swaps(P.potFill, g_brew.potion);
				Scene::KeepShapes(P.potFill, liquid);
			} else {
				P.potState = 2;
				P.potLiqLo = lo.z;
				P.potLiqHi = lo.z + H * 0.8;
				if (!cork.empty()) {
					Scene::HideShapes(P.potGlass, cork);
				}
				P.potFill = Scene::Add(P.potModel);
				Swaps(P.potFill, g_brew.potion);
				if (!cork.empty()) {
					Scene::HideShapes(P.potFill, cork);
				}
			}
			if (P.potRelaxed) {
				Scene::Relax(P.potFill);
			}
			Scene::Hide(P.potFill, true);
			spdlog::info("Lab: the vial is the potion's own bottle, {}: parts {}; cork {}, liquid {}", P.potModel, names,
				cork.empty() ? "none" : cork.front(), P.potState == 1 ? liquid.front() : "not apart (drawn as one piece)");
		}

		void BuildLab()
		{
			Scene::RemoveAll();
			P = Props{};
			g_fits.clear();
			// the table (the game's, stretched under the bench's space)
			P.table = KitAdd(Kit::Role::Table);
			Settle(P.table, Kit::Role::Table, { 0.0, 0.0, -14.0 }, { L::kTopW, L::kTopD, 14.0 }, 0.0, true, {});
			// the mortar, and its pestle (the game's mortar and pestle are one mesh: split by its parts' names)
			P.mortar = KitAdd(Kit::Role::Mortar);
			Settle(P.mortar, Kit::Role::Mortar, MortarAt(), { 2 * L::kMortarR, 2 * L::kMortarR, 0.0 }, 0.0, false, MortarAt());
			P.pestleOurs = true;
			if (Game(Kit::Role::Mortar)) {
				const auto& km = Kit::Get(Kit::Role::Mortar);
				const auto  names = Scene::ShapeNames(P.mortar);
				// (split only if some parts are the pestle and some aren't)
				bool anyPestle = false, anyMortar = false;
				for (const auto& n : names) {
					bool p = false;
					for (const auto& w : km.pestleShapes) {
						p |= n.find(w) != std::string::npos;
					}
					(p ? anyPestle : anyMortar) = true;
				}
				const bool split = anyPestle && anyMortar;
				const auto& kp = Kit::Get(Kit::Role::Pestle);
				const bool  samePestle = kp.vanilla && _stricmp(kp.path.c_str(), km.path.c_str()) == 0;
				if (split && samePestle) {
					Scene::HideShapes(P.mortar, km.pestleShapes);
					P.pestle = Scene::Add(km.path);
					if (P.pestle >= 0) {
						Scene::KeepShapes(P.pestle, km.pestleShapes);
						P.pestleOurs = false;
					}
				} else if (kp.vanilla && !samePestle) {
					P.pestle = Scene::Add(kp.path);  // a pestle of its own, named in the INI
					P.pestleOurs = P.pestle < 0;
				} else if (samePestle) {
					// one shape: split by its pieces (the bowl, the long thin pestle), checked for a hole where the
					// pestle was (Scene::SetPart; settled in SettleSplit)
					Scene::SetPart(P.mortar, 1);
					P.pestle = Scene::Add(km.path);
					if (P.pestle >= 0) {
						Scene::SetPart(P.pestle, 2);
						P.pestleOurs = false;
						P.splitting = true;
					}
				}
				std::string list;
				for (const auto& n : names) {
					list += (list.empty() ? "" : ", ") + n;
				}
				spdlog::info("Lab: the game's mortar's parts: {} ({})", list, split ? "its pestle taken out of it" : "no pestle part found: ours is used");
			}
			if (P.pestle < 0) {
				P.pestle = Ours("Pestle");
			}
			// the green mortar and its own pestle, when there are berries to crush
			bool juice = false;
			for (const auto& in : g_ings) {
				juice |= in.Juice();
			}
			if (juice) {
				// a mortar as the others, in a dark green stone
				P.juicer = Ours("Mortar");
				P.muddler = Ours("Pestle");
				Scene::Place(P.juicer, JuicerAt(), {}, static_cast<float>(JuicerK()));
				for (auto id : { P.juicer, P.muddler }) {
					auto& jl = Scene::LookOf(id);
					jl.tint[0] = 0.34f, jl.tint[1] = 0.46f, jl.tint[2] = 0.38f;
				}
			}
			// the cutting board and its knife, when anything's chopped
			bool chop = false;
			for (const auto& in : g_ings) {
				chop |= in.Chops();
			}
			if (chop) {
				P.board = KitAdd(Kit::Role::Board);
				Settle(P.board, Kit::Role::Board, BoardAt(), { L::kBoardW, L::kBoardD, 0.0 }, 0.0, false, BoardAt());
				P.knife = KitAdd(Kit::Role::Knife);
				Scene::Hide(P.knife, true);
				P.paster = Ours("Mortar");
				P.masher = Ours("Pestle");
				Scene::Place(P.paster, PasterAt(), RotZ(0.6), static_cast<float>(L::kPasteK));
				for (auto id : { P.paster, P.masher }) {
					auto& pl = Scene::LookOf(id);
					pl.tint[0] = 0.62f, pl.tint[1] = 0.5f, pl.tint[2] = 0.42f;  // (a darker, redder stone: the paste mortar)
				}
			}
			// the dishes along the front
			for (int k = 0; k < static_cast<int>(g_brew.ings.size()); ++k) {
				const auto id = KitAdd(Kit::Role::Dish);
				Settle(id, Kit::Role::Dish, DishAt(k), { 2 * L::kDishR, 2 * L::kDishR, 0.0 }, 0.0, false, DishAt(k));
				P.dishes.push_back(id);
			}
			P.readyDish.assign(P.dishes.size(), false);
			// the fire: the brazier's pan on its post, the charcoal in a dish, the bellows, a candle and its taper
			P.burner = KitAdd(Kit::Role::Burner);  // (the candle: the game's candle or oil lamp, else ours)
			Settle(P.burner, Kit::Role::Burner, CandleAt(), CandleBox(), 0.0, false, CandleAt());
			P.pan = Ours("Brazier");
			P.post = Ours("BrazierPost");
			Scene::Place(P.post, { L::kPostX, L::kPostY, 0.0 }, {}, 1.0f);
			P.coalDish = KitAdd(Kit::Role::Dish);
			Settle(P.coalDish, Kit::Role::Dish, CoalsAt(), { 2 * L::kDishR + 0.6, 2 * L::kDishR + 0.6, 1.4 }, 0.3, false, CoalsAt());
			{
				const std::string charcoal = CharcoalModel();
				auto lump = [&]() {
					Scene::Id id = charcoal.empty() ? -1 : Scene::Add(charcoal);
					if (id < 0) {
						id = Ours("Coal");
					}
					Scene::Hide(id, true);
					return id;
				};
				P.coalsGame = !charcoal.empty();
				P.coals.clear();
				P.coalHeap.clear();
				for (int k = 0; k < hb::Brazier::kMaxCoals; ++k) {
					P.coals.push_back(lump());
				}
				for (int k = 0; k < 6; ++k) {
					P.coalHeap.push_back(lump());
				}
				P.coalCarry = lump();
			}
			P.bellowsBase = Ours("BellowsBase");
			P.bellowsTop = Ours("BellowsTop");
			P.bellowsLeather = Ours("BellowsLeather");
			Scene::Place(P.bellowsBase, BellowsAt(), RotZ(BellowsYaw()), 1.0f);
			P.taper = Ours("Taper");
			g_fireSpell = nullptr;  // (the coals are lit with the taper alone: no fire spell)
			// the game's alchemy lab you're at: its mesh and its parts, for the log (to take its apparatus and candles from)
			if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
				if (auto furn = pc->GetOccupiedFurniture().get(); furn && furn->GetBaseObject()) {
					auto* m = furn->GetBaseObject()->As<RE::TESModel>();
					const std::string model = m && m->GetModel() ? m->GetModel() : "";
					if (!model.empty()) {
						const auto id = Scene::Add(model);
						std::string names;
						for (const auto& n : Scene::ShapeNames(id)) {
							names += "'" + n + "' ";
						}
						spdlog::info("Lab: at the game's alchemy lab {} ({:08X}): its parts {}", model, furn->GetBaseObject()->GetFormID(), names);
						Scene::Remove(id);
					}
				}
			}
			// the distiller: the game's own (its alchemy workbench's), on our plinth
			{
				static constexpr const char* kApp = "Furniture\\AlchemyWorkbench.nif";
				const Vec3  at{ L::kAppX, L::kAppY, L::kAppZ };
				const float sc = static_cast<float>(L::kAppScale);
				auto part = [&](std::vector<std::string> a_keep) {
					const auto id = Scene::Add(kApp);
					if (id >= 0) {
						Scene::KeepShapes(id, std::move(a_keep));
						Scene::Place(id, at, {}, sc);
					}
					return id;
				};
				P.app = part({ "hose01", "dish01", "frame01", "frame02", "burner01:10" });
				// its glass: ours, smooth and clear, made over the game's to stand where it stands
				for (auto* id : { &P.glassTeal, &P.glassGreen }) {
					*id = Ours(id == &P.glassTeal ? "GlassTeal" : "GlassGreen");
					Scene::Place(*id, at, {}, sc);
					auto& gl = Scene::LookOf(*id);
					// fine clear glass, faintly tinted (deeper at its edges, where the eye looks through more of it)
					const bool teal = id == &P.glassTeal;
					gl.glass[0] = teal ? 0.80f : 0.84f, gl.glass[1] = teal ? 0.95f : 0.94f, gl.glass[2] = teal ? 0.93f : 0.82f, gl.glass[3] = 1.0f;
					gl.shadow = false;
					gl.occludes = false;
					gl.unshadowed = true;
				}
				// the water: in the flask on the burner only (the game's own fills the bulb and the flask under it too,
				// before anything's distilled)
				P.appWater = Ours("FlaskWater");
				if (P.appWater >= 0) {
					Scene::Place(P.appWater, at, {}, sc);
				}
				P.appDrip = part({ "liquid01:15" });
				P.appGlow = part({ "burner01:23" });
				Scene::Relax(P.appGlow);  // (an effect shader: the coals' glow)
				if (P.app < 0) {
					spdlog::warn("Lab: the game's alchemy workbench ({}) didn't load: no distiller to draw", kApp);
				} else {
					std::string names;
					for (const auto& n : Scene::ShapeNames(P.app)) {
						names += "'" + n + "' ";
					}
					spdlog::info("Lab: the distiller is the game's {} (its parts {})", kApp, names);
				}
				P.plinth = -1;  // (no foot under it: the stone's own, down to the bench)
				// the base's top: the game's alchemy table's own round top (its legs and the carving behind cut away)
				P.baseTop = Scene::Add(kApp);
				if (P.baseTop >= 0) {
					Scene::KeepShapes(P.baseTop, { "table01:10", "table01:24" });
					const double bs = L::kBaseScale;
					// its slab (the mesh's z 54 to 66) stretched to stand on the bench, its top at kPlinthH
					const double sz = L::kPlinthH / 12.0;
					Scene::Place(P.baseTop, { L::kBaseX, L::kBaseY - 70.8 * bs, -54.0 * sz }, {}, static_cast<float>(bs));
					Scene::Stretch(P.baseTop, 1.0f, 1.0f, static_cast<float>(sz / bs));
					auto& bl = Scene::LookOf(P.baseTop);
					bl.clips[0][2] = 1.0f, bl.clips[0][3] = static_cast<float>(L::kPlinthH + 0.03);
					bl.clips[1][2] = -1.0f, bl.clips[1][3] = 0.03f;
				}
				// the bellows' stand: a wrought-iron cradle on splayed legs, on the base (their nozzle in the burner's grate)
				P.crate = Ours("BellowsStand");
				Scene::Place(P.crate, BellowsBodyAt() - Vec3{ 0, 0, BellowsBodyAt().z - L::kPlinthH }, RotZ(BellowsYaw()), 1.0f);
				// the coals' grate, on top of the burner: an iron grid, the air coming up through its holes; a glow under it
				P.grate = Ours("CoalGrate");
				P.grateGlow = Ours("GrateGlow");
				Scene::LookOf(P.grateGlow).unshadowed = true;
				Scene::LookOf(P.grateGlow).shadow = false;
				P.stopper = Ours("Stopper");
				P.damper = Ours("Damper");
			}
			// the slop dish under the spout, and the vial (the potion's own bottle)
			P.slop = KitAdd(Kit::Role::Slop);
			// (low, so the vial stands up out of it)
			Settle(P.slop, Kit::Role::Slop, SlopAt(), { 2 * L::kSlopR + 1.0, 2 * L::kSlopR + 1.0, 2.2 }, 0.0, false, SlopAt());
			// the vial: an empty one of the game's if there is one; and its cork, on the bench beside it
			P.vial = KitAdd(Kit::Role::Vial);
			Scene::Hide(P.vial, true);
			P.vialCollar = Ours("VialCollar");  // (its iron collar: drawn apart from the see-through glass)
			Scene::Hide(P.vialCollar, true);
			P.vialLiquid = -1;
			P.vialLevel = 0;
			PotionVial();
			P.cork = Ours("CorkLoose");
			// the clutter at the back
			static const Vec3 kSpots[] = { { -24.0, 13.0, 0.0 }, { -6.0, 14.0, 0.0 }, { 29.0, 12.0, 0.0 }, { 30.0, -11.0, 0.0 }, { -30.0, -13.0, 0.0 } };
			const auto&       decor = Kit::Decor();
			for (int k = 0; k < static_cast<int>(decor.size()) && k < static_cast<int>(std::size(kSpots)); ++k) {
				const auto id = Scene::Add(decor[k]);
				if (id >= 0) {
					Scene::Hide(id, true);
					g_fits.push_back({ id, Kit::Role::Count, kSpots[k], { 6.5, 6.5, 0.0 }, 0.6 * k, false });
					P.decor.emplace_back(id, k);
				}
			}
			// the ingredients, on the rack, and their powders
			int lastDish = static_cast<int>(P.dishes.size());
			for (auto& in : g_ings) {
				in.meshes = Kit::IngredientMeshes(in.name, in.model);
				in.tried = 0;
				in.whole = -1;
				while (in.whole < 0 && in.tried < static_cast<int>(in.meshes.size())) {
					in.whole = Scene::Add(in.meshes[in.tried]);
					if (in.whole < 0) {
						++in.tried;
					}
				}
				if (in.whole >= 0 && in.meshes[in.tried] == in.model) {
					Swaps(in.whole, in.form);  // (its own mesh only: another's would be wrongly dressed)
				}
				in.powder = Ours("Powder");
				Scene::Hide(in.powder, true);
				if (in.Liquid()) {
					in.pool = Ours("Liquid");
					Scene::Hide(in.pool, true);
				}
				// one that comes in a bowl of its own (bone meal): that bowl is its dish, set out at the front, ready to
				// pour (the dishes from the right)
				if (in.whole >= 0 && !in.Grinds() && !in.egg) {
					std::string m = in.tried < static_cast<int>(in.meshes.size()) ? in.meshes[in.tried] : in.model, nm = in.name;
					std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					std::transform(nm.begin(), nm.end(), nm.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					bool bowl = m.find("bowl") != std::string::npos || m.find("dish") != std::string::npos || nm.find("bone meal") != std::string::npos;
					for (const auto& sh : Scene::ShapeNames(in.whole)) {
						bowl |= sh.find("bowl") != std::string::npos || sh.find("dish") != std::string::npos;
					}
					if (bowl && lastDish > 0) {
						const int d = --lastDish;
						DropFits(P.dishes[d]);
						Scene::Remove(P.dishes[d]);
						P.dishes[d] = in.whole;
						P.readyDish[d] = true;
						in.ready = true;
						in.at = Ing::At::Dish;
						in.dish = d;
						in.left = kDishFull;
						in.kept = true;
						// its contents apart from its bowl (its flattest part), to go down as it's poured; with only one
						// part, the bowl's swapped for an empty dish once it's poured out
						if (Scene::ShapeNames(in.whole).size() >= 2) {
							Scene::LookOf(in.whole).hideFlat = true;
							in.contents = Scene::Add(in.tried < static_cast<int>(in.meshes.size()) ? in.meshes[in.tried] : in.model);
							if (in.contents >= 0) {
								Scene::LookOf(in.contents).onlyFlat = true;
								Scene::Hide(in.contents, true);
					if (in.Juice()) {
						Scene::Hide(in.pool, true);
					}
							}
						}
						spdlog::info("Lab: the {} comes in its own bowl ({}, parts {}): set out as dish {}", in.name,
							in.tried < static_cast<int>(in.meshes.size()) ? in.meshes[in.tried] : in.model, Scene::ShapeNames(in.whole).size(), d);
					}
				}
				if (in.bulb) {
					in.cloves = Ours("GarlicCloves");
					Scene::Hide(in.cloves, true);
					Scene::Hide(in.contents, true);
				}
				if (in.egg) {
					in.yolk = Ours("Yolk");
					in.white = Ours("White");
					Scene::Hide(in.yolk, true);
					Scene::Hide(in.white, true);
					Scene::Hide(in.cloves, true);
				}
			}
		}

		// The game's mortar, split: once it's done, keep it; if it couldn't be split, our pestle; if its bowl has a hole
		// where the pestle was, our bowl dressed in its textures
		void SettleSplit()
		{
			if (!P.splitting) {
				return;
			}
			const int bowl = Scene::PartState(P.mortar), pestle = Scene::PartState(P.pestle);
			if (bowl == 0 || pestle == 0) {
				return;
			}
			P.splitting = false;
			if (bowl == 2 || pestle == 2) {
				// it couldn't be split: the game's whole mortar as it is (its own pestle standing in it, its own look),
				// and no pestle of ours beside it (grinding still works, in the bowl)
				Scene::SetPart(P.mortar, 0);
				Scene::Remove(P.pestle);
				P.pestle = -1;
				P.pestleOurs = false;
				spdlog::info("Lab: the game's mortar couldn't be split: it's used whole");
				return;
			}
			if (bowl == 3) {
				spdlog::info("Lab: the game's mortar's bowl may have a gap where its pestle lay; it's kept (it looked whole in game)");
			}
		}

		void ResetHands()
		{
			g_hold = Hold::None;
			g_held = -1;
			g_inMortar = -1;
			g_inJuicer = -1;
			g_muddleTip = JuicerAt() + Vec3{ 0.6, 0.5, JuicerFloor() };
			g_pestleTip = MortarAt() + Vec3{ 0.8, 0.4, FloorZ() };
			g_travel = 0.0;
			g_head = 0.0;
			g_vialUnder = false;
			g_vialAt = { L::kVialAsideX, L::kVialAsideY, kVialLift };
			g_pourT = g_tipT = 0.0;
			g_overDish = -1;
			g_overFlask = false;
			g_corkIn = -1.0;
			g_grains.clear();
		}

		void CloseLab()
		{
			if (g_soundBox) {
				g_soundBox = false;
				Config::Save();  // (the sliders kept)
			}
			Audio::StopAll();
			Scene::Close();
			g_phase = Phase::Idle;
			g_ings.clear();
			g_flask.reset();
			g_brew = Potions::Brew{};
			g_help = g_confirm = false;
			ShowCrafting(true);
		}

		void OpenLab()
		{
			std::lock_guard lk(g_mtx);
			if (Scene::IsOpen() || !Config::Get().enabled) {
				return;
			}
			Potions::Brew b;
			if (!Potions::TakeWaiting(b)) {
				return;
			}
			if (b.ings.size() < 2) {
				spdlog::warn("Brewed {}, but its ingredients weren't seen: the game's own is kept", b.name);
				return;
			}
			if (!Overlay::InstallInputSink()) {  // (normally in since the game data loaded: this is the last chance)
				spdlog::error("No input for the lab: the game's own {} is kept", b.name);
				return;
			}
			g_brew = std::move(b);
			g_ings.clear();
			std::vector<double> hard;
			for (const auto& in : g_brew.ings) {
				Ing i;
				i.name = in.name;
				i.model = in.model;
				i.form = in.form;
				i.prep = in.prep;
				i.paste = in.paste;
				i.bulb = in.bulb;
				{
					std::string n = in.name;
					std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					i.egg = in.prep == Potions::Prep::Liquid && (n.find("egg") != std::string::npos || n.find("roe") != std::string::npos);
					if (i.egg) {
						EggLook(i, n);
					}
				}
				std::memcpy(i.colour, in.colour, sizeof(i.colour));
				i.powderKnown = in.powderKnown;
				std::memcpy(i.dust, in.powder, sizeof(i.dust));
				i.hardness = in.hardness;
				g_ings.push_back(std::move(i));
				hard.push_back(in.hardness);
			}
			bool grind[hb::Flask::kMax]{};
			for (int k = 0; k < static_cast<int>(g_ings.size()) && k < hb::Flask::kMax; ++k) {
				grind[k] = g_ings[k].Grinds() || g_ings[k].Chops();
			}
			g_flask = std::make_unique<hb::Flask>(hard.data(), static_cast<int>(hard.size()), grind);
			for (int k = 0; k < g_flask->Count(); ++k) {
				g_flask->At(k).paste = g_ings[k].paste;
				g_flask->At(k).chop = g_ings[k].Chops();
				if (g_ings[k].Chops()) {
					g_flask->At(k).paste = true;
					g_ings[k].paste = false;  // (its look: chopped pieces, then a paste in the second mortar)
				}
			}
			g_onBoard = -1;
			g_inPaster = -1;
			g_mashTip = PasterAt() + Vec3{ 0.5, 0.3, PasteFloor() };
			g_lastCut = 1e9;
			g_brazier = hb::Brazier{};
			g_taperLit = false;
			g_taperHeld = 0.0;
			g_pumpT = -10.0;
			g_castT = -10.0;
			g_castLit = false;
			ShowCrafting(false);
			Scene::Open();
			BuildLab();
			ResetHands();
			g_clock = 0.0;
			g_toast.clear();
			g_toastAt = -10.0;
			g_help = g_confirm = false;
			Scene::SetCamera({ -1.0, 0.0, 4.0 }, 84.0f, true);
			Audio::Ready();
			g_phase = Config::Get().ask ? Phase::Ask : Phase::Brewing;
			g_batch = 1;
			g_batchMax = Potions::MaxBatch(g_brew);
			if (!Potions::EspLoaded()) {
				Toast(Tr("Hearthbrew.esp isn't enabled: this potion can't be ranked"));
			}
			if (g_phase == Phase::Brewing) {
				Audio::Play({ "ui_equip", 0.8f });
			}
			spdlog::info("At the lab: {} ({})", g_brew.name, g_phase == Phase::Ask ? "asking" : "by hand");
			if (Kit::OursMissing()) {
				Toast(Tr("Hearthbrew's meshes aren't installed: reinstall it with its whole Data folder (meshes, textures, SKSE)"));
			}
		}

		// ---------------------------------------------------------------- particles
		void Spray(const Vec3& a_at, int a_n, const float (&a_col)[4], double a_speed, double a_up, float a_size, double a_floor, bool a_gravity = true,
			Render3D::Sprite::Kind a_kind = Render3D::Sprite::Kind::Grain, double a_life = 0.9)
		{
			for (int k = 0; k < a_n && g_grains.size() < 600; ++k) {
				Grain g;
				g.p = a_at + Vec3{ (Rand01() - 0.5) * 0.4, (Rand01() - 0.5) * 0.4, 0.0 };
				const double a = Rand01() * 2 * kPi;
				g.v = { std::cos(a) * a_speed * Rand01(), std::sin(a) * a_speed * Rand01(), a_up * (0.5 + Rand01()) };
				g.life = a_life * (0.6 + 0.8 * Rand01());
				std::memcpy(g.col, a_col, sizeof(g.col));
				g.size = a_size * (0.7f + 0.6f * Rand01());
				g.kind = a_kind;
				g.gravity = a_gravity;
				g.floor = a_floor;
				g_grains.push_back(g);
			}
		}

		// A fire spell at the coals: its magicka spent, the jet of flame drawn, and the coals catch as it reaches them
		void CastFire()
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			if (!g_fireSpell || !pc || g_brazier.Lit() || g_brazier.Coals() == 0) {
				return;
			}
			auto* av = pc->AsActorValueOwner();
			if (av->GetActorValue(RE::ActorValue::kMagicka) < g_fireCost) {
				Toast(Tr("Not enough magicka: use the taper and the candle"));
				Audio::Play({ "ui_deny", 0.6f });
				return;
			}
			av->DamageActorValue(RE::ActorValue::kMagicka, g_fireCost);
			g_castT = g_clock;
			g_castLit = false;
			Audio::Take("bellows_", 0.7f, 0.15f);
			spdlog::info("Lab: cast {} at the coals ({:.0f} magicka)", g_fireSpell->GetName(), g_fireCost);
		}

		// ---------------------------------------------------------------- serving
		void Serve()
		{
			if (g_phase != Phase::Brewing || !g_flask) {
				return;
			}
			const auto& cfg = Config::Get();
			g_result = g_flask->Score(cfg.maxBonus / 100.0, cfg.failedPenalty / 100.0);
			// several at once: their ingredients taken now (as many as the pack still holds), each made the same
			g_batch = std::clamp(g_batch, 1, Potions::MaxBatch(g_brew));
			Potions::TakeBatch(g_brew, g_batch - 1);
			g_given = Potions::Give(g_brew, g_result.rank, g_givenName, g_batch);
			GiveCraftNote(g_givenName, g_batch);
			// the experience: the extra share for brewing by hand, and the extra potions' own (with their share)
			{
				const double share = cfg.xpBonus / 100.0;
				Potions::AwardXp(g_brew, share + (g_batch - 1) * (1.0 + share));
				// and the character's level: by how well it went, for each potion
				Potions::AwardLevelXp(cfg.levelXp * static_cast<float>(static_cast<int>(g_result.rank)) / 4.0f * static_cast<float>(g_batch));
			}
			g_unranked = g_given == g_brew.potion;
			g_phase = Phase::Result;
			g_servedAt = g_clock;
			g_hold = Hold::None;
			Audio::SetLoop("loop_flame", 0.0f);
			Audio::SetLoop("loop_simmer", 0.0f);
			Audio::SetLoop("loop_boil", 0.0f);
			Audio::Play({ "cork", 0.9f });
			Audio::Play({ g_result.rank == hb::Rank::Failed ? "fizzle" : "done", 0.9f });
			spdlog::info("Stoppered {}: {} (quality {:.2f})", g_givenName, hb::RankName(g_result.rank), g_result.quality);
			// the potion, stood on the bench in front of you
			if (P.result >= 0) {
				DropFits(P.result);
				Scene::Remove(P.result);
			}
			auto* m = g_given ? g_given->As<RE::TESModel>() : nullptr;
			if (m && m->GetModel() && *m->GetModel()) {
				P.result = Scene::Add(m->GetModel());
				Swaps(P.result, g_given);
				if (P.result >= 0 && P.potRelaxed) {
					Scene::Relax(P.result);  // (the same setup's bottles come with their parts hidden)
				}
				if (P.result >= 0) {
					Scene::Hide(P.result, true);
					if (P.vialPotion) {
						// the very bottle that was filled, at the size it stood at, now whole (corked, full)
						g_fits.push_back({ P.result, Kit::Role::Count, ResultAt() + Vec3{ 0, 0, kVialLift }, { 0.0, 0.0, L::kVialH }, 0.4, false, P.potScale });
					} else {
						g_fits.push_back({ P.result, Kit::Role::Count, ResultAt(), { 0.0, 0.0, 6.5 }, 0.3, false });
					}
				}
			}
			Scene::Hide(P.vial, true);
			Scene::Hide(P.vialLiquid, true);
			Scene::Hide(P.vialCollar, true);
			Scene::Hide(P.potGlass, true);
			Scene::Hide(P.potFill, true);
			Scene::SetCamera(ResultAt() + Vec3{ -2.0, 0.0, 3.5 }, 40.0f);
		}

		// ---------------------------------------------------------------- picking
		bool NearScreen(const Vec3& a_p, float a_mx, float a_my, double a_r, float a_minPx = 16.0f)
		{
			float sx = 0, sy = 0;
			if (!Scene::Project(a_p, sx, sy)) {
				return false;
			}
			const float r = (std::max)(S(a_minPx), static_cast<float>(a_r) * Scene::PixelsPerUnit(a_p));
			return std::hypot(sx - a_mx, sy - a_my) <= r;
		}

		bool OnPlane(float a_mx, float a_my, double a_z, double& a_x, double& a_y) { return Scene::Unproject(a_mx, a_my, a_z, a_x, a_y); }

		bool CanStopperNow() { return g_flask && (g_flask->Run() > 0.0 || g_flask->Done()); }

		Vec3 PestleTop() { return g_pestleTip + Vec3{ 0.25, 0.15, 1.0 }.Normalized() * L::kPestleLen; }

		// the flask's stopper, out: lying on the plinth by the burner
		Vec3 StopperRest() { return { L::kBaseX - 5.0, L::kBaseY - 1.4, L::kPlinthH + 0.35 }; }  // (on the base's front left, clear of the glass)

		Vec3 HeadAt()
		{
			const double k = Smooth(g_head);
			return StopperRest() * (1.0 - k) + (MouthAt() + Vec3{ 0, 0, 0.3 }) * k;
		}

		bool OverMortar(float mx, float my) { return NearScreen(MortarAt() + Vec3{ 0, 0, L::kMortarRim * 0.6 }, mx, my, L::kMortarR + 0.5, 40.0f); }
		int  DishUnder(float mx, float my)
		{
			for (int k = 0; k < static_cast<int>(P.dishes.size()); ++k) {
				if (NearScreen(DishAt(k) + Vec3{ 0, 0, 0.8 }, mx, my, L::kDishR + 0.8, 32.0f)) {
					return k;
				}
			}
			return -1;
		}
		int IngInDish(int a_dish)
		{
			for (int i = 0; i < static_cast<int>(g_ings.size()); ++i) {
				if (g_ings[i].at == Ing::At::Dish && g_ings[i].dish == a_dish) {
					return i;
				}
			}
			return -1;
		}
		bool OverMouth(float mx, float my) { return NearScreen(MouthAt() + Vec3{ 0, 0, 1.0 }, mx, my, 3.2, 44.0f); }

		// A pump of the bellows: the coals flare (from a grab of their handle, or the controller's shoulder button)
		void PumpBellows()
		{
			g_brazier.Pump();
			g_pumpT = g_clock;
			Audio::Take("bellows_", 0.6f);
			if (g_brazier.Lit()) {
				const float col[4] = { 1.0f, 0.6f, 0.2f, 1.0f };
				Spray(CoalTopAt() + Vec3{ 0, 0, 0.3 }, 8, col, 0.6, 2.5, 0.05f, -5.0, false, Render3D::Sprite::Kind::Ember, 1.0);
			}
		}

		void Grab(float mx, float my)
		{
			if (g_phase != Phase::Brewing || !g_flask) {
				return;
			}
			// the fire: the pan's handle (wound up and down), the bellows, the taper, the charcoal
			if (NearScreen(HandleAt(), mx, my, 1.1, 24.0f)) {
				g_hold = Hold::Pan;
				g_grabY = mx;  // (slid side to side)
				g_grabNotch = g_brazier.Notch();
				return;
			}
			if (NearScreen(BellowsBodyAt(), mx, my, 2.0, 30.0f)) {
				g_hold = Hold::Bellows;
				PumpBellows();
				return;
			}
			if (NearScreen(TaperRestTip() - Vec3{ 2.4, 0.7, 0 }, mx, my, 2.6, 22.0f)) {
				g_hold = Hold::Taper;
				g_taperHeld = 0.0;
				g_carry = TaperRestTip() + Vec3{ 0, 0, TaperZ() };
				return;
			}
			if (NearScreen(CoalsAt() + Vec3{ 0, 0, 1.0 }, mx, my, L::kDishR + 0.6, 30.0f)) {
				g_hold = Hold::Coal;
				g_carry = CoalsAt() + Vec3{ 0, 0, 3.0 };
				Audio::Take("coal_", 0.35f);
				return;
			}
			// the knife comes down where it is (over the board, something on it)
			if (g_knifeOn && g_knifeAnim < 0.0) {
				g_knifeAnim = 0.0;
				g_knifeCut = false;
				return;
			}
			// the board, by its handle (the end away from the knife), with what's chopped on it: to the paste mortar
			if (P.board >= 0 && g_onBoard >= 0 && NearScreen(BoardHandleAt(), mx, my, 1.8, 30.0f)) {
				if (g_ings[g_onBoard].chops == 0) {
					Toast(TrF("Chop the {} first: click over it with the knife", g_ings[g_onBoard].name));
					return;
				}
				g_hold = Hold::Board;
				g_carry = BoardHandleAt() + Vec3{ 0, 0, kBoardCarryZ - L::kBoardH };
				return;
			}
			// the paste mortar: its pestle (mashing), or the mortar with a paste in it (to a dish)
			if (P.paster >= 0) {
				const Vec3 top = g_mashTip + Vec3{ 0.2, 0.3, 1.0 }.Normalized() * L::kPestleLen;
				if (NearScreen(top, mx, my, 1.3, 24.0f) || (g_inPaster >= 0 && NearScreen(PasterAt() + Vec3{ 0, 0, PasteFloor() }, mx, my, L::kMortarIn * L::kPasteK * 0.6, 26.0f))) {
					g_hold = Hold::Mash;
					return;
				}
				if (g_inPaster >= 0 && NearScreen(PasterAt() + Vec3{ 0, 0, 2.0 }, mx, my, L::kMortarR * L::kPasteK + 0.5, 36.0f)) {
					const auto& r = g_flask->At(g_inPaster);
					if (r.ground < r.ChopLimit() + 0.03) {
						Toast(Tr("Mash it first: take the pestle and work it round the bowl"));
						return;
					}
					g_hold = Hold::Paster;
					g_carry = PasterAt();
					return;
				}
			}
			// the cork: picked up, carried to the vial's mouth to stopper it
			if (NearScreen(CorkAt(), mx, my, 1.0, 22.0f)) {
				if (!CanStopperNow()) {
					Toast(Tr("The vial is still empty: collect the clear run first"));
					return;
				}
				g_hold = Hold::Cork;
				g_carry = CorkAt() + Vec3{ 0, 0, 3.0 };
				return;
			}
			// the vial
			if (NearScreen(g_vialAt + Vec3{ 0, 0, L::kVialH * 0.5 }, mx, my, 1.8, 26.0f)) {
				g_hold = Hold::Vial;
				g_flask->SetVial(false);
				g_vialUnder = false;
				Audio::Take("clink_", 0.5f);
				return;
			}
			// the flask's stopper: picked up (out of the flask's mouth, if it's in) and carried
			if (NearScreen(HeadAt(), mx, my, 1.4, 26.0f)) {
				if (g_flask->HeadOn()) {
					g_flask->SetHead(false);
					Audio::Take("stopper_", 0.45f, 0.1f);
				}
				g_hold = Hold::Stopper;
				g_carry = HeadAt() + Vec3{ 0, 0, 1.0 };
				return;
			}
			// the pestle (by its handle, or anywhere in the mortar with something in it)
			if (NearScreen(PestleTop(), mx, my, 1.4, 26.0f) || (g_inMortar >= 0 && NearScreen(MortarAt() + Vec3{ 0, 0, FloorZ() }, mx, my, L::kMortarIn, 30.0f))) {
				g_hold = Hold::Pestle;
				return;
			}
			// the green mortar: its pestle (by its handle, or anywhere in it with berries in), or the bowl by its rim
			if (P.juicer >= 0) {
				const Vec3 top = g_muddleTip + Vec3{ 0.2, 0.3, 1.0 }.Normalized() * (L::kPestleLen * 0.85);
				if (NearScreen(top, mx, my, 1.3, 24.0f) || (g_inJuicer >= 0 && NearScreen(JuicerAt() + Vec3{ 0, 0, 0.6 }, mx, my, L::kJuicerR * 0.6, 26.0f))) {
					g_hold = Hold::Muddle;
					return;
				}
				if (g_inJuicer >= 0 && NearScreen(JuicerAt() + Vec3{ 0, 0, 0.8 }, mx, my, L::kJuicerR + 0.6, 34.0f)) {
					if (g_ings[g_inJuicer].squeezed < 0.05) {
						Toast(Tr("Crush them with the pestle first"));
						return;
					}
					g_hold = Hold::Juicer;
					g_carry = JuicerAt();
					return;
				}
			}
			// a dish with powder in it
			if (const int d = DishUnder(mx, my); d >= 0) {
				const int i = IngInDish(d);
				if (i >= 0 && g_ings[i].left > 0.02) {
					if (g_flask->HeadOn()) {
						Toast(Tr("Take the stopper out of the flask to pour"));
						return;
					}
					g_hold = Hold::Dish;
					g_held = d;
					g_carry = DishAt(d) + Vec3{ 0, 0, kPourZ };
					Audio::Take("clink_", 0.4f);
					return;
				}
			}
			// an ingredient on the rack
			for (int i = 0; i < static_cast<int>(g_ings.size()); ++i) {
				if (g_ings[i].at == Ing::At::Rack && NearScreen(RackAt(i) + Vec3{ 0, 0, 1.0 }, mx, my, 2.6, 30.0f)) {
					if (g_inMortar >= 0 && g_ings[i].Grinds()) {
						Toast(Tr("Tip the mortar out into a dish first"));
						return;
					}
					if (g_onBoard >= 0 && g_ings[i].Chops()) {
						Toast(Tr("Tip the board out into the stone mortar first"));
						return;
					}
					g_hold = Hold::Ingredient;
					g_held = i;
					g_ings[i].at = Ing::At::Held;
					g_carry = RackAt(i) + Vec3{ 0, 0, kCarryZ };
					return;
				}
			}
			// the mortar, with a powder in it: carried to a dish
			if (g_inMortar >= 0 && OverMortar(mx, my)) {
				g_hold = Hold::Mortar;
				g_carry = MortarAt();
				return;
			}
		}

		// what's chopped, slid off the board's right end into the paste mortar
		void SpillBoard()
		{
			if (g_onBoard < 0 || g_inPaster >= 0) {
				return;
			}
			auto& in = g_ings[g_onBoard];
			in.at = Ing::At::Paster;
			g_inPaster = g_onBoard;
			g_fallT = 0.0;
			Audio::Take("squish_", 0.4f);
			Audio::Take("clink_", 0.3f);
			g_onBoard = -1;
		}

		// the held board: its middle and its tilt (held by its left end, tipped down to the right over the mortar)
		void BoardHeld(Vec3& a_mid, Quat& a_tilt)
		{
			a_tilt = RotY(Smooth(g_tipT) * 0.5);
			a_mid = g_carry + a_tilt.Rotate(Vec3{ L::kBoardW * 0.5 - 0.8, 0, 0 });
		}
		// (its right end, tipped: over the mortar)
		Vec3 BoardSpillEnd() { return g_carry + Vec3{ (L::kBoardW - 0.8) * 0.92, 0, 0 }; }

		void Drop(float mx, float my)
		{
			switch (g_hold) {
			case Hold::Ingredient:
				if (g_held >= 0 && g_ings[g_held].Juice()) {
					// berries: into the green mortar, to be crushed
					auto& in = g_ings[g_held];
					in.at = Ing::At::Rack;
					if (P.juicer >= 0 && g_inJuicer < 0 && NearScreen(JuicerAt() + Vec3{ 0, 0, 0.8 }, mx, my, L::kJuicerR + 0.6, 34.0f)) {
						in.at = Ing::At::Juicer;
						in.squeezed = 0.0;
						g_inJuicer = g_held;
						Audio::Take("squish_", 0.35f);
					} else if (g_inJuicer >= 0) {
						Toast(Tr("Tip the green mortar out into a dish first"));
					} else if (DishUnder(mx, my) >= 0 || OverMortar(mx, my)) {
						Toast(TrF("Crush the {} in the green mortar, with its own pestle", in.name));
					}
				} else if (g_held >= 0 && g_ings[g_held].Chops()) {
					// onto the cutting board, to be chopped
					auto& in = g_ings[g_held];
					in.at = Ing::At::Rack;
					if (P.board >= 0 && g_onBoard < 0 && NearScreen(BoardAt() + Vec3{ 0, 0, 0.5 }, mx, my, L::kBoardW * 0.5 + 0.6, 40.0f)) {
						in.at = Ing::At::Board;
						g_onBoard = g_held;
						in.cuts.clear();
						in.chops = 0;
						MakeBits(in);
						Audio::Take("clink_", 0.4f);
					} else if (g_onBoard >= 0) {
						Toast(Tr("Tip the board out into the stone mortar first"));
					} else if (DishUnder(mx, my) >= 0 || OverMortar(mx, my)) {
						Toast(TrF("Chop the {} on the board, with the knife", in.name));
					}
				} else if (g_held >= 0 && !g_ings[g_held].Grinds()) {
					// a liquid or a powder: straight into a dish
					auto&     in = g_ings[g_held];
					const int d = DishUnder(mx, my);
					in.at = Ing::At::Rack;
					if (d >= 0 && IngInDish(d) < 0) {
						in.at = Ing::At::Dish;
						in.dish = d;
						in.left = kDishFull;
						const float col[4] = { in.colour[0], in.colour[1], in.colour[2], 1.0f };
						const float dust[4] = { in.dust[0], in.dust[1], in.dust[2], 1.0f };
						if (in.Juice()) {
							// in the dish whole, to be squeezed: the juice comes as they're pressed
							in.left = 0.0;
							in.squeezed = 0.0;
							Audio::Take("squish_", 0.4f);
						} else if (in.egg) {
							// cracked on the rim: its own mesh, twice, each half cut at the middle
							in.crackT = 0.0;
							const auto& m = in.tried < static_cast<int>(in.meshes.size()) ? in.meshes[in.tried] : in.model;
							if (!m.empty()) {
								in.shellA = Scene::Add(m);
								in.shellB = Scene::Add(m);
								if (m == in.model) {
									Swaps(in.shellA, in.form);
									Swaps(in.shellB, in.form);
								}
								// drawn the way its whole was on the rack (a spider's egg shows only with its hidden and
								// effect-shader parts)
								if (in.relaxed) {
									Scene::Relax(in.shellA);
									Scene::Relax(in.shellB);
								}
								spdlog::info("Lab: cracked the {} ({}{})", in.name, m, in.relaxed ? ", relaxed" : "");
							}
							Audio::Take("egg_", 0.7f, 0.05f);
						} else {
							Spray(DishAt(d) + Vec3{ 0, 0, 2.5 }, in.Liquid() ? 10 : 24, in.Liquid() ? col : dust, 0.8, -1.0, in.Liquid() ? 0.12f : 0.08f, 0.9);
							if (in.Liquid()) {
								Audio::Take("plop_", 0.7f);  // (a powder goes onto its dish in silence)
							}
							if (in.Liquid()) {
								Audio::Take("clink_", 0.35f);  // (the stopper)
							}
						}
					} else if (d >= 0) {
						Toast(Tr("That dish already has something in it"));
					} else if (OverMortar(mx, my)) {
						Toast(TrF("No need to grind the {}: put it straight in a dish", in.name));
					}
				} else if (g_held >= 0) {
					auto& in = g_ings[g_held];
					if (DishUnder(mx, my) >= 0) {
						Toast(TrF("Grind the {} in the mortar first", in.name));
					}
					if (OverMortar(mx, my) && g_inMortar < 0) {
						in.at = Ing::At::Mortar;
						g_inMortar = g_held;
						g_pestleTip = MortarAt() + Vec3{ 0.8, 0.4, FloorZ() };
						Audio::Take("clink_", 0.6f);
					} else {
						in.at = Ing::At::Rack;
					}
				}
				break;
			case Hold::Mortar:
				if (g_overDish >= 0 && g_inMortar >= 0 && IngInDish(g_overDish) < 0) {
					auto& in = g_ings[g_inMortar];
					in.at = Ing::At::Dish;
					in.dish = g_overDish;
					in.left = kDishFull;
					const float col[4] = { in.dust[0], in.dust[1], in.dust[2], 1.0f };
					Spray(DishAt(g_overDish) + Vec3{ 0, 0, 3.0 }, 24, col, 1.0, -1.0, 0.08f, 0.9);  // (tipped out in silence)
					g_inMortar = -1;
				} else if (g_overDish >= 0) {
					Toast(Tr("That dish already has a powder in it"));
				}
				break;
			case Hold::Coal:
				// over the burner's cage: in it goes
				if (NearScreen(CoalTopAt() + Vec3{ 0, 0, 1.2 }, mx, my, L::kPanR + 1.6, 46.0f) ||
					std::hypot(g_carry.x - L::kBurnerX, g_carry.y - L::kBurnerY) < L::kPanR + 1.6) {
					if (g_brazier.AddCoal()) {
						Audio::Take("coal_", 0.7f);
						if (g_brazier.Lit()) {
							const float col[4] = { 1.0f, 0.55f, 0.18f, 1.0f };
							Spray(CoalTopAt() + Vec3{ 0, 0, 0.4 }, 10, col, 1.2, 2.0, 0.05f, -5.0, false, Render3D::Sprite::Kind::Ember, 0.9);
						}
					} else {
						Toast(Tr("The pan's full"));
					}
				}
				break;
			case Hold::Taper:
				g_taperLit = false;  // (pinched out, laid back down)
				break;
			case Hold::Board:
				// over the paste mortar: what's chopped tipped in, to be mashed
				if (g_overPaster && g_onBoard >= 0 && g_inPaster < 0) {
					SpillBoard();
				} else if (g_overPaster && g_onBoard >= 0) {
					Toast(Tr("Scrape the mortar out into a dish first"));
				} else if (g_overDish >= 0) {
					Toast(Tr("Mash it to a paste in the stone mortar first"));
				}
				break;
			case Hold::Paster:
				// over an empty dish: the paste scraped in
				if (g_overDish >= 0 && g_inPaster >= 0 && IngInDish(g_overDish) < 0) {
					auto& in = g_ings[g_inPaster];
					in.at = Ing::At::Dish;
					in.dish = g_overDish;
					in.left = kDishFull;
					const float col[4] = { in.dust[0], in.dust[1], in.dust[2], 1.0f };
					Spray(DishAt(g_overDish) + Vec3{ 0, 0, 2.5 }, 8, col, 0.5, -1.0, 0.09f, 0.9);  // (scraped in, in silence)
					g_inPaster = -1;
				} else if (g_overDish >= 0) {
					Toast(Tr("That dish already has something in it"));
				}
				break;
			case Hold::Juicer:
				// over an empty dish: the juice tipped in (as much as was crushed out)
				if (g_overDish >= 0 && g_inJuicer >= 0 && IngInDish(g_overDish) < 0) {
					auto& in = g_ings[g_inJuicer];
					in.at = Ing::At::Dish;
					in.dish = g_overDish;
					in.left = kDishFull * Clamp(in.squeezed, 0.0, 1.0);
					in.squeezed = 1.0;  // (what's left of the berries stays in the green mortar's dregs)
					const float col[4] = { in.colour[0], in.colour[1], in.colour[2], 1.0f };
					Spray(DishAt(g_overDish) + Vec3{ 0, 0, 3.0 }, 10, col, 0.6, -1.0, 0.12f, 0.9);
					Audio::Take("plop_", 0.6f);
					g_inJuicer = -1;
				} else if (g_overDish >= 0) {
					Toast(Tr("That dish already has something in it"));
				}
				break;
			case Hold::Stopper:
				// over the flask's mouth: pushed in, sealing it; anywhere else, laid back down on the base
				if (NearScreen(MouthAt(), mx, my, 1.8, 40.0f) || std::hypot(g_carry.x - L::kFlaskX, g_carry.y - L::kFlaskY) < 2.0) {
					if (!g_flask->AllIn()) {
						Toast(Tr("Every powder goes in before the flask's stoppered"));
						g_head = 0.0;
					} else {
						g_flask->SetHead(true);
						g_head = 1.0;
						Audio::Take("stopper_", 0.7f);
					}
				} else {
					g_head = 0.0;
				}
				break;
			case Hold::Cork:
				// over the vial's mouth: pushed in, and the brew's done
				if (NearScreen(g_vialAt + Vec3{ 0, 0, L::kVialH + 0.4 }, mx, my, 1.4, 34.0f)) {
					g_corkIn = g_clock;
				}
				break;
			case Hold::Vial:
				{
					const Vec3 u = VialUnderAt();
					g_vialUnder = std::hypot(g_vialAt.x - u.x, g_vialAt.y - u.y) < 4.5;
					g_vialAt = g_vialUnder ? u + Vec3{ 0, 0, kVialLift } : Vec3{ L::kVialAsideX, L::kVialAsideY, kVialLift };
					g_flask->SetVial(g_vialUnder);
					Audio::Take("clink_", 0.6f);
				}
				break;
			default:
				break;
			}
			g_hold = Hold::None;
			g_held = -1;
			g_overDish = -1;
			g_overPaster = false;
		}

		void Carry(float mx, float my, double dt)
		{
			double x = 0, y = 0;
			switch (g_hold) {
			case Hold::Ingredient:
				if (OnPlane(mx, my, kCarryZ, x, y)) {
					g_carry = { x, y, kCarryZ };
				}
				break;
			case Hold::Mortar:
				if (OnPlane(mx, my, 3.0, x, y)) {
					g_carry = { x, y, 3.0 };
				}
				g_overDish = DishUnder(mx, my);
				break;
			case Hold::Dish:
				if (OnPlane(mx, my, kPourZ, x, y)) {
					g_carry = { x, y, kPourZ };
				}
				break;
			case Hold::Pan:
				{
					const int n = g_grabNotch + static_cast<int>(std::lround((mx - g_grabY) / (22.0 * (std::max)(0.3f, g_ui))));
					if (std::clamp(n, 0, hb::Brazier::kNotches - 1) != g_brazier.Notch()) {
						g_brazier.SetNotch(n);
						Audio::Take("knob_", 0.55f);
					}
				}
				break;
			case Hold::Coal:
				if (OnPlane(mx, my, CoalTopAt().z + 1.5, x, y)) {
					g_carry = { x, y, CoalTopAt().z + 1.5 };
				}
				break;
			case Hold::Taper:
				{
					// held by its end: the mouse at your fingers, its tip out ahead of them (what lights). The tip at the
					// candle's flame's height by the candle, the coals' over the burner (between, between)
					const Vec3 d = TaperHeldQ().Rotate(Vec3{ kTaperGrip, 0, 0 });
					double     z = g_carry.z;
					for (int it = 0; it < 3; ++it) {
						if (!OnPlane(mx, my, z - d.z, x, y)) {
							break;
						}
						const double tx = x + d.x, ty = y + d.y;
						const Vec3   cf = CandleFlameAt();
						const double dc = std::hypot(tx - cf.x, ty - cf.y), db = std::hypot(tx - L::kBurnerX, ty - L::kBurnerY);
						const double w = Smooth(Clamp(dc / (std::max)(0.01, dc + db) * 1.6 - 0.3, 0.0, 1.0));
						z = cf.z + (CoalTopAt().z + 0.4 - cf.z) * w;
					}
					if (OnPlane(mx, my, z - d.z, x, y)) {
						g_carry = { x + d.x, y + d.y, z };
					}
				}
				break;
			case Hold::Juicer:
			case Hold::Board:
			case Hold::Paster:
				{
					// (the board held up high, over the mortar's rim)
					const double cz = g_hold == Hold::Board ? kBoardCarryZ : 3.0;
					if (OnPlane(mx, my, cz, x, y)) {
						g_carry = { x, y, cz };
					}
				}
				g_overDish = DishUnder(mx, my);
				// (the board's right end over the paste mortar: it tips to the right and its pieces slide off into it)
				g_overPaster = g_hold == Hold::Board &&
				               std::hypot(BoardSpillEnd().x - L::kPasteX, BoardSpillEnd().y - L::kPasteY) < L::kMortarR * L::kPasteK + 1.6;
				if (g_overPaster) {
					g_overDish = -1;
				}
				break;
			case Hold::Mash:
				// round the paste mortar's bowl: the pieces mashed down to a paste
				if (OnPlane(mx, my, PasteFloor(), x, y)) {
					const Vec3   c = PasterAt() + Vec3{ 0, 0, PasteFloor() };
					Vec3         d{ x - c.x, y - c.y, 0.0 };
					const double r = std::hypot(d.x, d.y), lim = L::kMortarIn * L::kPasteK - 0.9;
					if (r > lim) {
						d = d * (lim / r);
					}
					const Vec3   next = c + d;
					const double moved = std::hypot(next.x - g_mashTip.x, next.y - g_mashTip.y);
					g_mashTip = next;
					if (g_inPaster >= 0 && moved > 0.0) {
						auto& r2 = g_flask->At(g_inPaster);
						r2.Grind((std::min)(moved, 40.0 * dt), 1.0);
						g_travel += moved;
						if (g_travel > 2.6) {
							g_travel = 0.0;
							Audio::Take("mash_", 0.45f, 0.1f);
							const auto& pw = g_ings[g_inPaster].dust;
							const float col[4] = { pw[0], pw[1], pw[2], 1.0f };
							Spray(g_mashTip + Vec3{ 0, 0, 0.3 }, 2, col, 0.5, 0.8, 0.06f, PasteFloor());
						}
					}
				}
				break;
			case Hold::Muddle:
				if (OnPlane(mx, my, JuicerFloor(), x, y)) {
					const Vec3   c = JuicerAt() + Vec3{ 0, 0, JuicerFloor() };
					Vec3         d{ x - c.x, y - c.y, 0.0 };
					const double r = std::hypot(d.x, d.y), lim = L::kMortarIn * JuicerK() - 0.6;
					if (r > lim) {
						d = d * (lim / r);
					}
					const Vec3   next = c + d;
					const double moved = std::hypot(next.x - g_muddleTip.x, next.y - g_muddleTip.y);
					g_muddleTip = next;
					if (g_inJuicer >= 0 && moved > 0.0) {
						auto& in = g_ings[g_inJuicer];
						in.squeezed = (std::min)(1.0, in.squeezed + (std::min)(moved, 40.0 * dt) * 0.012);
						g_travel += moved;
						if (g_travel > 2.4) {
							g_travel = 0.0;
							Audio::Take("squish_", 0.5f, 0.1f);
							const float col[4] = { in.colour[0], in.colour[1], in.colour[2], 1.0f };
							Spray(g_muddleTip + Vec3{ 0, 0, 0.4 }, 3, col, 1.2, 2.0, 0.08f, 0.6);
						}
					}
				}
				break;
			case Hold::Stopper:
				if (OnPlane(mx, my, L::kNeckTop + 1.2, x, y)) {
					g_carry = { x, y, L::kNeckTop + 1.2 };
				}
				break;
			case Hold::Cork:
				if (OnPlane(mx, my, L::kVialH + 1.5, x, y)) {
					g_carry = { x, y, L::kVialH + 1.5 };
				}
				break;
			case Hold::Vial:
				if (OnPlane(mx, my, 0.0, x, y)) {
					g_vialAt = { Clamp(x, L::kSpoutX - 6.0, L::kSpoutX + 6.0), Clamp(y, L::kVialAsideY - 2.0, L::kSpoutY + 2.0), kVialLift };
				}
				break;
			case Hold::Pestle:
				if (OnPlane(mx, my, FloorZ(), x, y)) {
					Vec3         want{ x, y, FloorZ() };
					const Vec3   c = MortarAt() + Vec3{ 0, 0, FloorZ() };
					Vec3         d = want - c;
					const double r = std::hypot(d.x, d.y), lim = L::kMortarIn - 0.9;
					if (r > lim) {
						d = d * (lim / r);
					}
					const Vec3   next = c + Vec3{ d.x, d.y, 0.0 };
					const double moved = std::hypot(next.x - g_pestleTip.x, next.y - g_pestleTip.y);
					g_pestleTip = next;
					if (g_inMortar >= 0 && moved > 0.0) {
						auto& r2 = g_flask->At(g_inMortar);
						r2.Grind((std::min)(moved, 40.0 * dt), 0.8);
						g_travel += moved;
						if (g_travel > 2.6) {
							g_travel = 0.0;
							Audio::Take("grind_", static_cast<float>(0.45 + 0.4 * Clamp(moved / (dt * 20.0 + 1e-6), 0.0, 1.0)));
							if (r2.ground > 0.2) {
								const auto& pw = g_ings[g_inMortar].dust;
								const float col[4] = { pw[0], pw[1], pw[2], 0.9f };
								Spray(g_pestleTip + Vec3{ 0, 0, 0.3 }, 2, col, 0.6, 1.0, 0.05f, FloorZ());
							}
						}
					}
				}
				break;
			default:
				break;
			}
		}

		void Cancel()
		{
			if (g_hold == Hold::Ingredient && g_held >= 0) {
				g_ings[g_held].at = Ing::At::Rack;
			}
			g_hold = Hold::None;
			g_held = -1;
			g_overDish = -1;
		}

		void HandleInput(double dt)
		{
			float mx = 0, my = 0;
			Overlay::MousePos(mx, my);
			for (const auto& p : Overlay::TakePresses()) {
				if (g_soundBox) {
					continue;  // (the sound panel's up: the bench waits)
				}
				if (p.button == 1 && p.down) {
					Cancel();
					continue;
				}
				if (p.button != 0) {
					continue;
				}
				if (p.down) {
					if (!p.onUi && g_hold == Hold::None) {
						Grab(p.x, p.y);
					}
				} else if (g_hold != Hold::None) {
					Drop(p.x, p.y);
				}
			}
			if (g_hold != Hold::None && !Overlay::ButtonHeld(0)) {
				Drop(mx, my);  // a release that never arrived
			}
			if (g_hold != Hold::None) {
				Carry(mx, my, dt);
			}
			g_overFlask = g_hold == Hold::Dish && OverMouth(mx, my) && !g_flask->HeadOn();
			// the knife follows the mouse over the board (not over its handle end)
			g_knifeOn = false;
			if (g_hold == Hold::None && P.knife >= 0 && g_onBoard >= 0) {
				double x = 0, y = 0;
				if (OnPlane(mx, my, BoardTop() + 1.0, x, y) && std::abs(y - L::kBoardY) < L::kBoardD * 0.5 + 0.5 &&
					x > L::kBoardX - L::kBoardW * 0.5 + 2.0 && x < L::kBoardX + L::kBoardW * 0.5) {
					g_knifeOn = true;
					if (g_knifeAnim < 0.0) {
						g_knifeX = Clamp(x, L::kBoardX - L::kBoardW * 0.5 + 2.0, L::kBoardX + L::kBoardW * 0.5 - 0.8);
					}
				}
			}
		}

		// ---------------------------------------------------------------- every frame: the lab moves
		void Step(double dt)
		{
			if (!g_flask) {
				return;
			}
			g_brazier.Step(dt);
			g_flask->Step(dt, g_brazier.Flame());
			g_fallT += dt;
			if (g_hold == Hold::Board && g_overPaster && g_tipT > 0.75) {
				SpillBoard();  // (tipped far enough: off it slides)
			}
			// the knife's chop lands a moment after the click
			if (g_knifeAnim >= 0.0) {
				g_knifeAnim += dt;
				if (!g_knifeCut && g_knifeAnim >= 0.06) {
					g_knifeCut = true;
					g_chopAt = g_clock;
					const double rel = g_knifeX - L::kBoardX;
					if (g_onBoard >= 0 && std::abs(rel) < kChopLen * 0.5 - 0.15) {
						auto& in = g_ings[g_onBoard];
						bool  closeBy = false;
						for (double c : in.cuts) {
							closeBy |= std::abs(c - rel) < 0.3;
						}
						if (static_cast<int>(in.cuts.size()) >= kMaxBits - 1) {
							Toast(Tr("Chopped small enough: tip it into the stone mortar"));
							Audio::Take("chop_", 0.4f, 0.08f);
						} else if (closeBy) {
							Audio::Take("chop_", 0.4f, 0.08f);  // (the same cut again: the board)
						} else {
							in.cuts.push_back(rel);
							g_flask->At(g_onBoard).Chop();
							++in.chops;
							Audio::Take("chop_", 0.8f, 0.08f);
							const float col[4] = { in.dust[0], in.dust[1], in.dust[2], 1.0f };
							Spray(Vec3{ g_knifeX, L::kBoardY, BoardTop() + 0.3 }, 3, col, 0.8, 1.2, 0.06f, BoardTop());
						}
					} else {
						Audio::Take("chop_", 0.4f, 0.08f);
					}
				}
				if (g_knifeAnim > 0.2) {
					g_knifeAnim = -1.0;
				}
			}
			// the taper: lit by holding its end in the candle's flame a moment; it lights the coals it's held over
			if (g_hold == Hold::Taper) {
				bool atFlame = false;
				for (const auto& c : CandleFlames()) {
					atFlame |= std::hypot(g_carry.x - c.x, g_carry.y - c.y) < 1.0 && std::abs(g_carry.z - c.z) < 1.2;
				}
				if (!g_taperLit && atFlame) {
					g_taperHeld += dt;
					if (g_taperHeld > 0.5) {
						g_taperLit = true;
						Audio::Take("light_", 0.6f, 0.08f);  // (the taper catching at the candle)
					}
				}
				if (g_taperLit && std::hypot(g_carry.x - L::kBurnerX, g_carry.y - L::kBurnerY) < L::kPanR + 0.8) {
					if (!g_brazier.Lit()) {
						if (g_brazier.Light()) {
							Audio::Play({ "ignite", 0.8f });
							const float col[4] = { 1.0f, 0.6f, 0.2f, 1.0f };
							Spray(CoalTopAt() + Vec3{ 0, 0, 0.3 }, 14, col, 0.8, 2.5, 0.05f, -5.0, false, Render3D::Sprite::Kind::Ember, 1.0);
						} else if (g_toast.empty() || g_clock - g_toastAt > 2.0) {
							Toast(Tr("Put some charcoal in the pan first"));
						}
					}
				}
			}
			// a fire spell cast at the coals: they catch as it reaches them
			if (g_castT >= 0.0 && !g_castLit && g_clock - g_castT > 0.45) {
				g_castLit = true;
				if (g_brazier.Light()) {
					Audio::Play({ "ignite", 0.9f });
					const float col[4] = { 1.0f, 0.6f, 0.2f, 1.0f };
					Spray(CoalTopAt() + Vec3{ 0, 0, 0.3 }, 20, col, 1.2, 3.0, 0.05f, -5.0, false, Render3D::Sprite::Kind::Ember, 1.0);
				}
			}
			const double headWant = g_flask->HeadOn() ? 1.0 : 0.0;
			g_head += Clamp(headWant - g_head, -dt * 2.5, dt * 2.5);

			// the held dish tips over the flask and pours
			g_pourT += Clamp((g_overFlask ? 1.0 : 0.0) - g_pourT, -dt * 4.0, dt * 4.0);
			if (g_hold == Hold::Dish && g_held >= 0 && g_pourT > 0.6) {
				const int i = IngInDish(g_held);
				if (i >= 0 && g_ings[i].left > 0.0) {
					const double amt = (std::min)(g_ings[i].left, kPourRate * dt);
					if (g_flask->Pour(i, amt)) {
						g_ings[i].left -= amt;
						const auto& in = g_ings[i];
						const float* c3 = in.Liquid() ? in.colour : in.dust;
						const float  col[4] = { c3[0], c3[1], c3[2], 1.0f };
						Spray(g_carry + Vec3{ (MouthAt().x - g_carry.x) * 0.3, (MouthAt().y - g_carry.y) * 0.3, -0.6 }, 3, col, 0.4, -2.0, in.Liquid() ? 0.1f : 0.06f, MouthAt().z - 1.0);
						// (poured into the flask in silence)
					}
				}
			}
			// berries squeezed while the button's held on their dish
			if (g_hold == Hold::Squeeze && g_held >= 0) {
				if (const int i = IngInDish(g_held); i >= 0 && g_ings[i].Juice()) {
					auto& in = g_ings[i];
					in.squeezed = (std::min)(1.0, in.squeezed + dt * 0.45);
					in.left = kDishFull * in.squeezed;
					if (g_clock > g_pourSound) {
						g_pourSound = g_clock + 0.35;
						Audio::Take("squish_", 0.55f, 0.1f);
						const float col[4] = { in.colour[0], in.colour[1], in.colour[2], 1.0f };
						Spray(DishAt(g_held) + Vec3{ 0, 0, 1.4 }, 4, col, 1.6, 2.5, 0.09f, 0.8);
					}
					if (in.squeezed >= 1.0) {
						g_hold = Hold::None;
						g_held = -1;
						Toast(TrF("The {} are squeezed dry", in.name));
					}
				}
			}
			// an egg's crack, playing out
			for (auto& in : g_ings) {
				if (in.crackT >= 0.0 && in.crackT < 100.0) {
					in.crackT += dt;
				}
			}
			// the mortar tips over a dish it's held over
			g_tipT += Clamp((((g_hold == Hold::Mortar || g_hold == Hold::Juicer || g_hold == Hold::Board || g_hold == Hold::Paster) && (g_overDish >= 0 || g_overPaster)) ? 1.0 : 0.0) - g_tipT, -dt * 4.0, dt * 4.0);

			// drops off the spout
			int intoVial = 0;
			const int drops = g_flask->TakeDrops(intoVial);
			if (drops > 0) {
				const double c = g_flask->Cloudiness();
				const float  col[4] = { static_cast<float>(0.75 + 0.2 * c), static_cast<float>(0.82 + 0.1 * c), static_cast<float>(0.88), static_cast<float>(0.55 + 0.4 * c) };
				const double floorZ = g_vialUnder ? L::kVialH + kVialLift : 1.2;
				for (int k = 0; k < drops && k < 4; ++k) {
					Spray(SpoutAt(), 1, col, 0.0, 0.0, 0.11f, floorZ, true, Render3D::Sprite::Kind::Grain, std::sqrt(2.0 * (SpoutAt().z - floorZ) / 60.0));
				}
				Audio::Take("drip_", g_vialUnder ? 0.55f : 0.4f, 0.12f);
			}

			// the sounds that go on: the flame, the simmer, the boil
			const double fl = g_brazier.Glow(), tmp = g_flask->Temp();
			Audio::SetLoop("loop_flame", static_cast<float>(Clamp(fl * 0.6, 0.0, 0.8)));
			Audio::SetLoop("loop_simmer", static_cast<float>(Clamp((tmp - 0.38) / 0.2, 0.0, 1.0) * (1.0 - Clamp((tmp - 0.8) / 0.1, 0.0, 1.0)) * 0.7));
			Audio::SetLoop("loop_boil", static_cast<float>(Clamp((tmp - 0.76) / 0.15, 0.0, 1.0) * 0.75));

			for (auto& g : g_grains) {
				g.age += dt;
				if (g.gravity) {
					g.v.z -= 60.0 * dt;
				} else {
					g.v = g.v * (1.0 / (1.0 + dt * 1.5));
					g.v.z += 3.0 * dt;
				}
				g.p += g.v * dt;
				if (g.p.z < g.floor) {
					g.p.z = g.floor;
					g.v = {};
					g.age = (std::max)(g.age, g.life - 0.12);
				}
			}
			std::erase_if(g_grains, [](const Grain& g) { return g.age > g.life; });
		}

		// ---------------------------------------------------------------- every frame: the lab as it looks
		Render3D::Sprite Sprite(const Vec3& a_p, float a_size, const float (&a_col)[4], Render3D::Sprite::Kind a_kind, float a_seed = 0.0f, float a_stretch = 1.0f)
		{
			Render3D::Sprite s;
			s.pos[0] = static_cast<float>(a_p.x);
			s.pos[1] = static_cast<float>(a_p.y);
			s.pos[2] = static_cast<float>(a_p.z);
			s.size = a_size;
			std::memcpy(s.color, a_col, sizeof(s.color));
			s.kind = a_kind;
			s.seed = a_seed;
			s.stretch = a_stretch;
			return s;
		}

		// An egg cracked into its dish: knocked on the rim, pulled apart in two halves of shell (its own mesh, each cut at
		// its middle), the yolk and white dropping in; the shells set down behind the dish. The yolk and white lie on the
		// dish's floor, tip with it and pour out (smaller as they go).
		// What's inside an egg, by its kind (a_n: its name, lower case)
		void EggLook(Ing& a_in, const std::string& a_n)
		{
			auto set3 = [](float (&a_c)[3], float r, float g, float b) { a_c[0] = r, a_c[1] = g, a_c[2] = b; };
			if (a_n.find("spider") != std::string::npos) {
				// a spider's: a milky, greenish goo with a darker heart, in its shell's own texture
				set3(a_in.yolkCol, 0.62f, 0.66f, 0.48f);
				set3(a_in.whiteCol, 0.86f, 0.88f, 0.8f);
				a_in.whiteAlpha = 0.85f;
				a_in.yolkSize = 0.45f;
				a_in.eggSkin = true;
			} else if (a_n.find("chaurus") != std::string::npos) {
				set3(a_in.yolkCol, 0.3f, 0.62f, 0.56f);
				set3(a_in.whiteCol, 0.5f, 0.78f, 0.72f);
				a_in.whiteAlpha = 0.7f;
				a_in.yolkSize = 0.5f;
				a_in.eggSkin = true;
			} else if (a_n.find("slaughterfish") != std::string::npos || a_n.find("roe") != std::string::npos || a_n.find("fish") != std::string::npos) {
				set3(a_in.yolkCol, 0.95f, 0.5f, 0.16f);
				set3(a_in.whiteCol, 0.96f, 0.7f, 0.42f);
				a_in.whiteAlpha = 0.55f;
				a_in.yolkSize = 0.5f;
				a_in.eggSkin = true;
			} else if (a_n.find("chicken") == std::string::npos && a_n.find("hawk") == std::string::npos && a_n.find("warbler") == std::string::npos &&
					   a_n.find("thrush") == std::string::npos && a_n.find("bird") == std::string::npos && a_n.find("nightingale") == std::string::npos) {
				// another creature's (a mod's): its shell's texture, a little tinted toward a pale yolk
				a_in.eggSkin = true;
				a_in.yolkSize = 0.5f;
			}
		}

		void DrawEgg(Ing& in, int a_dish, const Vec3& a_base, const Quat& a_tilt, double a_dh, double a_full, bool a_held)
		{
			const double t = in.crackT;
			const Vec3   dish = DishAt(a_dish);
			Lie          lie;
			const bool   shells = t >= 0.0 && in.shellA >= 0 && in.shellB >= 0 && LieOf(in.shellA, lie);
			for (int k = 0; k < 2; ++k) {
				const auto id = k ? in.shellB : in.shellA;
				if (id < 0) {
					continue;
				}
				Scene::Hide(id, !shells);
				if (!shells) {
					continue;
				}
				const double s = k ? 1.0 : -1.0;  // which end: -x (k 0) or +x (k 1)
				const double ks = 2.3 / (std::max)(0.01, lie.d[0]);
				Quat         q;
				Vec3         at;
				if (t < 1.4) {
					const double tap = t < 0.3 ? -std::sin(t / 0.3 * kPi) * 0.7 : 0.0;  // knocked on the rim
					const double open = Clamp((t - 0.3) / 0.45, 0.0, 1.0);
					q = RotY(-s * open * 1.35) * lie.q;  // the cracked ends tip down and apart
					at = dish + Vec3{ s * open * 0.85, 0.0, a_dh + 3.2 + tap };
				} else {
					// set down behind the dish, hollow up
					q = RotZ(0.6 + k * 1.9) * RotY(s * kPi * 0.5) * lie.q;
					at = dish + Vec3{ -0.9 + k * 1.8, 3.6, ks * lie.d[0] * 0.5 * 0.95 };
				}
				Scene::Place(id, at - q.Rotate(lie.c) * ks, q, static_cast<float>(ks));
				// cut at its middle: only its own end shows
				auto&      lk = Scene::LookOf(id);
				const Vec3 n = q.Rotate(lie.q.Conjugate().Rotate({ 1, 0, 0 })) * (k ? -1.0 : 1.0);
				std::memset(lk.clips, 0, sizeof(lk.clips));
				lk.clips[0][0] = static_cast<float>(n.x), lk.clips[0][1] = static_cast<float>(n.y), lk.clips[0][2] = static_cast<float>(n.z);
				lk.clips[0][3] = static_cast<float>(n.Dot(at));
				lk.flesh[3] = 0.0f;
				lk.shadow = t >= 1.4;
			}
			// the yolk and white: dropping from the shell, then lying on the dish's floor (and tipping and pouring with it)
			const bool in_ = t >= 0.45 && a_full > 0.02;
			const double fall = Clamp((t - 0.45) / 0.35, 0.0, 1.0);
			const double k = std::sqrt(Clamp(a_full, 0.0, 1.0));  // (shrinking as it pours)
			Vec3 slide{};
			if (a_held) {
				const Vec3   to = MouthAt() - a_base;
				const double ang = std::atan2(to.y, to.x);
				slide = Vec3{ std::cos(ang), std::sin(ang), 0.0 } * (L::kDishR * 0.3 * Smooth(g_pourT));
			}
			const Vec3 floor = a_base + a_tilt.Rotate(slide + Vec3{ 0, 0, a_dh * 0.22 });
			const Vec3 from = dish + Vec3{ 0, 0, a_dh + 2.8 };
			const Vec3 at = t < 0.8 ? from + (floor - from) * (fall * fall) : floor;
			if (in.white >= 0) {
				Scene::Hide(in.white, !in_);
				if (in_) {
					// runs out once it lands (no wider than the bowl's floor; narrower as the dish tips)
					const double spread = L::kDishR * (0.3 + 0.18 * Clamp((t - 0.75) / 0.4, 0.0, 1.0)) * k * (a_held ? 1.0 - 0.45 * Smooth(g_pourT) : 1.0);
					Scene::Place(in.white, at + a_tilt.Rotate({ 0, 0, -0.04 }), a_tilt * RotZ(0.7), static_cast<float>(spread));
					Scene::Stretch(in.white, 1.0f, 0.88f, 0.5f);
					auto& wl = Scene::LookOf(in.white);
					wl.lift[0] = in.whiteCol[0], wl.lift[1] = in.whiteCol[1], wl.lift[2] = in.whiteCol[2];
					wl.lift[3] = in.eggSkin ? 0.6f : 0.85f;
					wl.skin = in.eggSkin ? Scene::Skin(in.shellA >= 0 ? in.shellA : in.whole) : nullptr;
					wl.alpha = in.whiteAlpha;
					wl.shadow = false;
					wl.occludes = false;
				}
			}
			if (in.yolk >= 0) {
				Scene::Hide(in.yolk, !in_ || in.yolkSize <= 0.0f);
				if (in_ && in.yolkSize > 0.0f) {
					Scene::Place(in.yolk, at + a_tilt.Rotate({ 0.15, 0.1, 0.18 * k }), a_tilt, static_cast<float>(in.yolkSize * k));
					Scene::Stretch(in.yolk, 1.0f, 1.0f, 0.62f);
					auto& yl = Scene::LookOf(in.yolk);
					yl.lift[0] = in.yolkCol[0], yl.lift[1] = in.yolkCol[1], yl.lift[2] = in.yolkCol[2];
					yl.lift[3] = in.eggSkin ? 0.6f : 0.92f;
					yl.skin = in.eggSkin ? Scene::Skin(in.shellA >= 0 ? in.shellA : in.whole) : nullptr;
					yl.shadow = false;
					yl.occludes = false;
				}
			}
		}

		// A dish's height as it stands on the bench (the game's bowl, fitted; or ours)
		double DishHeight(Scene::Id a_id)
		{
			Pose p;
			Vec3 mn, mx;
			if (Game(Kit::Role::Dish) && Scene::Bounds(a_id, mn, mx) &&
				FitBox(a_id, Kit::Get(Kit::Role::Dish), {}, { 2 * L::kDishR, 2 * L::kDishR, 0.0 }, 0.0, false, p)) {
				return (std::max)(0.5, (mx.z - mn.z) * p.s);
			}
			return 1.25;
		}

		// A heap of powder: its middle at a_at (its base), a_r across, wearing its ingredient's own skin
		void Heap(Ing& in, const Vec3& a_at, double a_r, bool a_paste, const Quat& a_tilt = Quat{})
		{
			if (in.powder < 0) {
				return;
			}
			if (a_r < 0.08) {
				Scene::Hide(in.powder, true);
				return;
			}
			Scene::Place(in.powder, a_at, a_tilt * RotZ(Hash(static_cast<int>(&in - g_ings.data()), 3) * 6.0), static_cast<float>(a_r));
			Scene::Stretch(in.powder, 1.0f, 1.0f, a_paste ? 0.28f : 0.5f);
			Scene::Hide(in.powder, false);
			auto& lk = Scene::LookOf(in.powder);
			if (in.powderKnown) {
				// the colour it grinds to (garlic ivory), on the powder's own grainy texture
				lk.skin = nullptr;
				lk.lift[0] = in.dust[0], lk.lift[1] = in.dust[1], lk.lift[2] = in.dust[2], lk.lift[3] = a_paste ? 0.75f : 0.88f;
			} else {
				if (auto* sk = in.whole >= 0 ? Scene::Skin(in.whole) : nullptr) {
					lk.skin = sk;  // its own colour, ground fine
					lk.uv[0] = lk.uv[1] = 0.08f;
				}
				// a powder is dry, pale and dusty, with no shine; a paste darker and damp
				lk.lift[0] = 0.8f, lk.lift[1] = 0.76f, lk.lift[2] = 0.68f, lk.lift[3] = a_paste ? 0.12f : 0.5f;
			}
			lk.tint[0] = lk.tint[1] = lk.tint[2] = a_paste ? 0.7f : 1.0f;
			lk.fx[0] = 0.0f;
			lk.fx[1] = a_paste ? 0.0f : 0.8f;  // dusted
			lk.fx[3] = a_paste ? 0.35f : 0.0f;
			if (in.Chops()) {
				// a paste of what was chopped: its own insides mashed smooth, lumpy and wet, glistening
				float rgb[3];
				if (auto* tex = FleshOf(in, rgb)) {
					lk.skin = tex;
					lk.uv[0] = lk.uv[1] = 0.35f;
				}
				lk.lift[0] = rgb[0], lk.lift[1] = rgb[1], lk.lift[2] = rgb[2], lk.lift[3] = 0.3f;
				lk.tint[0] = lk.tint[1] = lk.tint[2] = 0.9f;
				lk.fx[0] = 0.65f;  // lumps
				lk.fx[3] = 0.75f;  // wet
				Scene::Stretch(in.powder, 1.0f, 1.0f, 0.4f);
			}
			lk.occludes = false;
		}

		void Look3D()
		{
			const double t = g_clock;
			std::vector<Render3D::Sprite> sp;
			Refit();
			SettleSplit();
			if (!g_flask) {
				Scene::SetSprites(std::move(sp));
				return;
			}
			// ---- the mortar: at home, or carried and tipping toward a dish
			{
				Vec3 base = MortarAt();
				Quat T{};
				if (g_hold == Hold::Mortar) {
					base = g_carry;
					if (g_overDish >= 0) {
						const Vec3   to = DishAt(g_overDish) - base;
						const double ang = std::atan2(to.y, to.x);
						T = RotZ(ang) * RotY(Smooth(g_tipT) * 1.9) * RotZ(-ang);
						base = base + Vec3{ 0, 0, 2.5 * g_tipT };
					}
				}
				if (Game(Kit::Role::Mortar)) {
					Pose p;
					if (FitBox(P.mortar, Kit::Get(Kit::Role::Mortar), MortarAt(), { 2 * L::kMortarR, 2 * L::kMortarR, 0.0 }, 0.0, false, p)) {
						p.pos = base + T.Rotate(p.pos - MortarAt());
						p.q = T * p.q;
						Apply(P.mortar, p);
					}
				} else {
					Scene::Place(P.mortar, base, T, 1.0f);
				}
				// the pestle: in your hand grinding, leaning in the mortar, or laid by while the mortar's carried
				if (g_hold == Hold::Mortar) {
					const Vec3 tip = MortarAt() + Vec3{ 3.0, 4.5, 0.55 };
					LayAlong(P.pestle, tip + Vec3{ 0.2, 1.0, 0.0 }.Normalized() * (L::kPestleLen * 0.5), { 0.2, 1.0, 0.0 }, L::kPestleLen);
				} else {
					const Vec3 c = MortarAt() + Vec3{ 0, 0, FloorZ() };
					const Vec3 off = g_pestleTip - c;
					const Vec3 dir = Vec3{ 0.25 + off.x * 0.07, 0.15 + off.y * 0.07, 1.0 }.Normalized();
					LayAlong(P.pestle, g_pestleTip + dir * (L::kPestleLen * 0.5), dir, L::kPestleLen, t * 0.0);
				}
				// what's in it: the ingredient whole, going to powder as it's ground
				if (g_inMortar >= 0) {
					auto&        in = g_ings[g_inMortar];
					const auto&  rg = g_flask->At(g_inMortar);
					const double whole = Clamp(1.0 - rg.ground / (std::max)(0.12, rg.Target() * 0.6), 0.0, 1.0);  // (broken up as fast as the powder heaps)
					const Vec3   c = base + T.Rotate(Vec3{ 0, 0, FloorZ() - 0.2 });
					if (in.standIn >= 0) {
						Scene::Hide(in.standIn, true);  // (straight to its powder)
					}
					if (in.bulb && rg.ground > 0.03 && in.cloves >= 0) {
						// knocked apart into its cloves, which are crushed smaller and smaller into the paste
						Scene::Hide(in.whole, true);
						const double left = Clamp(1.0 - (rg.ground - 0.03) * 1.3, 0.0, 1.0);
						if (left > 0.04) {
							const double len = 4.0 * (0.3 + 0.7 * left);
							LayAlong(in.cloves, c + Vec3{ 0, 0, LieHeight(in.cloves, len) * 0.5 }, T.Rotate({ 1, 0.4, 0 }), len, 0.0);
						} else {
							Scene::Hide(in.cloves, true);
						}
					} else if (in.whole >= 0) {
						if (whole > 0.05) {
							const double len = 3.6 * (0.35 + 0.65 * whole);
							LayAlong(in.whole, c + Vec3{ 0, 0, LieHeight(in.whole, len) * 0.5 }, T.Rotate({ 1, 0.3, 0 }), len, Hash(g_inMortar, 9));
						} else {
							Scene::Hide(in.whole, true);
						}
					}
					// the powder (or paste) heaps up early and plenty: most of it there by half way to its grind
					const double amount = Clamp(rg.ground / (std::max)(0.12, rg.Target() * 0.5), 0.0, 1.0);
					const double heapR = L::kMortarIn * 0.92 * std::sqrt(amount) * (in.paste ? 0.85 : 1.0);
					Heap(in, c, heapR, rg.Paste() || in.paste, T);
					// a hard one (bone, shell, stone) leaves small chunks in its powder, fewer and smaller as it's ground fine
					const bool   chunky = in.hardness >= 0.55 && !in.paste && !rg.Paste() && !in.Chops();
					const double left = Clamp(1.0 - rg.ground / (std::max)(0.1, rg.Target()), 0.0, 1.0);
					const int    show = chunky && amount > 0.12 ? static_cast<int>(std::ceil(6.0 * std::pow(left, 0.6) - 0.15)) : 0;
					for (int j = 0; j < 6; ++j) {
						if (j >= show) {
							if (in.chunks[j] >= 0) {
								Scene::Hide(in.chunks[j], true);
							}
							continue;
						}
						if (in.chunks[j] < 0) {
							in.chunks[j] = Ours("Coal");
							if (in.chunks[j] < 0) {
								continue;
							}
						}
						const int    seed = g_inMortar * 17 + j;
						const double a = Hash(seed, 41) * 6.283, rr = heapR * 0.62 * std::sqrt(0.15 + 0.85 * Hash(seed, 42));
						const double rise = heapR * 0.5 * (1.0 - (rr / (std::max)(heapR, 0.01)) * (rr / (std::max)(heapR, 0.01)));
						const double sc = (0.22 + 0.3 * left * in.hardness) * (0.75 + 0.5 * Hash(seed, 43));
						Scene::Place(in.chunks[j], c + T.Rotate(Vec3{ std::cos(a) * rr, std::sin(a) * rr, rise - 0.05 }),
							T * RotZ(Hash(seed, 44) * 6.283) * RotY((Hash(seed, 45) - 0.5) * 1.2), static_cast<float>(sc));
						Scene::Hide(in.chunks[j], false);
						auto& ck = Scene::LookOf(in.chunks[j]);
						if (auto* sk = in.whole >= 0 ? Scene::Skin(in.whole) : nullptr) {
							ck.skin = sk;  // (bits of the thing itself)
							ck.uv[0] = ck.uv[1] = 0.15f;
						}
						ck.lift[0] = in.dust[0], ck.lift[1] = in.dust[1], ck.lift[2] = in.dust[2], ck.lift[3] = 0.35f;
					}
				}
				// (nothing in it: no chunks left lying about)
				for (auto& ing : g_ings) {
					if (&ing - g_ings.data() != g_inMortar) {
						for (auto id : ing.chunks) {
							if (id >= 0) {
								Scene::Hide(id, true);
							}
						}
					}
				}
			}
			// ---- the cutting board: at home, or carried and tipping what's chopped into a dish; the knife; the pieces
			if (P.board >= 0) {
				Vec3 base = BoardAt();
				Quat T{};
				if (g_hold == Hold::Board) {
					BoardHeld(base, T);
				}
				if (Game(Kit::Role::Board)) {
					Pose p;
					if (FitBox(P.board, Kit::Get(Kit::Role::Board), BoardAt(), { L::kBoardW, L::kBoardD, 0.0 }, 0.0, false, p)) {
						p.pos = base + T.Rotate(p.pos - BoardAt());
						p.q = T * p.q;
						Apply(P.board, p);
					}
				} else {
					Scene::Place(P.board, base + T.Rotate(Vec3{ 0, 0, L::kBoardH * 0.5 }), T, 1.0f);  // (its middle at its middle)
					// Hearthcooking's: it wears the game's own table wood, lighter, a patch of it to a face
					if (Game(Kit::Role::Table)) {
						if (auto* wood = Scene::Skin(P.table)) {
							auto& lk = Scene::LookOf(P.board);
							lk.skin = wood;
							lk.tint[0] = 1.45f, lk.tint[1] = 1.3f, lk.tint[2] = 1.12f;
							lk.uv[0] = lk.uv[1] = 0.45f;
						}
					}
				}
				const double top = BoardTop();
				// the knife: laid behind the board, or chopping (upright across it, coming down with each stroke)
				if (P.knife >= 0) {
					if (g_knifeOn || g_knifeAnim >= 0.0) {
						const double dip = g_knifeAnim < 0.0 ? 0.0 : g_knifeAnim < 0.06 ? g_knifeAnim / 0.06 : 1.0 - (g_knifeAnim - 0.06) / 0.14;
						const double h = g_onBoard >= 0 ? LieHeight(g_ings[g_onBoard].whole >= 0 ? g_ings[g_onBoard].whole : g_ings[g_onBoard].standIn, kChopLen) : 1.0;
						const double z = top + (1.0 - Clamp(dip, 0.0, 1.0)) * (h + 1.2);  // (the blade's edge)
						if (Game(Kit::Role::Knife)) {
							// the game's knife on its edge across the board (as Hearthcooking holds it): long along y, its
							// blade's depth up, its thin side along x, turned over so the edge is down (the silver knife is
							// modelled the other way up: it isn't turned)
							Lie kl;
							if (LieOf(P.knife, kl)) {
								static const double kCyc[3][3] = { { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 } };
								std::string kp = Kit::Get(Kit::Role::Knife).path;
								std::transform(kp.begin(), kp.end(), kp.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
								const bool   flipped = kp.find("silver") != std::string::npos;
								const Quat   q = (flipped ? Quat{} : RotY(kPi)) * FromRows(kCyc) * kl.q;
								const double ks = L::kKnifeLen / kl.d[0];
								const Vec3   c{ g_knifeX, L::kBoardY + 0.4, z + kl.d[1] * ks * 0.5 };
								Scene::Place(P.knife, c - q.Rotate(kl.c) * ks, q, static_cast<float>(ks));
								Scene::StretchWorld(P.knife, 1.0f, 1.0f, 1.0f);
								Scene::Hide(P.knife, false);
							}
						} else {
							// ours: along y (its tip away from you), its edge down
							Scene::Place(P.knife, Vec3{ g_knifeX, L::kBoardY - 2.0, z }, RotZ(kPi * 0.5), 1.0f);
							Scene::StretchWorld(P.knife, 1.0f, 1.0f, 1.0f);
							Scene::Hide(P.knife, false);
						}
					} else {
						LayAlong(P.knife, KnifeRestAt() + Vec3{ 0, 0, LieHeight(P.knife, L::kKnifeLen) * 0.5 }, { 1, 0, 0 }, L::kKnifeLen, 0.0);
					}
				}
				// what's on it, in its pieces (spread a little apart), minced smaller past its last pieces
				if (g_onBoard >= 0) {
					auto&        in = g_ings[g_onBoard];
					const double mince = Clamp((in.chops - (kMaxBits - 1)) / 8.0, 0.0, 1.0);
					const double len = kChopLen * (1.0 - 0.35 * mince);
					if (!in.bits.empty()) {
						const Scene::Id ref = in.bits.front();
						const double    lh = LieHeight(ref, len);
						DrawBits(in, len, kMaxBits, [&](int k, int n, double a, double b) {
							const double gap = 0.16 + 0.1 * mince;
							return base + T.Rotate(Vec3{ (a + b) * 0.5 + (k - (n - 1) * 0.5) * gap, 0.0, top + lh * 0.5 }); },
							[&](int) { return T; });
					} else if (in.standIn >= 0) {
						Scene::Place(in.standIn, base + T.Rotate(Vec3{ 0, 0, top }), T, static_cast<float>(1.0 - 0.4 * mince));
						Scene::Hide(in.standIn, false);
					}
					Scene::Hide(in.whole, true);
				}
			}
			// ---- the paste mortar: at home, or carried and scraped into a dish; its pestle; the pieces mashed into a paste
			if (P.paster >= 0) {
				Vec3 base = PasterAt();
				Quat T{};
				if (g_hold == Hold::Paster) {
					base = g_carry;
					if (g_overDish >= 0) {
						const Vec3   to = DishAt(g_overDish) - base;
						const double ang = std::atan2(to.y, to.x);
						T = RotZ(ang) * RotY(Smooth(g_tipT) * 1.7) * RotZ(-ang);
						base = base + Vec3{ 0, 0, 2.0 * g_tipT };
					}
				}
				Scene::Place(P.paster, base, T * RotZ(0.6), static_cast<float>(L::kPasteK));
				const double plen = L::kPestleLen;
				if (g_hold == Hold::Paster) {
					LayAlong(P.masher, PasterAt() + Vec3{ 3.0, -3.5, 0.5 }, { 1.0, -0.3, 0.0 }, plen);
				} else {
					const Vec3 off = g_mashTip - (PasterAt() + Vec3{ 0, 0, PasteFloor() });
					const Vec3 dir = Vec3{ 0.2 + off.x * 0.06, 0.3 + off.y * 0.06, 1.0 }.Normalized();
					LayAlong(P.masher, g_mashTip + dir * (plen * 0.5), dir, plen);
				}
				if (g_inPaster >= 0) {
					auto&        in = g_ings[g_inPaster];
					const auto&  r = g_flask->At(g_inPaster);
					const double k = Clamp((r.ground - r.ChopLimit()) / (std::max)(0.05, r.Target() - r.ChopLimit()), 0.0, 1.3);
					const Vec3   floor = base + T.Rotate(Vec3{ 0, 0, PasteFloor() });
					// the pieces: smaller and fewer as they're mashed
					if (!in.bits.empty()) {
						const double len = (std::min)(kChopLen, L::kMortarIn * L::kPasteK * 1.3);
						const double lh = LieHeight(in.bits.front(), len);
						const int    show = static_cast<int>(std::ceil(kMaxBits * (1.0 - Clamp(k, 0.0, 1.0)) - 0.01));
						DrawBits(in, len, show, [&](int j, int, double, double) {
							const double a = Hash(j + g_inPaster * 13, 31) * 6.283, rr = L::kMortarIn * L::kPasteK * 0.35 * std::sqrt(Hash(j + g_inPaster * 13, 32));
							// tipped in off the board: falling, one after another, then lying in the bowl
							const double ft = Clamp((g_fallT - 0.04 * j) / 0.4, 0.0, 1.0);
							const double drop = (1.0 - ft * ft) * 5.0;
							return floor + T.Rotate(Vec3{ std::cos(a) * rr * (0.4 + 0.6 * ft), std::sin(a) * rr * (0.4 + 0.6 * ft), lh * 0.5 * (1.0 - 0.5 * k) + 0.06 * (j % 3) + drop }); },
							[&](int j) { return T * RotZ(Hash(j + g_inPaster * 13, 33) * 6.283); }, 1.0 - 0.6 * Clamp(k, 0.0, 1.0));
					}
					// the paste, growing as it's mashed
					Heap(in, floor, L::kMortarIn * L::kPasteK * 0.9 * std::sqrt(Clamp(k * 1.8, 0.0, 1.0)), true, T);  // (plenty, early)
					if (g_hold == Hold::Paster && g_tipT > 0.6) {
						Scene::Hide(in.powder, true);
					}
				}
			}
			// ---- the green mortar: at home, or carried and tipping its juice into a dish; its pestle; the berries in it
			if (P.juicer >= 0) {
				Vec3 base = JuicerAt();
				Quat T{};
				if (g_hold == Hold::Juicer) {
					base = g_carry;
					if (g_overDish >= 0) {
						const Vec3   to = DishAt(g_overDish) - base;
						const double ang = std::atan2(to.y, to.x);
						T = RotZ(ang) * RotY(Smooth(g_tipT) * 1.7) * RotZ(-ang);
						base = base + Vec3{ 0, 0, 2.0 * g_tipT };
					}
				}
				Scene::Place(P.juicer, base, T, static_cast<float>(JuicerK()));
				// its pestle: in your hand crushing, leaning in the bowl, or laid by while the bowl's carried
				if (g_hold == Hold::Juicer) {
					LayAlong(P.muddler, JuicerAt() + Vec3{ 2.5, 4.0, 0.5 }, { 1.0, 0.3, 0.0 }, L::kPestleLen * 0.85);
				} else {
					const Vec3 off = g_muddleTip - (JuicerAt() + Vec3{ 0, 0, JuicerFloor() });
					const Vec3 dir = Vec3{ 0.2 + off.x * 0.06, 0.3 + off.y * 0.06, 1.0 }.Normalized();
					LayAlong(P.muddler, g_muddleTip + dir * (L::kPestleLen * 0.85 * 0.5), dir, L::kPestleLen * 0.85);
				}
				if (g_inJuicer >= 0) {
					auto&        in = g_ings[g_inJuicer];
					const double sq = in.squeezed;
					const Vec3   floor = base + T.Rotate(Vec3{ 0, 0, JuicerFloor() });
					// the berries, crushed smaller and flatter
					const Scene::Id b = in.whole >= 0 ? in.whole : in.standIn;
					if (b >= 0 && sq < 0.97) {
						if (in.whole >= 0) {
							const double len = 3.0 * (1.0 - 0.65 * sq);
							LayAlong(in.whole, floor + T.Rotate(Vec3{ 0, 0, LieHeight(in.whole, len) * 0.5 * (1.0 - 0.5 * sq) }), T.Rotate({ 1, 0.25, 0 }), len, 0.0);
						} else {
							Scene::Place(in.standIn, floor, T, static_cast<float>(0.9 * (1.0 - 0.5 * sq)));
							Scene::Stretch(in.standIn, 1.0f, 1.0f, static_cast<float>(1.0 - 0.6 * sq));
							Scene::Hide(in.standIn, false);
						}
					} else if (b >= 0) {
						Scene::Hide(b, true);
					}
					// their juice, pooling as they're crushed (tipping with the bowl, gone into the stream once it's over)
					if (in.pool >= 0) {
						const double tip = g_hold == Hold::Juicer ? Smooth(g_tipT) : 0.0;
						const double r = L::kJuicerR * (0.25 + 0.3 * sq) * (1.0 - 0.6 * tip);
						Scene::Hide(in.pool, sq < 0.04 || tip > 0.7);
						Scene::Place(in.pool, floor + T.Rotate(Vec3{ 0, 0, 0.05 + 0.25 * sq }), T, 1.0f);
						Scene::Stretch(in.pool, static_cast<float>(r), static_cast<float>(r), 1.0f);
						auto& lk = Scene::LookOf(in.pool);
						lk.lift[0] = in.colour[0], lk.lift[1] = in.colour[1], lk.lift[2] = in.colour[2], lk.lift[3] = 0.95f;
						lk.shadow = false;
						lk.unshadowed = true;
						lk.occludes = false;
						lk.fx[3] = 0.8f;
					}
				}
			}
			// ---- the ingredients: on the rack, carried, or done with
			for (int i = 0; i < static_cast<int>(g_ings.size()); ++i) {
				auto& in = g_ings[i];
				if (in.at == Ing::At::Rack || in.at == Ing::At::Held) {
					const Vec3 at = in.at == Ing::At::Held ? g_carry : RackAt(i);
					Lie        lie;
					// its own mesh, unless it can't be measured or nothing of it is drawn (a flower drawn by a shader
					// the lab doesn't have): then a stand-in
					if (in.standIn < 0 && (in.whole < 0 || !LieOf(in.whole, lie) || Scene::Drawn(in.whole) == 0)) {
						in.waited += 1.0 / 60.0;
						if (in.whole >= 0 && in.waited > 1.2 && !in.relaxed) {
							// nothing of it drawn: once more with its hidden parts and effect-shader parts drawn too
							spdlog::info("Lab: the {}: {} shows nothing ({}); trying it with its hidden and effect parts", in.name, in.meshes[in.tried], Scene::WhyNotDrawn(in.whole));
							Scene::Relax(in.whole);
							in.relaxed = true;
							in.waited = 0.0;
						} else if (in.whole < 0 || in.waited > 1.2) {
							// that mesh has nothing the lab can draw: the next that carries its name
							in.relaxed = false;
							if (in.whole >= 0) {
								spdlog::info("Lab: the {}: {} shows nothing, trying the next: {}", in.name, in.meshes[in.tried], Scene::WhyNotDrawn(in.whole));
							}
							Scene::Remove(in.whole);
							in.whole = -1;
							in.waited = 0.0;
							while (in.whole < 0 && ++in.tried < static_cast<int>(in.meshes.size())) {
								in.whole = Scene::Add(in.meshes[in.tried]);
							}
							if (in.whole < 0) {
								spdlog::warn("Lab: none of the {}'s {} meshes showed: a stand-in is used", in.name, in.meshes.size());
								in.standIn = Ours(in.Juice() ? "Berries" : in.Grinds() ? "Sprig" : "Powder");  // (berries: a cluster; a herb: a sprig)
							}
						}
					} else if (in.standIn < 0 && !in.kept && in.whole >= 0 && in.tried < static_cast<int>(in.meshes.size())) {
						in.kept = true;
						if (in.meshes[in.tried] != in.model) {
							Kit::KeepIngredientMesh(in.name, in.meshes[in.tried]);
						}
					}
					if (in.standIn >= 0) {
						// a little heap of it (or berries), in its own colour if it's a liquid
						Scene::Place(in.standIn, at, RotZ(i * 1.3), in.Juice() || in.Grinds() ? 1.0f : 1.6f);
						Scene::Stretch(in.standIn, 1.0f, 1.0f, in.Juice() || in.Grinds() ? 1.0f : 0.7f);
						Scene::Hide(in.standIn, false);
						auto& lk = Scene::LookOf(in.standIn);
						const float dk = in.Juice() ? 0.75f : 1.0f;  // (berries a shade darker than their juice)
						if (in.Grinds()) {
							// a sprig: green, touched with the colour it grinds to (a thistle's purple)
							lk.lift[0] = in.dust[0], lk.lift[1] = in.dust[1], lk.lift[2] = in.dust[2], lk.lift[3] = 0.25f;
						} else {
							lk.lift[0] = in.colour[0] * dk, lk.lift[1] = in.colour[1] * dk, lk.lift[2] = in.colour[2] * dk, lk.lift[3] = in.Liquid() ? 0.8f : 0.2f;
						}
					} else {
						LayAlong(in.whole, at + Vec3{ 0, 0, LieHeight(in.whole, 4.4) * 0.5 }, { 1, 0.15, 0 }, 4.4, 0.0);
					}
					Scene::Hide(in.powder, true);
				} else {
					if (in.at != Ing::At::Juicer) {
						Scene::Hide(in.standIn, true);  // (in the green mortar it's drawn there)
					}
					if (in.at != Ing::At::Mortar) {
						Scene::Hide(in.cloves, true);
					}
					if ((in.at == Ing::At::Dish || in.at == Ing::At::Board || in.at == Ing::At::Paster) && !in.ready && !in.Juice()) {
						Scene::Hide(in.whole, true);
					}
					if (in.at != Ing::At::Board && in.at != Ing::At::Paster) {
						for (auto id : in.bits) {
							Scene::Hide(id, true);
						}
						for (auto id : in.cores) {
							Scene::Hide(id, true);
						}
					}
				}
			}
			// ---- the dishes, and the powder in each; the held one carried and tipping over the flask
			for (int d = 0; d < static_cast<int>(P.dishes.size()); ++d) {
				const auto id = P.dishes[d];
				const bool held = g_hold == Hold::Dish && g_held == d;
				Vec3       base = held ? g_carry : DishAt(d);
				Quat       T{};
				if (held) {
					const Vec3   to = MouthAt() - base;
					const double ang = std::atan2(to.y, to.x);
					T = RotZ(ang) * RotY(Smooth(g_pourT) * 1.5) * RotZ(-ang);
				}
				const bool ready = d < static_cast<int>(P.readyDish.size()) && P.readyDish[d];
				if (Game(Kit::Role::Dish) || ready) {
					Pose p;
					if (FitBox(id, ready ? Kit::Mesh{} : Kit::Get(Kit::Role::Dish), DishAt(d), { 2 * L::kDishR + (ready ? 0.6 : 0.0), 2 * L::kDishR + (ready ? 0.6 : 0.0), 0.0 }, 0.0, false, p)) {
						p.pos = base + T.Rotate(p.pos - DishAt(d));
						p.q = T * p.q;
						Apply(id, p);
						// a ready bowl's contents: the same, shrunk toward the bowl's floor as they're poured
						if (const int i = IngInDish(d); ready && i >= 0 && g_ings[i].contents >= 0) {
							const double k = std::sqrt(Clamp(g_ings[i].left / kDishFull, 0.0, 1.0));
							if (k < 0.08) {
								Scene::Hide(g_ings[i].contents, true);
							} else {
								Pose c = p;
								c.pos = base + (p.pos - base) * k;
								c.s = static_cast<float>(p.s * k);
								Apply(g_ings[i].contents, c);
							}
						}
					}
				} else {
					Scene::Place(id, base, T, 1.0f);
				}
				if (const int i = IngInDish(d); i >= 0) {
					auto&        in = g_ings[i];
					Vec3         bmn, bmx;
					const double full = Clamp(in.left / kDishFull, 0.0, 1.0);
					const double dh = DishHeight(id);
					if (false && in.Juice() && in.squeezed < 0.97 && (in.whole >= 0 || in.standIn >= 0)) {
						// the berries in the dish, pressed smaller as their juice runs out round them
						const double sq = in.squeezed + (g_hold == Hold::Squeeze && g_held == d ? 0.04 * std::sin(g_clock * 18.0) : 0.0);
						if (in.whole >= 0) {
							const double len = 2.8 * (1.0 - 0.65 * sq);
							LayAlong(in.whole, base + T.Rotate(Vec3{ 0, 0, dh * 0.25 + LieHeight(in.whole, len) * 0.5 }), T.Rotate({ 1, 0.25, 0 }), len, 0.0);
						} else {
							const double k = 1.0 - 0.6 * sq;
							Scene::Place(in.standIn, base + T.Rotate(Vec3{ 0, 0, dh * 0.22 }), T, static_cast<float>(0.75 * k));
							Scene::Stretch(in.standIn, 1.0f, 1.0f, static_cast<float>(1.0 - 0.5 * sq));  // (squashed flat)
							Scene::Hide(in.standIn, false);
						}
					} else if (in.Juice()) {
						Scene::Hide(in.whole, true);
						Scene::Hide(in.standIn, true);
					}
					if (in.ready && !held && (Scene::Drawn(id) == 0 || !Scene::Bounds(id, bmn, bmx))) {
						// its bowl shows nothing: once more with its hidden and effect parts drawn too; then a dish of ours
						in.waited += 1.0 / 60.0;
						if (in.waited > 1.2 && !in.relaxed) {
							spdlog::info("Lab: the {}'s bowl shows nothing ({}); trying it with its hidden and effect parts", in.name, Scene::WhyNotDrawn(id));
							Scene::Relax(id);
							Scene::Relax(in.contents);
							in.relaxed = true;
						} else if (in.waited > 3.5) {
							spdlog::warn("Lab: the {}'s bowl still shows nothing ({}): set out in a dish instead", in.name, Scene::WhyNotDrawn(id));
							Scene::Hide(id, true);
							Scene::Remove(in.contents);
							in.contents = -1;
							P.dishes[d] = KitAdd(Kit::Role::Dish);
							P.readyDish[d] = false;
							in.ready = false;
							if (!Game(Kit::Role::Dish)) {
								Scene::Place(P.dishes[d], DishAt(d), {}, 1.0f);
							}
						}
					} else if (in.ready) {
						in.waited = 0.0;
					}
					if (in.ready) {
						// its own bowl, its own powder in it, as it comes
						Scene::Hide(in.powder, true);
						Scene::Hide(in.standIn, true);
						if (in.contents < 0 && full < 0.02 && !held) {
							// poured out, and its contents can't be drawn apart: an empty dish in its place
							P.dishes[d] = KitAdd(Kit::Role::Dish);
							P.readyDish[d] = false;
							Scene::Hide(in.whole, true);
							in.ready = false;
							if (!Game(Kit::Role::Dish)) {
								Scene::Place(P.dishes[d], DishAt(d), {}, 1.0f);
							}
						}
					} else if (in.egg) {
						Scene::Hide(in.powder, true);
						Scene::Hide(in.pool, true);
						DrawEgg(in, d, base, T, dh, full, held);
					} else if (in.Liquid()) {
						// a pool inside the bowl: a bowl narrows to its floor, so the lower it sits the smaller it is. Tipped,
						// it tips with the dish (a level pool would cut out through its side or its foot), runs toward the
						// lip and narrows, and once it's well over it's all in the stream
						Scene::Hide(in.powder, true);
						if (in.pool >= 0) {
							const double tip = held ? Smooth(g_pourT) : 0.0;
							const double z = dh * (0.22 + 0.33 * full) * (1.0 - 0.3 * tip);
							const double r = L::kDishR * (0.42 + 0.3 * (z / dh)) * (1.0 - 0.6 * tip);
							Scene::Hide(in.pool, full < 0.02 || tip > 0.7);
							Scene::Place(in.pool, base + T.Rotate(Vec3{ 0, 0, z }), T * RotZ(g_clock * 0.2), 1.0f);
							Scene::Stretch(in.pool, static_cast<float>(r), static_cast<float>(r), 1.0f);
							auto& lk = Scene::LookOf(in.pool);
							lk.lift[0] = in.colour[0], lk.lift[1] = in.colour[1], lk.lift[2] = in.colour[2], lk.lift[3] = 0.95f;
							lk.shadow = false;
							lk.unshadowed = true;
							lk.occludes = false;
							lk.fx[3] = 0.8f;  // wet
						}
					} else {
						// on the bowl's floor, inside its sloping sides
						// tipped with the dish, kept to the bowl's floor (a bowl narrows to it: a wider heap would show through
						// its side when it's tipped), smaller while it's tipped
						const double tipK = held ? 1.0 - 0.4 * Smooth(g_pourT) : 1.0;
						Heap(in, base + T.Rotate(Vec3{ 0, 0, dh * 0.24 }), L::kDishR * 0.42 * std::sqrt(full) * tipK, g_flask->At(i).Paste() || in.paste || in.Chops(), T);
					}
				}
			}
			// ---- the fire: the brazier's pan at its notch, the coals in it (glowing as they burn), the charcoal waiting
			// in its dish, the bellows, the candle's flame and the taper
			const double fl = g_brazier.Flame();
			const double glow = g_brazier.Glow();
			Scene::Hide(P.pan, true);  // (the coals lie in the game's burner)
			Scene::Hide(P.post, true);
			auto lumpPose = [&](Scene::Id a_id, const Vec3& a_at, double a_turn, double a_size) {
				if (a_id < 0) {
					return;
				}
				Pose p;
				if (FitBox(a_id, Kit::Mesh{}, a_at, { a_size, a_size, 0.0 }, a_turn, false, p)) {
					Apply(a_id, p);
				}
			};
			{
				// in the pan, a ring of lumps on the bottom and one on top
				static const double kSlots[hb::Brazier::kMaxCoals][3] = {
					{ -0.7, -0.4, 0.0 }, { 0.75, -0.3, 0.0 }, { 0.0, 0.8, 0.0 }, { 0.05, -0.95, 0.0 }, { -0.85, 0.55, 0.0 }, { 0.1, 0.0, 0.35 }
				};
				const int    n = g_brazier.Coals();
				const double burning = g_brazier.Burning();
				for (int k = 0; k < static_cast<int>(P.coals.size()); ++k) {
					const auto id = P.coals[k];
					if (k >= n) {
						Scene::Hide(id, true);
						continue;
					}
					// the first lumps in are the ones burning; the last of those part burnt away (smaller)
					const double left = Clamp(burning - k, 0.0, 1.0);
					const bool   alight = g_brazier.Lit() && left > 0.0;
					const double size = alight ? 0.62 * (0.55 + 0.45 * left) : 0.62;
					const Vec3   at = PanAt() + Vec3{ kSlots[k][0] * 0.55, kSlots[k][1] * 0.55, 0.05 + kSlots[k][2] * 0.6 };
					lumpPose(id, at, k * 1.3, size);
					auto& lk = Scene::LookOf(id);
					const double flick = 0.85 + 0.15 * std::sin(g_clock * (3.0 + k) + k * 1.7);
					const double e = alight ? Clamp(glow, 0.0, 1.4) * flick * (0.6 + 0.4 * left) : 0.0;
					lk.emissive[0] = static_cast<float>(1.6 * e);
					lk.emissive[1] = static_cast<float>(0.42 * e);
					lk.emissive[2] = static_cast<float>(0.08 * e);
					// burnt lumps grey over with ash
					const float ash = static_cast<float>(alight ? 0.25 * (1.0 - left) : 0.0);
					CoalLook(id);
					lk.lift[3] += ash;
				}
				// the charcoal waiting in its dish
				// (heaped up out of the bowl, so they show over its rim)
				static const double kHeap[6][3] = { { 0, 0, 0.2 }, { 0.95, 0.35, 0.15 }, { -0.9, 0.45, 0.15 }, { 0.25, -0.95, 0.15 }, { 0.15, 0.3, 0.85 }, { -0.45, -0.55, 0.75 } };
				for (int k = 0; k < static_cast<int>(P.coalHeap.size()); ++k) {
					lumpPose(P.coalHeap[k], CoalsAt() + Vec3{ kHeap[k][0], kHeap[k][1], 0.3 + kHeap[k][2] }, k * 2.1, 1.45);
					CoalLook(P.coalHeap[k]);
				}
				if (g_hold == Hold::Coal) {
					lumpPose(P.coalCarry, g_carry, 0.4, 1.4);
					CoalLook(P.coalCarry);
				} else {
					Scene::Hide(P.coalCarry, true);
				}
			}
			if (glow > 0.03) {
				const Vec3 fz = CoalTopAt();
				const int  licks = 2 + static_cast<int>(glow * 3.0);
				for (int k = 0; k < licks; ++k) {
					const float c[4] = { 1, 1, 1, static_cast<float>(Clamp(glow * 1.2, 0.0, 1.0)) };
					const double a = Hash(k, 5) * 6.283, r = Hash(k, 6) * L::kPanR * 0.6;
					sp.push_back(Sprite(fz + Vec3{ std::cos(a) * r, std::sin(a) * r, 0.1 }, static_cast<float>(0.2 + 0.4 * glow * (0.7 + 0.3 * Hash(k, 3))),
						c, Render3D::Sprite::Kind::Flame, 3.0f + k * 1.7f, 1.8f));
				}
				const float g[4] = { 1.0f, 0.42f, 0.1f, static_cast<float>(0.25 * glow) };
				sp.push_back(Sprite(fz + Vec3{ 0, 0, 0.4 }, static_cast<float>(2.4 + 2.0 * glow), g, Render3D::Sprite::Kind::Glow));
				Scene::SetFire(fz + Vec3{ 0, 0, 0.6 }, static_cast<float>(0.3 + 0.55 * glow));
				// a pump of the bellows: the air up through the grate's holes, sparks rising off the coals
				if (g_clock - g_pumpT < 0.5 && Hash(static_cast<int>(g_clock * 30.0), 21) < 0.5) {
					const int   h = static_cast<int>(g_clock * 30.0);
					const float ec[4] = { 1.0f, 0.6f, 0.18f, 1.0f };
					const double a = Hash(h, 22) * 6.283, r = Hash(h, 23) * L::kPanR * 0.7;
					Spray(PanAt() + Vec3{ std::cos(a) * r, std::sin(a) * r, 0.2 }, 1, ec, 0.4, 2.6, 0.035f, -4.0, false, Render3D::Sprite::Kind::Ember, 1.0);
				}
				if (Hash(static_cast<int>(g_clock * 7.0), 9) < 0.15 * glow) {
					const float ec[4] = { 1.0f, 0.55f, 0.15f, 1.0f };
					Spray(fz + Vec3{ (Hash(static_cast<int>(g_clock * 7.0), 10) - 0.5) * 2.0, 0, 0.2 }, 1, ec, 0.3, 1.6, 0.04f, -5.0, false, Render3D::Sprite::Kind::Ember, 1.2);
				}
			} else {
				Scene::SetFire(CoalTopAt(), 0.0f);
			}
			Scene::SetHaze(CoalTopAt() + Vec3{ 0, 0, 1.5 }, static_cast<float>(fl * 0.4));
			// the bellows: the top board hinged open, squeezed shut by a pump and easing back
			{
				const Quat   yaw = RotZ(BellowsYaw());
				const double since = g_clock - g_pumpT;
				const double squeeze = since < 0.15 ? Smooth(since / 0.15) : since < 0.8 ? 1.0 - Smooth((since - 0.15) / 0.65) : 0.0;
				const double open = 0.21 - 0.17 * squeeze;
				const Vec3   hinge = BellowsAt() + yaw.Rotate(Vec3{ -1.0, 0, 0.18 });
				Scene::Place(P.bellowsTop, hinge, yaw * RotY(open), 1.0f);
				Scene::Place(P.bellowsLeather, hinge, yaw, 1.0f);
				Scene::Stretch(P.bellowsLeather, 1.0f, 1.0f, static_cast<float>((std::max)(0.05, 5.0 * std::sin(open))));
			}
			// the candle's flame, always lit
			{
				int k = 0;
				for (const auto& cf : CandleFlames()) {
					const float c[4] = { 1, 1, 1, 0.9f };
					sp.push_back(Sprite(cf + Vec3{ 0, 0, 0.12 }, 0.36f, c, Render3D::Sprite::Kind::Flame, 7.0f + 3.1f * k, 2.2f));
					const float g[4] = { 1.0f, 0.6f, 0.25f, 0.2f };
					sp.push_back(Sprite(cf + Vec3{ 0, 0, 0.35 }, 2.0f, g, Render3D::Sprite::Kind::Glow));
					++k;
				}
			}
			// the taper: lying by the candle, or held by its end (lit at the candle)
			{
				Vec3 tip;
				Quat q;
				if (g_hold == Hold::Taper) {
					q = TaperHeldQ();
					tip = g_carry;
				} else {
					q = RotZ(0.28);
					tip = TaperRestTip();
				}
				Scene::Place(P.taper, tip - q.Rotate(Vec3{ kTaperLen, 0, 0 }), q, 1.0f);
				if (g_taperLit && g_hold == Hold::Taper) {
					const float c[4] = { 1, 1, 1, 0.95f };
					sp.push_back(Sprite(tip + Vec3{ 0, 0, 0.15 }, 0.2f, c, Render3D::Sprite::Kind::Flame, 11.0f, 2.0f));
				}
			}
			// a fire spell cast at the coals: a jet of flame from your hand to the pan
			if (g_castT >= 0.0 && g_clock - g_castT < 0.9) {
				const double t = g_clock - g_castT;
				const Vec3   from = PanAt() + Vec3{ -6.0, -16.0, 9.0 }, to = CoalTopAt();
				const double reach = Clamp(t / 0.45, 0.0, 1.0), fade = t > 0.6 ? 1.0 - (t - 0.6) / 0.3 : 1.0;
				for (int k = 0; k < 14; ++k) {
					const double u = std::fmod(k / 14.0 + t * 2.2, 1.0) * reach;
					const Vec3   p = from + (to - from) * u + Vec3{ (Hash(k, 21) - 0.5) * 0.6, (Hash(k, 22) - 0.5) * 0.6, (Hash(k, 23) - 0.5) * 0.6 };
					const float  c[4] = { 1, 1, 1, static_cast<float>(0.9 * fade) };
					sp.push_back(Sprite(p, static_cast<float>(0.5 + 0.6 * u), c, Render3D::Sprite::Kind::Flame, 13.0f + k, 1.3f));
				}
			}
			// ---- the flask: glass; the water in it, coloured as the powders go in and steep
			if (P.appWater >= 0) {
				const double z = LiquidZ();
				const double dz = z - L::kBulbZ;
				const double r = L::kBulbR * std::sqrt((std::max)(0.02, 1.0 - (dz / L::kBulbRz) * (dz / L::kBulbRz))) - 0.15;
				const double tmp = g_flask->Temp();
				// the water takes the colours of what's gone into it (each ingredient's own: its powder's, its juice's),
				// deepening as it steeps; distilling, it turns to the potion's own colour (a poison's green, a resist's
				// element, a restore's red, blue or green)
				double mixc[3]{}, wsum = 0.0, amount = 0.0;
				for (int i = 0; i < g_flask->Count() && i < static_cast<int>(g_ings.size()); ++i) {
					const auto&  r = g_flask->At(i);
					const double w = r.dissolved * (std::min)(r.dosed, 1.5);
					const float* c3 = g_ings[i].Liquid() ? g_ings[i].colour : g_ings[i].dust;
					for (int c = 0; c < 3; ++c) {
						mixc[c] += c3[c] * w;
					}
					wsum += w;
					amount += w;
				}
				const float water[3] = { 0.42f, 0.52f, 0.56f };  // (clear water: dark, mostly the glass's)
				float       steep[3];
				for (int c = 0; c < 3; ++c) {
					steep[c] = static_cast<float>(wsum > 0.0 ? mixc[c] / wsum : water[c]);
				}
				const double k = Clamp(amount / (std::max)(1, g_flask->Count()) * (0.45 + 0.55 * g_flask->Steeped()), 0.0, 1.0);
				const double turn = g_flask->Distilling() || g_flask->Run() > 0.0 ? Smooth(Clamp(g_flask->Run() / 0.5, 0.0, 1.0) * 0.85 + 0.15) : 0.0;
				// the game's water in the flask (and the bulb by it), coloured so, down to its level as it boils off
				auto& lk = Scene::LookOf(P.appWater);
				for (int c = 0; c < 3; ++c) {
					const double brew = water[c] + (steep[c] - water[c]) * k;  // the ingredients in the water
					lk.lift[c] = static_cast<float>(brew + (g_brew.colour[c] - brew) * turn);
				}
				lk.lift[3] = 0.85f;
				lk.alpha = 0.82f;  // (a little clear: the glass's far side faintly through it)
				lk.shadow = false;
				lk.occludes = false;
				std::memset(lk.clips, 0, sizeof(lk.clips));
				lk.clips[0][2] = 1.0f, lk.clips[0][3] = static_cast<float>(z);
				lk.fx2[0] = static_cast<float>(Clamp((tmp - 0.4) * 1.8, 0.0, 1.0));
				// the distillate in the retort: gathering as it runs, the potion's colour
				if (P.appDrip >= 0) {
					const double run = Clamp(g_flask->Run() / hb::Flask::kTails, 0.0, 1.0);
					Scene::Hide(P.appDrip, run < 0.01);
					auto& dl = Scene::LookOf(P.appDrip);
					for (int c = 0; c < 3; ++c) {
						dl.lift[c] = g_brew.colour[c];
					}
					dl.lift[3] = 0.85f;
					dl.shadow = false;
					dl.occludes = false;
					std::memset(dl.clips, 0, sizeof(dl.clips));
					dl.clips[0][2] = 1.0f;
					dl.clips[0][3] = static_cast<float>(L::kRetortLo + (L::kRetortHi - L::kRetortLo) * (0.15 + 0.85 * run));
				}
				// bubbles: a few small ones at a simmer, a roil at the boil
				if (g_flask->Bubbling()) {
					const int n = g_flask->Boiling() ? 14 : 6;
					for (int b = 0; b < n; ++b) {
						const double p = std::fmod(t * (0.8 + 0.6 * Hash(b, 11)) + Hash(b, 12), 1.0);
						const double a = Hash(b, 13) * 2 * kPi, rr = Hash(b, 14) * r * 0.8;
						const float  c[4] = { 0.95f, 0.95f, 0.95f, static_cast<float>(0.7 * (1.0 - p * p)) };
						sp.push_back(Sprite({ L::kFlaskX + std::cos(a) * rr, L::kFlaskY + std::sin(a) * rr, z + 0.02 }, static_cast<float>(0.08 + 0.22 * p * (g_flask->Boiling() ? 1.6 : 1.0)),
							c, Render3D::Sprite::Kind::Bubble));
					}
				}
				// steam: out of the open neck at the boil (the head lifted), or a haze inside the glass with it on
				if (tmp > 0.7) {
					const double s = Clamp((tmp - 0.7) / 0.2, 0.0, 1.0);
					for (int k2 = 0; k2 < 6; ++k2) {
						const double p = std::fmod(t * 0.35 + k2 / 6.0, 1.0);
						const Vec3   at = g_head < 0.5 ? MouthAt() + Vec3{ std::sin(t * 0.7 + k2) * p * 1.5, 0.0, p * 9.0 } :
						                                 Vec3{ L::kFlaskX + std::sin(t + k2) * 1.5, L::kFlaskY, z + 0.8 + p * 3.0 };
						const float  c[4] = { 0.92f, 0.92f, 0.92f, static_cast<float>(0.16 * s * (1.0 - p)) };
						sp.push_back(Sprite(at, static_cast<float>((g_head < 0.5 ? 0.8 : 0.5) + p * 2.0), c, Render3D::Sprite::Kind::Smoke, k2 * 2.3f));
					}
				}
			}
			// ---- the flask's stopper: in its top, or lying on the plinth beside it; the burner's air vent; the coals' glow
			{
				// (in the mouth: half pushed in; out: lying on its side on the base)
				const double k = Smooth(g_head);
				const Vec3   rest = StopperRest() + Vec3{ 0, 0, 0.6 }, seat = MouthAt() + Vec3{ 0, 0, -0.5 };
				const Vec3   at = rest * (1.0 - k) + seat * k + Vec3{ 0, 0, std::sin(k * kPi) * 3.0 };
				if (g_hold == Hold::Stopper) {
					Scene::Place(P.stopper, g_carry, {}, 1.0f);  // (carried upright, ready to push in)
				} else {
					Scene::Place(P.stopper, at, Quat::Nlerp(RotZ(0.4) * RotY(kPi * 0.5) * Quat{}, Quat{}, k), 1.0f);
				}
				Scene::Place(P.damper, HandleAt(), RotZ(kDamperA), 1.0f);
				// the coals' grate, the coals on it; under it, their glow through its holes (brighter as the air's blown)
				Scene::Place(P.grate, PanAt() - Vec3{ 0, 0, kGrateT }, {}, 1.0f);
				Scene::Place(P.grateGlow, PanAt() - Vec3{ 0, 0, kGrateT + 0.3 }, {}, 1.0f);
				{
					const double gw = g_brazier.Lit() ? Clamp(g_brazier.Glow(), 0.0, 1.5) : 0.0;
					const double pumped = Clamp(1.0 - (g_clock - g_pumpT) / 0.9, 0.0, 1.0);
					const double e = gw * (0.75 + 0.25 * std::sin(g_clock * 5.3)) * (1.0 + 0.8 * pumped);
					auto& lg = Scene::LookOf(P.grateGlow);
					lg.emissive[0] = static_cast<float>(2.4 * e), lg.emissive[1] = static_cast<float>(0.7 * e), lg.emissive[2] = static_cast<float>(0.12 * e);
					Scene::Hide(P.grateGlow, gw <= 0.01);
				}
				Scene::Hide(P.appGlow, !g_brazier.Lit() || g_brazier.Glow() < 0.15);
			}
			// ---- the vial: under the spout or aside (stood up to the vial's height); its cork lying by
			Scene::Hide(P.cork, g_phase == Phase::Result);
			if (g_corkIn >= 0.0) {
				const double k = Smooth((g_clock - g_corkIn) / 0.35);
				Scene::Place(P.cork, g_vialAt + Vec3{ 0, 0, L::kVialH + 0.9 - 0.55 * k }, {}, 1.0f);  // (pushed down into its neck)
				if (g_clock - g_corkIn > 0.55 && g_phase == Phase::Brewing) {
					Post(Act::Stopper);
				}
			} else if (g_hold == Hold::Cork) {
				Scene::Place(P.cork, g_carry, {}, 1.0f);
			} else {
				Scene::Place(P.cork, CorkAt(), RotY(kPi * 0.5) * RotZ(0.3), 1.0f);
			}
			if (g_phase != Phase::Result && P.vialPotion) {
				// the potion's own bottle: its glass as it is and its liquid filled up inside it to the level (cut flat
				// across, the surface the brew's colour); or, in one piece, empty glass above the level and the bottle
				// below. Its own cork is left off (the finished potion wears it).
				Scene::Hide(P.vial, true);
				Scene::Hide(P.vialCollar, true);
				Scene::Hide(P.vialLiquid, true);
				LiquidColour();
				Pose p;
				if (P.potState == 0) {
					// measured, and with parts to sort: else (its parts all came hidden, as some setups load a potion's
					// mesh) once more with its hidden parts drawn too; then our own vial
					Vec3 mn, mx;
					if (Scene::Bounds(P.potGlass, mn, mx) && !Scene::ShapeBoxes(P.potGlass).empty()) {
						SortPotionVial();
					} else {
						P.potWait += 1.0 / 60.0;
						if (!P.potRelaxed && P.potWait > 0.5) {
							spdlog::info("Lab: the potion's own bottle {} shows nothing ({}); trying it with its hidden parts", P.potModel, Scene::WhyNotDrawn(P.potGlass));
							Scene::Relax(P.potGlass);
							P.potRelaxed = true;
							P.potWait = 0.0;
						} else if (P.potRelaxed && P.potWait > 1.5) {
							spdlog::warn("Lab: the potion's own bottle {} still shows nothing: using ours", P.potModel);
							Scene::Remove(P.potGlass);
							P.potGlass = -1;
							P.vialPotion = false;
						}
					}
				} else if (FitBox(P.potGlass, Kit::Mesh{}, g_vialAt, { 0.0, 0.0, L::kVialH }, 0.4, false, p)) {
					P.potScale = p.s;
					Apply(P.potGlass, p);
					// a clean heart fills it to about four fifths
					const double fill = Clamp(g_flask->InVial() / (hb::Flask::kTails - hb::Flask::kHeads) * 0.95, 0.0, 0.95);  // (a tenth fuller)
					const double cloud = g_flask->InVial() > 0.0 ? Clamp(g_flask->CutInVial() / g_flask->InVial() * 2.5, 0.0, 1.0) : 0.0;
					Vec3         gmn, gmx;
					Scene::Bounds(P.potGlass, gmn, gmx);
					const double base = p.pos.z + gmn.z * p.s;  // (the glass's bottom on the bench)
					const double z0 = p.pos.z + P.potLiqLo * p.s, z1 = p.pos.z + P.potLiqHi * p.s;
					const float  level = static_cast<float>(z0 + (z1 - z0) * fill);
					(void)base;
					auto& gl = Scene::LookOf(P.potGlass);
					std::memset(gl.clips, 0, sizeof(gl.clips));
					gl.shadow = false;
					gl.occludes = false;
					if (P.potState == 2) {
						gl.alpha = 0.32f;  // empty glass above the level: its colour left out, what's behind it shows
						gl.lift[0] = 0.78f, gl.lift[1] = 0.82f, gl.lift[2] = 0.84f, gl.lift[3] = 0.7f;
					} else {
						gl.alpha = 1.0f;  // (its own glass, see-through as its maker made it)
						gl.lift[3] = 0.0f;
					}
					const bool any = fill >= 0.015 && P.potFill >= 0;
					if (any) {
						if (P.potState == 2) {
							gl.clips[0][2] = -1.0f, gl.clips[0][3] = -level;  // (below the level: the bottle's own)
						}
						Apply(P.potFill, p);
						auto& fl = Scene::LookOf(P.potFill);
						std::memset(fl.clips, 0, sizeof(fl.clips));
						fl.clips[0][2] = 1.0f, fl.clips[0][3] = level;
						if (P.potState == 1) {
							// the liquid's surface, flat across it at the level, a shade darker than the brew
							for (int c = 0; c < 3; ++c) {
								fl.flesh[c] = static_cast<float>((g_brew.colour[c] + (0.8 - g_brew.colour[c]) * cloud * 0.6) * 0.7);
							}
							fl.flesh[3] = 1.0f;
						} else {
							fl.flesh[3] = 0.0f;
						}
						fl.lift[0] = fl.lift[1] = fl.lift[2] = 0.8f;
						fl.lift[3] = static_cast<float>(cloud * 0.35);  // muddied by the cloudy runs let in
						fl.shadow = false;
						fl.occludes = false;
					} else if (P.potState == 1 && P.potFill >= 0 && !Scene::Skin(P.potFill)) {
						// (drawn, but cut away entirely, so its texture's known: the brew's colour is read from it)
						Apply(P.potFill, p);
						Scene::Hide(P.potFill, false);
						auto& fl = Scene::LookOf(P.potFill);
						std::memset(fl.clips, 0, sizeof(fl.clips));
						fl.clips[0][2] = 1.0f, fl.clips[0][3] = -1.0e6f;
						fl.shadow = false;
						fl.occludes = false;
					} else {
						Scene::Hide(P.potFill, true);
					}
				}
			} else if (g_phase != Phase::Result) {
				Pose p, vialPose;
				bool vialPlaced = false;
				if (FitBox(P.vial, Kit::Get(Kit::Role::Vial), g_vialAt, { 0.0, 0.0, L::kVialH }, 0.4, false, p)) {
					Apply(P.vial, p);
					vialPose = p;
					vialPlaced = true;
					if (!Game(Kit::Role::Vial)) {
						Apply(P.vialCollar, p);
					}
					auto& vl = Scene::LookOf(P.vial);
					vl.alpha = 0.38f;  // glass: what's in it shows
					vl.shadow = false;
					vl.occludes = false;
				}
				// what's in it: the inside of its body filled to the level (one of its fill steps), clear or clouded by
				// what's been let in
				{
					const double fill = Clamp(g_flask->InVial() / (hb::Flask::kTails - hb::Flask::kHeads) * 1.1, 0.0, 1.0);  // (a tenth fuller)
					const int    level = fill < 0.02 || Game(Kit::Role::Vial) ? 0 : std::clamp(static_cast<int>(std::lround(fill * 16.0)), 1, 16);
					if (level != P.vialLevel) {
						Scene::Remove(P.vialLiquid);
						P.vialLiquid = level ? Ours(fmt::format("VialLiquid{:02}", level).c_str()) : -1;
						P.vialLevel = level;
					}
					if (P.vialLiquid >= 0 && vialPlaced) {
						Apply(P.vialLiquid, vialPose);
						const double cloud = g_flask->InVial() > 0.0 ? Clamp(g_flask->CutInVial() / g_flask->InVial() * 2.5, 0.0, 1.0) : 0.0;
						auto&        ll = Scene::LookOf(P.vialLiquid);
						for (int c = 0; c < 3; ++c) {
							ll.lift[c] = static_cast<float>(g_brew.colour[c] + (0.8 - g_brew.colour[c]) * cloud * 0.6);
						}
						ll.lift[3] = 0.95f;
						ll.alpha = static_cast<float>(0.75 + 0.2 * cloud);
						ll.shadow = false;
						ll.unshadowed = true;
						ll.occludes = false;
					} else if (P.vialLiquid >= 0) {
						Scene::Hide(P.vialLiquid, true);
					}
				}

			}
			// ---- the grains: powder, drops
			for (const auto& g : g_grains) {
				Render3D::Sprite s = Sprite(g.p, g.size, g.col, g.kind, static_cast<float>(&g - g_grains.data()) * 0.7f);
				const double     k = g.age / (std::max)(0.01, g.life);
				s.color[3] *= static_cast<float>(1.0 - k * k);
				sp.push_back(s);
			}
			// ---- the result, once stoppered
			if (g_phase == Phase::Result) {
				for (auto& in : g_ings) {
					Scene::Hide(in.powder, true);
					Scene::Hide(in.whole, true);
					Scene::Hide(in.pool, true);
					Scene::Hide(in.standIn, true);
					Scene::Hide(in.yolk, true);
					Scene::Hide(in.white, true);
					Scene::Hide(in.shellA, true);
					Scene::Hide(in.shellB, true);
					for (auto id : in.bits) {
						Scene::Hide(id, true);
					}
					for (auto id : in.cores) {
						Scene::Hide(id, true);
					}
				}
				Scene::Hide(P.knife, true);
			}
			Scene::SetSprites(std::move(sp));
		}

		// ---------------------------------------------------------------- the menu's buttons, and the keys
		void ProcessActs()
		{
			std::vector<Act> acts;
			{
				std::lock_guard lk(g_actMtx);
				acts.swap(g_acts);
			}
			for (const auto act : acts) {
				switch (act) {
				case Act::ByHand:
					if (g_phase == Phase::Ask) {
						g_phase = Phase::Brewing;
						Audio::Play({ "ui_equip", 0.8f });
						spdlog::info("Brewing {} by hand", g_brew.name);
					}
					break;
				case Act::Quick:
					if (g_phase == Phase::Ask && g_batch > 1) {
						g_batch = std::clamp(g_batch, 1, Potions::MaxBatch(g_brew));
						Potions::TakeBatch(g_brew, g_batch - 1);
						Potions::GiveExtraPlain(g_brew, g_batch - 1);
						Potions::AwardXp(g_brew, g_batch - 1.0);  // (each extra one as the game gives)
					}
					spdlog::info("Quick Brew: the game's own {}{}", g_brew.name, g_batch > 1 ? fmt::format(" x{}", g_batch) : std::string());
					GiveCraftNote(g_brew.name, g_batch);
					CloseLab();
					return;
				case Act::Abandon:
					if (g_phase == Phase::Brewing) {
						g_confirm = true;
					}
					break;
				case Act::AbandonYes:
					spdlog::info("Stopped brewing: the game's own {} is kept", g_brew.name);
					GiveCraftNote(g_brew.name, 1);
					CloseLab();
					return;
				case Act::AbandonNo:
					g_confirm = false;
					break;
				case Act::Stopper:
					Serve();
					break;
				case Act::CastFire:
					CastFire();
					break;
				case Act::Done:
					CloseLab();
					return;
				case Act::Help:
					g_help = !g_help;
					break;
				case Act::Mute:
					g_soundBox = !g_soundBox;
					g_help = false;
					if (!g_soundBox) {
						Config::Save();
					}
					break;
				}
			}
		}

		void HandleKeys()
		{
			for (int key : Overlay::TakeKeys()) {
				if (key == 0x01) {  // Esc
					if (g_soundBox) {
						g_soundBox = false;
						Config::Save();
					} else if (g_help) {
						g_help = false;
					} else if (g_confirm) {
						g_confirm = false;
					} else if (g_hold != Hold::None) {
						Cancel();
					} else if (g_phase == Phase::Ask) {
						Post(Act::Quick);
					} else if (g_phase == Phase::Result) {
						Post(Act::Done);
					} else if (g_phase == Phase::Brewing) {
						g_confirm = true;
					}
				} else if (key == 0x0F) {  // Tab
					if (g_phase == Phase::Brewing) {
						g_confirm = !g_confirm;
					} else if (g_phase == Phase::Ask) {
						Post(Act::Quick);
					} else if (g_phase == Phase::Result) {
						Post(Act::Done);
					}
				} else if ((key == 0xCB || key == 0xCD) && g_phase == Phase::Ask) {  // Left, Right: how many at once
					g_batch = std::clamp(g_batch + (key == 0xCD ? 1 : -1), 1, g_batchMax);
				} else if (key == 0x12 || key == 0x1C) {  // E, Enter
					if (g_phase == Phase::Ask) {
						Post(Act::ByHand);
					} else if (g_phase == Phase::Result) {
						Post(Act::Done);
					} else if (g_confirm) {
						Post(Act::AbandonYes);
					}
				} else if (key == 0x23) {  // H
					g_help = !g_help;
				} else if (key == Overlay::kPadPumpKey) {  // the controller's left shoulder: a pump of the bellows
					if (g_phase == Phase::Brewing && g_hold == Hold::None) {
						PumpBellows();
					}
				} else if (key == 0x32 || key == Overlay::kPadSoundKey) {  // M: the sound panel
					g_soundBox = !g_soundBox;
					g_help = false;
					if (!g_soundBox) {
						Config::Save();
					}
				}
			}
		}

		// ---------------------------------------------------------------- the interface
		std::string GrindWord(double a_target) { return a_target < 0.45 ? Tr("a coarse grind") : a_target < 0.7 ? Tr("a medium grind") : Tr("a fine grind"); }
		std::string GrindShort(double a_target) { return a_target < 0.45 ? Tr("coarse grind") : a_target < 0.7 ? Tr("medium grind") : Tr("fine grind"); }

		bool CanStopper() { return g_flask && (g_flask->Run() > 0.0 || g_flask->Done()); }

		struct CardLine
		{
			std::string text;
			bool        done = false;
		};

		std::vector<CardLine> Steps()
		{
			std::vector<CardLine> out;
			if (!g_flask) {
				return out;
			}
			for (int i = 0; i < static_cast<int>(g_ings.size()); ++i) {
				const auto& in = g_ings[i];
				const auto text = in.ready ? TrF("{}: already prepared in its bowl", in.name) :
				                  in.paste ? TrF("Pound the {} into a paste", in.name) :
				                  in.Juice() ? TrF("Press the {} in the green mortar and pour the juice into a dish", in.name) :
				                  in.Chops() ? TrF("Chop the {}, then mash it smooth", in.name) : in.Grinds() ? TrF("Grind the {} ({})", in.name, GrindShort(g_flask->At(i).Target())) :
				                  in.Liquid() ? TrF("Pour the {} into a dish (no grinding)", in.name) :
				                                TrF("Tip the {} into a dish (already a powder)", in.name);
				out.push_back({ text, in.at == Ing::At::Dish });
			}
			out.push_back({ Tr("Warm the water to a gentle simmer"), g_flask->Temp() >= hb::Flask::kSimmerLo - 0.03 || g_flask->AllIn() });
			for (int i = 0; i < static_cast<int>(g_ings.size()); ++i) {
				out.push_back({ TrF("Add a measure of {} to the flask", g_ings[i].name), g_flask->At(i).dosed > 0.85 || (g_flask->HeadOn() && g_flask->At(i).order >= 0) });
			}
			out.push_back({ Tr("Steep at a simmer until the colour deepens"), g_flask->Steeped() >= 0.98 || g_flask->Distilling() });
			out.push_back({ Tr("Seal the flask with its stopper"), g_flask->HeadOn() });
			out.push_back({ Tr("Collect the clear middle run in the vial"), g_flask->Done() || g_flask->Run() > hb::Flask::kTails });
			out.push_back({ Tr("Cork the vial to finish"), false });
			return out;
		}

		std::string Hint()
		{
			if (!g_flask) {
				return {};
			}
			auto& f = *g_flask;
			if (g_hold == Hold::Dish) {
				return g_overFlask ? Tr("Pouring... a level dose is about two thirds of the dish") : Tr("Hold the dish over the flask's neck to pour");
			}
			if (g_hold == Hold::Mortar) {
				return Tr("Over an empty dish: let go to tip the powder in");
			}
			if (g_hold == Hold::Pan) {
				return Tr("Slide the burner's air vent open for more heat, shut for less");
			}
			if (g_hold == Hold::Coal) {
				return Tr("Over the grate on top of the burner, under the flask: let go to drop it on");
			}
			if (g_hold == Hold::Taper) {
				return g_taperLit ? (g_brazier.Lit() ? Tr("The coals are lit: let go to put the taper down") : Tr("Hold the lit tip over the coals on the burner's grate")) :
				                    Tr("You hold it by its end: put its tip (out ahead of your hand) in the candle's flame to light it");
			}
			if (g_hold == Hold::Bellows) {
				return Tr("A pump of the bellows: the coals flare, then settle");
			}
			if (g_hold == Hold::Cork) {
				return Tr("Over the vial's mouth: let go to stopper it");
			}
			if (g_hold == Hold::Stopper) {
				return Tr("Carry it up over the flask's mouth and let go to seal it (anywhere else lays it back down)");
			}
			if (g_hold == Hold::Board) {
				return Tr("Hold its right end over the stone mortar: it tips, and the pieces slide in");
			}
			if (g_hold == Hold::Mash) {
				return Tr("Work the pestle round the bowl: the pieces mash down to a paste");
			}
			if (g_hold == Hold::Paster) {
				return Tr("Over an empty dish: let go to scrape the paste in");
			}
			if (g_inPaster >= 0) {
				const auto& in = g_ings[g_inPaster];
				const auto& r = f.At(g_inPaster);
				if (r.ground < r.Target() - 0.06) {
					return TrF("Take the stone mortar's pestle and mash the {} to a smooth paste", in.name);
				}
				return r.Paste() ? Tr("Mashed too long. Drag the mortar to a dish to scrape it in") : Tr("A smooth paste. Drag the stone mortar by its rim to a dish to scrape it in");
			}
			if (g_onBoard >= 0) {
				const auto& in = g_ings[g_onBoard];
				const auto& r = f.At(g_onBoard);
				if (r.ground < r.ChopLimit() - 0.04) {
					return TrF("Move the knife over the {} and click to chop it, piece by piece", in.name);
				}
				return Tr("Chopped. Pick the board up by its left end and hold its right end over the stone mortar: the pieces slide in");
			}
			if (g_hold == Hold::Muddle) {
				return Tr("Press round the bowl: the more you crush them, the more juice");
			}
			if (g_hold == Hold::Juicer) {
				return Tr("Over an empty dish: let go to tip the juice in");
			}
			if (g_inJuicer >= 0) {
				const auto& in = g_ings[g_inJuicer];
				return in.squeezed < 0.9 ? TrF("Hold the green mortar's pestle and crush the {} for their juice", in.name) :
				                           Tr("Crushed dry. Drag the green mortar by its rim to a dish to tip the juice in");
			}
			if (g_inMortar >= 0) {
				const auto& r = f.At(g_inMortar);
				const auto& in = g_ings[g_inMortar];
				if (in.paste) {
					if (r.ground < 0.03) {
						return TrF("Hold the pestle and knock the {} apart into its cloves", in.name);
					}
					if (r.ground < r.Target() - 0.06) {
						return TrF("Keep crushing the {} cloves down to a smooth paste", in.name);
					}
					return Tr("A smooth paste. Drag the mortar by its rim to a dish to scrape it out");
				}
				if (r.Paste()) {
					return Tr("Ground to paste. Drag the mortar by its rim to a dish to tip it out");
				}
				if (r.ground < r.Target() - 0.06) {
					return TrF("Hold the pestle and grind in circles: the {} wants {}", in.name, GrindWord(r.Target()));
				}
				return Tr("Ground. Drag the mortar by its rim to a dish to tip the powder out");
			}
			bool anyRack = false, anyDish = false;
			for (int i = 0; i < static_cast<int>(g_ings.size()); ++i) {
				anyRack |= g_ings[i].at == Ing::At::Rack;
				anyDish |= g_ings[i].at == Ing::At::Dish && f.At(i).order < 0;
			}
			if (!f.AllIn() && f.Temp() < hb::Flask::kSimmerLo - 0.05 && !anyRack) {
				if (g_brazier.Coals() == 0) {
					return Tr("Drag a few lumps of charcoal from the dish onto the grate on top of the burner (under the flask)");
				}
				if (!g_brazier.Lit()) {
					return g_fireSpell ? TrF("Light the coals: cast {} at them, or light the taper at the candle", g_fireSpell->GetName()) :
					                     std::string(Tr("Light the taper at the candle and hold it over the coals"));
				}
				if (g_brazier.Glow() < 0.5) {
					return Tr("Let the coals catch (the bellows hurry them), and open the burner's air vent");
				}
			}
			if (anyRack && !anyDish) {
				for (const auto& in : g_ings) {
					if (in.at == Ing::At::Rack && in.Juice() && g_inJuicer < 0) {
						return TrF("Drag the {} into the green mortar", in.name);
					}
					if (in.at == Ing::At::Rack && in.Chops() && g_onBoard < 0) {
						return TrF("Drag the {} onto the cutting board", in.name);
					}
					if (in.at == Ing::At::Rack && !in.Grinds() && !in.Juice() && !in.Chops()) {
						return TrF("The {} needs no grinding: drag it straight onto a dish", in.name);
					}
				}
				return Tr("Drag an ingredient into the mortar");
			}
			if (anyDish && !f.AllIn()) {
				if (f.Temp() < hb::Flask::kSimmerLo - 0.05) {
					return Tr("Wait for small bubbles: powders don't take in cold water");
				}
				return Tr("Carry a dish over the flask to pour a dose: hardest first, each once the last has gone in");
			}
			if (anyRack) {
				for (const auto& in : g_ings) {
					if (in.at == Ing::At::Rack) {
						return in.Grinds() ? TrF("Drag the {} into the mortar", in.name) :
						       in.Chops()  ? TrF("Drag the {} onto the cutting board", in.name) :
						                     TrF("The {} needs no grinding: drag it straight onto a dish", in.name);
					}
				}
			}
			if (f.Temp() > hb::Flask::kSimmerHi + 0.03 && !f.HeadOn()) {
				return Tr("It's boiling: slide the burner's air vent shut a notch or two");
			}
			if (f.Temp() < hb::Flask::kSimmerLo - 0.04 && !f.HeadOn()) {
				return g_brazier.Coals() <= 1 ? Tr("It's cooling: the coals are burning down, add more charcoal") : Tr("It's cooling: slide the air vent open a notch");
			}
			if (f.Steeped() < 0.98 && !f.HeadOn()) {
				return Tr("Keep it at a gentle simmer while it steeps: small bubbles, no boil");
			}
			if (!f.HeadOn()) {
				return Tr("Fully steeped. Lift the stopper from the base and seat it in the flask's mouth");
			}
			if (!f.Distilling()) {
				return Tr("Open the air vent (or work the bellows) to raise the heat and start the run");
			}
			if (f.Done()) {
				return Tr("The flask is spent. Carry the cork to the vial and seal it");
			}
			const double c = f.Cloudiness();
			if (f.Run() < hb::Flask::kHeads) {
				return g_vialUnder ? Tr("The first drops run cloudy: move the vial aside") : Tr("The first drops run cloudy: let them fall into the slop dish");
			}
			if (f.Run() < hb::Flask::kTails && c < 0.05) {
				if (f.Temp() > hb::Flask::kScorch) {
					return Tr("Boiling too hard: the drops are muddied. Turn it down a little");
				}
				return g_vialUnder ? Tr("The clear run is filling the vial") : Tr("It's running clear: slide the vial under the spout now");
			}
			return g_vialUnder ? Tr("It's clouding again: pull the vial away and cork it") : Tr("Only the cloudy last drops are left: cork the vial when you're ready");
		}

		bool MenuBtnInk(const char* a_id, const std::string& a_label, float a_cx, float a_y, bool a_enabled)
		{
			auto*       dl = ImGui::GetWindowDrawList();
			const float w = Measure(F.bookSC, a_label, 0.04f) + S(40), h = F.bookSC->FontSize + S(8);
			bool        hov = false;
			const bool  r = Clicked(a_id, ImVec2(a_cx - w * 0.5f, a_y), ImVec2(a_cx + w * 0.5f, a_y + h), &hov, a_enabled);
			const ImU32 c = !a_enabled ? Alpha(kInkSoft, 0.45f) : hov ? kRubric : kInk;
			if (hov) {
				Diamond(dl, ImVec2(a_cx - w * 0.5f + S(6), a_y + h * 0.5f), S(4), kRubric, 0);
				Diamond(dl, ImVec2(a_cx + w * 0.5f - S(6), a_y + h * 0.5f), S(4), kRubric, 0);
			}
			TextC(dl, F.bookSC, a_cx, a_y + S(3), c, a_label, 0.04f);
			return r;
		}

		void AskCard(float W, float H)
		{
			Vignette(ImGui::GetBackgroundDrawList(), W, H);
			const float  w = S(520), h = S(360) + S(26) * static_cast<float>(g_brew.ings.size());
			const ImVec2 pos(W * 0.5f - w * 0.5f, H * 0.5f - h * 0.5f);
			BeginArea("##ask", pos, ImVec2(w, h));
			auto* dl = ImGui::GetWindowDrawList();
			Sheet(dl, pos, ImVec2(w, h), 1);
			float y = pos.y + S(28);
			TextC(dl, F.bookSC, pos.x + w * 0.5f, y, kInk, g_brew.name);
			y += S(42);
			TextC(dl, F.bookIt, pos.x + w * 0.5f, y, kInkSoft, Tr("Brewed at the alchemy lab, from"));
			y += S(30);
			for (const auto& in : g_brew.ings) {
				TextC(dl, F.book, pos.x + w * 0.5f, y, kInk, in.name);
				y += S(26);
			}
			y += S(10);
			// how many at once: as many as the pack holds the ingredients for, up to five
			{
				const float cx = pos.x + w * 0.5f;
				if (MenuBtnInk("fewer", "<", cx - S(70), y, g_batch > 1)) {
					g_batch = (std::max)(1, g_batch - 1);
					Audio::Play({ "ui_hover", 0.6f });
				}
				TextC(dl, F.bookSC, cx, y + S(3), kInk, g_batch == 1 ? std::string(Tr("One potion")) : TrF("{} potions", g_batch), 0.04f);
				if (MenuBtnInk("more", ">", cx + S(70), y, g_batch < g_batchMax)) {
					g_batch = (std::min)(g_batchMax, g_batch + 1);
					Audio::Play({ "ui_hover", 0.6f });
				}
				y += S(34);
				TextC(dl, F.bookIt, cx, y, Alpha(kInkSoft, 0.8f),
					g_batchMax > 1 ? TrF("Ingredients for up to {} in your pack (all made alike)", g_batchMax) : std::string(Tr("Ingredients for one in your pack")));
				y += S(26);
			}
			FadeRule(dl, pos.x + S(40), pos.x + w - S(40), y, 0.5f, kInkSoft);
			y += S(22);
			if (MenuBtnInk("hand", Tr("Brew by Hand"), pos.x + w * 0.5f, y, true)) {
				Post(Act::ByHand);
			}
			y += S(46);
			if (MenuBtnInk("quick", Tr("Quick Brew (the game's own)"), pos.x + w * 0.5f, y, true)) {
				Post(Act::Quick);
			}
			y += S(46);
			TextC(dl, F.bookIt, pos.x + w * 0.5f, y, Alpha(kInkSoft, 0.8f), Tr("Brewed by hand, it's named for how well it went: Failed to Master"));
			ImGui::End();
		}

		void StepsCard()
		{
			const auto steps = Steps();
			float      w = S(400);
			for (const auto& st : steps) {
				w = (std::max)(w, Measure(F.book, st.text, 0.0f) + S(84));
			}
			w = (std::min)(w, S(640));
			const float rowH = S(25);
			const float h = S(30) + S(44) + S(14) + rowH * static_cast<float>(steps.size()) + S(26);
			const ImVec2 pos(S(22), S(22));
			BeginArea("##card", pos, ImVec2(w, h));
			auto* dl = ImGui::GetWindowDrawList();
			Sheet(dl, pos, ImVec2(w, h), 0);
			float y = pos.y + S(24);
			Text(dl, F.bookSC, ImVec2(pos.x + S(30), y), kInk, g_brew.name, 0.02f);
			y += S(42);
			FadeRule(dl, pos.x + S(26), pos.x + w - S(26), y, 0.45f, kInkSoft);
			y += S(12);
			bool first = true;
			for (const auto& st : steps) {
				const bool now = !st.done && first;
				if (!st.done) {
					first = false;
				}
				const ImVec2 c(pos.x + S(38), y + rowH * 0.5f);
				if (st.done) {
					dl->AddLine(ImVec2(c.x - S(5), c.y), ImVec2(c.x - S(1), c.y + S(4)), kGreenInk, S(2));
					dl->AddLine(ImVec2(c.x - S(1), c.y + S(4)), ImVec2(c.x + S(6), c.y - S(5)), kGreenInk, S(2));
				} else {
					Diamond(dl, c, S(3.5f), now ? kRubric : 0, Alpha(kInkSoft, 0.8f));
				}
				Text(dl, now ? F.book : F.bookIt, ImVec2(pos.x + S(54), y + (rowH - F.book->FontSize) * 0.5f), st.done ? Alpha(kInkSoft, 0.7f) : now ? kInk : kInkSoft, st.text);
				y += rowH;
			}
			ImGui::End();
		}

		// With a controller in hand, the words the mouse wants turned into its buttons (Xbox's, or PlayStation's)
		struct PadNames
		{
			const char *a, *b, *x, *y, *lb, *rb, *lt, *back;
		};
		const PadNames& Pad()
		{
			static const PadNames kXbox{ "A", "B", "X", "Y", "LB", "RB", "LT", "View" };
			static const PadNames kPs{ "Cross", "Circle", "Square", "Triangle", "L1", "R1", "L2", "Share" };
			return Config::Get().padStyle == 1 ? kPs : kXbox;
		}

		std::string PadWords(std::string a_s)
		{
			if (!Overlay::UsingPad()) {
				return a_s;
			}
			const auto& p = Pad();
			auto swap = [&](const std::string& from, const std::string& to) {
				if (from.empty() || from == to) {
					return;
				}
				for (std::size_t at = a_s.find(from); at != std::string::npos; at = a_s.find(from, at + to.size())) {
					a_s.replace(at, from.size(), to);
				}
			};
			swap(Tr("Right-click"), TrF("Press {}", p.lt));
			swap(Tr("right-click"), TrF("press {}", p.lt));
			swap(Tr("Drag "), TrF("Hold {} and move ", p.a));
			swap(Tr("drag "), TrF("hold {} and move ", p.a));
			swap(Tr("Click "), TrF("Press {} on ", p.a));
			swap(Tr("and click to"), TrF("and press {} to", p.a));
			swap(Tr("click over"), TrF("press {} over", p.a));
			swap(Tr("each click"), TrF("each press of {}", p.a));
			swap(Tr("let go"), TrF("let go of {}", p.a));
			swap(Tr("the mouse"), Tr("the pointer"));
			swap(Tr("pump the bellows"), TrF("pump the bellows ({})", p.lb));
			swap(Tr("the bellows hurry them"), TrF("the bellows ({}) hurry them", p.lb));
			return a_s;
		}

		void HintLine(float W, float H)
		{
			if (!Config::Get().hints) {
				return;
			}
			const auto h = PadWords(Hint());
			if (h.empty()) {
				return;
			}
			auto*       dl = ImGui::GetBackgroundDrawList();
			const float y = S(74);  // (near the top, in the middle: easier to see)
			const float tw = Measure(F.sans, h, 0.02f);
			Shadow(dl, ImVec2(W * 0.5f - tw * 0.5f - S(30), y - S(8)), ImVec2(W * 0.5f + tw * 0.5f + S(30), y + F.sans->FontSize + S(8)), S(12), 0.55f);
			TextC(dl, F.sans, W * 0.5f, y, kWhite, h, 0.02f, 0.8f);
		}

		// The flask's temperature, as a gauge beside it: cold, a simmer (to steep), the distilling heat, too hot; a mark
		// for the water now and a fainter one for where the flame is taking it
		// How fine what's in a mortar (or on the board) is: a bar from whole to dust, its right fineness marked in green
		// (a little either side of it yellow; past it, red: worked to slurry), and where it is now
		void FinenessMeter(float W, float H, const Vec3& a_at, const hb::Reagent& a_r, bool a_board)
		{
			float sx = 0, sy = 0;
			if (!Scene::Project(a_at, sx, sy)) {
				return;
			}
			(void)W;
			sy = Clamp(sy, S(90), H - S(120));
			auto*        dl = ImGui::GetBackgroundDrawList();
			const float  w = S(190), h = S(12);
			const float  x0 = sx - w * 0.5f, x1 = sx + w * 0.5f, y0 = sy, y1 = sy + h;
			const double tg = a_r.Target();
			auto X = [&](double v) { return x0 + static_cast<float>(Clamp(v, 0.0, 1.0)) * w; };
			Shadow(dl, ImVec2(x0 - S(12), y0 - S(30)), ImVec2(x1 + S(12), y1 + S(10)), S(10), 0.5f);
			dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(70, 70, 70, 200));
			if (a_board) {
				// chopping only goes so far (then it's mashed): the bar fills to there
				dl->AddRectFilled(ImVec2(X(a_r.ChopLimit() - 0.02), y0), ImVec2(X(a_r.ChopLimit()), y1), IM_COL32(80, 160, 90, 230));
			} else {
				dl->AddRectFilled(ImVec2(X(tg - 0.18), y0), ImVec2(X(tg - 0.06), y1), IM_COL32(190, 170, 80, 210));
				dl->AddRectFilled(ImVec2(X(tg - 0.06), y0), ImVec2(X(tg + 0.06), y1), IM_COL32(80, 160, 90, 230));
				dl->AddRectFilled(ImVec2(X(tg + 0.06), y0), ImVec2(X(tg + 0.12), y1), IM_COL32(190, 170, 80, 210));
				dl->AddRectFilled(ImVec2(X(tg + 0.12), y0), ImVec2(x1, y1), IM_COL32(190, 70, 50, 210));
			}
			dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), Alpha(kWhite, 0.7f), 0.0f, 0, 1.2f * g_ui);
			const float cx = X(a_r.ground);
			dl->AddRectFilled(ImVec2(cx - S(1.5f), y0 - S(4)), ImVec2(cx + S(1.5f), y1 + S(4)), kWhite);
			const double d = a_r.ground - tg;
			std::string label;
			if (a_board) {
				label = a_r.ground >= a_r.ChopLimit() - 0.005 ? Tr("CHOPPED: INTO THE PASTE MORTAR") : Tr("CHOP");
			} else {
				const bool p = a_r.paste || a_r.chop;
				label = d < -0.18 ? (p ? Tr("LUMPY") : Tr("COARSE")) : d < -0.06 ? Tr("NEARLY") : d <= 0.06 ? Tr("JUST RIGHT") : d <= 0.12 ? (p ? Tr("A LITTLE THIN") : Tr("A LITTLE FINE")) : (p ? Tr("SLURRY") : Tr("PASTE"));
				label = std::string(p ? Tr("PASTE: ") : Tr("GRIND: ")) + label;
			}
			TextC(dl, F.tiny, sx, y0 - S(22), kWhite, label, 0.12f, 0.75f);
		}

		void FinenessMeters(float W, float H)
		{
			if (!Config::Get().grindMeter || !g_flask || g_phase != Phase::Brewing) {
				return;
			}
			if (g_inMortar >= 0 && g_inMortar < g_flask->Count()) {
				FinenessMeter(W, H, MortarAt() + Vec3{ 0, 0, L::kMortarRim + 9.0 }, g_flask->At(g_inMortar), false);
			}
			if (g_inPaster >= 0 && g_inPaster < g_flask->Count()) {
				FinenessMeter(W, H, PasterAt() + Vec3{ 0, 0, L::kMortarRim * L::kPasteK + 9.0 }, g_flask->At(g_inPaster), false);
			}
			if (g_onBoard >= 0 && g_onBoard < g_flask->Count() && g_inPaster != g_onBoard) {
				FinenessMeter(W, H, BoardAt() - Vec3{ 0, L::kBoardD * 0.5 + 1.6, 0 }, g_flask->At(g_onBoard), true);  // (below the board, clear of what's on it)
			}
		}

		void TempMeter(float W, float H)
		{
			if (!Config::Get().tempMeter || !g_flask) {
				return;
			}
			float sx = 0, sy = 0;
			if (!Scene::Project({ L::kBaseX + L::kBaseR + 3.0, L::kBaseY, L::kBulbZ }, sx, sy)) {
				sx = W * 0.7f, sy = H * 0.45f;
			}
			auto*       dl = ImGui::GetBackgroundDrawList();
			const float h = S(230), w = S(16);
			const float x0 = sx, y1 = sy + h * 0.5f, y0 = sy - h * 0.5f;
			constexpr double kTop = 1.1;
			auto Y = [&](double t) { return y1 - static_cast<float>(Clamp(t / kTop, 0.0, 1.0)) * h; };
			Shadow(dl, ImVec2(x0 - S(10), y0 - S(30)), ImVec2(x0 + w + S(96), y1 + S(14)), S(10), 0.5f);
			struct Band
			{
				double      lo, hi;
				ImU32       col;
				const char* label;
			};
			const Band bands[] = {
				{ 0.0, hb::Flask::kSimmerLo, IM_COL32(70, 110, 170, 200), N_("Cold") },
				{ hb::Flask::kSimmerLo, hb::Flask::kSimmerHi, IM_COL32(80, 160, 90, 220), N_("Simmer") },
				{ hb::Flask::kSimmerHi, hb::Flask::kDistil, IM_COL32(150, 140, 90, 200), "" },
				{ hb::Flask::kDistil, hb::Flask::kScorch, IM_COL32(210, 150, 60, 220), N_("Distil") },
				{ hb::Flask::kScorch, kTop, IM_COL32(200, 60, 45, 220), N_("Too hot") },
			};
			for (const auto& b : bands) {
				dl->AddRectFilled(ImVec2(x0, Y(b.hi)), ImVec2(x0 + w, Y(b.lo)), b.col);
				if (*b.label) {
					Text(dl, F.tiny, ImVec2(x0 + w + S(8), (Y(b.hi) + Y(b.lo)) * 0.5f - F.tiny->FontSize * 0.5f), kGrey, Upper(Tr(b.label)), 0.1f, 0.7f);
				}
			}
			dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + w, y1), Alpha(kWhite, 0.7f), 0.0f, 0, 1.2f * g_ui);
			// where the flame's taking it, and where it is now
			const float ty = Y(Clamp(0.1 + g_brazier.Flame(), 0.0, 1.1));
			dl->AddTriangleFilled(ImVec2(x0 - S(2), ty), ImVec2(x0 - S(9), ty - S(5)), ImVec2(x0 - S(9), ty + S(5)), Alpha(kWhite, 0.45f));
			const float cy = Y(g_flask->Temp());
			dl->AddRectFilled(ImVec2(x0 - S(4), cy - S(1.5f)), ImVec2(x0 + w + S(4), cy + S(1.5f)), kWhite);
			TextC(dl, F.tiny, x0 + w * 0.5f, y0 - S(22), kWhite, Tr("HEAT"), 0.12f, 0.7f);
		}

		// Light the coals with a fire spell, when you know one: under the flask's gauge
		void FireButton(float W, float H)
		{
			if (!g_fireSpell || g_phase != Phase::Brewing || g_brazier.Lit() || g_brazier.Coals() == 0 || g_hold != Hold::None) {
				return;
			}
			(void)W;
			Vec3 at = CoalTopAt() + Vec3{ 0, -L::kPanR - 4.0, 0 };
			float sx = 0, sy = 0;
			if (!Scene::Project(at, sx, sy)) {
				return;
			}
			sy = (std::min)(sy, H - S(140));
			BeginArea("##fire", ImVec2(sx - S(150), sy - S(27)), ImVec2(S(300), S(54)));
			if (MenuButton("fire", TrF("Cast {} ({:.0f})", g_fireSpell->GetName(), g_fireCost).c_str(), sx, sy - S(19))) {
				Post(Act::CastFire);
			}
			ImGui::End();
		}

		void StopperButton(float W, float H)
		{
			if (!CanStopper()) {
				return;
			}
			BeginArea("##stopper", ImVec2(W * 0.5f - S(180), H - S(84)), ImVec2(S(360), S(54)));
			if (MenuButton("stopper", Tr("Stopper the vial"), W * 0.5f, H - S(76))) {
				Post(Act::Stopper);
			}
			ImGui::End();
		}

		void KeyBar(float W, float H)
		{
			struct Key
			{
				const char* key;
				const char* label;
				Act         act;
			};
			const bool brewing = g_phase == Phase::Brewing;
			const bool pad = Overlay::UsingPad();
			const Key  keys[3] = { { pad ? Pad().x : "H", N_("How to brew"), Act::Help }, { pad ? Pad().back : "M", g_soundBox ? N_("Close sound") : Audio::Muted() ? N_("Sound (muted)") : N_("Sound"), Act::Mute },
				 { pad ? Pad().y : "Tab", brewing ? N_("Stop brewing") : g_phase == Phase::Ask ? N_("Quick Brew") : N_("Done"), brewing ? Act::Abandon : g_phase == Phase::Ask ? Act::Quick : Act::Done } };
			float widths[3]{}, total = 0;
			for (int k = 0; k < 3; ++k) {
				widths[k] = (std::max)(S(26), Measure(F.sansSemi, keys[k].key, 0.04f) + S(10)) + S(9) + Measure(F.sans, Upper(Tr(keys[k].label)), 0.14f);
				total += widths[k];
			}
			total += S(26) * 2;
			const float  right = W - S(30), bottom = H - S(22), h = S(24);
			const ImVec2 area(right - total - S(120), bottom - h - S(26));
			BeginArea("##keys", area, ImVec2(W - area.x, H - area.y));
			auto* dl = ImGui::GetWindowDrawList();
			dl->AddRectFilledMultiColor(area, ImVec2(area.x + (W - area.x) * 0.3f, H), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 158), IM_COL32(0, 0, 0, 158), IM_COL32(0, 0, 0, 0));
			dl->AddRectFilled(ImVec2(area.x + (W - area.x) * 0.3f, area.y), ImVec2(W, H), IM_COL32(0, 0, 0, 158));
			float x = right - total;
			for (int k = 0; k < 3; ++k) {
				bool hov = false;
				ImGui::PushID(k);
				if (Clicked("key", ImVec2(x, bottom - h - S(2)), ImVec2(x + widths[k], bottom + S(2)), &hov)) {
					Post(keys[k].act);
				}
				ImGui::PopID();
				const ImU32  col = hov ? kWhite : kGrey;
				const float  kw = (std::max)(S(26), Measure(F.sansSemi, keys[k].key, 0.04f) + S(10));
				const ImVec2 ka(x, bottom - h), kb(x + kw, bottom);
				dl->AddRectFilled(ka, kb, IM_COL32(0, 0, 0, 90), S(4));
				dl->AddRect(ka, kb, col, S(4), 0, 1.5f * g_ui);
				TextC(dl, F.sansSemi, x + kw * 0.5f + S(0.5f), ka.y + (h - F.sansSemi->FontSize) * 0.5f, col, keys[k].key, 0.04f);
				Text(dl, F.sans, ImVec2(kb.x + S(9), ka.y + (h - F.sans->FontSize) * 0.5f), col, Upper(Tr(keys[k].label)), 0.14f, 0.7f);
				x += widths[k] + S(26);
			}
			ImGui::End();
		}

		void ToastLine(float W, float H)
		{
			const double age = g_clock - g_toastAt;
			if (g_toast.empty() || age > 2.8) {
				return;
			}
			const float a = static_cast<float>(Clamp((2.8 - age) / 0.5, 0.0, 1.0));
			auto*       dl = ImGui::GetBackgroundDrawList();
			TextC(dl, F.toast, W * 0.5f, H * 0.2f, Alpha(kWhite, a), PadWords(g_toast), 0.04f, 0.9f * a);
		}

		void ConfirmBox(float W, float H)
		{
			const float  w = S(560), h = S(170);
			const ImVec2 a(W * 0.5f - w * 0.5f, H * 0.5f - h * 0.5f), b(a.x + w, a.y + h);
			BeginArea("##confirm", a, ImVec2(w, h));
			auto* dl = ImGui::GetWindowDrawList();
			MsgBox(dl, a, b);
			TextC(dl, F.sans, W * 0.5f, a.y + S(34), kWhite, TrF("Stop brewing? You keep the game's own {}.", g_brew.name), 0.02f);
			switch (MenuButtons("confirm", { { Tr("Stop"), false }, { Tr("Keep brewing"), false } }, W * 0.5f, a.y + S(100))) {
			case 0:
				Post(Act::AbandonYes);
				break;
			case 1:
				Post(Act::AbandonNo);
				break;
			default:
				break;
			}
			ImGui::End();
		}

		// M: the sounds, each with a slider (0 off, 1 as it comes, 2 twice as loud), and all of them off at once; kept in
		// Hearthbrew.ini when it's closed (as Hearthcooking's)
		void SoundBox(float W, float H)
		{
			auto& v = Config::Edit();
			struct Row
			{
				std::string label;
				float*      value;
			};
			std::vector<Row> rows;
			rows.push_back({ Tr("All the lab's sounds"), &v.volume });
			rows.push_back({ Tr("Fire, simmer and boil"), &v.ambience });
			rows.push_back({ Tr("Menu clicks"), &v.effectsVolume });
			for (std::size_t k = 0; k < std::size(Config::kSoundNames); ++k) {
				if (!v.soundLevels.count(Config::kSoundNames[k])) {
					v.soundLevels[Config::kSoundNames[k]] = Config::Values::kSoundDefault;
				}
				rows.push_back({ Tr(Config::kSoundLabels[k]), &v.soundLevels[Config::kSoundNames[k]] });
			}
			const float rowH = (std::min)(S(28), (H - S(220)) / static_cast<float>(rows.size() + 1));
			const float w = S(600), h = S(130) + rowH * (rows.size() + 1), x = W * 0.5f - w * 0.5f, y = (std::max)(S(30), H * 0.5f - h * 0.5f);
			BeginArea("##sound", ImVec2(x, y), ImVec2(w, h));
			auto* dl = ImGui::GetWindowDrawList();
			MsgBox(dl, ImVec2(x, y), ImVec2(x + w, y + h));
			TextC(dl, F.menu, W * 0.5f, y + S(22), kWhite, Tr("SOUND"), 0.26f);
			float yy = y + S(66);
			{
				bool       hov = false;
				const bool muted = Audio::Muted();
				if (Clicked("mute", ImVec2(x + S(32), yy), ImVec2(x + w - S(32), yy + rowH), &hov)) {
					Audio::SetMuted(!muted);
				}
				Text(dl, F.sans, ImVec2(x + S(32), yy + (rowH - F.sans->FontSize) * 0.5f), hov ? kWhite : kGrey,
					muted ? (Overlay::UsingPad() ? TrF("Muted: press {} here to hear it again", Pad().a) : std::string(Tr("Muted: click to hear it again"))) : std::string(Tr("Mute everything")), 0.0f, 0.7f);
				yy += rowH + S(6);
			}
			const float bx0 = x + S(320), bx1 = x + w - S(84);
			for (std::size_t r = 0; r < rows.size(); ++r) {
				ImGui::PushID(static_cast<int>(r));
				const float cy = yy + rowH * 0.5f;
				Text(dl, F.sans, ImVec2(x + S(32), yy + (rowH - F.sans->FontSize) * 0.5f), r < 3 ? kWhite : kGrey, rows[r].label, 0.0f, 0.7f);
				ImGui::SetCursorScreenPos(ImVec2(bx0 - S(8), yy));
				ImGui::InvisibleButton("bar", ImVec2(bx1 - bx0 + S(16), rowH));
				const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
				if (act) {
					const float f = std::clamp((ImGui::GetIO().MousePos.x - bx0) / (bx1 - bx0), 0.0f, 1.0f);
					float       val = f * 2.0f;
					if (std::abs(val - 1.0f) < 0.04f) {
						val = 1.0f;  // (it catches at "as it comes")
					}
					*rows[r].value = val;
				}
				const float f = std::clamp(*rows[r].value / 2.0f, 0.0f, 1.0f);
				dl->AddRectFilled(ImVec2(bx0, cy - S(2)), ImVec2(bx1, cy + S(2)), IM_COL32(255, 255, 255, 40), S(2));
				dl->AddRectFilled(ImVec2(bx0, cy - S(2)), ImVec2(bx0 + (bx1 - bx0) * f, cy + S(2)), hov || act ? kGold : kGrey, S(2));
				dl->AddLine(ImVec2((bx0 + bx1) * 0.5f, cy - S(6)), ImVec2((bx0 + bx1) * 0.5f, cy + S(6)), IM_COL32(255, 255, 255, 60), 1.0f * g_ui);  // (1: as it comes)
				dl->AddCircleFilled(ImVec2(bx0 + (bx1 - bx0) * f, cy), S(act ? 8 : 7), hov || act ? kWhite : kGrey);
				Text(dl, F.sans, ImVec2(bx1 + S(14), yy + (rowH - F.sans->FontSize) * 0.5f), kGrey, fmt::format("{:.0f}%", *rows[r].value * 100.0f), 0.0f, 0.7f);
				ImGui::PopID();
				yy += rowH;
			}
			TextC(dl, F.sans, W * 0.5f, y + h - S(34), kDim, Overlay::UsingPad() ? TrF("{} or {} to close", Pad().back, Pad().b) : std::string(Tr("M or Esc to close")), 0.1f);
			ImGui::End();
		}

		void HelpBox(float W)
		{
			static const char* kText[] = {
				N_("Grind: drag an ingredient into the mortar, hold the pestle and grind in circles. Petals and leaves want a coarse grind, caps and flesh medium, roots, bone, scales and crystals fine. Past it the powder turns to paste."),
				N_("Chop: mushrooms, hearts, flesh, ears and tails are chopped, not ground: drag one onto the cutting board; the knife follows the mouse over it, and each click brings it down for a cut. Pick the board up by its left end and hold its right end over the stone mortar to slide the pieces in, mash the pieces to a smooth paste with its pestle, and scrape the paste into a dish."),
				N_("Eggs, oils, blood, venom and the like need no grinding, nor do dusts and salts: drag them straight onto a dish."),
				N_("Berries and grapes are juiced: drag them into the green mortar, crush them with its own pestle, and tip the juice into a dish."),
				N_("Tip it out: drag the mortar by its rim over an empty dish and let go."),
				N_("Heat: drag lumps of charcoal onto the grate on top of the burner (under the flask) and light them, with the taper (its tip in the candle's flame, then over the coals). Slide the brass air vent on the burner's pot open for more heat, shut for less; pump the bellows for a quick flare (the air comes up through the grate). The coals burn down: add more as it goes. Read the water: small bubbles are a simmer, a roil is a boil."),
				N_("Measure: carry a dish over the flask's neck to pour. About two thirds of a dish is one dose. Hardest first, each once the last has gone into the water. Not into cold water."),
				N_("Steep: keep it at a simmer while its colour deepens."),
				N_("Distil: drag the stopper lying on the base up to the flask's mouth to seal it, and bring up the heat. The first drops are cloudy, then clear, then cloudy again: slide the vial under the spout for the clear middle run only. Too much flame muddies it."),
				N_("Stopper the vial when you're done: carry the cork beside it to the vial's mouth (or use the button). The potion is named for how well it went: Failed, Apprentice, Adept, Expert or Master."),
			};
			const float              w = S(600);
			float                    h = S(70);
			std::vector<std::string> text;
			for (const char* p : kText) {
				text.push_back(PadWords(Tr(p)));  // (with a controller: its buttons named)
			}
			if (Overlay::UsingPad()) {
				text.push_back(TrF("Controller: left stick moves the pointer (right stick finely); {} picks up and holds, {} puts back; {} pumps the bellows; {} is Brew by Hand and Done; {} stops brewing.",
					Pad().a, Pad().lt, Pad().lb, Pad().rb, Pad().y));
			}
			for (const auto& p : text) {
				h += F.book->CalcTextSizeA(F.book->FontSize, FLT_MAX, w - S(70), p.c_str()).y + S(10);
			}
			const ImVec2 pos(W - w - S(30), S(30));
			BeginArea("##help", pos, ImVec2(w, h));
			auto* dl = ImGui::GetWindowDrawList();
			Sheet(dl, pos, ImVec2(w, h), 1);
			float y = pos.y + S(22);
			TextC(dl, F.bookSC, pos.x + w * 0.5f, y, kInk, Tr("How to brew"));
			y += S(44);
			for (const auto& p : text) {
				y += Para(dl, F.book, pos.x + S(35), y, w - S(70), kInk, p.c_str()) + S(10);
			}
			ImGui::End();
		}

		std::string Advice(const hb::Line& a_l)
		{
			const std::string l = a_l.label;
			if (l == "The grind") {
				return Tr("Each ingredient wants its own grind (the meter by the mortar shows it): petals coarse, roots and bone fine. Stop in the green.");
			}
			if (l == "The measure (unused)") {
				return Tr("About two thirds of a dish is one dose: not a pinch, not the lot.");
			}
			if (l == "The paste") {
				return Tr("Chop it small, then mash it in the paste mortar till the meter's in the green: smooth, but not worked to slurry.");
			}
			if (l == "The heat") {
				return Tr("Keep it at a simmer while it steeps: small bubbles, never a rolling boil.");
			}
			if (l == "The steep") {
				return Tr("Give it time at a simmer before you seat the head and distil.");
			}
			if (l == "The distillate") {
				return Tr("Only the clear drops: let the cloudy first ones fall in the slop dish, and pull the vial away when it clouds again. Not too much heat.");
			}
			return {};
		}

		void DrawResult(float W, float H)
		{
			auto* bg = ImGui::GetBackgroundDrawList();
			Vignette(bg, W, H);
			const double t = g_clock - g_servedAt;
			const float  a = static_cast<float>(Clamp(t / 0.6, 0.0, 1.0));
			const auto   rank = g_result.rank;
			const ImU32  col = rank == hb::Rank::Master ? kGold : rank == hb::Rank::Failed ? IM_COL32(190, 150, 140, 255) : kWhite;
			const auto   title = Upper(Tr(hb::RankName(rank)));
			const float  ty = S(70);
			if (rank == hb::Rank::Master) {
				Glow(bg, F.title, ImVec2(W * 0.5f - Measure(F.title, title, 0.12f) * 0.5f, ty), Alpha(kGold, 0.08f * a), title, 0.12f, S(8));
			}
			TextC(bg, F.title, W * 0.5f, ty, Alpha(col, a), title, 0.12f, 0.9f * a);
			DiamondRule(bg, W * 0.5f, ty + F.title->FontSize + S(12), S(520));
			TextC(bg, F.menu, W * 0.5f, ty + F.title->FontSize + S(26), Alpha(kGrey, a), Upper(g_batch > 1 ? fmt::format("{}  x{}", g_givenName, g_batch) : g_givenName), 0.2f, 0.8f);
			{
				const double b = g_result.bonus;
				const auto   s = std::abs(b) < 0.0005 ? std::string(Tr("As strong as the game's own")) : TrF("{}{:.0f}% strength, duration and worth", b > 0 ? "+" : "-", std::abs(b) * 100.0);
				TextC(bg, F.sans, W * 0.5f, ty + F.title->FontSize + S(64), Alpha(b < 0 ? IM_COL32(230, 170, 150, 255) : kWhite, a), s, 0.05f, 0.8f);
				if (g_unranked) {
					TextC(bg, F.sans, W * 0.5f, ty + F.title->FontSize + S(94), Alpha(IM_COL32(230, 170, 150, 255), a),
						Potions::EspLoaded() ? Tr("It couldn't be made: you keep the game's own potion (see Hearthbrew.log)") :
						                       Tr("Hearthbrew.esp isn't enabled: you keep the game's own potion. Enable it in your load order."),
						0.03f, 0.8f);
				}
			}
			std::vector<std::pair<double, std::string>> tips;
			for (int i = 0; i < g_result.count; ++i) {
				if (g_result.lines[i].score < 0.8) {
					if (auto adv = Advice(g_result.lines[i]); !adv.empty()) {
						tips.emplace_back(g_result.lines[i].score, std::move(adv));
					}
				}
			}
			std::sort(tips.begin(), tips.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
			if (tips.size() > 2) {
				tips.resize(2);
			}
			const float w = S(470), rowH = S(30);
			float       tipsH = 0.0f;
			for (const auto& tp : tips) {
				tipsH += F.hand->CalcTextSizeA(F.hand->FontSize, FLT_MAX, w - S(60), PadWords(tp.second).c_str()).y + S(6);
			}
			const float  h = S(30) + S(40) + rowH * static_cast<float>(g_result.count) + (tips.empty() ? 0.0f : S(44) + tipsH) + S(28);
			const ImVec2 pos(W - w - S(40), H * 0.5f - h * 0.5f);
			BeginArea("##verdict", pos, ImVec2(w, h));
			auto* dl = ImGui::GetWindowDrawList();
			Sheet(dl, pos, ImVec2(w, h), 1);
			float y = pos.y + S(24);
			TextC(dl, F.bookSC, pos.x + w * 0.5f, y, kInk, Tr("How it went"));
			y += S(42);
			for (int i = 0; i < g_result.count; ++i) {
				const auto& l = g_result.lines[i];
				const ImU32 c = l.score >= 0.8 ? kGreenInk : l.score >= 0.5 ? kInk : kRubric;
				const char* mark = l.score >= 0.8 ? "+" : l.score >= 0.5 ? "~" : "-";
				TextC(dl, F.bookSC, pos.x + S(26), y - S(1), c, mark);
				Text(dl, F.bookSCsm, ImVec2(pos.x + S(44), y + S(4)), kRubric, Tr(l.label), 0.04f);
				Text(dl, F.hand, ImVec2(pos.x + w - S(30) - Measure(F.hand, Tr(l.verdict), 0), y), c, Tr(l.verdict));
				y += rowH;
			}
			if (!tips.empty()) {
				y += S(10);
				dl->AddLine(ImVec2(pos.x + S(30), y), ImVec2(pos.x + w - S(30), y), Alpha(kInkSoft, 0.35f), 1.0f * g_ui);
				y += S(10);
				Text(dl, F.bookSCsm, ImVec2(pos.x + S(30), y + S(2)), kRubric, Tr("Next time"), 0.04f);
				y += S(24);
				for (const auto& tp : tips) {
					y += Para(dl, F.hand, pos.x + S(30), y, w - S(60), kInkSoft, PadWords(tp.second)) + S(6);
				}
			}
			ImGui::End();
			BeginArea("##done", ImVec2(W * 0.5f - S(160), H - S(90)), ImVec2(S(320), S(60)));
			if (MenuButton("done", Tr("Done"), W * 0.5f, H - S(80))) {
				Post(Act::Done);
			}
			ImGui::End();
		}

		void DebugMarks()
		{
			if (!Config::Get().debugOverlay || g_phase != Phase::Brewing) {
				return;
			}
			auto* dl = ImGui::GetForegroundDrawList();
			auto  mark = [&](const Vec3& a_p, double a_r, ImU32 a_c) {
				float sx = 0, sy = 0;
				if (Scene::Project(a_p, sx, sy)) {
					dl->AddCircle(ImVec2(sx, sy), (std::max)(S(12), static_cast<float>(a_r) * Scene::PixelsPerUnit(a_p)), a_c, 24, 1.5f);
				}
			};
			mark(HandleAt(), 1.1, IM_COL32(255, 200, 80, 200));
			mark(BellowsBodyAt(), 2.0, IM_COL32(255, 160, 80, 200));
			mark(TaperRestTip() - Vec3{ 2.4, 0.7, 0 }, 2.6, IM_COL32(255, 240, 160, 200));
			mark(CoalsAt() + Vec3{ 0, 0, 1.0 }, L::kDishR + 0.6, IM_COL32(160, 160, 160, 200));
			mark(g_vialAt + Vec3{ 0, 0, L::kVialH * 0.5 }, 1.8, IM_COL32(120, 200, 255, 200));
			mark(HeadAt(), 2.4, IM_COL32(255, 140, 80, 200));
			mark(PestleTop(), 1.4, IM_COL32(200, 200, 200, 200));
			mark(MouthAt() + Vec3{ 0, 0, 1.0 }, 3.2, IM_COL32(120, 255, 120, 200));
			mark(MortarAt() + Vec3{ 0, 0, L::kMortarRim * 0.6 }, L::kMortarR + 0.5, IM_COL32(200, 200, 200, 120));
			for (int k = 0; k < static_cast<int>(P.dishes.size()); ++k) {
				mark(DishAt(k) + Vec3{ 0, 0, 0.8 }, L::kDishR + 0.8, IM_COL32(220, 180, 120, 160));
			}
			for (int i = 0; i < static_cast<int>(g_ings.size()); ++i) {
				mark(RackAt(i) + Vec3{ 0, 0, 1.0 }, 2.6, IM_COL32(160, 220, 160, 160));
			}
		}

		class MenuWatch final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_e, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (a_e && !a_e->opening && std::string_view(a_e->menuName.c_str()) == RE::CraftingMenu::MENU_NAME) {
					SKSE::GetTaskInterface()->AddTask([] {
						std::lock_guard lk(g_mtx);
						if (Scene::IsOpen()) {
							CloseLab();  // the lab went away under us
						}
					});
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	void OnDataLoaded()
	{
		Kit::Resolve();
		Scene::Register();
		Potions::OnDataLoaded();
		Potions::SetOnBrewed([] { OpenLab(); });
		{
			std::vector<std::string> ours;
			for (const char* n : { "Worktop", "Mortar", "Pestle", "Powder", "Dish", "Slop", "Burner", "Brazier", "BrazierPost", "Plinth", "Damper", "Crate", "BellowsStand", "CoalGrate", "GrateGlow", "Stopper", "GlassTeal", "GlassGreen", "FlaskWater", "Coal", "BellowsBase", "BellowsTop", "BellowsLeather", "Taper", "Board", "Knife", "Hull", "Stand", "Flask", "Liquid", "Alembic", "Vial", "CorkLoose", "Yolk", "White", "GarlicCloves", "Berries", "VialCollar", "Sprig" }) {
				ours.push_back(fmt::format("Hearthbrew\\{}.nif", n));
			}
			for (int k = 1; k <= 16; ++k) {
				ours.push_back(fmt::format("Hearthbrew\\VialLiquid{:02}.nif", k));
			}
			for (int k = 0; k < static_cast<int>(Kit::Role::Count); ++k) {
				const auto& m = Kit::Get(static_cast<Kit::Role>(k));
				if (m.vanilla && !m.path.empty()) {
					ours.push_back(m.path);
				}
			}
			Scene::Preload(ours);
		}
		static MenuWatch s_watch;
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&s_watch);
		}
	}

	void OnGameLoaded()
	{
		std::lock_guard lk(g_mtx);
		if (Scene::IsOpen()) {
			CloseLab();
		}
	}

	void Tick(float a_dt)
	{
		std::lock_guard lk(g_mtx);
		const double    dt = std::clamp(static_cast<double>(a_dt), 0.001, 0.05);
		// the Steam overlay up (Shift+Tab), or the game in the background: everything holds still, sound too
		const bool paused = g_phase != Phase::Idle && (SteamOverlay::Open() || !Overlay::GameFocused());
		Audio::SetPaused(paused);
		if (paused) {
			Overlay::TakePresses();
			if (g_hold != Hold::None) {
				Cancel();
			}
			Look3D();
			return;
		}
		g_clock += dt;
		ProcessActs();
		if (g_phase == Phase::Idle) {
			return;
		}
		// the lab open but nothing drawing it (another program owns the screen, an overlay or frame generation the lab
		// can't draw into): it would hold the game with nothing to click, so it closes and the game's potion is kept
		// (counted in the lab's own time, so a long hitch or the game in the background doesn't count)
		static double s_undrawn = 0.0;
		s_undrawn = Overlay::SecondsSinceDrawn() > 1.0f ? s_undrawn + dt : 0.0;
		if (s_undrawn > 6.0) {
			s_undrawn = 0.0;
			spdlog::error("The lab couldn't draw for 6 s (nothing on screen to click): closed, the game's own {} is kept. "
			              "Something between the game and the screen (ENB, ReShade, an overlay, frame generation) may be in the way",
				g_brew.name);
			RE::SendHUDMessage::ShowHUDMessage("Hearthbrew couldn't draw the lab here, so the game's own potion was kept. See Hearthbrew.log.");
			GiveCraftNote(g_brew.name, 1);
			CloseLab();
			return;
		}
		if (g_phase == Phase::Ask || g_phase == Phase::Brewing) {
			HoldCraftNote(g_brew.name);  // (not once it's served: the served potion's own note is up then)
		}
		HandleKeys();
		if (g_phase == Phase::Brewing && !g_confirm && !g_help) {
			HandleInput(dt);
		} else {
			Overlay::TakePresses();  // the buttons are ImGui's
			if (g_hold != Hold::None) {
				Cancel();
			}
			g_overFlask = false;
		}
		if (g_phase == Phase::Brewing || g_phase == Phase::Ask) {
			Step(dt);
		}
		Look3D();
	}

	void Abort()
	{
		std::lock_guard lk(g_mtx);
		spdlog::error("The lab hit a problem and was closed; the game's own potion is kept");
		CloseLab();
	}

	void SetupUi(float a_screenH) { Ui::Setup(a_screenH); }

	void DrawUi()
	{
		std::lock_guard lk(g_mtx);
		if (!Scene::IsOpen() || g_phase == Phase::Idle) {
			return;
		}
		Ui::LoadArt();
		auto& io = ImGui::GetIO();
		io.MouseDrawCursor = false;
		const float W = io.DisplaySize.x, H = io.DisplaySize.y;
		switch (g_phase) {
		case Phase::Ask:
			AskCard(W, H);
			break;
		case Phase::Brewing:
			Vignette(ImGui::GetBackgroundDrawList(), W, H);
			StepsCard();
			TempMeter(W, H);
			FinenessMeters(W, H);
			HintLine(W, H);
			StopperButton(W, H);
			FireButton(W, H);
			if (g_confirm) {
				ConfirmBox(W, H);
			}
			if (g_help) {
				HelpBox(W);
			}
			break;
		case Phase::Result:
			DrawResult(W, H);
			break;
		default:
			break;
		}
		KeyBar(W, H);
		if (g_soundBox) {
			SoundBox(W, H);
		}
		ToastLine(W, H);
		DebugMarks();
		// the pointer: the game's own cursor (or a cursor mod's) when it's up; ours, tinted while carrying, with a controller
		if (!Overlay::GameCursorShown()) {
			Ui::Cursor(g_hold != Hold::None ? IM_COL32(255, 226, 170, 245) : IM_COL32(241, 238, 232, 245));
		}
	}

	void Save(SKSE::SerializationInterface* a_intfc) { Potions::Save(a_intfc); }
	void Load(SKSE::SerializationInterface* a_intfc) { Potions::Load(a_intfc); }
	void Revert(SKSE::SerializationInterface*) { Potions::Revert(); }
}
