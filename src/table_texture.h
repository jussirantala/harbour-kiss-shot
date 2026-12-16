#pragma once

#include "physics.h"
#include "theme.h"

namespace ks {

constexpr double kRailOuter = kCushionDepth + 0.075;  // cushion + wood, metres
constexpr Vec2 kTableLamp{kTableW / 2, kTableL / 2};

// Decorative opening; the physics capture circle is deliberately slightly larger.
Vec2 pocketOpeningCenter(int pocket);

// One texel per output pixel. The destination includes the frame's drop shadow.
// On success the caller owns the texture.
SDL_Texture *bakeTableTexture(SDL_Renderer *renderer, const Theme &theme, SDL_FPoint origin,
                              float scale, SDL_Rect &destination);

// Soft disc, opaque out to kBallShadowCore of its radius and fading to nothing at the edge.
// Tinted deep burgundy from kClothColor so it reads as a shadow on lamp-lit red felt.
// On success the caller owns the texture.
constexpr float kBallShadowCore = 0.58f;
SDL_Texture *bakeBallShadowTexture(SDL_Renderer *renderer, int size);

// White heart on transparent, for tinting. On success the caller owns the texture.
SDL_Texture *bakeHeartTexture(SDL_Renderer *renderer, int size);

} // namespace ks
