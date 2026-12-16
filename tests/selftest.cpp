// Headless checks for the physics and rules. Build with -DKS_SELFTEST=ON and run
// ./ks-selftest; exits non-zero on failure.

#include "game.h"
#include "bot.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>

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
	s.cuePos = {kTableW / 2, kTableL * 0.8};
	s.angle = 1.234567;
	s.power = 0.42;
	Shot p;
	CHECK(Shot::parse(s.serialize(), p), "shot parse failed");
	CHECK(p.placeCue && std::fabs(p.angle - s.angle) < 1e-6 && std::fabs(p.power - 0.42) < 1e-6 &&
	          std::fabs(p.cuePos.y - s.cuePos.y) < 1e-6,
	      "shot round trip differs: %s", p.serialize().c_str());
	CHECK(!Shot::parse("SHOT 1 nan 0 0 0", p), "nan accepted");

	s.spinX = -0.3;
	s.spinY = 0.7;
	CHECK(Shot::parse(s.serialize(), p) && std::fabs(p.spinX + 0.3) < 1e-6 && std::fabs(p.spinY - 0.7) < 1e-6,
	      "spin round trip differs: %s", p.serialize().c_str());
	// The older five-field form is a centre hit.
	CHECK(Shot::parse("SHOT 0 0 0 -1.5708 1", p) && p.spinX == 0 && p.spinY == 0 && std::fabs(p.power - 1) < 1e-9,
	      "old shot form not accepted as a centre hit");
	CHECK(!Shot::parse("SHOT 0 0 0 -1.5708 1 0.5", p), "half a spin accepted");
	CHECK(!Shot::parse("SHOT 0 0 0 -1.5708 1 0.5 inf", p), "infinite spin accepted");
	CHECK(Shot::parse("SHOT 0 0 0 0 1 3 4", p) && std::fabs(p.spinX - 0.6) < 1e-9 && std::fabs(p.spinY - 0.8) < 1e-9,
	      "spin radius not clamped: %s", p.serialize().c_str());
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
	// The 1-ball stays put somewhere else on the table: same offsets from the rails.
	e.phys.balls[1].pos = {kTableW - 0.27, kTableL - 0.34};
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

// A table with only the listed balls, all at rest; tests set velocities and spins directly.
static Physics bareTable()
{
	Physics p;
	for (Ball &b : p.balls) b.onTable = false;
	return p;
}

static double angleDeg(Vec2 a, Vec2 b)
{
	return std::acos(std::clamp(a.norm().dot(b.norm()), -1.0, 1.0)) * 180.0 / M_PI;
}

static void setRolling(Ball &b, Vec2 vel)
{
	b.vel = vel;
	b.omega = {vel.y / kBallR, -vel.x / kBallR, 0};
}

// Steps until ball `i` has a ball-ball event; returns false if it never comes.
static bool stepToContact(Physics &p, int i, std::vector<PhysicsEvent> &ev, double maxTime = 5)
{
	for (double t = 0; t < maxTime; t += Physics::kStep) {
		const size_t from = ev.size();
		p.step(ev);
		for (size_t k = from; k < ev.size(); ++k)
			if (ev[k].type == EventType::BallBall && (ev[k].ball == i || ev[k].other == i)) return true;
	}
	return false;
}

// Steps until ball `i` rolls (or rests); returns the time taken.
static double stepToRolling(Physics &p, int i, std::vector<PhysicsEvent> &ev, double maxTime = 5)
{
	double t = 0;
	while (clothSlip(p.balls[i]).len() > 1e-6 && t < maxTime) {
		p.step(ev);
		t += Physics::kStep;
	}
	return t;
}

