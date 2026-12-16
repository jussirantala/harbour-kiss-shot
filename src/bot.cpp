#include "bot.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <random>
#include <thread>
#include <vector>

namespace ks {

namespace {

using Clock = std::chrono::steady_clock;
constexpr double kDeg = M_PI / 180.0;

// A cut only exists while the cue ball still sends the object ball at the pocket: below
// this cosine the ghost ball would be behind the object ball.
constexpr double kMinCut = 0.35;

Vec2 rotate(Vec2 v, double a)
{
	const double c = std::cos(a), s = std::sin(a);
	return {v.x * c - v.y * s, v.x * s + v.y * c};
}

double angleOf(Vec2 v) { return std::atan2(v.y, v.x); }

bool onTable(const Game &g, int b) { return g.phys.balls[b].onTable; }
Vec2 posOf(const Game &g, int b) { return g.phys.balls[b].pos; }

bool insideCloth(Vec2 p, double margin)
{
	return p.x >= margin && p.x <= kTableW - margin && p.y >= margin && p.y <= kTableL - margin;
}

// ------------------------------------------------------------------------------------------
// Table geometry

// The balls `player` may legally hit first, from the groups in `g`.
std::vector<int> legalTargets(const Game &g, int player)
{
	std::vector<int> out;
	if (g.breakShot) { // anything in the rack is fair on the break
		for (int i = 1; i < kBallCount; ++i)
			if (onTable(g, i)) out.push_back(i);
		return out;
	}
	if (g.onEight(player)) {
		if (onTable(g, 8)) out.push_back(8);
		return out;
	}
	const Group mine = g.group[player];
	for (int i = 1; i < kBallCount; ++i) {
		if (!onTable(g, i)) continue;
		if (mine == Group::None ? i != 8 : groupOf(i) == mine) out.push_back(i);
	}
	return out;
}

// Balls block a straight line when their centre comes within one ball diameter of it.
// The two balls the line is about are skipped: the cue ball at the start of its own
// line, the object ball at the far end of the aim line, where the two are supposed to touch.
bool lineClear(const Game &g, Vec2 a, Vec2 b, int skipA, int skipB)
{
	const double r = 2 * kBallR - 0.004;
	const Vec2 ab = b - a;
	const double l2 = ab.len2();
	for (int i = 0; i < kBallCount; ++i) {
		if (!onTable(g, i) || i == skipA || i == skipB) continue;
		const Ball &o = g.phys.balls[i];
		const double t = l2 > 0 ? std::clamp((o.pos - a).dot(ab) / l2, 0.0, 1.0) : 0.0;
		if ((a + ab * t - o.pos).len2() < r * r) return false;
	}
	return true;
}

// True when a ball fits at `p` without overlapping any ball but the two skipped.
bool roomFor(const Game &g, Vec2 p, int skipA, int skipB)
{
	const double r = 2 * kBallR - 0.002;
	for (int i = 0; i < kBallCount; ++i) {
		if (!onTable(g, i) || i == skipA || i == skipB) continue;
		if ((g.phys.balls[i].pos - p).len2() < r * r) return false;
	}
	return true;
}

// How far (metres, sideways at the pocket) an object ball travelling along `dir` may miss
// the pocket centre and still drop; 0 when the pocket does not take a ball from that side.
// Corners take balls up to 50 degrees off their diagonal, sides up to 55 degrees off square.
double pocketTolerance(int pk, Vec2 dir)
{
	if (pk < 4) {
		const Vec2 axis = Vec2{(pk & 1) ? 1.0 : -1.0, (pk & 2) ? 1.0 : -1.0} * M_SQRT1_2;
		const double c = dir.dot(axis);
		return c < 0.64 ? 0 : 0.045 * c * c;
	}
	const double c = dir.dot(Vec2{pk == 4 ? -1.0 : 1.0, 0});
	return c < 0.57 ? 0 : 0.034 * c * c;
}

// Object-ball direction error on top of the aim error: throw, speed, cloth.
constexpr double kBaseObjectSigma = 0.5 * kDeg;

// Chance to pot a ball `objDist` from the pocket, hit from `cueDist` away at cut cosine
// `cosCut`, for a shooter whose aim is off by `sigmaAim` (radians, one sigma). An aim error
// moves the contact point sideways by cueDist * error, which turns the object ball by that
// over 2R cos(cut).
double potChance(double tol, double objDist, double cueDist, double cosCut, double sigmaAim)
{
	const double spread =
		std::hypot(sigmaAim * cueDist / (2 * kBallR * cosCut), kBaseObjectSigma / std::sqrt(cosCut)) * objDist;
	if (spread < 1e-9) return 1;
	return std::erf(tol / (M_SQRT2 * spread));
}

// The object ball's half of a pot: ball `t` into pocket `pk`. `ok` is false when its path is
// blocked, the pocket does not take it from there or the ghost ball has no room.
struct ObjLine {
	bool ok = false;
	Vec2 ghost, dir;
	double tol = 0, dist = 0;
};

ObjLine objectLine(const Game &g, int t, int pk)
{
	ObjLine o;
	const Vec2 tp = posOf(g, t);
	const Vec2 pc = tableGeometry().pockets[pk].center;
	const Vec2 to = pc - tp;
	o.dist = to.len();
	if (o.dist < 1e-9) return o;
	o.dir = to * (1 / o.dist);
	o.tol = pocketTolerance(pk, o.dir);
	if (o.tol <= 0) return o;
	o.ghost = tp - o.dir * (2 * kBallR);
	if (!insideCloth(o.ghost, kBallR) || !roomFor(g, o.ghost, 0, t)) return o;
	if (!lineClear(g, tp, pc, 0, t)) return o;
	o.ok = true;
	return o;
}

// The cue ball's half: chance to pot along `o` from `cue`, 0 when the cue ball can't get there.
double cuePot(const Game &g, const ObjLine &o, int t, Vec2 cue, double sigmaAim)
{
	if (!o.ok) return 0;
	const Vec2 to = o.ghost - cue;
	const double d = to.len();
	if (d < 0.03) return 0;
	const double c = to.dot(o.dir) / d;
	if (c < kMinCut || !lineClear(g, cue, o.ghost, 0, t)) return 0;
	return potChance(o.tol, o.dist, d, c, sigmaAim);
}

// How the player can reach a legal ball from `cue` in a straight line: 2 when one can be hit
// full in the face, 1 when only part of one shows, 0 when the player is snookered.
int directHit(const Game &g, int player, Vec2 cue)
{
	int best = 0;
	for (int t : legalTargets(g, player)) {
		const Vec2 tp = posOf(g, t);
		const Vec2 to = tp - cue;
		const double d = to.len();
		if (d < 1e-6) continue;
		if (lineClear(g, cue, tp, 0, t)) return 2;
		if (best) continue;
		const Vec2 side = to.perp() * (1 / d);
		for (double f : {0.55, -0.55, 0.9, -0.9}) {
			if (lineClear(g, cue, tp + side * (f * 2 * kBallR), 0, t)) {
				best = 1;
				break;
			}
		}
	}
	return best;
}

// The rails as the lines a ball centre bounces off: 0 left, 1 right, 2 top, 3 bottom.
// `h` is how far `p` lies inside the line, `s` its coordinate along it.
struct RailLine {
	int index;
	double h(Vec2 p) const
	{
		switch (index) {
		case 0: return p.x - kBallR;
		case 1: return kTableW - kBallR - p.x;
		case 2: return p.y - kBallR;
		default: return kTableL - kBallR - p.y;
		}
	}
	double s(Vec2 p) const { return index < 2 ? p.y : p.x; }
	Vec2 at(double s) const
	{
		switch (index) {
		case 0: return {kBallR, s};
		case 1: return {kTableW - kBallR, s};
		case 2: return {s, kBallR};
		default: return {s, kTableL - kBallR};
		}
	}
	// Whether a ball centre at `s` meets cushion there rather than a pocket mouth.
	bool cushionAt(double s) const
	{
		const double len = index < 2 ? kTableL : kTableW;
		if (s < 0.12 || s > len - 0.12) return false;
		return index >= 2 || std::fabs(s - kTableL / 2) > 0.10;
	}
	// Where a ball from `a` has to meet this rail to come off toward `b`, if the cushion
	// keeps `e` of the speed into it (e = 1 is the mirror image). Fails when either point is
	// not inside the rail or the contact is in a pocket mouth.
	bool contact(Vec2 a, Vec2 b, double e, Vec2 &p) const
	{
		const double ha = h(a), hb = h(b);
		if (ha < 0.03 || hb < 0.03) return false;
		const double s = this->s(a) + (this->s(b) - this->s(a)) * ha * e / (hb + ha * e);
		if (!cushionAt(s)) return false;
		p = at(s);
		return true;
	}
};

// How far a centre-hit cue ball rolls on open cloth at `power`, from physics.cpp's cloth
// model: it slides until it rolls at 5/7 of its speed, then slows by 0.16 + 0.12 v m/s^2.
double travelForPower(double power)
{
	const double v0 = cueSpeedForPower(power), vr = v0 * 5.0 / 7.0;
	const double mu = 0.2 * 9.81, c = 0.16, k = 0.12;
	return (v0 * v0 - vr * vr) / (2 * mu) + vr / k - c / (k * k) * std::log1p(k * vr / c);
}

double powerForTravel(double metres)
{
	double lo = 0.02, hi = 1.0;
	for (int i = 0; i < 40; ++i) {
		const double mid = (lo + hi) / 2;
		(travelForPower(mid) < metres ? lo : hi) = mid;
	}
	return hi;
}

// ------------------------------------------------------------------------------------------
// Evaluation: the chance that `me` wins from a table at rest.
//
// A player who comes to the table runs out with a chance that is the product of how easy
// each remaining ball of theirs is (`ease`, about the chance to pot it from decent position)
// times how well they get position from ball to ball, the 8 last. Their first shot depends
// on where the cue ball lies, or is close to certain with ball in hand. Visits alternate:
// with run-out chances a and b per visit, the player at the table generically wins
// a / (a + b - ab). The player who does not run out leaves a generic table; a player with no
// legal ball in sight is likely to foul, which hands the other ball in hand. Groups not yet
// chosen count as the better of the two for each player.

struct Skill {
	double sigmaAim;   // radians, one sigma
	double position;   // per ball, the chance to get position for the next one in a run
	double kickLegal;  // chance to reach a legal ball when snookered
};

// What the evaluation knows about one table, worked out once per position.
struct TableView {
	const Game *g = nullptr;
	std::array<std::array<ObjLine, 6>, kBallCount> lines{};
	std::array<double, kBallCount> ease{};
};

constexpr double kEaseSigma = 0.2 * kDeg;
constexpr double kEaseFloor = 0.2;  // no pocket in sight: banks and break-outs only

void buildView(const Game &g, TableView &v)
{
	v.g = &g;
	static const double kOpenFactor[4] = {0.4, 0.8, 0.93, 1.0};
	for (int t = 1; t < kBallCount; ++t) {
		v.ease[t] = 0;
		for (ObjLine &o : v.lines[t]) o = ObjLine{};
		if (!onTable(g, t)) continue;
		double best = kEaseFloor;
		for (int pk = 0; pk < 6; ++pk) {
			ObjLine &o = v.lines[t][pk];
			o = objectLine(g, t, pk);
			if (!o.ok) continue;
			const double straight = potChance(o.tol, o.dist, 0.3, 1.0, kEaseSigma);
			if (straight <= best) continue;
			// Room for the cue ball to come in: straight behind the ghost ball and 45 degrees
			// either side. A ghost ball boxed in by other balls is a cluster to break up first.
			int open = 0;
			for (double a : {0.0, 0.8, -0.8}) {
				const Vec2 from = o.ghost - rotate(o.dir, a) * 0.25;
				if (insideCloth(from, kBallR) && lineClear(g, o.ghost, from, 0, t)) ++open;
			}
			best = std::max(best, straight * kOpenFactor[open]);
		}
		v.ease[t] = best;
	}
}

struct Runs {
	double generic = 0;  // run-out chance coming to the table with no particular position
	double inHand = 0;   // ... with ball in hand
	double fromCue = 0;  // ... with the cue ball where it lies (only when asked)
};

double bestCuePot(const TableView &v, int t, Vec2 cue, double sigmaAim)
{
	double best = 0;
	for (int pk = 0; pk < 6; ++pk) best = std::max(best, cuePot(*v.g, v.lines[t][pk], t, cue, sigmaAim));
	return best;
}

Runs runsForGroup(const TableView &v, Group grp, const Skill &sk, const Vec2 *cue)
{
	const Game &g = *v.g;
	Runs r;
	double prod = 1;
	int n = 0;
	for (int b = 1; b < kBallCount; ++b) {
		if (groupOf(b) != grp || !onTable(g, b)) continue;
		prod *= v.ease[b] * sk.position;
		++n;
	}
	if (n == 0) {
		r.inHand = v.ease[8];
		r.generic = 0.7 * v.ease[8];
		if (cue) r.fromCue = bestCuePot(v, 8, *cue, sk.sigmaAim);
		return r;
	}
	// The 8 usually opens up by the time it is the last ball.
	const double last = std::max(v.ease[8], 0.5) * sk.position;
	r.inHand = prod / sk.position * last;
	r.generic = 0.7 * r.inHand;
	if (cue) {
		for (int b = 1; b < kBallCount; ++b) {
			if (groupOf(b) != grp || !onTable(g, b)) continue;
			const double first = bestCuePot(v, b, *cue, sk.sigmaAim);
			if (first > 0) r.fromCue = std::max(r.fromCue, first * prod / (v.ease[b] * sk.position) * last);
		}
	}
	return r;
}

Runs runsFor(const TableView &v, int player, const Skill &sk, const Vec2 *cue)
{
	const Group grp = v.g->group[player];
	if (grp != Group::None) return runsForGroup(v, grp, sk, cue);
	const Runs a = runsForGroup(v, Group::Solids, sk, cue), b = runsForGroup(v, Group::Stripes, sk, cue);
	return {std::max(a.generic, b.generic), std::max(a.inHand, b.inHand), std::max(a.fromCue, b.fromCue)};
}

struct WinTerms {
	Runs mine, theirs;
	double X, Y;  // generic: me to move wins X, opponent to move wins Y
};

WinTerms winTerms(const TableView &v, int me, const Skill &own, const Skill &opp, const Vec2 *myCue,
                  const Vec2 *theirCue)
{
	WinTerms w;
	w.mine = runsFor(v, me, own, myCue);
	w.theirs = runsFor(v, 1 - me, opp, theirCue);
	const double a = w.mine.generic, b = w.theirs.generic, den = a + b - a * b;
	w.X = den > 1e-9 ? a / den : 0.5;
	w.Y = den > 1e-9 ? b / den : 0.5;
	return w;
}

double evaluate(const Game &g, int me, const Skill &own, const Skill &opp)
{
	if (g.over) return g.winner == me ? 1.0 : 0.0;
	TableView v;
	buildView(g, v);
	const bool myTurn = g.current == me;
	const Vec2 cue = posOf(g, 0);
	const bool fromCue = !g.ballInHand && onTable(g, 0);
	const WinTerms w = winTerms(v, me, own, opp, myTurn && fromCue ? &cue : nullptr, !myTurn && fromCue ? &cue : nullptr);
	if (myTurn) {
		const double A = g.ballInHand ? w.mine.inHand : w.mine.fromCue;
		return A + (1 - A) * (1 - w.Y);
	}
	if (g.ballInHand) return (1 - w.theirs.inHand) * w.X;
	const int hit = directHit(g, 1 - me, cue);
	const double foul = hit == 2 ? 0 : hit == 1 ? 0.15 : 1 - opp.kickLegal;
	const double meInHand = w.mine.inHand + (1 - w.mine.inHand) * (1 - w.Y);
	return foul * meInHand + (1 - foul) * (1 - w.theirs.fromCue) * w.X;
}

// `me` to move with nothing worth potting: playing safe hands over a generic table.
double passValue(const Game &g, int me, const Skill &own, const Skill &opp)
{
	TableView v;
	buildView(g, v);
	return 1 - winTerms(v, me, own, opp, nullptr, nullptr).Y;
}

// ------------------------------------------------------------------------------------------
// Search

struct Noise {
	double angle;          // radians, one sigma
	double power;          // relative
	double spin;           // tip offset units
	double nominalWeight;  // the unperturbed shot counts as this many samples
};

struct Model {
	Skill own, opp;
	Noise noise;
};

// Stops the search: cancel or the deadline. Every thread asks before each simulation.
struct Budget {
	const std::atomic<bool> *cancel = nullptr;
	bool useDeadline = true;
	Clock::time_point deadline;
	std::atomic<bool> stopped{false};
	std::atomic<long> sims{0};

