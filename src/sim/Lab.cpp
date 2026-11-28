#include "Lab.h"

#include <algorithm>
#include <cmath>

namespace hb
{
	namespace
	{
		double Lag(double a_value, double a_target, double a_tau, double a_dt) { return a_value + (a_target - a_value) * a_dt / (a_tau + a_dt); }

		constexpr double kWarm = 0.4;           // below this the water's too cold for a powder to take
		constexpr double kDropsPerRun = 120.0;  // drops in the whole distillate
	}

	const char* RankName(Rank a_rank)
	{
		switch (a_rank) {
		case Rank::Apprentice:
			return "Apprentice";
		case Rank::Adept:
			return "Adept";
		case Rank::Expert:
			return "Expert";
		case Rank::Master:
			return "Master";
		default:
			return "Failed";
		}
	}

	double RankBonus(Rank a_rank, double a_maxBonus, double a_failedPenalty)
	{
		if (a_rank == Rank::Failed) {
			return -m::Clamp(a_failedPenalty, 0.0, 0.9);
		}
		return m::Max(0.0, a_maxBonus) * static_cast<int>(a_rank) / 4.0;
	}

	// ------------------------------------------------------------------ the scoring
	void HeatLog::Add(double a_temp, double a_dt)
	{
		time += a_dt;
		if (a_temp < lo) {
			cold += a_dt;
		} else if (a_temp > hi) {
			hot += a_dt;
		} else {
			inZone += a_dt;
		}
	}

	double HeatLog::Score() const { return time > 0.0 ? inZone / time : 0.0; }

	const char* HeatLog::Verdict() const
	{
		const double s = Score();
		if (s >= 0.85) {
			return "A steady simmer";
		}
		if (s >= 0.6) {
			return hot > cold ? "Ran a little hot" : "Dipped a little cool";
		}
		return hot > cold ? "Boiled hard" : "Barely warm";
	}

	Result Grade(const Line* a_lines, const double* a_weights, int a_count, int a_key, double a_maxBonus, double a_failedPenalty)
	{
		Result r;
		double sum = 0.0, wsum = 0.0;
		for (int i = 0; i < a_count && r.count < 8; ++i) {
			if (a_weights[i] < 0.0) {
				continue;
			}
			r.lines[r.count++] = a_lines[i];
			sum += a_lines[i].score * a_weights[i];
			wsum += a_weights[i];
		}
		r.quality = wsum > 0.0 ? sum / wsum : 0.0;
		double share = m::Clamp((r.quality - 0.3) / 0.65, 0.0, 1.0);
		if (a_key >= 0 && a_key < a_count) {
			share = m::Min(share, a_lines[a_key].score);
		}
		if (share >= 0.9) {
			r.rank = Rank::Master;
		} else if (share >= 0.7) {
			r.rank = Rank::Expert;
		} else if (share >= 0.45) {
			r.rank = Rank::Adept;
		} else if (share >= 0.2) {
			r.rank = Rank::Apprentice;
		} else {
			r.rank = Rank::Failed;
		}
		r.bonus = RankBonus(r.rank, a_maxBonus, a_failedPenalty);
		return r;
	}

	// ------------------------------------------------------------------ an ingredient
	void Reagent::Grind(double a_travel, double a_pressure)
	{
		// harder things grind slower; a light touch barely does anything
		const double p = m::Clamp(a_pressure, 0.0, 1.0);
		ground = m::Min(1.0, ground + m::Abs(a_travel) * p * 0.012 / (0.6 + hardness));
	}

	// chopping takes it only so far: the rest is mashing it to a paste in the mortar
	void Reagent::Chop() { ground = m::Min(ChopLimit(), ground + 0.06 / (0.7 + 0.5 * hardness)); }

	double Reagent::GrindScore() const
	{
		if (!grind) {
			return 1.0;  // nothing to grind
		}
		const double d = ground - Target();
		const double off = m::Abs(d) - 0.06;  // near enough is right
		if (off <= 0.0) {
			return 1.0;
		}
		return m::Max(0.0, 1.0 - off * (d > 0.0 ? 4.0 : 2.5));  // paste is worse than coarse
	}

