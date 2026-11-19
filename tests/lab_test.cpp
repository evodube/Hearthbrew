// Hearthbrew's lab, played by script: a careful alchemist is a Master, a careless one Failed (5% weaker than the game's).
#include "../src/sim/Lab.h"

#include <cmath>
#include <cstdio>

using namespace hb;

static int g_fail = 0;
#define CHECK(c, ...)                                        \
	do {                                                     \
		if (!(c)) {                                          \
			std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			std::printf(__VA_ARGS__);                        \
			std::printf("\n");                               \
			++g_fail;                                        \
		}                                                    \
	} while (0)

static void Print(const char* a_name, const Result& r)
{
	std::printf("%-18s %-10s %+3.0f%%  q %.2f", a_name, RankName(r.rank), r.bonus * 100.0, r.quality);
	for (int i = 0; i < r.count; ++i) {
		std::printf(" | %s: %s (%.2f)", r.lines[i].label, r.lines[i].verdict, r.lines[i].score);
	}
	std::printf("\n");
}

constexpr double kDt = 1.0 / 60;

struct Bench
{
	Burner b;
	Flask  f;
	double t = 0.0;
	explicit Bench(const double* a_h, int a_n) :
		f(a_h, a_n) {}
	void Run(double a_s)
	{
		for (double e = 0.0; e < a_s; e += kDt) {
			b.Step(kDt);
			f.Step(kDt, b.Flame());
			t += kDt;
		}
	}
	// Turn the knob until the flask sits near a temperature, the way a player watches the bubbles
	void HoldAt(double a_temp, double a_s)
	{
		for (double e = 0.0; e < a_s; e += kDt) {
			const double want = a_temp - 0.1;  // the flask settles at 0.1 + flame
			b.SetWick(want + (a_temp - f.Temp()) * 1.5);
			Run(kDt);
		}
	}
};

static void GrindTo(Reagent& r, double a_target)
{
	while (r.ground < a_target - 0.01) {
		r.Grind(2.0, 0.8);
	}
}

static void TestGrind()
{
	Reagent petal, bone;
	petal.hardness = 0.1;
	bone.hardness = 1.0;
	int petalTurns = 0, boneTurns = 0;
	while (petal.ground < petal.Target()) {
		petal.Grind(19.0, 0.8);  // once round the bowl
		++petalTurns;
	}
	while (bone.ground < bone.Target()) {
		bone.Grind(19.0, 0.8);
		++boneTurns;
	}
	std::printf("turns to grind: petal %d, bone %d\n", petalTurns, boneTurns);
	CHECK(petalTurns <= 3 && boneTurns >= 6 && boneTurns <= 12, "petal %d turns, bone %d", petalTurns, boneTurns);

	Reagent r;
	r.hardness = 0.5;
	GrindTo(r, r.Target());
	CHECK(r.GrindScore() > 0.99, "on target scores %.2f", r.GrindScore());
	Reagent p = r;
	GrindTo(p, 1.0);
	CHECK(p.Paste() && p.GrindScore() < 0.4, "paste scores %.2f", p.GrindScore());
	Reagent c;
	c.hardness = 0.5;
	GrindTo(c, 0.35);
	CHECK(c.GrindScore() < 0.75 && c.GrindScore() > p.GrindScore(), "coarse %.2f, should beat paste %.2f", c.GrindScore(), p.GrindScore());
}

static void TestBurner()
{
	const double h[1] = { 0.5 };
	Bench k(h, 1);
	k.b.SetWick(0.5);
	k.Run(40.0);
	CHECK(std::abs(k.f.Temp() - 0.6) < 0.03, "half wick settles at a simmer: %.2f", k.f.Temp());
	CHECK(k.f.Bubbling() && !k.f.Boiling(), "simmering, not boiling");
	k.b.SetWick(0.0);
	k.Run(3.0);
	CHECK(k.f.Temp() > 0.4, "the flask cools slowly: %.2f after 3 s", k.f.Temp());
}