	bool stop()
	{
		if (stopped.load(std::memory_order_relaxed)) return true;
		if ((cancel && cancel->load(std::memory_order_relaxed)) || (useDeadline && Clock::now() > deadline)) {
			stopped.store(true, std::memory_order_relaxed);
			return true;
		}
		return false;
	}
};

struct Ctx {
	const Model *model;
	Budget *budget;
};

constexpr double kIncomplete = std::numeric_limits<double>::quiet_NaN();

uint64_t mixSeed(uint64_t a, uint64_t b)
{
	uint64_t z = a + 0x9e3779b97f4a7c15ULL * (b + 1);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return z ^ (z >> 31);
}

// Runs fn(0) .. fn(n - 1) on up to `threads` threads, the caller's included. Each job writes
// only its own results, so the outcome does not depend on the number of threads.
template <class F>
void forEachJob(int n, int threads, const F &fn)
{
	const int workers = std::min(threads, n);
	if (workers <= 1) {
		for (int i = 0; i < n; ++i) fn(i);
		return;
	}
	std::atomic<int> next{0};
	const auto work = [&] {
		for (int i; (i = next.fetch_add(1, std::memory_order_relaxed)) < n;) fn(i);
	};
	std::vector<std::thread> pool;
	pool.reserve(workers - 1);
	for (int k = 1; k < workers; ++k) pool.emplace_back(work);
	work();
	for (std::thread &t : pool) t.join();
}

// Plays the shot out on a copy. False if the rules refuse it.
bool playOut(const Game &g, const Shot &s, Game &out, Budget &budget)
{
	out = g;
	if (!out.takeShot(s)) return false;
	std::vector<PhysicsEvent> ev;
	ev.reserve(64);
	out.finishShot(ev);
	budget.sims.fetch_add(1, std::memory_order_relaxed);
	return true;
}

Shot perturb(Shot s, const Noise &n, std::mt19937_64 &rng)
{
	std::normal_distribution<double> N(0.0, 1.0);
	s.angle += N(rng) * n.angle;
	s.power = std::clamp(s.power * (1 + N(rng) * n.power), 0.02, 1.0);
	s.spinX += N(rng) * n.spin;
	s.spinY += N(rng) * n.spin;
	const double r = std::hypot(s.spinX, s.spinY);
	if (r > 1) {
		s.spinX /= r;
		s.spinY /= r;
	}
	return s;
}

struct SpinOption {
	double x, y;  // Shot::spinX, spinY
};

struct Variant {
	double power;
	SpinOption spin;
};

// Pot: object ball into a pocket. Bank: object ball off one cushion into a pocket. Combo:
// object ball into another ball of ours, that one into a pocket. Kick: cue ball off one
// cushion onto a legal ball. Touch: a plain hit somewhere across the face of a legal ball,
// for safeties, kisses, caroms and break-outs; the simulation finds what it does.
enum class LineKind { Pot, Bank, Combo, Kick, Touch };

struct Line {
	LineKind kind = LineKind::Pot;
	int target = 0;  // the ball the cue ball has to hit first
	Vec2 cue;
	bool place = false;
	double angle = 0;     // aim from the geometry
	bool steer = false;   // correct the aim for throw so the target leaves along `want`
	double want = 0;      // radians
	double cueDist = 1, cosCut = 1;
	double prior = 0;     // cheap ranking among pots
	std::vector<Variant> variants;  // tried in stage one
};

// The cue-ball half of a line that sends `t` along `dir` (the ghost ball sits at `ghost`).
bool aimLine(const Game &g, int t, Vec2 cue, Vec2 ghost, Vec2 dir, Line &L)
{
	const Vec2 to = ghost - cue;
	const double d = to.len();
	if (d < 0.03) return false;
	const double c = to.dot(dir) / d;
	if (c < kMinCut || !lineClear(g, cue, ghost, 0, t)) return false;
	L.target = t;
	L.cue = cue;
	L.angle = angleOf(to);
	L.steer = true;
	L.want = angleOf(dir);
	L.cueDist = d;
	L.cosCut = c;
	return true;
}

// Direction the target leaves in when `s` is played, if the cue ball's first contact is it.
bool firstObjectDirection(const Game &g, const Shot &s, int target, double &dir)
{
	Physics p = g.phys;
	if (s.placeCue) {
		p.balls[0].pos = s.cuePos;
		p.balls[0].onTable = true;
	}
	p.clearResidualSpin();
	p.strike(0, s.angle, cueSpeedForPower(s.power), s.spinX, s.spinY);
	std::vector<PhysicsEvent> ev;
	for (int i = 0; i < 12000 && p.moving(); ++i) {
		ev.clear();
		p.step(ev);
		for (const PhysicsEvent &e : ev) {
			if (e.type != EventType::BallBall || e.ball != 0) continue;
			if (e.other != target) return false;
			dir = angleOf(p.balls[target].vel);
			return true;
		}
	}
	return false;
}

// Ghost-ball aim ignores throw: friction between the balls turns the object ball a few
// degrees, depending on cut, speed and spin. Measures where the target really goes and
// corrects the aim (Newton steps: turning the cue by da turns the object ball by about
// -da * cueDist / (2R cos cut)).
double steerAim(const Game &g, const Line &L, Shot s, int iters, Budget &budget)
{
	const double slope = 2 * kBallR * L.cosCut / L.cueDist;
	double bestAngle = s.angle, bestErr = 0, bestAbs = 1e9;
	for (int i = 0; i < iters; ++i) {
		double dir;
		if (!firstObjectDirection(g, s, L.target, dir)) break;
		budget.sims.fetch_add(1, std::memory_order_relaxed);
		const double err = std::remainder(dir - L.want, 2 * M_PI);
		if (std::fabs(err) < bestAbs) {
			bestAbs = std::fabs(err);
			bestErr = err;
			bestAngle = s.angle;
		}
		if (bestAbs < 0.02 * kDeg) break;
		s.angle += err * slope;
	}
	return bestAbs < 1e8 ? bestAngle + bestErr * slope : s.angle;
}

struct SearchConfig {
	int potLines;  // the best pot lines (by prior) stage one tries
	bool banks, combos, kicks;
	int touchFractions;               // hits across each legal ball's face: 0, 1, 3, 5, 7 or 9
	std::vector<double> touchTravel;  // cue ball travel past the target, metres
	bool touchDraw;                   // also with draw, for the fuller hits
	int placements;                   // ball in hand: spots around each legal ball for a touch
	std::vector<double> powersA;      // stage one, centre hit, for pots, banks and combos
	int topLinesB;                    // stage two: the best lines again with every power and spin
	std::vector<double> powersB;
	std::vector<SpinOption> spinsB;
	int throwIters;  // throw-correction measurements per shot
	int topMC, samplesMC;      // stage three: the best shots rated over noisy executions
	int topDeep, samplesDeep;  // stage four: same, but planning the next shot with `deeper`
	const SearchConfig *deeper;
};

std::vector<double> touchFractionsFor(int n)
{
	switch (n) {
	case 0: return {};
	case 1: return {0};
	case 3: return {0, -0.5, 0.5};
	case 5: return {0, -0.35, 0.35, -0.7, 0.7};
	case 7: return {0, -0.3, 0.3, -0.6, 0.6, -0.85, 0.85};
	default: return {0, -0.25, 0.25, -0.5, 0.5, -0.7, 0.7, -0.88, 0.88};
	}
}

std::vector<Line> generateLines(const Game &g, const SearchConfig &cfg, const Skill &own)
{
	const int me = g.current;
	const std::vector<int> targets = legalTargets(g, me);
	const bool inHand = g.ballInHand;
	const Vec2 cue0 = posOf(g, 0);
	const auto canPlace = [&](Vec2 c) { return g.canPlaceCue(c); };
	const auto byPrior = [](const Line &a, const Line &b) { return a.prior > b.prior; };

	std::vector<Variant> potVariants;
	for (double p : cfg.powersA) potVariants.push_back({p, {0, 0}});

	// Pots, from where the cue ball lies or, in hand, from spots behind the ghost ball:
	// straight in at three distances and cut 20 degrees either way.
	std::vector<Line> pots;
	for (int t : targets) {
		for (int pk = 0; pk < 6; ++pk) {
			const ObjLine o = objectLine(g, t, pk);
			if (!o.ok) continue;
			const auto add = [&](Vec2 cue, bool place) {
				Line L;
				if (!aimLine(g, t, cue, o.ghost, o.dir, L)) return;
				L.kind = LineKind::Pot;
				L.place = place;
				L.prior = potChance(o.tol, o.dist, L.cueDist, L.cosCut, own.sigmaAim);
				L.variants = potVariants;
				pots.push_back(L);
			};
			if (!inHand) {
				add(cue0, false);
				continue;
			}
			static const double kSpots[5][2] = {{0.12, 0}, {0.30, 0}, {0.30, 0.35}, {0.30, -0.35}, {0.55, 0}};
			for (const auto &sp : kSpots) {
				const Vec2 c = o.ghost - rotate(o.dir, sp[1]) * sp[0];
				if (canPlace(c)) add(c, true);
			}
		}
	}
	std::stable_sort(pots.begin(), pots.end(), byPrior);
	if ((int)pots.size() > cfg.potLines) pots.resize(cfg.potLines);
	std::vector<Line> out = pots;

	const auto &pockets = tableGeometry().pockets;

	// Banks: the object ball off one cushion into a pocket.
	if (cfg.banks && !inHand) {
		std::vector<Line> banks;
		for (int t : targets) {
			const Vec2 tp = posOf(g, t);
			for (int pk = 0; pk < 6; ++pk) {
				for (int r = 0; r < 4; ++r) {
					const RailLine rail{r};
					for (double e : {0.75, 0.9}) {
						Vec2 P;
						if (!rail.contact(tp, pockets[pk].center, e, P)) continue;
						const Vec2 out1 = P - tp, out2 = pockets[pk].center - P;
						const double tol = pocketTolerance(pk, out2.norm());
						if (tol <= 0 || out1.len() < 0.05) continue;
						if (!lineClear(g, tp, P, 0, t) || !lineClear(g, P, pockets[pk].center, 0, t)) continue;
						const Vec2 dir = out1.norm();
						const Vec2 ghost = tp - dir * (2 * kBallR);
						if (!insideCloth(ghost, kBallR) || !roomFor(g, ghost, 0, t)) continue;
						Line L;
						if (!aimLine(g, t, cue0, ghost, dir, L)) continue;
						L.kind = LineKind::Bank;
						L.prior = 0.6 * potChance(tol, out1.len() + out2.len(), L.cueDist, L.cosCut, own.sigmaAim);
						L.variants = potVariants;
						banks.push_back(L);
					}
				}
			}
		}
		std::stable_sort(banks.begin(), banks.end(), byPrior);
		if (banks.size() > 16) banks.resize(16);
		out.insert(out.end(), banks.begin(), banks.end());
	}

	// Combinations: a legal ball into another ball of ours (any group ball on an open table),
	// that one into a pocket.
	if (cfg.combos && !inHand && !g.onEight(me)) {
		std::vector<Line> combos;
		const Group mine = g.group[me];
		for (int a : targets) {
			if (a == 8) continue;
			const Vec2 ap = posOf(g, a);
			for (int b = 1; b < kBallCount; ++b) {
				if (b == a || b == 8 || !onTable(g, b)) continue;
				if (mine != Group::None && groupOf(b) != mine) continue;
				if ((posOf(g, b) - ap).len() > 0.9) continue;
				for (int pk = 0; pk < 6; ++pk) {
					const ObjLine ob = objectLine(g, b, pk);
					if (!ob.ok) continue;
					const Vec2 toB = ob.ghost - ap;
					const double dab = toB.len();
					if (dab < 0.01) continue;
					const Vec2 dir = toB * (1 / dab);
					const double cutB = dir.dot(ob.dir);
					if (cutB < 0.6 || !lineClear(g, ap, ob.ghost, a, b)) continue;
					const Vec2 ghost = ap - dir * (2 * kBallR);
					if (!insideCloth(ghost, kBallR) || !roomFor(g, ghost, 0, a)) continue;
					Line L;
					if (!aimLine(g, a, cue0, ghost, dir, L)) continue;
					L.kind = LineKind::Combo;
					L.prior = 0.5 * potChance(ob.tol, ob.dist, dab, cutB, 4 * own.sigmaAim) *
					          potChance(0.03, dab, L.cueDist, L.cosCut, own.sigmaAim);
					L.variants = potVariants;
					combos.push_back(L);
				}
			}
		}
		std::stable_sort(combos.begin(), combos.end(), byPrior);
		if (combos.size() > 16) combos.resize(16);
		out.insert(out.end(), combos.begin(), combos.end());
	}

	// Touches: plain hits on each legal ball, thin to full, soft to firm.
	const std::vector<double> fractions = touchFractionsFor(cfg.touchFractions);
	const auto touchVariants = [&](double dist, bool draw) {
		std::vector<Variant> vs;
		for (double extra : cfg.touchTravel) {
			const double p = powerForTravel(dist + extra);
			vs.push_back({p, {0, 0}});
			if (draw) vs.push_back({std::min(1.0, p * 1.15), {0, -0.6}});
		}
		return vs;
	};
	if (!fractions.empty()) {
		for (int t : targets) {
			const Vec2 tp = posOf(g, t);
			const auto addTouches = [&](Vec2 cue, bool place, const std::vector<double> &fr) {
				const Vec2 to = tp - cue;
				const double d = to.len();
				if (d < 2 * kBallR + 0.002) return;
				const Vec2 side = to.perp() * (1 / d);
				for (double f : fr) {
					const Vec2 aim = tp + side * (f * 2 * kBallR * 0.95);
					if (!lineClear(g, cue, aim, 0, t)) continue;
					Line L;
					L.kind = LineKind::Touch;
					L.target = t;
					L.cue = cue;
					L.place = place;
					L.angle = angleOf(aim - cue);
					L.cueDist = d;
					L.variants = touchVariants(d, cfg.touchDraw && std::fabs(f) <= 0.35);
					out.push_back(L);
				}
			};
			if (!inHand) {
				addTouches(cue0, false, fractions);
			} else {
				for (int k = 0; k < cfg.placements; ++k) {
					const double a = 2 * M_PI * k / cfg.placements;
					const Vec2 c = tp + Vec2{std::cos(a), std::sin(a)} * 0.14;
					if (canPlace(c)) addTouches(c, true, {0});
				}
			}
		}
	}

	// Kicks: one cushion onto a legal ball, when no legal ball can be hit full on directly.
	if (cfg.kicks && !inHand && directHit(g, me, cue0) < 2) {
		for (int t : targets) {
			const Vec2 tp = posOf(g, t);
			for (int r = 0; r < 4; ++r) {
				const RailLine rail{r};
				for (double e : {0.7, 0.85, 1.0}) {
					Vec2 P;
					if (!rail.contact(cue0, tp, e, P)) continue;
					if (!lineClear(g, cue0, P, 0, t) || !lineClear(g, P, tp, 0, t)) continue;
					Line L;
					L.kind = LineKind::Kick;
					L.target = t;
					L.cue = cue0;
					L.angle = angleOf(P - cue0);
					const double d1 = (P - cue0).len(), d2 = (tp - P).len();
					L.cueDist = d1 + d2;
					// The cushion keeps about 0.8 of the speed, so a bit over half the travel
					// left; past the ball, enough to reach it after a little throw-off.
					for (double extra : {0.3, 1.0})
						L.variants.push_back({powerForTravel(d1 + (d2 + extra) / 0.55), {0, 0}});
					out.push_back(L);
				}
			}
		}
	}

	// Nothing at all: the cue ball all round the compass, the simulation sorts out the rest.
	if (out.empty()) {
		for (int k = 0; k < 24; ++k) {
			Line L;
			L.kind = LineKind::Touch;
			L.cue = cue0;
			L.place = inHand;  // in hand, leaving the cue ball where it lies is always allowed
			L.angle = 2 * M_PI * k / 24;
			L.variants = {{0.3, {0, 0}}, {0.55, {0, 0}}};
			out.push_back(L);
		}
	}
	return out;
}

Shot shotFor(const Line &L, const Variant &v)
{
	Shot s;
	s.placeCue = L.place;
	s.cuePos = L.cue;
	s.angle = L.angle;
	s.power = v.power;
	s.spinX = v.spin.x;
	s.spinY = v.spin.y;
	return s;
}

struct Cand {
	int line;
	Variant variant;
	Shot shot;
	double value = -1;
	int stage = 0;  // 0 not rated yet, 1 one simulation, 2 noisy executions, 3 planned ahead
};

struct Choice {
	bool found = false;
	Shot shot;
	double value = 0;
};

Choice search(const Game &g, const SearchConfig &cfg, const Ctx &ctx, uint64_t seed, int threads);

// Value of the table after a shot by `me`. With `deeper`, a table where `me` is still at the
// table is rated by searching that next shot (or playing safe, if nothing better).
double leafValue(const Game &after, int me, const SearchConfig *deeper, const Ctx &ctx, uint64_t seed)
{
	const Model &M = *ctx.model;
	if (after.over) return after.winner == me ? 1.0 : 0.0;
	if (!deeper || after.current != me) return evaluate(after, me, M.own, M.opp);
	const Choice c = search(after, *deeper, ctx, seed, 1);
	if (ctx.budget->stop()) return kIncomplete;
	const double pass = passValue(after, me, M.own, M.opp);
	return c.found ? std::max(c.value, pass) : pass;
}

// One execution of candidate `c`: sample 0 is the shot as planned, the others are perturbed
// with a seed of their own, the same in every stage.
double rateSample(const Game &g, const Shot &shot, int sample, uint64_t candSeed, const SearchConfig *deeper,
                  const Ctx &ctx)
{
	Budget &B = *ctx.budget;
	if (B.stop()) return kIncomplete;
	Shot s = shot;
	if (sample > 0) {
		std::mt19937_64 rng(mixSeed(candSeed, sample));
		s = perturb(s, ctx.model->noise, rng);
	}
	Game out;
	if (!playOut(g, s, out, B)) return -1;
	return leafValue(out, g.current, deeper, ctx, mixSeed(candSeed, 1000 + sample));
}

Choice search(const Game &g, const SearchConfig &cfg, const Ctx &ctx, uint64_t seed, int threads)
{
	Budget &B = *ctx.budget;
	const Model &M = *ctx.model;
	const int me = g.current;
	const std::vector<Line> lines = generateLines(g, cfg, M.own);

	std::vector<Cand> cands;
	for (int i = 0; i < (int)lines.size(); ++i)
		for (const Variant &v : lines[i].variants) cands.push_back({i, v, {}});

	// Stages one and two: every candidate once, as planned.
	const auto rateOnce = [&](int first, int count) {
		forEachJob(count, threads, [&](int k) {
			Cand &c = cands[first + k];
			if (B.stop()) return;
			const Line &L = lines[c.line];
			c.shot = shotFor(L, c.variant);
			if (L.steer && cfg.throwIters > 0) c.shot.angle = steerAim(g, L, c.shot, cfg.throwIters, B);
			Game out;
			if (!playOut(g, c.shot, out, B)) {
				c.value = -1;
			} else {
				c.value = leafValue(out, me, nullptr, ctx, 0);
			}
			c.stage = 1;
		});
	};
	rateOnce(0, (int)cands.size());

	if (cfg.topLinesB > 0 && !B.stop()) {
		std::vector<double> lineBest(lines.size(), -2);
		for (const Cand &c : cands)
			if (c.stage >= 1) lineBest[c.line] = std::max(lineBest[c.line], c.value);
		std::vector<int> order;
		for (int i = 0; i < (int)lines.size(); ++i)
			if (lines[i].steer && lineBest[i] > 0) order.push_back(i);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return lineBest[a] > lineBest[b]; });
		if ((int)order.size() > cfg.topLinesB) order.resize(cfg.topLinesB);
		const int first = (int)cands.size();
		for (int i : order) {
			for (const SpinOption &sp : cfg.spinsB) {
				for (double p : cfg.powersB) {
					const bool seen = sp.x == 0 && sp.y == 0 &&
					                  std::find(cfg.powersA.begin(), cfg.powersA.end(), p) != cfg.powersA.end();
					if (!seen) cands.push_back({i, {p, sp}, {}});
				}
			}
		}
		rateOnce(first, (int)cands.size() - first);
	}

