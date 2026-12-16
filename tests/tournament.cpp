// Computer-vs-computer matches between bot levels, and against the first bot (bot_v1), to
// measure strength. Not part of the self-test: a match takes minutes.
//
//   ks-tournament [games] [match ...]
//
// A match is "A:B" with players easy, normal, hard, expert (the current bot) or v1-easy,
// v1-normal, v1-hard (the first one). Without matches it plays hard:v1-hard, expert:hard,
// hard:normal and normal:easy. Players alternate the break. Per side it reports wins, fouls,
// run-outs (a visit that starts before the player is on the 8 and ends with the win),
// snookers left (the turn passes without a foul and the opponent has no straight line to any
// legal ball) and the time spent thinking. KS_THREADS sets the search threads; KS_VERBOSE=1
// prints every shot.

#include "bot.h"
#include "bot_v1.h"
#include "game.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace ks;

namespace {

struct Player {
	std::string name;
	bool v1 = false;
	int level = 0;
};

bool parsePlayer(const std::string &s, Player &p)
{
	static const char *names[kBotLevels] = {"easy", "normal", "hard", "expert", "ultra"};
	const bool v1 = s.rfind("v1-", 0) == 0;
	const std::string base = v1 ? s.substr(3) : s;
	for (int i = 0; i < (v1 ? 3 : kBotLevels); ++i) {
		if (base == names[i]) {
			p = {s, v1, i};
			return true;
		}
	}
	return false;
}

struct SideStats {
	int wins = 0, fouls = 0, runouts = 0, snookers = 0, shots = 0, thinks = 0;
	double thinkSum = 0, thinkMax = 0;
	long sims = 0;
};

std::vector<int> legalTargets(const Game &g, int player)
{
	std::vector<int> out;
	if (g.onEight(player)) {
		if (g.phys.balls[8].onTable) out.push_back(8);
		return out;
	}
	for (int i = 1; i < kBallCount; ++i) {
		if (!g.phys.balls[i].onTable) continue;
		if (g.group[player] == Group::None ? i != 8 : groupOf(i) == g.group[player]) out.push_back(i);
	}
	return out;
}

bool lineClear(const Game &g, Vec2 a, Vec2 b, int skip)
{
	const double r = 2 * kBallR - 0.004;
	const Vec2 ab = b - a;
	const double l2 = ab.len2();
	for (int i = 1; i < kBallCount; ++i) {
		const Ball &o = g.phys.balls[i];
		if (!o.onTable || i == skip) continue;
		const double t = l2 > 0 ? std::clamp((o.pos - a).dot(ab) / l2, 0.0, 1.0) : 0.0;
		if ((a + ab * t - o.pos).len2() < r * r) return false;
	}
	return true;
}

// True when the player to move has no straight line to any part of a legal ball.
bool snookered(const Game &g)
{
	const Vec2 cue = g.phys.balls[0].pos;
	for (int t : legalTargets(g, g.current)) {
		const Vec2 tp = g.phys.balls[t].pos, to = tp - cue;
		const double d = to.len();
		if (d < 1e-6) return false;
		const Vec2 side = to.perp() * (1 / d);
		for (double f : {0.0, 0.5, -0.5, 0.9, -0.9})
			if (lineClear(g, cue, tp + side * (f * 2 * kBallR), t)) return false;
	}
	return true;
}

int ownLeft(const Game &g, int player)
{
	int n = 0;
	for (int i = 1; i < kBallCount; ++i)
		if (g.phys.balls[i].onTable && i != 8 &&
		    (g.group[player] == Group::None || groupOf(i) == g.group[player]))
			++n;
	return n;
}

struct MatchResult {
	SideStats side[2];
	int unfinished = 0;
};

Shot think(const Player &p, const Game &g, uint32_t seed, int threads, SideStats &st)
{
	using clock = std::chrono::steady_clock;
	const auto t0 = clock::now();
	Shot s;
	long sims = 0;
	if (p.v1) {
		s = v1::chooseShotV1(g, p.level, seed);
	} else {
		BotOptions o;
		o.threads = threads;
		o.simulations = &sims;
		s = chooseShot(g, p.level, seed, nullptr, o);
	}
	const double ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
	st.thinkSum += ms;
	st.thinkMax = std::max(st.thinkMax, ms);
	++st.thinks;
	st.sims += sims;
	return s;
}

MatchResult playMatch(const Player &a, const Player &b, int games, uint32_t seed, int threads, bool verbose)
{
	MatchResult r;
	const Player *players[2] = {&a, &b};
	std::mt19937 rng(seed);
	std::vector<PhysicsEvent> ev;
	for (int gi = 0; gi < games; ++gi) {
		// Side k plays as player (k + gi) % 2 in the game: player 0 breaks.
		const int breaker = gi % 2;  // side that breaks
		const auto sideOf = [&](int player) { return player == 0 ? breaker : 1 - breaker; };
		Game g;
		g.newGame(rng());
		int visitShooter = -1;
		bool visitBeforeEight = false;
		int shots = 0;
		for (; shots < 300 && !g.over; ++shots) {
			const int mover = g.current;
			if (mover != visitShooter) {
				visitShooter = mover;
				visitBeforeEight = !g.breakShot && ownLeft(g, mover) > 0;
			}
			const int side = sideOf(mover);
			SideStats &st = r.side[side];
			const Shot s = think(*players[side], g, rng(), threads, st);
			if (!g.takeShot(s)) {
				std::printf("  game %d: %s's shot refused (%s)\n", gi, players[side]->name.c_str(),
				            g.shotRejection(s));
				break;
			}
			++st.shots;
			g.finishShot(ev);
			ev.clear();
			if (g.message.find("FOUL") != std::string::npos) ++st.fouls;
			const bool snooker = !g.over && g.current != mover && !g.ballInHand && snookered(g);
			if (snooker) ++st.snookers;
			if (verbose)
				std::printf("    %-8s %s -> %s%s\n", players[side]->name.c_str(), s.serialize().c_str(), g.message.c_str(),
				            snooker ? " (snookered)" : "");
		}
		if (g.over) {
			const int ws = sideOf(g.winner);
			++r.side[ws].wins;
			if (g.winner == visitShooter && visitBeforeEight) ++r.side[ws].runouts;
		} else {
			++r.unfinished;
		}
		std::printf("  game %2d: %s breaks, %s, %d shots (score %d-%d)\n", gi + 1, players[breaker]->name.c_str(),
		            g.over ? (players[sideOf(g.winner)]->name + " wins").c_str() : "unfinished", shots,
		            r.side[0].wins, r.side[1].wins);
		std::fflush(stdout);
	}
	return r;
}

void report(const Player &a, const Player &b, int games, const MatchResult &r)
{
	std::printf("\n%s vs %s, %d games%s\n", a.name.c_str(), b.name.c_str(), games,
	            r.unfinished ? (", " + std::to_string(r.unfinished) + " unfinished").c_str() : "");
	std::printf("  %-10s %5s %6s %8s %8s %10s %8s %10s %9s %10s\n", "side", "wins", "win%", "fouls/g", "runouts",
	            "snookers/g", "shots/g", "think avg", "think max", "sims/shot");
	const Player *players[2] = {&a, &b};
	for (int k = 0; k < 2; ++k) {
		const SideStats &s = r.side[k];
		std::printf("  %-10s %5d %5.0f%% %8.2f %8d %10.2f %8.1f %8.0fms %7.0fms %10.0f\n", players[k]->name.c_str(), s.wins,
		            100.0 * s.wins / std::max(games, 1), double(s.fouls) / games, s.runouts, double(s.snookers) / games,
		            double(s.shots) / games, s.thinkSum / std::max(s.thinks, 1), s.thinkMax,
		            double(s.sims) / std::max(s.thinks, 1));
	}
	std::fflush(stdout);
}

} // namespace

