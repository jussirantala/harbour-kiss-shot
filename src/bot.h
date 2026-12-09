#pragma once

// The computer opponent (step 2). Headless, part of kscore: it only needs the rules and
// the physics, so the game can run it on a copy of the table on another thread while the
// UI keeps drawing. The result is an ordinary Shot, so takeShot() judges it exactly like a
// human's.

#include "game.h"

namespace ks {

// level: 0 = easy, 1 = normal, 2 = hard. Harder levels look at more shots and miss less.
// `seed` makes the choice repeatable, which the self-test relies on.
// Returns a shot takeShot() accepts, unless the game is already over.
Shot chooseShot(const Game &g, int level, uint32_t seed);

} // namespace ks
