#pragma once

// The computer opponent (step 2). Headless, part of kscore: it only needs the rules and
// the physics, so the game can run it on a copy of the table on another thread while the
// UI keeps drawing. The result is an ordinary Shot, so takeShot() judges it exactly like a
// human's.

#include "game.h"

#include <atomic>

namespace ks {

// level: 0 = easy, 1 = normal, 2 = hard. Harder levels look at more shots (hard also uses
// side spin) and miss less. On the phone easy answers in milliseconds, normal within about
// a second and hard within a few seconds; a deadline stops normal at 2 s and hard at 9 s.
// `seed` makes the choice repeatable (unless that deadline cuts the search short), which the
// self-test relies on.
// If `cancel` is set and turns true, the search stops after the simulation in progress and
// returns what it has (the caller is going to throw the answer away).
// Returns a shot takeShot() accepts, unless the game is already over.
Shot chooseShot(const Game &g, int level, uint32_t seed, const std::atomic<bool> *cancel = nullptr);

} // namespace ks
