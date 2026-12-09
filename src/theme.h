#pragma once

// All colours in one place, so more themes (pink, hearts, ...) are just more Theme values.

#include <SDL2/SDL.h>

#include <array>

namespace ks {

struct Theme {
	SDL_Color background;
	SDL_Color woodLight, woodDark;
	SDL_Color felt, feltEdge;  // centre and edge of the cloth (vignette)
	SDL_Color cushion, cushionNose;
	SDL_Color pocket;
	SDL_Color sight;  // diamonds on the rails
	SDL_Color text, textDim, accent;
	SDL_Color panel, panelActive;
	SDL_Color aim, ghost;
	std::array<SDL_Color, 16> balls;  // base colour of each ball; 0 = cue ball
};

inline const Theme &classicTheme()
{
	static const Theme t = {
		{14, 18, 22, 255},
		{150, 88, 44, 255}, {92, 48, 22, 255},
		{28, 120, 74, 255}, {14, 74, 44, 255},
		{22, 96, 58, 255}, {46, 150, 96, 255},
		{8, 8, 10, 255},
		{236, 222, 190, 255},
		{240, 240, 235, 255}, {140, 150, 150, 255}, {255, 196, 60, 255},
		{30, 36, 42, 255}, {52, 70, 64, 255},
		{255, 255, 255, 200}, {255, 255, 255, 150},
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