// The brazier: unlit gives nothing; three coals lit, wound halfway up, settle the flask to distilling; the bellows
// flare it; wound down it falls back to a simmer; left alone it burns down
static void TestBrazier()
{
	const double h[1] = { 0.5 };
	Brazier      z;
	Flask        f(h, 1);
	auto run = [&](double a_s) {
		for (double e = 0.0; e < a_s; e += kDt) {
			z.Step(kDt);
			f.Step(kDt, z.Flame());
		}
	};
	CHECK(!z.Light(), "nothing to light in an empty pan");
	for (int k = 0; k < 3; ++k) {
		z.AddCoal();
	}
	z.SetNotch(4);
	run(5.0);
	CHECK(z.Flame() < 0.01, "cold coals give no heat: %.2f", z.Flame());
	CHECK(z.Light(), "lit");
	run(30.0);
	CHECK(z.Burning() > 2.0 && z.Fresh() < 0.4, "the coals have caught: %.2f burning, %.2f cold", z.Burning(), z.Fresh());
	CHECK(f.Temp() > Flask::kDistil - 0.06 && f.Temp() < Flask::kScorch, "halfway up, three coals distil: %.2f", f.Temp());
	const double before = z.Flame();
	z.Pump();
	z.Pump();
	run(1.0);
	CHECK(z.Flame() > before * 1.15, "the bellows flare it: %.2f -> %.2f", before, z.Flame());
	z.SetNotch(0);
	run(25.0);
	CHECK(f.Temp() < Flask::kDistil - 0.05, "wound down, it cools: %.2f", f.Temp());
	run(400.0);
	CHECK(z.Coals() <= 1, "left alone it burns down: %d lumps", z.Coals());
	for (int k = 0; k < 10; ++k) {
		z.AddCoal();
	}
	CHECK(z.Coals() <= Brazier::kMaxCoals, "the pan holds %d at most: %d", Brazier::kMaxCoals, z.Coals());
}

// Chopped: the knife takes it only so far; mashed in the mortar after, it can be just right
static void TestChop()
{
	Reagent r;
	r.hardness = 0.4;
	r.chop = true;
	r.paste = true;
	for (int k = 0; k < 40; ++k) {
		r.Chop();
	}
	CHECK(std::abs(r.ground - r.ChopLimit()) < 1e-9 && r.GrindScore() < 0.6, "chopping alone stops short: %.2f (score %.2f)", r.ground, r.GrindScore());
	while (r.ground < r.Target()) {
		r.Grind(1.0, 1.0);
	}
	CHECK(r.GrindScore() > 0.95, "mashed to a paste it's right: %.2f", r.GrindScore());
}

// The careful alchemist: grinds each to its fineness, simmers, hardest first, waits, steeps, cuts the heart clean
static Result Careful(const double* h, int n, bool a_print, double a_max = kMaxBonus)
{
	Bench k(h, n);
	for (int i = 0; i < n; ++i) {
		GrindTo(k.f.At(i), k.f.At(i).Target());
	}
	k.HoldAt(0.6, 20.0);
	// hardest first
	int order[Flask::kMax] = { 0, 1, 2, 3 };
	for (int a = 0; a < n; ++a) {
		for (int b = a + 1; b < n; ++b) {
			if (h[order[b]] > h[order[a]]) {
				const int t = order[a];
				order[a] = order[b];
				order[b] = t;
			}
		}
	}
	for (int j = 0; j < n; ++j) {
		k.f.Pour(order[j], 1.0);
		while (k.f.At(order[j]).dissolved < 0.9) {
			k.HoldAt(0.6, kDt);
		}
	}
	while (k.f.Steeped() < 1.0) {
		k.HoldAt(0.6, kDt);
	}
	// the head on, up to distil: the heads into the slop dish, the heart into the vial, pulled away when it clouds
	k.f.SetHead(true);
	int guard = 0;
	while (!k.f.Done() && ++guard < 60 * 300) {
		k.HoldAt(0.88, kDt);
		if (k.f.Dripping()) {
			k.f.SetVial(k.f.Cloudiness() < 0.02);
		}
	}
	const Result r = k.f.Score(a_max);
	if (a_print) {
		Print("careful", r);
	}
	return r;
}