	const auto ranked = [&](int minStage) {
		std::vector<int> order;
		for (int i = 0; i < (int)cands.size(); ++i)
			if (cands[i].stage >= minStage) order.push_back(i);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return cands[a].value > cands[b].value; });
		return order;
	};

	// Stages three and four: the best candidates over noisy executions, with the nominal
	// one counting nominalWeight times; stage four plans the next shot after each.
	const auto rateNoisy = [&](std::vector<int> pick, int samples, const SearchConfig *deeper, int stage) {
		if (pick.empty() || B.stop()) return;
		const bool withNominal = deeper != nullptr;  // stage three reuses the stage-one rating
		const int per = samples + (withNominal ? 1 : 0);
		std::vector<double> vals(pick.size() * per, kIncomplete);
		forEachJob((int)vals.size(), threads, [&](int j) {
			const int ci = pick[j / per];
			const int sample = j % per + (withNominal ? 0 : 1);
			vals[j] = rateSample(g, cands[ci].shot, sample, mixSeed(seed, ci), deeper, ctx);
		});
		for (size_t k = 0; k < pick.size(); ++k) {
			Cand &c = cands[pick[k]];
			double sum = M.noise.nominalWeight * (withNominal ? vals[k * per] : c.value);
			double weight = M.noise.nominalWeight;
			bool complete = true;
			for (int s = withNominal ? 1 : 0; s < per; ++s) {
				const double v = vals[k * per + s];
				if (std::isnan(v)) complete = false;
				sum += v;
				weight += 1;
			}
			if (!complete || (withNominal && std::isnan(vals[k * per]))) continue;
			c.value = sum / weight;
			c.stage = stage;
		}
	};

	if (cfg.topMC > 0 && cfg.samplesMC > 0) {
		std::vector<int> order = ranked(1), pick;
		for (int i : order) {
			if ((int)pick.size() >= cfg.topMC) break;
			if (cands[i].value >= 0) pick.push_back(i);
		}
		// Keep a few safeties in the running even when pots look better on one simulation.
		int touches = 0;
		for (int i : order) {
			if (touches >= 3) break;
			if (lines[cands[i].line].kind != LineKind::Touch || cands[i].value < 0) continue;
			++touches;
			if (std::find(pick.begin(), pick.end(), i) == pick.end()) pick.push_back(i);
		}
		rateNoisy(pick, cfg.samplesMC, nullptr, 2);
	}
	if (cfg.deeper && cfg.topDeep > 0) {
		std::vector<int> order = ranked(2);
		if ((int)order.size() > cfg.topDeep) order.resize(cfg.topDeep);
		rateNoisy(order, cfg.samplesDeep, cfg.deeper, 3);
	}

	Choice best;
	int bestStage = 0;
	for (const Cand &c : cands) bestStage = std::max(bestStage, c.stage);
	if (bestStage == 0) return best;
	for (const Cand &c : cands) {
		if (c.stage != bestStage || c.value < 0) continue;
		if (!best.found || c.value > best.value) {
			best.found = true;
			best.shot = c.shot;
			best.value = c.value;
		}
	}
	return best;
}