	const char* Reagent::GrindVerdict() const
	{
		const double d = ground - Target();
		if (ground < 0.05) {
			return "Went in whole";
		}
		if (chop && ground < ChopLimit() + 0.02) {
			return "Chopped, never mashed";
		}
		if (paste) {
			return d < -0.18 ? "Still in lumps" : d < -0.06 ? "A little lumpy" : d <= 0.06 ? "Crushed to a smooth paste" : "Mashed too long";
		}
		if (d < -0.18) {
			return "Coarse and lumpy";
		}
		if (d < -0.06) {
			return "A little coarse";
		}
		if (d <= 0.06) {
			return "Ground just right";
		}
		return Paste() ? "Ground to paste" : "A little fine";
	}

	double Reagent::DoseScore() const
	{
		if (dosed < 0.85) {
			return dosed / 0.85;
		}
		if (dosed > 1.15) {
			return m::Max(0.0, 1.0 - (dosed - 1.15) * 1.5);
		}
		return 1.0;
	}

	// ------------------------------------------------------------------ the burner
	void Burner::Step(double a_dt) { _flame = Lag(_flame, _wick, 1.2, a_dt); }

	// ------------------------------------------------------------------ the brazier
	bool Brazier::AddCoal()
	{
		if (Coals() >= kMaxCoals) {
			return false;
		}
		_fresh += 1.0;
		return true;
	}

	bool Brazier::Light()
	{
		if (_fresh + _burning < 0.1) {
			return false;
		}
		if (!_lit) {
			_lit = true;
			const double catchNow = m::Clamp(_fresh, 0.0, 0.5);  // the tinder under it: half a lump catches at once
			_fresh -= catchNow;
			_burning += catchNow;
		}
		return true;
	}

	void Brazier::Pump() { _air = m::Clamp(_air + 0.4, 0.0, 1.0); }

	void Brazier::SetNotch(int a_notch) { _notch = a_notch < 0 ? 0 : (a_notch >= kNotches ? kNotches - 1 : a_notch); }

	int Brazier::Coals() const
	{
		const double all = _fresh + _burning;
		return all < 0.05 ? 0 : static_cast<int>(std::ceil(all - 0.05));
	}

	void Brazier::Step(double a_dt)
	{
		_height = Lag(_height, static_cast<double>(_notch) / (kNotches - 1), 0.15, a_dt);
		if (_lit) {
			// cold lumps catch from the burning ones (quicker as more burn, and with air)
			const double catchRate = (0.12 + 0.1 * (std::min)(_burning, 3.0)) * (1.0 + 2.0 * _air);
			const double caught = (std::min)(_fresh, _fresh * catchRate * a_dt + (_fresh > 0 ? 0.02 * a_dt : 0.0));
			_fresh -= caught;
			_burning += caught;
			// and burn away: a lump lasts a minute and a half or so, less with the bellows going
			_burning -= _burning * (0.009 + 0.012 * _air) * a_dt + 0.0015 * a_dt;
			if (_burning <= 0.02) {
				_burning = 0.0;
				_lit = false;  // gone out (fresh lumps left in it want lighting again)
			}
		}
		_air = (std::max)(0.0, _air - 0.4 * a_dt);
		const double target = _lit ? (std::min)(1.3, _burning / 2.6) * (1.0 + 0.55 * _air) : 0.0;
		_glow = Lag(_glow, target, target > _glow ? 1.2 : 2.5, a_dt);
	}

	double Brazier::Flame() const { return _glow * (0.4 + 0.6 * _height); }

	// ------------------------------------------------------------------ the flask
	Flask::Flask(const double* a_hardness, int a_count, const bool* a_grind)
	{
		_n = a_count < 0 ? 0 : (a_count > kMax ? kMax : a_count);
		for (int i = 0; i < _n; ++i) {
			_r[i].hardness = m::Clamp(a_hardness[i], 0.0, 1.0);
			_r[i].grind = a_grind ? a_grind[i] : true;
			if (!_r[i].grind) {
				_r[i].ground = _r[i].Target();  // as it comes
			}
		}
	}

	bool Flask::Pour(int a_i, double a_amount)
	{
		if (_head || a_i < 0 || a_i >= _n || a_amount <= 0.0) {
			return false;
		}
		Reagent& r = _r[a_i];
		if (r.order < 0) {
			r.order = _added++;
			r.cold = _temp < kWarm;
			for (int j = 0; j < _n && r.order > 0; ++j) {
				if (j != a_i && _r[j].order == r.order - 1 && _r[j].dissolved < 0.85) {
					r.early = true;
				}
			}
		}
		r.dosed += a_amount;
		return true;
	}