static void TestCareful()
{
	const double two[2] = { 0.2, 0.9 };
	const double three[3] = { 0.5, 1.0, 0.1 };
	const Result a = Careful(two, 2, true);
	const Result b = Careful(three, 3, true);
	CHECK(a.rank == Rank::Master && a.bonus == kMaxBonus, "careful two-ingredient brew is %s +%.0f%%", RankName(a.rank), a.bonus * 100);
	CHECK(b.rank == Rank::Master, "careful three-ingredient brew is %s (%.2f)", RankName(b.rank), b.quality);
	CHECK(std::abs(Careful(two, 2, false, 0.4).bonus - 0.4) < 1e-9, "the INI's MaxBonus is what a Master earns");
}

static void TestCareless()
{
	// Grinds nothing, dumps it all into cold water, cranks the flame, holds the vial under the whole time
	const double h[3] = { 0.1, 0.5, 1.0 };
	Bench k(h, 3);
	k.f.Pour(0, 2.0);
	k.f.Pour(1, 0.3);
	k.f.Pour(2, 1.0);
	k.b.SetWick(1.0);
	k.f.SetVial(true);
	k.Run(120.0);
	const Result r = k.f.Score();
	Print("careless", r);
	CHECK(r.rank == Rank::Failed && std::abs(r.bonus + 0.05) < 1e-9, "careless brew is %s %+.0f%%: 5%% weaker than the game's", RankName(r.rank), r.bonus * 100);
}

static void TestMiddling()
{
	// Grinds well and keeps the simmer, but leaves the vial under through the heads
	const double h[2] = { 0.3, 0.8 };
	Bench k(h, 2);
	for (int i = 0; i < 2; ++i) {
		GrindTo(k.f.At(i), k.f.At(i).Target());
	}
	k.HoldAt(0.6, 20.0);
	k.f.Pour(1, 1.0);
	while (k.f.At(1).dissolved < 0.9) {
		k.HoldAt(0.6, kDt);
	}
	k.f.Pour(0, 1.0);
	k.HoldAt(0.6, 16.0);
	k.f.SetHead(true);
	k.f.SetVial(true);
	int guard = 0;
	while (!k.f.Done() && ++guard < 60 * 300) {
		k.HoldAt(0.88, kDt);
		if (k.f.Run() > Flask::kTails) {
			k.f.SetVial(false);
		}
	}
	const Result r = k.f.Score();
	Print("caught the heads", r);
	CHECK(r.rank == Rank::Adept || r.rank == Rank::Apprentice, "heads in the vial: %s", RankName(r.rank));
	CHECK(r.lines[5].score < 0.85, "the cut shows it: %.2f", r.lines[5].score);
}

static void TestScorch()
{
	// A good brew, distilled at full flame: the heart comes over muddied
	const double h[2] = { 0.3, 0.8 };
	Bench k(h, 2);
	for (int i = 0; i < 2; ++i) {
		GrindTo(k.f.At(i), k.f.At(i).Target());
	}
	k.HoldAt(0.6, 20.0);
	k.f.Pour(1, 1.0);
	while (k.f.At(1).dissolved < 0.9) {
		k.HoldAt(0.6, kDt);
	}
	k.f.Pour(0, 1.0);
	while (k.f.Steeped() < 1.0) {
		k.HoldAt(0.6, kDt);
	}
	k.f.SetHead(true);
	k.b.SetWick(1.0);
	int guard = 0;
	while (!k.f.Done() && ++guard < 60 * 300) {
		k.Run(kDt);
		k.f.SetVial(k.f.Run() > Flask::kHeads && k.f.Run() < Flask::kTails);
	}
	const Result r = k.f.Score();
	Print("full flame", r);
	CHECK(r.rank < Rank::Expert, "boiling it hard is no Expert: %s", RankName(r.rank));
	CHECK(r.lines[5].score < 0.8, "the cut is muddied: %.2f", r.lines[5].score);
}

