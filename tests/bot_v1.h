#pragma once

// The first computer opponent (levels 0 easy, 1 normal, 2 hard), for comparison only.

#include "game.h"

#include <atomic>

namespace ks::v1 {

Shot chooseShotV1(const Game &g, int level, uint32_t seed, const std::atomic<bool> *cancel = nullptr);

} // namespace ks::v1