int main(int argc, char **argv)
{
	int games = 20;
	int first = 1;
	if (argc > 1 && std::atoi(argv[1]) > 0) {
		games = std::atoi(argv[1]);
		first = 2;
	}
	std::vector<std::string> matches;
	for (int i = first; i < argc; ++i) matches.push_back(argv[i]);
	if (matches.empty()) matches = {"hard:v1-hard", "expert:hard", "hard:normal", "normal:easy"};
	const int threads = std::getenv("KS_THREADS") ? std::atoi(std::getenv("KS_THREADS")) : 0;
	const bool verbose = std::getenv("KS_VERBOSE") != nullptr;
	for (size_t m = 0; m < matches.size(); ++m) {
		const std::string &spec = matches[m];
		const size_t colon = spec.find(':');
		Player a, b;
		if (colon == std::string::npos || !parsePlayer(spec.substr(0, colon), a) || !parsePlayer(spec.substr(colon + 1), b)) {
			std::fprintf(stderr, "bad match %s\n", spec.c_str());
			return 2;
		}
		std::printf("%s vs %s\n", a.name.c_str(), b.name.c_str());
		const auto t0 = std::chrono::steady_clock::now();
		const MatchResult r = playMatch(a, b, games, 0x70A7 + (uint32_t)m * 7919u, threads, verbose);
		report(a, b, games, r);
		std::printf("  (%.0f s)\n\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
	}
	return 0;
}