// ------------------------------------------------------------------------------------------
// Levels

struct LevelPlan {
	double aimErrorDeg;  // deliberate, on the chosen shot
	double deadlineMs;
	Model model;
	const SearchConfig *search;
};

const std::vector<SpinOption> kSpins3 = {{0, 0}, {0, 0.5}, {0, -0.6}};
const std::vector<SpinOption> kSpins5 = {{0, 0}, {0, 0.5}, {0, -0.6}, {0.6, 0}, {-0.6, 0}};
const std::vector<SpinOption> kSpins7 = {{0, 0}, {0, 0.5}, {0, -0.6}, {0.6, 0}, {-0.6, 0}, {0.45, 0.4}, {-0.45, 0.4}};
const std::vector<SpinOption> kSpins9 = {{0, 0},      {0, 0.5},     {0, -0.6},     {0.6, 0},     {-0.6, 0},
                                         {0.45, 0.4}, {-0.45, 0.4}, {0.45, -0.45}, {-0.45, -0.45}};
const std::vector<SpinOption> kSpins13 = {{0, 0},        {0, 0.5},      {0, -0.6},      {0.6, 0},     {-0.6, 0},
                                          {0.45, 0.4},   {-0.45, 0.4},  {0.45, -0.45},  {-0.45, -0.45},
                                          {0.3, 0.55},   {-0.3, 0.55},  {0.65, -0.2},   {-0.65, -0.2}};