// A centre hit slides with no spin, and cloth friction turns it into natural roll at 5/7 of
// the cue speed after t = 2 v0 / (7 mu g). (Full power, 7 m/s, would slide about 6 m, more than
// the table is long.)
static void testNaturalRoll()
{
	for (double v0 : {0.87, 2.0, 3.0}) {
		Physics p = bareTable();
		p.balls[0].onTable = true;
		p.balls[0].pos = {kTableW / 2, kTableL - 0.1};
		p.strike(0, -M_PI / 2, v0, 0, 0);
		CHECK(p.balls[0].omega.len() < 1e-9, "centre hit put spin on the ball");
		std::vector<PhysicsEvent> ev;
		const Vec2 start = p.balls[0].pos;
		const double t = stepToRolling(p, 0, ev);
		const double ratio = p.balls[0].vel.len() / v0;
		std::printf("natural roll from %.2f m/s: %.3f of the speed after %.3f s and %.2f m (theory 0.714, %.3f s)\n",
		            v0, ratio, t, (p.balls[0].pos - start).len(), 2 * v0 / (7 * 0.2 * 9.81));
		CHECK(std::fabs(ratio - 5.0 / 7.0) < 0.03 * 5.0 / 7.0, "natural roll at %.3f of the cue speed", ratio);
	}
	// Tip at 2/5 R above centre is natural roll straight away; the scale is kMaxTipOffset.
	Physics p = bareTable();
	p.balls[0].onTable = true;
	p.balls[0].pos = {kTableW / 2, kTableL - 0.1};
	p.strike(0, -M_PI / 2, 2.0, 0, 0.4 / kMaxTipOffset);
	CHECK(clothSlip(p.balls[0]).len() < 1e-9, "a 2/5 R tip offset does not roll: slip %.4f",
	      clothSlip(p.balls[0]).len());
}

// Straight in on an object ball from 15 cm: a centre hit is still sliding and stops dead,
// follow runs on through, draw comes back.
static void testStunFollowDraw()
{
	const char *names[3] = {"stun", "follow", "draw"};
	const double spins[3] = {0, 0.8, -0.8};
	for (int k = 0; k < 3; ++k) {
		Physics p = bareTable();
		p.balls[0].onTable = p.balls[1].onTable = true;
		p.balls[0].pos = {kTableW / 2, kTableL - 0.34};
		p.balls[1].pos = {kTableW / 2, kTableL - 0.34 - 0.15 - 2 * kBallR};
		p.strike(0, -M_PI / 2, 2.0, 0, spins[k]);
		std::vector<PhysicsEvent> ev;
		Ball before = p.balls[0];
		bool hit = false;
		for (double t = 0; t < 1 && !hit; t += Physics::kStep) {
			before = p.balls[0];
			const size_t from = ev.size();
			p.step(ev);
			for (size_t e = from; e < ev.size(); ++e) hit |= ev[e].type == EventType::BallBall;
		}
		CHECK(hit, "%s: cue ball never reached the object ball", names[k]);
		const double vIn = before.vel.len(), vOut = p.balls[0].vel.len();
		const Vec2 at = p.balls[0].pos;
		for (double t = 0; t < 1.0; t += Physics::kStep) p.step(ev);
		const double forward = at.y - p.balls[0].pos.y;  // the shot runs toward -y
		std::printf("%s: cue ball %.2f m/s in, %.3f m/s out (%.1f%%), slip at impact %.2f m/s, "
		            "then %+.3f m along the shot; object ball %.2f m/s\n",
		            names[k], vIn, vOut, 100 * vOut / vIn, clothSlip(before).len(), forward, p.balls[1].vel.len());
		if (k == 0) {
			CHECK(vOut < 0.05 * vIn, "stun: cue ball kept %.1f%% of its speed", 100 * vOut / vIn);
			CHECK(std::fabs(forward) < 0.10, "stun: cue ball moved %.3f m after impact", forward);
		}
		if (k == 1) CHECK(forward > 0.15, "follow: cue ball only went %.3f m forward", forward);
		if (k == 2) CHECK(forward < -0.15, "draw: cue ball only came %.3f m back", -forward);
	}
}

