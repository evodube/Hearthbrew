#pragma once

// Hearthbrew's alchemy lab: the mortar, the burner, the flask and its alembic, and how good a potion turned out.
//
// Plain C++ with no game or standard-library code (as Hearthcooking's kitchen), so the same rules run in the SKSE
// plugin and in the native tests. The plugin draws what this says and feeds it the player's hands: turns of the
// pestle, the burner's knob, pours from the dishes, the vial slid under the spout.
//
// A brew goes:
//   1. Grind each ingredient in the mortar to its own fineness: petals and leaves stay coarse, caps and flesh
//      medium, roots, bone, scales and crystals fine. Grinding past it turns the powder to paste.
//   2. Light the burner and bring the flask of water up to a simmer.
//   3. Pour each powder in, a measured dose, hardest first (it needs the longest steep), each once the last has
//      gone into the water.
//   4. Keep it at a simmer while it steeps.
//   5. Seat the alembic's head on the flask's neck and turn the flame up to distil: the first drops off the spout are
//      cloudy (the heads), then it runs clear (the heart), then cloudy again (the tails). Slide the vial under for
//      the heart only. (The head is off while the powders go in: nothing distils without it.)
//
// A brew earns a rank, which goes in front of the game's name for the potion (Master Poison of Paralysis). Each rank
// above Failed adds a step of bonus on top of the game's potion, up to kMaxBonus for Master; a Failed brew comes out
// kFailedPenalty weaker than the game's own.

#include "Math.h"

namespace hb
{
	constexpr double kMaxBonus = 0.20;       // Master: 20% stronger, longer and dearer than the game's
	constexpr double kFailedPenalty = 0.05;  // Failed: 5% weaker, shorter and cheaper

	enum class Rank
	{
		Failed = 0,      // kFailedPenalty weaker than the game's
		Apprentice = 1,  // a quarter of the bonus
		Adept = 2,       // half
		Expert = 3,      // three quarters
		Master = 4       // all of it
	};

	// ------------------------------------------------------------------ where things are
	// Game units, z up, the worktop at z = 0; you look at the bench from the front (-y). tools/make_meshes.py makes
	// Hearthbrew's own things to these; the game's own are fitted into the same spaces.
	namespace layout
	{
		constexpr double kTopW = 70.0, kTopD = 36.0;

		// the ingredients, waiting their turn down the left
		constexpr double kRackX = -27.0, kRackY0 = 8.0, kRackStep = -5.5;

		// the mortar (its bowl's inside: radius, floor, rim) and the pestle
		constexpr double kMortarX = -14.0, kMortarY = -2.0;
		constexpr double kMortarR = 3.4, kMortarIn = 2.4, kMortarFloor = 0.8, kMortarRim = 2.9;  // (both mortars this size)
		constexpr double kPestleLen = 5.6;

		// the juicing bowl (berries crushed with a pestle of its own), at the front on the left
		constexpr double kJuicerX = -19.0, kJuicerY = -13.0, kJuicerR = 3.2;

		// the cutting board (what's chopped: mushrooms, hearts, flesh; its handle at +x) and its knife laid behind it,
		// front left of the dishes
		constexpr double kBoardX = -10.0, kBoardY = -12.6, kBoardW = 11.0, kBoardD = 6.4, kBoardH = 0.45;
		constexpr double kKnifeX = -10.5, kKnifeY = -8.0, kKnifeLen = 6.4;
		// the second mortar (the same as the first), where what's chopped is mashed to a paste: beside the board, left
		constexpr double kPasteX = -16.0, kPasteY = 10.0, kPasteK = 1.0;  // (well behind the other)

		// the dishes the powders wait in, along the front
		constexpr double kDishY = -12.8, kDishX0 = -1.0, kDishStep = 5.6, kDishR = 2.4;