// Planning, for hard and expert: the shot after this one, pots only, and (kPlan2) roughly
// the one after that.
const SearchConfig kPlan2{8, false, false, false, 0, {}, false, 0, {0.3, 0.5}, 0, {}, {}, 1, 2, 2, 0, 0, nullptr};
const SearchConfig kPlan{14,           false, false, false, 0, {}, false, 0, {0.3, 0.5}, 4, {0.22, 0.35, 0.5, 0.7},
                               kSpins5, 2, 4, 4, 2, 1, &kPlan2};

// Planning for ultra: one level deeper than expert's kPlan chain and a little wider.
const SearchConfig kPlan3{6, false, false, false, 0, {}, false, 0, {0.3, 0.5}, 0, {}, {}, 1, 2, 2, 0, 0, nullptr};
const SearchConfig kUltraPlan2{10,      false, false, false, 0, {}, false, 0, {0.3, 0.5}, 3, {0.25, 0.45, 0.7},
                               kSpins3, 1,     3,     3,     2, 1,  &kPlan3};
const SearchConfig kUltraPlan{18,      false, false, false, 0, {}, false, 0, {0.3, 0.5}, 6, {0.22, 0.35, 0.5, 0.7},
                              kSpins5, 2,     6,     5,     3, 2,  &kUltraPlan2};

