// Headless checks for the physics and rules. Build with -DKS_SELFTEST=ON and run
// ./ks-selftest; exits non-zero on failure.

#include "game.h"
#include "bot.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

using namespace ks;

static int failures = 0;

#define CHECK(cond, ...)                                    \
	do {                                                    \
		if (!(cond)) {                                      \
			++failures;                                     \
			std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			std::printf(__VA_ARGS__);                       \
			std::printf("\n");                              \
		}                                                   \
	} while (0)

static bool tableSane(const Game &g, const char *what)
{
	bool ok = true;
	for (int i = 0; i < kBallCount; ++i) {
		const Ball &b = g.phys.balls[i];
		if (!std::isfinite(b.pos.x) || !std::isfinite(b.pos.y)) {
			CHECK(false, "%s: ball %d has a non-finite position", what, i);
			ok = false;
		}
		if (!b.onTable) continue;
		if (b.pos.x < kBallR - 1e-3 || b.pos.x > kTableW - kBallR + 1e-3 || b.pos.y < kBallR - 1e-3 ||
		    b.pos.y > kTableL - kBallR + 1e-3) {
			// Balls may rest in a pocket mouth, slightly past the cushion line.
			const bool inMouth = b.pos.x > -0.06 && b.pos.x < kTableW + 0.06 && b.pos.y > -0.06 && b.pos.y < kTableL + 0.06;
			if (!inMouth) {
				CHECK(false, "%s: ball %d off the table at %.3f,%.3f", what, i, b.pos.x, b.pos.y);
				ok = false;
			}
		}
		for (int j = i + 1; j < kBallCount; ++j) {
			const Ball &o = g.phys.balls[j];
			if (o.onTable && (o.pos - b.pos).len() < 2 * kBallR - 0.002) {
				CHECK(false, "%s: balls %d and %d overlap", what, i, j);
				ok = false;
			}
		}
	}
	return ok;
}

static void testBreak()
{
	Game g;
	g.newGame(1);
	CHECK(tableSane(g, "rack"), "rack");
	Shot s;
	s.angle = -M_PI / 2;
	s.power = 1.0;
	CHECK(g.takeShot(s), "break shot rejected");
	std::vector<PhysicsEvent> ev;
	const Physics before = g.phys;
	double t = 0;
	while (g.shotInProgress() && t < 120) {
		g.step(ev);
		t += Physics::kStep;
	}
	int moved = 0;
	for (int i = 1; i < kBallCount; ++i) {
		if ((g.phys.balls[i].pos - before.balls[i].pos).len() > 0.05 || !g.phys.balls[i].onTable) ++moved;
	}
	std::printf("break: %.1f s to rest, %d object balls moved, %zu events, message: %s\n", t, moved, ev.size(),
	            g.message.c_str());
	CHECK(t > 2 && t < 40, "break took %.1f s", t);
	CHECK(moved >= 8, "break only moved %d balls", moved);
	CHECK(tableSane(g, "after break"), "after break");
	CHECK(!g.breakShot, "still a break shot");
}

static void testRoundTrips()
{
	Game g;
	g.newGame(7);
	g.group[0] = Group::Stripes;
	g.group[1] = Group::Solids;
	g.phys.balls[5].onTable = false;
	const std::string a = g.exportState();
	Game h;
	CHECK(h.importState(a), "import failed");
	CHECK(h.exportState() == a, "state round trip differs:\n%s\n%s", a.c_str(), h.exportState().c_str());
	CHECK(!h.importState("garbage"), "garbage accepted");

	Shot s;
	s.placeCue = true;
	s.cuePos = {0.5, 2.0};
	s.angle = 1.234567;
	s.power = 0.42;
	Shot p;
	CHECK(Shot::parse(s.serialize(), p), "shot parse failed");
	CHECK(p.placeCue && std::fabs(p.angle - s.angle) < 1e-6 && std::fabs(p.power - 0.42) < 1e-6 &&
	          std::fabs(p.cuePos.y - 2.0) < 1e-6,
	      "shot round trip differs: %s", p.serialize().c_str());
	CHECK(!Shot::parse("SHOT 1 nan 0 0 0", p), "nan accepted");
}

