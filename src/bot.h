#pragma once

// The computer opponent. Headless, part of kscore: it only needs the rules and the physics,
// so the game can run it on a copy of the table on another thread while the UI keeps
// drawing. The result is an ordinary Shot, so takeShot() judges it exactly like a human's.

#include "game.h"

#include <atomic>

namespace ks {

// chooseShot() levels: 0 easy, 1 normal, 2 hard, 3 expert, 4 ultra.
constexpr int kBotLevels = 5;

struct BotOptions {
	// Search threads, the calling one included. 0 picks the default: one fewer than the
	// machine has cores, at most 6 (on the phone 6 of 8, so the UI keeps a core).
	int threads = 0;
	// false: no time limit, the level's whole search runs however long it takes. The answer
	// then depends only on the table, the level and the seed (tests use this).
	bool deadline = true;
	// When set, receives the number of shots simulated (whole and partial).
	long *simulations = nullptr;
};

// Picks the shot for the player to move. Every level plays the candidate shots out on
// copies of the table and rates where they leave both players; the levels differ in how
// many shots they try, how far they plan ahead and how far off they deliberately aim:
//   easy    a few plain pots, rated by one simulation each, aims about 1 degree off;
//   normal  pots with spin, safeties and kicks, rated over a handful of noisy executions;
//   hard    adds banks and combinations, plans the next two shots of its run, thinks at
//           most 10 s;
//   expert  the same but wider and over more executions, no aim error, at most 20 s;
//   ultra   wider search, more noisy executions per candidate, plans one shot further,
//           at most 40 s.
// On the phone easy answers at once and normal within 2 s. A deadline is only a safety net:
// the search does a fixed amount of work, so with the same `seed` the answer is repeatable
// and does not depend on the number of threads (unless the deadline cuts the search short,
// in which case the best shot found so far comes back).
// If `cancel` is set and turns true, the search stops within a simulation or two and
// returns what it has (the caller is going to throw the answer away).
// Returns a shot takeShot() accepts, unless the game is already over.
Shot chooseShot(const Game &g, int level, uint32_t seed, const std::atomic<bool> *cancel = nullptr,
                const BotOptions &options = {});

} // namespace ks