const SearchConfig kEasy{10, false, false, false, 1, {0.3}, false, 0, {0.4}, 0, {}, {}, 1, 3, 2, 0, 0, nullptr};
const SearchConfig kNormal{20,      false, false, true, 5, {0.15, 0.6}, true, 4, {0.3, 0.5}, 5, {0.25, 0.4, 0.6},
                           kSpins3, 1,     12,    6,    0, 0,           nullptr};
const SearchConfig kHard{40, true, true, true, 9, {0.1, 0.4, 1.0}, true, 12, {0.3, 0.5}, 12,
                         {0.22, 0.32, 0.45, 0.6, 0.75, 0.9}, kSpins9, 2, 48, 16, 16, 8, &kPlan};
const SearchConfig kExpert{48, true, true, true, 9, {0.1, 0.4, 1.0}, true, 16, {0.3, 0.5}, 16,
                           {0.22, 0.32, 0.45, 0.6, 0.75, 0.9}, kSpins9, 2, 64, 20, 24, 12, &kPlan};
const SearchConfig kUltra{64, true, true, true, 9, {0.1, 0.4, 1.0}, true, 24, {0.3, 0.5}, 24,
                          {0.22, 0.3, 0.4, 0.5, 0.62, 0.75, 0.9}, kSpins13, 3, 96, 28, 32, 16, &kUltraPlan};