		// The distiller is the game's own (meshes\Furniture\AlchemyWorkbench.nif: its burner, the flask on the burner's
		// cage, the bulb on its stand, the hose and the retort on its dish), at kAppScale of its size, stood on a wooden
		// plinth kPlinthH high (so a vial fits under the retort's beak). Its mesh space (x, y, z) is here at
		// (kAppX, kAppY, kAppZ) + (x, y, z) * kAppScale; the places below are the mesh's, worked out the same way.
		constexpr double kAppScale = 0.38, kPlinthH = 3.2;
		constexpr double kAppX = 21.0 - 25.0 * kAppScale, kAppY = 3.2 - 95.0 * kAppScale, kAppZ = kPlinthH - 65.9 * kAppScale;
		constexpr double kBaseX = 21.8, kBaseY = 5.2, kBaseR = 12.8;  // the round stone base it stands on
		// the base's top: the game's alchemy table's own round top (its stone, its inlaid star), kBaseScale of its size, its
		// top (the mesh's z 66, its middle at 0, 70.8) at kPlinthH; under it a short foot of ours. Its stone (52.5 across
		// the middle, in the mesh) out to the foot's edge
		constexpr double kBaseScale = (kBaseR - 0.45) / 52.5, kBaseFoot = kPlinthH - 12.0 * kBaseScale;
		// the burner (its middle, its pot's top where the coals lie inside its cage)
		constexpr double kBurnerX = kAppX + 7.85 * kAppScale, kBurnerY = kAppY + 111.95 * kAppScale, kFlameZ = kAppZ + 93.8 * kAppScale;
		constexpr double kPanR = 1.25, kPanLow = kFlameZ - 0.2, kPanHigh = kPanLow, kCoalZ = 0.3;  // (the coals, on the grate on the burner's top rim: in sight)
		constexpr double kHandleDeg = 270.0;  // (the burner's air vent: a slide on the front of its pot, kDamperZ up)
		constexpr double kDamperZ = kAppZ + 76.0 * kAppScale;
		constexpr double kPostX = kBurnerX, kPostY = kBurnerY + 5.0;  // (unused)
		// the charcoal waiting in a dish, the bellows (its nozzle's end, pointing at the burner), the candle and its taper
		constexpr double kCoalsX = 1.0, kCoalsY = -1.5;
		// (the bellows' nozzle in the burner's grate, the opening in the front of its pot; the bellows on a crate)
		constexpr double kBellowsX = kAppX + 3.8 * kAppScale, kBellowsY = kAppY + 103.5 * kAppScale, kBellowsZ = kAppZ + 77.0 * kAppScale - 0.3;
		constexpr double kCandleX = -4.0, kCandleY = -0.5, kCandleH = 4.0;  // (beside the charcoal; ours this high)
		constexpr double kCandleStickH = 7.5;  // the game's silver candlestick, this high
		constexpr double kTaperX = -9.3, kTaperY = -5.2;
		// the flask on the burner: its top (where it's poured into, and stoppered), the water in it
		constexpr double kFlaskX = kAppX + 7.8 * kAppScale, kFlaskY = kAppY + 111.85 * kAppScale, kFlaskZ = kAppZ + 102.3 * kAppScale;  // its bottom
		constexpr double kBulbR = 6.75 * kAppScale, kBulbRz = 5.0 * kAppScale, kBulbZ = kAppZ + 107.3 * kAppScale;  // (round and a little squat, as the game's: it sits in the stand's ring)
		constexpr double kNeckR = 2.2 * kAppScale, kNeckTop = kAppZ + 115.0 * kAppScale;  // (its wide mouth)
		constexpr double kLiquidZ = kAppZ + 107.0 * kAppScale;  // the water's surface

		// the stopper's top, the retort's beak (the spout), the slop dish under it
		constexpr double kHeadTop = kNeckTop + 1.0;
		constexpr double kSpoutX = kAppX + 9.0 * kAppScale, kSpoutY = kAppY + 65.9 * kAppScale, kSpoutZ = kAppZ + 70.4 * kAppScale + 0.4;
		constexpr double kSlopR = 1.3;
		// the retort's liquid (the distillate gathering): its bottom and top
		constexpr double kRetortLo = kAppZ + 67.4 * kAppScale, kRetortHi = kAppZ + 76.3 * kAppScale;

		// the vial: under the spout, or standing aside in front
		constexpr double kVialAsideX = 22.5, kVialAsideY = -11.5;
		constexpr double kVialH = 3.8;
	}

	const char* RankName(Rank a_rank);
	// What the rank adds to the game's potion: 0.1 is 10% stronger, -0.05 is 5% weaker
	double      RankBonus(Rank a_rank, double a_maxBonus = kMaxBonus, double a_failedPenalty = kFailedPenalty);