// Only the cue ball and the listed balls on the table; it's player 0's turn in open play.
static Game emptyTable()
{
	Game g;
	g.newGame(3);
	for (Ball &b : g.phys.balls) b.onTable = false;
	g.phys.balls[0].onTable = true;
	g.breakShot = false;
	g.ballInHand = false;
	g.kitchenOnly = false;
	return g;
}

static void testPotAndTurn()
{
	// Straight shot: cue, 3-ball and the top-left corner pocket on one diagonal.
	Game g = emptyTable();
	g.phys.balls[0].pos = {0.60, 0.60};
	g.phys.balls[3].onTable = true;
	g.phys.balls[3].pos = {0.30, 0.30};
	Shot s;
	s.angle = std::atan2(-1.0, -1.0);
	s.power = 0.45;
	CHECK(g.takeShot(s), "pot shot rejected");
	std::vector<PhysicsEvent> ev;
	g.finishShot(ev);
	CHECK(!g.phys.balls[3].onTable, "3-ball not potted");
	CHECK(g.current == 0, "turn passed after a legal pot");
	CHECK(g.group[0] == Group::Solids && g.group[1] == Group::Stripes, "groups not assigned");
	std::printf("pot: %s\n", g.message.c_str());

	// Scratch: cue ball straight into the bottom-right corner, nothing else hit.
	Game h = emptyTable();
	h.phys.balls[9].onTable = true;
	h.phys.balls[9].pos = {0.2, 1.0};
	h.phys.balls[0].pos = {kTableW - 0.3, kTableL - 0.3};
	s.angle = std::atan2(1.0, 1.0);
	s.power = 0.4;
	CHECK(h.takeShot(s), "scratch shot rejected");
	h.finishShot(ev);
	CHECK(h.current == 1 && h.ballInHand && h.phys.balls[0].onTable, "scratch not handled: %s", h.message.c_str());
	std::printf("scratch: %s\n", h.message.c_str());

	// Ball in hand must reject placing on top of another ball.
	CHECK(!h.canPlaceCue(h.phys.balls[9].pos), "placed cue on a ball");

	// Early 8: sinking the 8 with your group still on the table loses.
	Game e = emptyTable();
	e.group[0] = Group::Solids;
	e.group[1] = Group::Stripes;
	e.phys.balls[1].onTable = true;
	e.phys.balls[1].pos = {1.0, 2.2};
	e.phys.balls[8].onTable = true;
	e.phys.balls[8].pos = {0.30, 0.30};
	e.phys.balls[0].pos = {0.60, 0.60};
	s.angle = std::atan2(-1.0, -1.0);
	s.power = 0.45;
	CHECK(e.takeShot(s), "8 shot rejected");
	e.finishShot(ev);
	CHECK(e.over && e.winner == 1, "early 8 not a loss: %s", e.message.c_str());
	std::printf("early 8: %s\n", e.message.c_str());
}

static void testDistances()
{
	for (double p : {0.1, 0.25, 0.5, 0.75, 1.0}) {
		Game g = emptyTable();
		g.phys.balls[0].pos = {kTableW / 2, kTableL - 0.1};
		Shot s;
		s.angle = -M_PI / 2;
		s.power = p;
		g.takeShot(s);
		std::vector<PhysicsEvent> ev;
		double t = 0;
		while (g.shotInProgress() && t < 120) {
			g.step(ev);
			t += Physics::kStep;
		}
		int cushions = 0;
		for (auto &e : ev) cushions += e.type == EventType::Cushion;
		std::printf("power %.2f: speed %.2f m/s, %.1f s to rest, %d cushion hits\n", p, cueSpeedForPower(p), t, cushions);
	}
}

static void testFuzz()
{
	std::mt19937 rng(12345);
	std::uniform_real_distribution<double> angle(-M_PI, M_PI), power(0.05, 1.0);
	int games = 0, finished = 0, shots = 0;
	for (; games < 40; ++games) {
		Game g;
		g.newGame(rng());
		for (int n = 0; n < 150 && !g.over; ++n) {
			Shot s;
			s.angle = angle(rng);
			s.power = power(rng);
			if (g.ballInHand) {
				s.placeCue = true;
				std::uniform_real_distribution<double> x(0.05, kTableW - 0.05), y(g.kitchenOnly ? kHeadStringY : 0.05, kTableL - 0.05);
				for (int k = 0; k < 50 && !g.canPlaceCue(s.cuePos); ++k) s.cuePos = {x(rng), y(rng)};
			}
			if (!g.takeShot(s)) {
				CHECK(false, "game %d shot %d rejected (in hand %d)", games, n, g.ballInHand);
				break;
			}
			++shots;
			std::vector<PhysicsEvent> ev;
			g.finishShot(ev);
			if (!tableSane(g, "fuzz")) break;
		}
		finished += g.over;
	}
	std::printf("fuzz: %d games, %d shots, %d finished\n", games, shots, finished);
	CHECK(finished > 0, "no fuzz game finished");
}