	bool Flask::AllIn() const
	{
		for (int i = 0; i < _n; ++i) {
			if (_r[i].order < 0) {
				return false;
			}
		}
		return _n > 0;
	}

	double Flask::Cloudiness() const
	{
		const double run = _run;
		double c;
		if (run < kHeads) {
			const double t = 1.0 - run / kHeads;
			c = t * t * 0.6 + t * 0.4;  // clears quickest at the end of the heads
		} else if (run < kTails) {
			c = 0.0;
		} else {
			const double t = (run - kTails) / (1.0 - kTails);
			c = m::Min(1.0, t * 1.6);
		}
		if (_temp > kScorch) {
			c = m::Max(c, 0.45);  // boiled too hard, everything comes over at once
		}
		return c;
	}

	void Flask::Step(double a_dt, double a_flame)
	{
		_temp = Lag(_temp, 0.1 + a_flame * 1.0, 5.0, a_dt);
		if (_temp > kScorch) {
			_scorch += a_dt;
		}

		// the powders go into the water
		for (int i = 0; i < _n; ++i) {
			Reagent& r = _r[i];
			if (r.order >= 0 && _temp >= kWarm) {
				r.dissolved = m::Min(1.0, r.dissolved + a_dt / (2.0 + 3.0 * r.hardness));
			}
		}

		if (!_distilling) {
			if (_added > 0) {
				_heat.Add(_temp, a_dt);
			}
			if (AllIn() && _temp >= kSimmerLo && _temp <= kDistil) {
				_steep = m::Min(1.0, _steep + a_dt / 14.0);
			}
			if (_head && AllIn() && _temp > kDistil) {
				_distilling = true;  // the vapour's reached the alembic
			}
			_dripRate = 0.0;
			return;
		}

		// distilling
		_dripRate = _temp > kDistil ? 0.012 + (_temp - kDistil) / (1.0 - kDistil) * 0.06 : 0.0;
		if (_dripRate <= 0.0 || _run >= 1.0) {
			return;
		}
		const double a = _run;
		const double b = m::Min(1.0, _run + _dripRate * a_dt);
		_run = b;

		const double drop = (b - a) * kDropsPerRun;
		_drip += drop;
		while (_drip >= 1.0) {
			_drip -= 1.0;
			++_drops;
			if (_vial) {
				++_dropsVial;
			}
		}
		if (!_vial) {
			return;
		}
		auto Part = [&](double a_lo, double a_hi) { return m::Max(0.0, m::Min(b, a_hi) - m::Max(a, a_lo)); };
		const double heads = Part(0.0, kHeads), heart = Part(kHeads, kTails), tails = Part(kTails, 1.0);
		_vHeads += heads;
		_vTails += tails;
		if (_temp > kScorch) {
			_vSmeared += heart;  // the heart, but come over muddied
		} else {
			_vHeart += heart;
		}
	}

	int Flask::TakeDrops(int& a_intoVial)
	{
		const int n = _drops;
		a_intoVial = _dropsVial;
		_drops = _dropsVial = 0;
		return n;
	}