	// ------------------------------------------------------------------ the scoring
	struct Line
	{
		const char* label = "";    // "The grind"
		const char* verdict = "";  // "Fine and even"
		double      score = 0.0;   // 0..1
	};

	struct Result
	{
		Rank   rank = Rank::Failed;
		double quality = 0.0;  // 0..1, the weighted lines
		double bonus = 0.0;    // on the game's potion, the rank's step (0.1: 10% stronger, -0.05: 5% weaker)
		Line   lines[8]{};
		int    count = 0;
	};

	// How a stretch went in the heat: the share of the time the flask sat in the window.
	struct HeatLog
	{
		double lo = 0.45, hi = 0.75;
		double time = 0.0, inZone = 0.0, hot = 0.0, cold = 0.0;
		void   Add(double a_temp, double a_dt);
		double Score() const;
		const char* Verdict() const;
	};

	// ------------------------------------------------------------------ an ingredient
	// Hardness 0 (a petal) .. 1 (a bone, a crystal) decides how fine it wants grinding, how slowly it grinds, and how
	// long it takes to go into the water. The plugin works it out from the ingredient (Hardness() in the plugin).
	struct Reagent
	{
		static constexpr double kDose = 1.0;  // one measured dose

		double hardness = 0.5;
		bool   grind = true;      // ground in the mortar (false: a liquid, or a powder already: straight into a dish)
		bool   paste = false;     // crushed to a paste, not a powder (garlic): its fineness is how smooth
		bool   chop = false;      // chopped with a knife on the board, not ground (a mushroom, a heart): its fineness is how small
		double ground = 0.0;      // 0 whole .. 1 dust
		double dosed = 0.0;       // how much has gone into the flask (kDose is right)
		int    order = -1;        // when it went in (0 first), -1 not yet
		double dissolved = 0.0;   // 0 .. 1, gone into the water
		bool   early = false;     // went in before the one before it had dissolved
		bool   cold = false;      // went in before the water was warm

		double Target() const { return 0.3 + 0.6 * hardness; }  // the fineness it wants
		bool   Paste() const { return ground > Target() + 0.12; }
		// A turn of the pestle round the bowl: this far (units) at this pressure (0..1)
		void   Grind(double a_travel, double a_pressure);
		void   Chop();  // a stroke of the knife through it (harder things take more)
		double ChopLimit() const { return Target() * 0.55; }  // as fine as chopping gets it (then it's mashed to a paste)
		double GrindScore() const;
		double DoseScore() const;
		const char* GrindVerdict() const;
	};

	// ------------------------------------------------------------------ the brazier
	// Charcoal in an iron pan under the flask. Lumps go in cold and catch from the ones burning (a few seconds each,
	// quicker with air); burning ones slowly burn away. The bellows blow air in: the coals flare, then settle. How
	// much of the coals' heat reaches the flask goes by how high the pan is wound up its post.
	class Brazier
	{
	public:
		static constexpr int kMaxCoals = 6;
		static constexpr int kNotches = 8;  // the post's notches: 0 at the bottom .. kNotches - 1 right under the flask

		bool   AddCoal();  // false: the pan's full
		bool   Light();    // false: nothing in it to light
		void   Pump();     // a breath of the bellows
		void   SetNotch(int a_notch);
		int    Notch() const { return _notch; }
		double Height() const { return _height; }  // 0 .. 1, eased toward the notch
		void   Step(double a_dt);

		bool   Lit() const { return _lit; }
		int    Coals() const;                       // lumps in the pan
		double Burning() const { return _burning; } // coals' worth alight
		double Fresh() const { return _fresh; }     // coals' worth not yet caught
		double Glow() const { return _glow; }       // 0 .. ~1.4
		double Air() const { return _air; }         // 0 .. 1, the last pumps
		double Flame() const;                       // the heat reaching the flask: 0 .. ~1.2 (as the burner's flame)

	private:
		double _fresh = 0.0, _burning = 0.0, _glow = 0.0, _air = 0.0, _height = 0.5;
		int    _notch = 4;
		bool   _lit = false;
	};