// Bot-vs-bot games: the computer opponent has to return a shot the rules accept, finish
// every game inside the shot cap, think fast enough for the phone and foul less the
// harder it plays. `pots` counts object balls pocketed, so pot rate is pots/shots.
struct BotRun {
	int level = 0, games = 0, finished = 0, shots = 0, pots = 0, fouls = 0, thinks = 0;
	double thinkSum = 0, thinkMax = 0;
};

static BotRun runBotGames(int level, int games, int shotCap, uint32_t seed)
{
	using clock = std::chrono::steady_clock;
	BotRun r;
	r.level = level;
	std::mt19937 rng(seed);
	std::vector<PhysicsEvent> ev;
	for (r.games = 0; r.games < games; ++r.games) {
		Game g;
		g.newGame(rng());
		for (int n = 0; n < shotCap && !g.over; ++n) {
			const auto t0 = clock::now();
			const Shot s = chooseShot(g, level, rng());
			const double ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
			r.thinkSum += ms;
			++r.thinks;
			if (ms > r.thinkMax) r.thinkMax = ms;
			if (!g.takeShot(s)) {
				CHECK(false, "level %d game %d shot %d rejected (%s)", level, r.games, n, g.message.c_str());
				break;
			}
			++r.shots;
			g.finishShot(ev);
			for (const PhysicsEvent &e : ev)
				if (e.type == EventType::Pocket && e.ball != 0) ++r.pots;
			ev.clear();
			if (g.message.find("FOUL:") != std::string::npos) ++r.fouls;
			if (!tableSane(g, "bot game")) break;
		}
		r.finished += g.over ? 1 : 0;
	}
	std::printf("bot level %d: %d games, %d finished, %.1f shots/game, pot rate %.3f, %.2f "
	            "fouls/game, think %.1f ms avg, %.1f ms max\n",
	            level, r.games, r.finished, double(r.shots) / double(r.games),
	            double(r.pots) / double(std::max(r.shots, 1)), double(r.fouls) / double(r.games),
	            r.thinkSum / double(std::max(r.thinks, 1)), r.thinkMax);
	return r;
}

static void testBot()
{
	const int perLevel = 10, shotCap = 200;
	const BotRun easy = runBotGames(0, perLevel, shotCap, 0xE0ED);
	const BotRun normal = runBotGames(1, perLevel, shotCap, 0x1E0ED);
	const BotRun hard = runBotGames(2, perLevel, shotCap, 0x2E0ED);
	for (const BotRun *r : {&easy, &normal, &hard})
		CHECK(r->finished == r->games, "level %d: only %d of %d games finished in %d shots", r->level,
		      r->finished, r->games, shotCap);
	// The phone has to be able to think this fast; a frame is tens of milliseconds.
	CHECK(easy.thinkMax < 1500.0 && normal.thinkMax < 1500.0 && hard.thinkMax < 1500.0,
	      "thinking took %.0f ms (easy %.0f, normal %.0f, hard %.0f)",
	      std::max(easy.thinkMax, std::max(normal.thinkMax, hard.thinkMax)), easy.thinkMax,
	      normal.thinkMax, hard.thinkMax);
	CHECK(hard.fouls < easy.fouls, "hard fouled %d times over %d games, easy %d", hard.fouls, hard.games,
	      easy.fouls);
	CHECK(hard.pots > 0 && easy.pots > 0, "no bot potted a single object ball");
}

int main()
{
	testBreak();
	testRoundTrips();
	testPotAndTurn();
	testDistances();
	testFuzz();
	testBot();
	std::printf(failures ? "%d FAILURES\n" : "all checks passed\n", failures);
	return failures ? 1 : 0;
}