// A 30 degree cut. A sliding (stun) cue ball leaves along the tangent line, 60 degrees off its
// path (a little less: restitution 0.94 leaves it 3% of its normal speed, and the throw
// friction takes some of its tangential speed); a rolling one curves to about 34 degrees (the 30 degree rule: tan = sin cos / (sin^2 + 2/5)).
// Friction between the balls throws the object ball a few degrees off the line of centres.
static void testCut()
{
	const double cut = 30 * M_PI / 180;
	for (int rolling = 0; rolling < 2; ++rolling) {
		for (double speed : {0.5, 2.0}) {
			Physics p = bareTable();
			p.balls[0].onTable = p.balls[1].onTable = true;
			p.balls[1].pos = {kTableW / 2, 1.2};
			// Moving along -y, offset sideways by 2R sin(cut) so the line of centres is 30 degrees off.
			p.balls[0].pos = {kTableW / 2 - 2 * kBallR * std::sin(cut), 1.2 + 2 * kBallR * std::cos(cut) + 0.002};
			const Vec2 dir{0, -1};
			if (rolling) setRolling(p.balls[0], dir * speed);
			else p.balls[0].vel = dir * speed;
			std::vector<PhysicsEvent> ev;
			const bool hit = stepToContact(p, 0, ev);
			CHECK(hit, "cut: no contact");
			const Vec2 line = (p.balls[1].pos - p.balls[0].pos).norm();
			const Vec2 cueOut = p.balls[0].vel;
			const double throwDeg = angleDeg(p.balls[1].vel, line);
			stepToRolling(p, 0, ev);
			const Vec2 cueFinal = p.balls[0].vel;
			std::printf("cut 30 %s %.1f m/s: cue leaves %.1f deg off its path, rolls on at %.1f deg; "
			            "object thrown %.2f deg\n",
			            rolling ? "rolling" : "sliding", speed, angleDeg(cueOut, dir), angleDeg(cueFinal, dir), throwDeg);
			if (!rolling) CHECK(std::fabs(angleDeg(cueOut, dir) - 60) < 5, "sliding cut: cue ball not on the tangent line");
			if (rolling) {
				const double a = angleDeg(cueFinal, dir);
				CHECK(a > 28 && a < 40, "rolling cut: cue ball deflected %.1f deg", a);
			}
			if (rolling && speed < 1) CHECK(throwDeg > 1 && throwDeg < 4, "slow rolling cut: throw %.2f deg", throwDeg);
		}
	}
}

// Straight into the top cushion: right english comes back to the shooter's right (+x when
// shooting up the screen), left english to the left. At an angle, running english (same side
// as the ball travels) widens the rebound and check english narrows it.
static void testCushionSpin()
{
	const auto rebound = [](double angle, double spinX) {
		Physics p = bareTable();
		p.balls[0].onTable = true;
		p.balls[0].pos = {kTableW / 2, 0.5};
		p.strike(0, angle, 1.5, spinX, 0);
		std::vector<PhysicsEvent> ev;
		for (double t = 0; t < 3; t += Physics::kStep) {
			const size_t from = ev.size();
			p.step(ev);
			if (ev.size() > from && ev.back().type == EventType::Cushion) break;
		}
		stepToRolling(p, 0, ev);
		return p.balls[0].vel;
	};
	const Vec2 centre = rebound(-M_PI / 2, 0), right = rebound(-M_PI / 2, 0.8), left = rebound(-M_PI / 2, -0.8);
	std::printf("straight into the cushion: rebound x speed centre %+.3f, right english %+.3f, left %+.3f m/s\n",
	            centre.x, right.x, left.x);
	CHECK(std::fabs(centre.x) < 1e-6, "centre ball came off the cushion sideways");
	CHECK(right.x > 0.05 && left.x < -0.05, "sidespin did not steer the rebound");

	const double in = -M_PI / 2 + 30 * M_PI / 180;  // up and to the right, 30 degrees off the normal
	const auto outDeg = [](Vec2 v) { return std::atan2(std::fabs(v.x), std::fabs(v.y)) * 180 / M_PI; };
	const double plain = outDeg(rebound(in, 0)), running = outDeg(rebound(in, 0.8)), check = outDeg(rebound(in, -0.8));
	std::printf("30 deg into the cushion: rebound %.1f deg off the normal plain, %.1f running, %.1f check\n", plain,
	            running, check);
	CHECK(running > plain + 3 && check < plain - 3, "running/check english did not change the rebound angle");
}

