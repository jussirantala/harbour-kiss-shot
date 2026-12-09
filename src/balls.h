#pragma once

// Ball sprites: each ball is shaded per pixel as a sphere with its own orientation, so
// stripes, numbers and the cue ball's dots visibly roll as the ball moves.

#include "physics.h"
#include "theme.h"

#include <SDL2/SDL.h>

#include <array>
#include <cstdint>
#include <vector>

namespace ks {

struct Mat3 {
	double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
};

class BallSprites {
public:
	BallSprites(SDL_Renderer *r, const Theme &theme) : r_(r), theme_(theme) {}
	~BallSprites();

	// Ball radius on screen in pixels. Recreates the textures when it changes.
	void setRadius(int radiusPx);
	int radius() const { return radius_; }
	int textureSize() const { return size_; }

	// Faces every number towards the viewer, with a random turn (after a new rack).
	void resetOrientation(uint32_t seed);
	// Rolls each ball by how far it moved since the last call, and re-shades moved balls.
	void update(const Physics &phys);
	SDL_Texture *texture(int ball) const { return tex_[ball]; }

	// A larger static sprite (number facing up), for the score panel.
	SDL_Texture *icon(int ball, int radiusPx);

private:
	SDL_Renderer *r_;
	const Theme &theme_;
	int radius_ = 0, size_ = 0;
	std::array<SDL_Texture *, kBallCount> tex_{};
	std::array<Mat3, kBallCount> orient_{};
	std::array<Vec2, kBallCount> lastPos_{};
	std::array<bool, kBallCount> dirty_{};
	std::array<bool, kBallCount> known_{};
	int iconRadius_ = 0;
	std::array<SDL_Texture *, kBallCount> icons_{};
	std::vector<uint32_t> pixels_;

	void shade(int ball, const Mat3 &m, int radiusPx, int size, SDL_Texture *t);
	void freeTextures();
};

} // namespace ks
