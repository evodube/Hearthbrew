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
//   5. Turn the flame up to distil: the first drops off the alembic are cloudy (the heads), then it runs clear
//      (the heart), then cloudy again (the tails). Slide the vial under for the heart only.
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
		double GrindScore() const;
		double DoseScore() const;
		const char* GrindVerdict() const;
	};

	// ------------------------------------------------------------------ the burner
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

		explicit Flask(const double* a_hardness, int a_count);

		int      Count() const { return _n; }
		Reagent& At(int a_i) { return _r[a_i]; }
		const Reagent& At(int a_i) const { return _r[a_i]; }

		// Pour from the i-th dish: this much (doses). False once the flask is distilling (it's sealed).
		bool   Pour(int a_i, double a_amount);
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
		double InVial() const { return _vHeads + _vHeart + _vTails; }
		double HeartInVial() const { return _vHeart; }
		double CutInVial() const { return _vHeads + _vTails; }

		// Drops since the last call (for sounds and the splashes): how many fell, and how many of them into the vial
		int    TakeDrops(int& a_intoVial);

		Result Score(double a_maxBonus = kMaxBonus, double a_failedPenalty = kFailedPenalty) const;

	private:
		Reagent _r[kMax]{};
		int     _n = 0, _added = 0;
		double  _temp = 0.1;
		double  _steep = 0.0;
		bool    _distilling = false, _vial = false;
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