// The same shot from the same table must end in exactly the same place.
static void testDeterminism()
{
	std::string out[2];
	for (std::string &o : out) {
		Game g;
		g.newGame(99);
		Shot s;
		s.angle = -M_PI / 2 + 0.01;
		s.power = 1.0;
		s.spinX = 0.4;
		s.spinY = -0.5;
		g.takeShot(s);
		std::vector<PhysicsEvent> ev;
		g.finishShot(ev);
		o = g.exportState();
	}
	CHECK(out[0] == out[1], "same shot, different result:\n%s\n%s", out[0].c_str(), out[1].c_str());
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
		double t = 0, path = 0;
		while (g.shotInProgress() && t < 120) {
			const Vec2 was = g.phys.balls[0].pos;
			g.step(ev);
			path += (g.phys.balls[0].pos - was).len();
			t += Physics::kStep;
		}
		int cushions = 0;
		for (auto &e : ev) cushions += e.type == EventType::Cushion;
		std::printf("power %.2f: speed %.2f m/s, %.1f s to rest, %.2f m travelled, %d cushion hits\n", p,
		            cueSpeedForPower(p), t, path, cushions);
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

static Game midGame(uint32_t seed, int shots);

// Think time on a few mid-game tables, for levels too slow to play whole games here.
static BotRun timeBotShots(int level, int tables, uint32_t seed)
{
	using clock = std::chrono::steady_clock;
	BotRun r;
	r.level = level;
	for (int i = 0; i < tables; ++i) {
		const Game g = midGame(seed + i, 2 + 2 * i);
		if (g.over) continue;
		const auto t0 = clock::now();
		const Shot s = chooseShot(g, level, seed + i);
		const double ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
		r.thinkSum += ms;
		++r.thinks;
		r.thinkMax = std::max(r.thinkMax, ms);
		Game copy = g;
		CHECK(copy.takeShot(s), "level %d refused its own shot (%s)", level, copy.shotRejection(s));
	}
	std::printf("bot level %d: %d tables, think %.1f ms avg, %.1f ms max\n", level, r.thinks,
	            r.thinkSum / double(std::max(r.thinks, 1)), r.thinkMax);
	return r;
}

static void testBot()
{
	// Hard and expert think for seconds per shot: by default hard plays one game and expert
	// only times a few shots, to keep the self-test short. KS_TOURNAMENT=1 plays more of their
	// games; ks-tournament measures the levels' strength against each other.
	const bool more = std::getenv("KS_TOURNAMENT") != nullptr;
	const int shotCap = 200;
	const BotRun easy = runBotGames(0, 10, shotCap, 0xE0ED);
	const BotRun normal = runBotGames(1, 6, shotCap, 0x1E0ED);
	const BotRun hard = runBotGames(2, more ? 4 : 1, shotCap, 0x2E0ED);
	const BotRun expert = more ? runBotGames(3, 2, shotCap, 0x3E0ED) : timeBotShots(3, 3, 0x3E0ED);
	// Easy against easy can get stuck fouling back and forth in a hard position. Physics rounds
	// differently on x86 and aarch64, so which seed hits that differs: allow one such game.
	for (const BotRun *r : {&easy, &normal, &hard, &expert})
		CHECK(r->finished >= r->games - (r->level == 0 ? 1 : 0),
		      "level %d: only %d of %d games finished in %d shots", r->level, r->finished, r->games,
		      shotCap);
	// Thinking runs off the render thread; these are the waits a player sees on the phone.
	const double limitMs[kBotLevels] = {1500, 2000, 10000, 20000, 42000};
	for (const BotRun *r : {&easy, &normal, &hard, &expert})
		CHECK(r->thinkMax < limitMs[r->level], "level %d thought for %.0f ms (limit %.0f)", r->level, r->thinkMax,
		      limitMs[r->level]);
	const double easyFouls = double(easy.fouls) / easy.games, hardFouls = double(hard.fouls) / hard.games;
	CHECK(hardFouls < easyFouls, "hard fouled %.2f times per game, easy %.2f", hardFouls, easyFouls);
	CHECK(hard.pots > 0 && easy.pots > 0, "no bot potted a single object ball");
}

// The computer's turn looped forever on the phone: with ball in hand and the cue ball resting
// against another ball, the table's contact distance (2R) is below canPlaceCue's margin, so
// the shot "place the cue ball where it already lies" was refused every time. Leaving the cue
// ball in place must be accepted, and so must the bot's own answer.
static void testFrozenCueBall()
{
	Game g;
	g.newGame(1);
	for (Ball &b : g.phys.balls) b.onTable = false;
	g.breakShot = false;
	g.ballInHand = true;
	g.kitchenOnly = false;
	g.current = 1;
	g.group[0] = Group::Solids;
	g.group[1] = Group::Stripes;  // all stripes gone: the 8 is the target
	const Vec2 cue{kTableW / 2, kTableL - 0.508};
	const auto put = [&](int i, Vec2 p) {
		g.phys.balls[i].onTable = true;
		g.phys.balls[i].pos = p;
		g.phys.balls[i].vel = {};
		g.phys.balls[i].omega = {};
	};
	put(0, cue);
	put(1, cue + Vec2{0.6, -0.8} * (2 * kBallR));
	put(2, {kTableW - 0.07, kTableL - 0.64});
	put(8, {kTableW - 0.04, kTableL - 0.75});
	CHECK(!g.canPlaceCue(cue), "setup: the frozen cue ball should fail canPlaceCue");

	Shot stay;
	stay.placeCue = true;
	stay.cuePos = cue;
	stay.angle = -0.4;
	stay.power = 0.3;
	CHECK(g.shotRejection(stay) == nullptr, "frozen cue ball left in place was refused: %s", g.shotRejection(stay));
	Shot elsewhere = stay;
	elsewhere.cuePos = cue + Vec2{0.001, 0};
	CHECK(g.shotRejection(elsewhere) != nullptr, "placing the cue ball into contact should still be refused");

	for (int level = 0; level < kBotLevels; ++level) {
		const Shot s = chooseShot(g, level, 5);
		Game copy = g;
		CHECK(copy.shotRejection(s) == nullptr, "level %d: bot shot refused (%s)", level, copy.shotRejection(s));
	}
	// The shot, as the app now fires it for a person, goes through and ends with the table at rest.
	std::vector<PhysicsEvent> ev;
	CHECK(g.takeShot(stay), "takeShot refused the frozen cue ball");
	g.finishShot(ev);
	CHECK(!g.shotInProgress() && !g.phys.moving(), "table not at rest after the shot");
}

// However a shot ends, the table is left at rest and the next shot is allowed, even from
// balls squeezed against each other and a cushion.
static void testSettlesAtRest()
{
	std::mt19937 rng(77);
	std::uniform_real_distribution<> U(0, 1);
	std::vector<PhysicsEvent> ev;
	int bad = 0;
	for (int trial = 0; trial < 60 && bad == 0; ++trial) {
		Game g;
		g.newGame(rng());
		g.breakShot = false;
		g.ballInHand = false;
		for (int i = 3; i < kBallCount; ++i)
			if (i != 8) g.phys.balls[i].onTable = false;
		const Vec2 c{kTableW - 0.27 + 0.2 * U(rng), 0.05 + 0.3 * U(rng)};
		g.phys.balls[0].pos = c;
		const double a = U(rng) * 6.28;
		g.phys.balls[1].pos = c + Vec2{std::cos(a), std::sin(a)} * (2 * kBallR);
		g.phys.balls[2].pos = {kTableW - 0.07, kTableL * 0.4};
		g.phys.balls[8].pos = {kTableW - 0.07, kTableL * 0.4 + 2 * kBallR};
		Shot s;
		s.angle = U(rng) * 6.28;
		s.power = 0.1 + 0.9 * U(rng);
		s.spinX = 2 * U(rng) - 1;
		s.spinY = 0.7 * (2 * U(rng) - 1);
		if (!g.takeShot(s)) { ++bad; CHECK(false, "trial %d: shot refused", trial); break; }
		g.finishShot(ev);
		ev.clear();
		CHECK(!g.shotInProgress() && !g.phys.moving(), "trial %d: table not at rest", trial);
		if (g.shotInProgress() || g.phys.moving()) ++bad;
	}
	Physics p;
	p.balls[3].vel = {0.001, 0};
	p.balls[4].omega.x = 1;
	CHECK(p.moving(), "setup: should be moving");
	p.settle();
	CHECK(!p.moving(), "settle() left a ball moving");
}

// The messages name the players as the game was told to.
static void testPlayerNames()
{
	Game g;
	g.newGame(3);
	CHECK(g.message == "PLAYER 1 BREAKS", "default break message: %s", g.message.c_str());
	g.names = {"COMPUTER 1", "COMPUTER 2"};
	g.newGame(3);
	CHECK(g.message == "COMPUTER 1 BREAKS", "named break message: %s", g.message.c_str());
	Shot s;
	s.placeCue = true;
	s.cuePos = {kTableW / 2, kTableL * 0.8};
	s.angle = -M_PI / 2;
	s.power = 0.05;
	CHECK(g.takeShot(s), "break refused");
	std::vector<PhysicsEvent> ev;
	g.finishShot(ev);
	CHECK(g.message.find("COMPUTER") != std::string::npos && g.message.find("PLAYER") == std::string::npos,
	      "message does not use the names: %s", g.message.c_str());
}

// A cancelled search comes back at once, so quitting or NEW GAME never waits for the computer.
static void testBotCancel()
{
	using clock = std::chrono::steady_clock;
	Game g;
	g.newGame(9);
	std::vector<PhysicsEvent> ev;
	const Shot brk = chooseShot(g, 0, 1);
	g.takeShot(brk);
	g.finishShot(ev);
	for (int level : {2, 3}) {
		// Cancelled before it starts, and while it runs.
		for (int delayMs : {0, 300}) {
			std::atomic<bool> cancel{delayMs == 0};
			std::thread canceller([&] {
				if (delayMs) std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
				cancel = true;
			});
			const auto t0 = clock::now();
			const Shot s = chooseShot(g, level, 1, &cancel);
			const double ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count() - delayMs;
			canceller.join();
			CHECK(ms < 200, "level %d search cancelled after %d ms still took %.0f ms more", level, delayMs, ms);
			Game copy = g;
			CHECK(copy.shotRejection(s) == nullptr, "cancelled search returned a refused shot (%s)", copy.shotRejection(s));
		}
	}
}

// A table a few shots into a game, the same on every run.
static Game midGame(uint32_t seed, int shots)
{
	Game g;
	g.newGame(seed);
	std::vector<PhysicsEvent> ev;
	for (int n = 0; n < shots && !g.over; ++n) {
		g.takeShot(chooseShot(g, 0, seed + n));
		g.finishShot(ev);
	}
	return g;
}

// Without the deadline the search is a fixed amount of work: the same table and seed give the
// same shot, however many threads share it.
static void testBotDeterminism()
{
	const Game g = midGame(21, 3);
	for (int level = 1; level < kBotLevels; ++level) {
		std::string first;
		for (int threads : {1, 3, 6}) {
			BotOptions o;
			o.threads = threads;
			o.deadline = false;
			const std::string s = chooseShot(g, level, 77, nullptr, o).serialize();
			if (first.empty()) first = s;
			CHECK(s == first, "level %d with %d threads chose %s, with 1 thread %s", level, threads, s.c_str(),
			      first.c_str());
		}
		std::printf("level %d determinism: %s\n", level, first.c_str());
	}
}

// Plays `s` on a copy of `g`; returns the copy.
static Game played(const Game &g, const Shot &s)
{
	Game c = g;
	std::vector<PhysicsEvent> ev;
	CHECK(c.takeShot(s), "shot refused: %s", c.shotRejection(s));
	c.finishShot(ev);
	return c;
}

// Snookered: a stripe right in front of the cue ball hides the only solid. Hard and expert
// find a kick off a cushion instead of fouling; with the 8 dead straight in, they win.
static void testBotStrategy()
{
	Game g = emptyTable();
	g.group[0] = Group::Solids;
	g.group[1] = Group::Stripes;
	const auto put = [&](int i, Vec2 p) {
		g.phys.balls[i].onTable = true;
		g.phys.balls[i].pos = p;
	};
	put(0, {kTableW / 2, kTableL * 0.72});
	put(3, {0.30, 0.25});
	const Vec2 toward = (g.phys.balls[3].pos - g.phys.balls[0].pos).norm();
	put(10, g.phys.balls[0].pos + toward * (2 * kBallR + 0.004));
	put(11, {kTableW - 0.10, kTableL * 0.45});
	put(8, {kTableW - 0.10, 0.60});
	for (int level : {2, 3}) {
		const Game after = played(g, chooseShot(g, level, 3));
		CHECK(after.message.find("FOUL") == std::string::npos, "level %d fouled out of a snooker: %s", level,
		      after.message.c_str());
		std::printf("level %d out of a snooker: %s\n", level, after.message.c_str());
	}

	Game e = emptyTable();
	e.group[0] = Group::Solids;
	e.group[1] = Group::Stripes;
	e.phys.balls[0].pos = {0.70, 0.70};
	e.phys.balls[8].onTable = true;
	e.phys.balls[8].pos = {0.40, 0.40};
	e.phys.balls[12].onTable = true;
	e.phys.balls[12].pos = {kTableW - 0.27, kTableL - 0.54};
	for (int level : {1, 2, 3}) {
		const Game after = played(e, chooseShot(e, level, 4));
		CHECK(after.over && after.winner == 0, "level %d missed the winning 8: %s", level, after.message.c_str());
	}
}

// `ks-selftest bench [threads]`: times the expert search on a mid-game table. Not a check.
static int benchBot(int threads)
{
	Game g;
	g.newGame(11);
	for (int n = 0; n < 6 && !g.over; ++n) {
		std::vector<PhysicsEvent> ev;
		g.takeShot(chooseShot(g, 0, 100 + n));
		g.finishShot(ev);
	}
	for (int b : {3, 5, 10, 12, 14}) g.phys.balls[b].onTable = false;
	int onTable = 0;
	for (const Ball &b : g.phys.balls) onTable += b.onTable;
	BotOptions o;
	o.deadline = false;
	o.threads = threads;
	long n = 0;
	o.simulations = &n;
	const auto t0 = std::chrono::steady_clock::now();
	const Shot s = chooseShot(g, 3, 42, nullptr, o);
	const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	std::printf("%d balls, %ld simulations in %.3f s = %.0f sims/s (threads %d)\n  %s\n", onTable, n, sec, n / sec,
	            threads, s.serialize().c_str());
	return 0;
}

// `ks-selftest quick` skips the slow fuzz and bot-vs-bot runs.
int main(int argc, char **argv)
{
	if (argc > 1 && std::string(argv[1]) == "bench") return benchBot(argc > 2 ? std::atoi(argv[2]) : 0);
	const bool quick = argc > 1 && std::string(argv[1]) == "quick";
	testBreak();
	testRoundTrips();
	testPotAndTurn();
	testNaturalRoll();
	testStunFollowDraw();
	testCut();
	testCushionSpin();
	testDistances();
	testDeterminism();
	testFrozenCueBall();
	testSettlesAtRest();
	testPlayerNames();
	testBotCancel();
	testBotDeterminism();
	testBotStrategy();
	if (!quick) {
		testFuzz();
		testBot();
	}
	std::printf(failures ? "%d FAILURES\n" : "all checks passed\n", failures);
	return failures ? 1 : 0;
}
