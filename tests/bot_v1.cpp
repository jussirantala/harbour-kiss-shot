// The computer opponent as it was before the strategic search (levels 0..2), kept for
// ks-tournament to measure the new one against. Unchanged but for the namespace and name.

#include "bot_v1.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <vector>

namespace ks::v1 {

namespace {

// A cut only exists while the cue ball still sends the object ball at the pocket: below
// this cosine the ghost ball would be behind the object ball.
constexpr double kMinCut = 0.35;

struct SpinOption {
	double x, y;  // Shot::spinX, spinY
};

// Difficulty: how many shots the level simulates and from which choices, and its aim error.
//
// A shot family is one candidate line at one power and spin, simulated at every throw offset:
// each offset moves the ghost ball sideways by 2R tan(offset), turning the object ball's path
// by about that angle, which makes up for throw (the ghost-ball aim ignores it). An offset is
// rated together with its neighbours, (left + 2 self + right) / 4, so the bot aims at the
// middle of the pocket rather than at a pot that only just drops; with one offset the rating
// is the shot's own score.
//
// Stage one runs a centre-hit family for every candidate line and stage-one power. Stage
// two takes the `refine` lines that potted best and runs families for every other spin and
// stage-two power, which is where position play comes from. simCap (simulations) bounds the
// work and keeps the choice repeatable; the deadline is only a safety net for a slow phone.
struct LevelPlan {
	int simCap;
	double deadlineMs;
	std::vector<double> stageOnePowers;
	std::vector<double> stageTwoPowers;
	std::vector<double> throwOffsetsDeg;  // ascending and symmetric around 0
	std::vector<SpinOption> spins;        // the first is the centre hit stage one uses
	int refine;
	double sigmaDeg;
};

const LevelPlan &levelPlan(int level)
{
	static const LevelPlan plans[3] = {
		{18, 1000, {0.45}, {}, {0}, {{0, 0}}, 0, 1.5},
		{1500, 2000, {0.35, 0.60}, {0.35, 0.50, 0.65}, {-3, -1.5, 0, 1.5, 3}, {{0, 0}, {0, 0.5}, {0, -0.6}}, 5, 0.6},
		{15000, 9000, {0.25, 0.40, 0.55, 0.75}, {0.25, 0.35, 0.45, 0.55, 0.65, 0.80}, {-4.5, -3, -1.5, 0, 1.5, 3, 4.5},
		 {{0, 0}, {0, 0.5}, {0, -0.6}, {0.6, 0}, {-0.6, 0}, {0.45, 0.4}, {-0.45, 0.4}, {0.45, -0.45}, {-0.45, -0.45}},
		 20, 0.15},
	};
	return plans[level];
}

// The balls `player` may legally hit first, from the groups in `g`.
std::vector<int> legalTargets(const Game &g, int player)
{
	std::vector<int> out;
	if (g.breakShot) { // anything in the rack is fair on the break
		for (int i = 1; i < kBallCount; ++i)
			if (g.phys.balls[i].onTable) out.push_back(i);
		return out;
	}
	if (g.onEight(player)) {
		if (g.phys.balls[8].onTable) out.push_back(8);
		return out;
	}
	const Group mine = g.group[player];
	for (int i = 1; i < kBallCount; ++i) {
		if (!g.phys.balls[i].onTable) continue;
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
		if (!g.phys.balls[i].onTable || i == skipA || i == skipB) continue;
		const Ball &o = g.phys.balls[i];
		const double t = l2 > 0 ? std::clamp((o.pos - a).dot(ab) / l2, 0.0, 1.0) : 0.0;
		if ((a + ab * t - o.pos).len2() < r * r) return false;
	}
	return true;
}

// Ghost ball the cue ball has to reach to pot `t` into `pk`, and the direction the
// object ball will travel. Fails when the object ball's path is blocked or the aim point
// is not reachable, which is the case for a ball frozen against a cushion.
bool ghostBall(const Game &g, int t, const Pocket &pk, Vec2 &ghost, Vec2 &dir)
{
	const Vec2 tp = g.phys.balls[t].pos;
	dir = (pk.center - tp).norm();
	if (dir.len2() <= 0) return false;
	ghost = tp - dir * (2 * kBallR);
	if (ghost.x < kBallR || ghost.x > kTableW - kBallR || ghost.y < kBallR || ghost.y > kTableL - kBallR)
		return false;
	return lineClear(g, tp, pk.center, 0, t);
}

// Cosine of the cut for aiming from `cue` at `ghost`, or -1 when the cue path is blocked
// or the cut is too wide. `dist`, when wanted, gets the cue ball's travel distance.
double cutFrom(const Game &g, Vec2 cue, Vec2 ghost, Vec2 dir, int t, double *dist)
{
	const Vec2 to = ghost - cue;
	const double cueDist = to.len();
	if (dist) *dist = cueDist;
	if (cueDist < 0.03) return -1; // cue ball already on the aim point
	const double cut = to.norm().dot(dir);
	if (cut < kMinCut) return -1;
	if (!lineClear(g, cue, ghost, 0, t)) return -1;
	return cut;
}

// Cheap ranking of a pot line, also used to rate position: a straight, short shot is best.
double linePrior(double cut, double cueDist, double objDist)
{
	return cut * 2.0 - cueDist * 0.3 - objDist * 0.25;
}

struct Cand {
	Vec2 cue;
	Vec2 ghost;
	double angle = 0;
	double prior = 0; // cheap ranking: a straight, short shot comes first
	bool place = false; // cue has to be placed here (ball in hand)
};

// Every pot the table suggests: each legal target ball toward each pocket, from where the
// cue ball is now and, when it is in hand, from a few placements on the pocket-to-ball
// line. Only geometrically possible shots make it in; the simulation decides the rest.
std::vector<Cand> buildCandidates(const Game &g)
{
	std::vector<Cand> cands;
	for (int t : legalTargets(g, g.current)) {
		for (const Pocket &pk : tableGeometry().pockets) {
			Vec2 ghost, dir;
			if (!ghostBall(g, t, pk, ghost, dir)) continue;
			const double objDist = (pk.center - g.phys.balls[t].pos).len();
			const auto add = [&](Vec2 cue, bool place) {
				double cueDist = 0;
				const double cut = cutFrom(g, cue, ghost, dir, t, &cueDist);
				if (cut < 0) return;
				cands.push_back({cue, ghost, std::atan2(ghost.y - cue.y, ghost.x - cue.x),
				                 linePrior(cut, cueDist, objDist), place});
			};
			if (g.ballInHand) {
				for (double back : {0.15, 0.30, 0.55}) {
					const Vec2 c = g.phys.balls[t].pos - dir * back;
					if (g.canPlaceCue(c)) add(c, true);
				}
			} else {
				add(g.phys.balls[0].pos, false);
			}
		}
	}
	std::sort(cands.begin(), cands.end(), [](const Cand &a, const Cand &b) { return a.prior > b.prior; });
	return cands;
}

// Rough positional bonus: how many pot lines this player still has from where the cue
// ball finished (up to five), and how easy the best of them is. Groups, not whose turn it
// is, so the score does not depend on the turn having passed.
double positionScore(const Game &g, int player)
{
	if (g.over || !g.phys.balls[0].onTable) return 0;
	const Vec2 cue = g.phys.balls[0].pos;
	int lines = 0;
	double best = 0;
	for (int t : legalTargets(g, player)) {
		for (const Pocket &pk : tableGeometry().pockets) {
			Vec2 ghost, dir;
			if (!ghostBall(g, t, pk, ghost, dir)) continue;
			double cueDist = 0;
			const double cut = cutFrom(g, cue, ghost, dir, t, &cueDist);
			if (cut < 0) continue;
			++lines;
			best = std::max(best, linePrior(cut, cueDist, (pk.center - g.phys.balls[t].pos).len()));
		}
	}
	return 6.0 * std::min(lines, 5) + 4.0 * best;
}

// Plays the shot out on a copy and scores the result. The scale is set so a win or a loss
// decides everything, potting your own ball beats leaving it on the table, and a foul is
// worse than missing.
double simScore(const Game &base, const Shot &shot, int me)
{
	Game g = base;
	if (!g.takeShot(shot)) return -1e6;
	std::vector<PhysicsEvent> ev;
	g.finishShot(ev);
	if (g.over) return g.winner == me ? 1000.0 : -1000.0;

	// resolveShot() hands the next player ball in hand exactly when the shot was a foul.
	if (g.ballInHand) return -150.0;

	double s = 0;
	int own = 0;
	for (int b = 1; b < kBallCount; ++b) {
		if (base.phys.balls[b].onTable && !g.phys.balls[b].onTable) {
			const Group mine = base.group[me];
			if (mine == Group::None || groupOf(b) == mine) ++own;
		}
	}
	if (own > 0) s += 100.0 * own;
	s += positionScore(g, me);
	return s;
}

// Nothing pots from here: hit the closest legal ball straight on, soft enough to leave
// the cue ball alone. First contact is legal, so the shot cannot be a foul.
Shot safeShot(const Game &g, std::mt19937 &rng)
{
	std::uniform_real_distribution<double> jitter(-0.03, 0.03);
	struct Best {
		bool found = false;
		Vec2 cue{};
		double angle = 0, dist = 1e9;
		bool place = false;
	};
	Best best;
	const auto consider = [&](Vec2 cue, bool place) {
		for (int t : legalTargets(g, g.current)) {
			const Vec2 to = g.phys.balls[t].pos - cue;
			const double d = to.len();
			if (d < 2 * kBallR + 0.01) continue;
			if (!lineClear(g, cue, g.phys.balls[t].pos, 0, t)) continue;
			if (!best.found || d < best.dist) best = {true, cue, std::atan2(to.y, to.x), d, place};
		}
	};
	if (g.phys.balls[0].onTable) consider(g.phys.balls[0].pos, false);
	if (g.ballInHand) {
		// A spot in line behind a legal ball, away from the middle of the table.
		const Vec2 mid{kTableW / 2, kTableL / 2};
		for (int t : legalTargets(g, g.current)) {
			const Vec2 away = (g.phys.balls[t].pos - mid).norm();
			for (double back : {0.25, 0.45}) {
				const Vec2 c = g.phys.balls[t].pos + away * back;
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
	s.angle = best.angle + jitter(rng);
	// Enough to reach the ball, matched roughly to its distance.
	s.power = std::clamp(0.15 + 0.12 * best.dist, 0.15, 0.60);
	return s;
}

// The break: cue ball on the head string, straight into the rack. chooseShot() adds the
// level's aim error afterwards, which is what makes the easy break scatter.
Shot breakShot(const Game &g, int level)
{
	Shot s;
	Vec2 cue = g.phys.balls[0].pos;
	if (g.ballInHand) {
		bool placed = false;
		for (double dx : {0.0, -0.07, 0.07, -0.15, 0.15}) {
			const Vec2 c{kTableW / 2 + dx, kTableL * 0.80};
			if (g.canPlaceCue(c)) { cue = c; s.placeCue = true; s.cuePos = c; placed = true; break; }
		}
		if (!placed) s.placeCue = false;
	}
	const Vec2 rack{kTableW / 2, kTableL * 0.25}; // apex of the rack
	s.angle = std::atan2(rack.y - cue.y, rack.x - cue.x);
	s.power = level == 0 ? 0.85 : 0.95;
	return s;
}

} // namespace

Shot chooseShotV1(const Game &g, int level, uint32_t seed, const std::atomic<bool> *cancel)
{
	using clock = std::chrono::steady_clock;
	const auto start = clock::now();
	level = std::clamp(level, 0, 2);
	const LevelPlan &plan = levelPlan(level);
	if (g.over) return {};
	std::mt19937 rng(seed);
	Shot chosen;
	if (g.breakShot) {
		chosen = breakShot(g, level);
	} else {
		double bestScore = -1e5;
		int sims = 0;
		const auto outOfBudget = [&] {
			return (cancel && cancel->load(std::memory_order_relaxed)) || sims >= plan.simCap ||
			       std::chrono::duration<double, std::milli>(clock::now() - start).count() > plan.deadlineMs;
		};
		// Offsets to rate, centre first so ties keep the plain ghost-ball aim; the outermost
		// ones only serve as neighbours.
		const std::vector<double> &offsets = plan.throwOffsetsDeg;
		const int n = (int)offsets.size();
		std::vector<int> rated;
		for (int k = n >= 3 ? 1 : 0; k < (n >= 3 ? n - 1 : n); ++k) rated.push_back(k);
		std::stable_sort(rated.begin(), rated.end(),
		                 [&](int a, int b) { return std::fabs(offsets[a]) < std::fabs(offsets[b]); });

		std::vector<Shot> shots(n);
		std::vector<double> scores(n);
		// Runs one family and returns its best rating; keeps the best shot overall in `chosen`.
		const auto family = [&](const Cand &c, double power, SpinOption spin) {
			for (int k = 0; k < n; ++k) {
				Shot &s = shots[k];
				s = Shot{};
				s.angle = c.angle;
				if (offsets[k] != 0) {
					const Vec2 side = (c.ghost - c.cue).norm().perp();
					const Vec2 aimAt = c.ghost + side * (2 * kBallR * std::tan(offsets[k] * M_PI / 180.0));
					s.angle = std::atan2(aimAt.y - c.cue.y, aimAt.x - c.cue.x);
				}
				s.power = power;
				s.spinX = spin.x;
				s.spinY = spin.y;
				if (c.place) {
					s.placeCue = true;
					s.cuePos = c.cue;
				}
				scores[k] = simScore(g, s, g.current);
				++sims;
			}
			double best = -1e6;
			for (int k : rated) {
				const double r = n >= 3 ? (scores[k - 1] + 2 * scores[k] + scores[k + 1]) / 4 : scores[k];
				best = std::max(best, r);
				if (r > bestScore) {
					bestScore = r;
					chosen = shots[k];
				}
			}
			return best;
		};

		// Stage one: a centre-hit family for every line and power.
		struct Line {
			size_t cand;
			double rating;
		};
		std::vector<Line> potting;
		const std::vector<Cand> cands = buildCandidates(g);
		for (size_t c = 0; c < cands.size() && !outOfBudget(); ++c) {
			double best = -1e6;
			for (double power : plan.stageOnePowers)
				if (!outOfBudget()) best = std::max(best, family(cands[c], power, plan.spins[0]));
			if (best >= 50.0) potting.push_back({c, best});
		}

		// Stage two: the lines that potted best, with spin, for position.
		std::stable_sort(potting.begin(), potting.end(), [](const Line &a, const Line &b) { return a.rating > b.rating; });
		if ((int)potting.size() > plan.refine) potting.resize(plan.refine);
		for (const Line &line : potting)
			for (size_t k = 1; k < plan.spins.size(); ++k)
				for (double power : plan.stageTwoPowers)
					if (!outOfBudget()) family(cands[line.cand], power, plan.spins[k]);

		if (bestScore <= -1e4) chosen = safeShot(g, rng);
	}

	// The level's aim error, and the reason easy loses more: the same shot, thrown off.
	std::normal_distribution<> err(0.0, plan.sigmaDeg * M_PI / 180.0);
	chosen.angle += err(rng);
	return chosen;
}

} // namespace ks::v1
