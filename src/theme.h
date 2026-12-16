#pragma once

// All colours in one place, so more themes (pink, hearts, ...) are just more Theme values.

#include <SDL2/SDL.h>

#include <array>

namespace ks {

// The cloth. Cushions, shading and lighting all derive from this one colour, so switching
// cloth is this one line.
constexpr SDL_Color kClothColor = {118, 22, 42, 255};  // burgundy
// constexpr SDL_Color kClothColor = {40, 122, 90, 255};  // tournament green

// `c` with its saturation and brightness scaled.
constexpr SDL_Color shade(SDL_Color c, float saturation, float gain)
{
	const float luma = 0.30f * c.r + 0.59f * c.g + 0.11f * c.b;
	const auto channel = [&](float v) {
		v = (luma + (v - luma) * saturation) * gain;
		return (Uint8)(v < 0 ? 0 : v > 255 ? 255 : v);
	};
	return {channel(c.r), channel(c.g), channel(c.b), c.a};
}

constexpr SDL_Color tint(SDL_Color c, float towardsWhite)
{
	const auto channel = [&](float v) { return (Uint8)(v + (255 - v) * towardsWhite); };
	return {channel(c.r), channel(c.g), channel(c.b), c.a};
}

struct Theme {
	SDL_Color background;
	SDL_Color woodLight, woodDark;
	SDL_Color felt;
	SDL_Color cushion, cushionNose;
	SDL_Color pocket;  // leather liner
	SDL_Color sight;  // inlays on the rails
	SDL_Color text, textDim, accent;
	SDL_Color pink, pinkHot;  // the Kiss Shot accents: highlights and effects; the full end of the power bar
	SDL_Color panel, panelActive;
	SDL_Color aim, ghost;
	std::array<SDL_Color, 16> balls;  // base colour of each ball; 0 = cue ball
};

inline const Theme &classicTheme()
{
	static const Theme t = {
		{14, 18, 22, 255},
		{150, 88, 44, 255}, {92, 48, 22, 255},
		kClothColor,
		shade(kClothColor, 1.35f, 0.62f), tint(kClothColor, 0.30f),
		{60, 43, 33, 255},
		{236, 222, 190, 255},
		{240, 240, 235, 255}, {140, 150, 150, 255}, {255, 196, 60, 255},
		{255, 112, 170, 255}, {226, 38, 62, 255},
		{30, 36, 42, 255}, {66, 36, 52, 255},
		{255, 178, 214, 215}, {255, 200, 226, 165},
		{{
			{246, 244, 236, 255},  // cue
			{246, 196, 22, 255},  {24, 64, 196, 255},  {212, 32, 30, 255},  {104, 40, 150, 255},
			{242, 112, 24, 255},  {24, 128, 64, 255},  {134, 26, 34, 255},
			{22, 22, 24, 255},  // 8
			{246, 196, 22, 255},  {24, 64, 196, 255},  {212, 32, 30, 255},  {104, 40, 150, 255},
			{242, 112, 24, 255},  {24, 128, 64, 255},  {134, 26, 34, 255},
		}},
	};
	return t;
}

} // namespace ks