	// ------------------------------------------------------------------ the burner (the tests' plain heat source)
	// An oil lamp under the flask with a knob for its wick: the flame follows the knob in a second or two, the flask
	// follows the flame slowly.
	class Burner
	{
	public:
		void   SetWick(double a_wick) { _wick = m::Clamp(a_wick, 0.0, 1.0); }
		double Wick() const { return _wick; }
		void   Step(double a_dt);
		double Flame() const { return _flame; }  // 0 (out) .. 1 (full)

	private:
		double _wick = 0.0, _flame = 0.0;
	};

	// ------------------------------------------------------------------ the flask and the alembic
	class Flask
	{
	public:
		static constexpr int kMax = 4;

		// The distillate, as a share of all there is: heads, then the heart, then the tails
		static constexpr double kHeads = 0.12, kTails = 0.80;

		// The water's temperature (0 cold .. 1 a hard boil) and what it means
		static constexpr double kSimmerLo = 0.45, kSimmerHi = 0.75;  // steeping
		static constexpr double kDistil = 0.78;                      // drops come off the alembic above this
		static constexpr double kScorch = 0.96;                      // and above this it's too hot: the cut smears

		// a_grind: which of them are ground (null: all of them)
		Flask(const double* a_hardness, int a_count, const bool* a_grind = nullptr);

		int      Count() const { return _n; }
		Reagent& At(int a_i) { return _r[a_i]; }
		const Reagent& At(int a_i) const { return _r[a_i]; }

		// Pour from the i-th dish: this much (doses). False with the alembic's head on (it's sealed).
		bool   Pour(int a_i, double a_amount);
		// The alembic's head seated on the neck (true) or lifted off. Lifting it off stops the distilling.
		void   SetHead(bool a_on) { _head = a_on; if (!a_on) _distilling = false; }
		bool   HeadOn() const { return _head; }
		bool   Distilling() const { return _distilling; }
		bool   AllIn() const;

		// The vial under the spout (true) or the slop dish (false)
		void   SetVial(bool a_under) { _vial = a_under; }
		bool   VialUnder() const { return _vial; }

		void   Step(double a_dt, double a_flame);

		double Temp() const { return _temp; }
		bool   Bubbling() const { return _temp > kSimmerLo - 0.03; }
		bool   Boiling() const { return _temp > kDistil; }
		double Steeped() const { return _steep; }     // 0 .. 1
		double Run() const { return _run; }           // 0 .. 1 of the distillate has come off
		bool   Dripping() const { return _dripRate > 0.0 && _run < 1.0; }
		double DripRate() const { return _dripRate; }  // share of the whole per second
		// How cloudy the drop coming off right now is: 1 heads/tails at their worst .. 0 clear
		double Cloudiness() const;
		bool   Done() const { return _run >= 1.0; }
		double InVial() const { return _vHeads + _vHeart + _vTails + _vSmeared; }  // (the smeared heart too: it came over)
		double HeartInVial() const { return _vHeart; }
		double CutInVial() const { return _vHeads + _vTails + _vSmeared * 0.4; }  // (what clouds it)

		// Drops since the last call (for sounds and the splashes): how many fell, and how many of them into the vial
		int    TakeDrops(int& a_intoVial);

		Result Score(double a_maxBonus = kMaxBonus, double a_failedPenalty = kFailedPenalty) const;

	private:
		Reagent _r[kMax]{};
		int     _n = 0, _added = 0;
		double  _temp = 0.1;
		double  _steep = 0.0;
		bool    _distilling = false, _vial = false, _head = false;
		double  _run = 0.0, _dripRate = 0.0, _drip = 0.0;
		int     _drops = 0, _dropsVial = 0;
		double  _vHeads = 0.0, _vHeart = 0.0, _vTails = 0.0, _vSmeared = 0.0;
		double  _scorch = 0.0;
		HeatLog _heat{ kSimmerLo, kSimmerHi };
	};

	// Puts the weighted lines together into a quality, a rank and its bonus. How far the quality goes from 0.3 (nothing
	// earned) to 0.95 (flawless) decides the rank. a_key is the line that says whether there's a potion worth the name
	// at all: the rank can't go past that line's own score.
	Result Grade(const Line* a_lines, const double* a_weights, int a_count, int a_key, double a_maxBonus, double a_failedPenalty);
}