const LevelPlan &levelPlan(int level)
{
	static const LevelPlan plans[kBotLevels] = {
		{1.2, 1000, {{1.2 * kDeg, 0.80, 0.4}, {0.30 * kDeg, 0.86, 0.5}, {1.2 * kDeg, 0.03, 0.05, 1}}, &kEasy},
		{0.45, 1800, {{0.45 * kDeg, 0.84, 0.5}, {0.25 * kDeg, 0.88, 0.55}, {0.45 * kDeg, 0.03, 0.05, 1}}, &kNormal},
		{0.12, 9000, {{0.15 * kDeg, 0.90, 0.6}, {0.20 * kDeg, 0.90, 0.6}, {0.15 * kDeg, 0.025, 0.04, 5}}, &kHard},
		{0.0, 18500, {{0.10 * kDeg, 0.92, 0.6}, {0.15 * kDeg, 0.90, 0.6}, {0.1 * kDeg, 0.02, 0.03, 5}}, &kExpert},
		{0.0, 40000, {{0.05 * kDeg, 0.95, 0.65}, {0.12 * kDeg, 0.91, 0.6}, {0.06 * kDeg, 0.015, 0.025, 6}}, &kUltra},
	};
	return plans[level];
}

// Nothing came out of the search (cancelled before the first simulation): hit the closest
// legal ball straight on, soft enough to leave the cue ball alone.
Shot safeShot(const Game &g)
{
	struct Best {
		bool found = false;
		Vec2 cue{};
		double angle = 0, dist = 1e9;
		bool place = false;
	};
	Best best;
	const auto consider = [&](Vec2 cue, bool place) {
		for (int t : legalTargets(g, g.current)) {
			const Vec2 to = posOf(g, t) - cue;
			const double d = to.len();
			if (d < 2 * kBallR + 0.01) continue;
			if (!lineClear(g, cue, posOf(g, t), 0, t)) continue;
			if (!best.found || d < best.dist) best = {true, cue, angleOf(to), d, place};
		}
	};
	if (onTable(g, 0)) consider(posOf(g, 0), false);
	if (g.ballInHand) {
		const Vec2 mid{kTableW / 2, kTableL / 2};
		for (int t : legalTargets(g, g.current)) {
			const Vec2 away = (posOf(g, t) - mid).norm();
			for (double back : {0.25, 0.45}) {
				const Vec2 c = posOf(g, t) + away * back;
				if (g.canPlaceCue(c)) consider(c, true);
				if (best.found) break;
			}
			if (best.found) break;
		}
	}
	if (!best.found) return {};
	Shot s;
	s.placeCue = best.place;
	s.cuePos = best.cue;
	s.angle = best.angle;
	s.power = std::clamp(0.15 + 0.12 * best.dist, 0.15, 0.60);
	return s;
}