static void TestRanks()
{
	CHECK(std::abs(RankBonus(Rank::Failed) + 0.05) < 1e-9 && RankBonus(Rank::Failed, kMaxBonus, 0.0) == 0.0 && std::abs(RankBonus(Rank::Adept) - 0.10) < 1e-9 && RankBonus(Rank::Master) == kMaxBonus, "the steps");
	for (int k = 0; k <= 100; ++k) {  // the rank never goes down as the work gets better
		Line   a{ "a", "", k / 100.0 }, b{ "b", "", k / 100.0 };
		Line   lo[2] = { a, b };
		double w[2] = { 1, 1 };
		static Rank last = Rank::Failed;
		const Rank r = Grade(lo, w, 2, 1, kMaxBonus, kFailedPenalty).rank;
		CHECK(r >= last, "rank fell at %.2f", k / 100.0);
		last = r;
	}
}

static void TestLiquid()
{
	// an egg (a liquid, not ground) and a root: the egg's left as it is, and still a Master
	const double h[2] = { 0.05, 0.7 };
	const bool   g[2] = { false, true };
	Bench        k(h, 2);
	k.f = Flask(h, 2, g);
	CHECK(k.f.At(0).GrindScore() == 1.0, "an egg isn't ground: %.2f", k.f.At(0).GrindScore());
	GrindTo(k.f.At(1), k.f.At(1).Target());
	k.HoldAt(0.6, 20.0);
	k.f.Pour(1, 1.0);
	while (k.f.At(1).dissolved < 0.9) {
		k.HoldAt(0.6, kDt);
	}
	k.f.Pour(0, 1.0);
	while (k.f.Steeped() < 1.0) {
		k.HoldAt(0.6, kDt);
	}
	k.f.SetHead(true);
	int guard = 0;
	while (!k.f.Done() && ++guard < 60 * 300) {
		k.HoldAt(0.88, kDt);
		if (k.f.Dripping()) {
			k.f.SetVial(k.f.Cloudiness() < 0.02);
		}
	}
	const Result r = k.f.Score();
	Print("egg and root", r);
	CHECK(r.rank == Rank::Master, "an egg and a root brewed well: %s", RankName(r.rank));
	const double e[2] = { 0.05, 0.1 };
	const bool   none[2] = { false, false };
	Flask        f(e, 2, none);
	CHECK(f.Score().count == 4, "nothing ground: no grind or paste line, and no order line (%d lines)", f.Score().count);
}

static void TestSealed()
{
	const double h[2] = { 0.3, 0.8 };
	Bench k(h, 2);
	k.HoldAt(0.6, 15.0);
	k.f.Pour(0, 1.0);
	k.f.Pour(1, 1.0);
	k.HoldAt(0.9, 10.0);
	CHECK(!k.f.Dripping(), "no head, no distilling: it boils away");
	k.f.SetHead(true);
	k.HoldAt(0.9, 10.0);
	CHECK(k.f.Dripping(), "distilling once the head's on and it boils");
	CHECK(!k.f.Pour(0, 0.5), "nothing more goes in with the head on");
	int intoVial = 0;
	const int drops = k.f.TakeDrops(intoVial);
	CHECK(drops > 0 && intoVial == 0, "drops into the slop dish: %d (%d in the vial)", drops, intoVial);
}

int main()
{
	TestGrind();
	TestBurner();
	TestBrazier();
	TestChop();
	TestCareful();
	TestCareless();
	TestMiddling();
	TestScorch();
	TestRanks();
	TestLiquid();
	TestSealed();
	if (g_fail) {
		std::printf("%d failed\n", g_fail);
		return 1;
	}
	std::printf("all passed\n");
	return 0;
}