	Result Flask::Score(double a_maxBonus, double a_failedPenalty) const
	{
		// only what this recipe asked for: a line for something that wasn't done is left out (weight < 0)
		Line   lines[7];
		double w[7] = { 1.0, 1.0, -1.0, -1.0, 1.0, 0.8, 1.4 };  // (the measure and the order: not shown, not counted)

		// the grind (the powders) and the paste (what's chopped and mashed, or crushed): a liquid, or a powder already,
		// isn't either
		double grind = 0.0, paste = 0.0, dose = 0.0, worstG = 2.0, worstP = 2.0;
		int    worstGAt = 0, worstPAt = 0, ground = 0, pasted = 0;
		for (int i = 0; i < _n; ++i) {
			dose += _r[i].DoseScore();
			if (!_r[i].grind) {
				continue;
			}
			const double g = _r[i].GrindScore();
			if (_r[i].paste || _r[i].chop) {
				paste += g;
				++pasted;
				if (g < worstP) {
					worstP = g;
					worstPAt = i;
				}
			} else {
				grind += g;
				++ground;
				if (g < worstG) {
					worstG = g;
					worstGAt = i;
				}
			}
		}
		grind = ground ? grind / ground : 1.0;
		paste = pasted ? paste / pasted : 1.0;
		if (!ground) {
			w[0] = -1.0;
		}
		if (!pasted) {
			w[1] = -1.0;
		}
		dose = _n ? dose / _n : 0.0;
		lines[0] = { "The grind", grind >= 0.9 ? "Each one ground just right" : _r[worstGAt].GrindVerdict(), grind };
		lines[1] = { "The paste", paste >= 0.9 ? "Mashed to a smooth paste" : _r[worstPAt].GrindVerdict(), paste };

		bool over = false, under = false;
		for (int i = 0; i < _n; ++i) {
			over |= _r[i].dosed > 1.15;
			under |= _r[i].dosed < 0.85;
		}
		lines[2] = { "The measure", dose >= 0.95 ? "Measured to the grain" : (over && !under ? "A heavy hand" : (under && !over ? "Too little of some" : "Uneven measures")), dose };

		// the order: hardest first, and each once the last has gone in
		int pairs = 0, right = 0, timely = 0, added = 0;
		for (int k = 0; k < _added; ++k) {
			const Reagent* cur = nullptr;
			const Reagent* prev = nullptr;
			for (int i = 0; i < _n; ++i) {
				if (_r[i].order == k) {
					cur = &_r[i];
				} else if (_r[i].order == k - 1) {
					prev = &_r[i];
				}
			}
			if (!cur) {
				continue;
			}
			++added;
			if (!cur->early && !cur->cold) {
				++timely;
			}
			if (prev) {
				++pairs;
				if (prev->hardness >= cur->hardness - 0.05) {
					++right;
				}
			}
		}
		const double orderScore = pairs ? static_cast<double>(right) / pairs : 1.0;
		const double timing = added ? static_cast<double>(timely) / added : 0.0;
		const double order = added ? orderScore * 0.5 + timing * 0.5 : 0.0;
		const char*  orderWhy = "Each in its turn";
		if (orderScore < 0.99) {
			orderWhy = "Soft before hard";
		} else if (timing < 0.99) {
			bool cold = false;
			for (int i = 0; i < _n; ++i) {
				cold |= _r[i].cold;
			}
			orderWhy = cold ? "Into cold water" : "Rushed in together";
		}
		lines[3] = { "The order", orderWhy, order };  // (kept for the record: not shown, not counted)

		// the heat while it steeped, less any time it boiled too hard
		double heat = m::Max(0.0, _heat.Score() - _scorch * 0.04);
		lines[4] = { "The heat", _scorch > 1.0 ? "Boiled too hard" : _heat.Verdict(), heat };

		lines[5] = { "The steep", _steep >= 0.95 ? "Steeped through" : (_steep >= 0.6 ? "Not quite steeped" : "Hardly steeped"), _steep };

		// the distillate: how much of the clear middle of the run went into the vial, and how little of the cloudy
		// first and last drops
		const double total = _vHeads + _vHeart + _vTails + _vSmeared;
		double       cut = 0.0;
		const char*  cutWhy = "Nothing ran into the vial";
		if (total > 0.0) {
			// a muddied heart is still mostly the heart, a little cloudy
			const double heartFrac = (_vHeart + _vSmeared * 0.75) / (kTails - kHeads);
			const double dirty = (_vHeads + _vTails + _vSmeared * 0.15) / total;
			cut = m::Clamp(heartFrac * (1.0 - dirty * 2.5), 0.0, 1.0);
			if (_vSmeared > 0.1) {
				cutWhy = "Boiled too hard: it came over muddied";
			} else if (_vHeads > 0.03 && _vHeads >= _vTails) {
				cutWhy = "Caught the cloudy first drops";
			} else if (_vTails > 0.03) {
				cutWhy = "Let in the cloudy last drops";
			} else if (heartFrac < 0.85) {
				cutWhy = "Missed some of the clear drops";
			} else {
				cutWhy = "Clear as springwater";
			}
		}
		lines[6] = { "The distillate", cutWhy, cut };

		return Grade(lines, w, 7, 6, a_maxBonus, a_failedPenalty);
	}
}