// The break: cue ball on the head string, straight into the rack. chooseShot() adds the
// level's aim error afterwards, which is what makes the easy break scatter.
Shot breakShot(const Game &g, int level)
{
	Shot s;
	Vec2 cue = posOf(g, 0);
	if (g.ballInHand) {
		for (double dx : {0.0, -0.07, 0.07, -0.15, 0.15}) {
			const Vec2 c{kTableW / 2 + dx, kTableL * 0.80};
			if (g.canPlaceCue(c)) {
				cue = c;
				s.placeCue = true;
				s.cuePos = c;
				break;
			}
		}
	}
	const Vec2 rack{kTableW / 2, kTableL * 0.25}; // apex of the rack
	s.angle = angleOf(rack - cue);
	s.power = level == 0 ? 0.85 : 0.95;
	return s;
}

int defaultThreads()
{
	const int hw = (int)std::thread::hardware_concurrency();
	return std::clamp(hw - 1, 1, 6);
}

} // namespace

Shot chooseShot(const Game &g, int level, uint32_t seed, const std::atomic<bool> *cancel, const BotOptions &options)
{
	const auto start = Clock::now();
	level = std::clamp(level, 0, kBotLevels - 1);
	const LevelPlan &plan = levelPlan(level);
	if (options.simulations) *options.simulations = 0;
	if (g.over) return {};
	Shot chosen;
	if (g.breakShot) {
		chosen = breakShot(g, level);
	} else {
		Budget budget;
		budget.cancel = cancel;
		budget.useDeadline = options.deadline;
		budget.deadline = start + std::chrono::microseconds((long)(plan.deadlineMs * 1000));
		const Ctx ctx{&plan.model, &budget};
		const int threads = options.threads > 0 ? options.threads : defaultThreads();
		const Choice c = search(g, *plan.search, ctx, mixSeed(seed, 0x5eed), threads);
		chosen = c.found ? c.shot : safeShot(g);
		if (options.simulations) *options.simulations = budget.sims.load();
	}
	// The level's aim error: the same shot, thrown off.
	if (plan.aimErrorDeg > 0) {
		std::mt19937 rng(seed);
		std::normal_distribution<> err(0.0, plan.aimErrorDeg * kDeg);
		chosen.angle += err(rng);
	}
	return chosen;
}

} // namespace ks
