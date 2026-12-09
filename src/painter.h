#pragma once

// Anti-aliased 2D primitives and pixel-font text on top of SDL_RenderGeometry.

#include <SDL2/SDL.h>

#include <string>
#include <vector>

namespace ks {

enum class Align { Left, Center, Right };

inline SDL_Color withAlpha(SDL_Color c, int a) { return {c.r, c.g, c.b, (Uint8)a}; }
SDL_Color mix(SDL_Color a, SDL_Color b, float t);

class Painter {
public:
	explicit Painter(SDL_Renderer *r) : r_(r) {}
	SDL_Renderer *renderer() const { return r_; }

	void circle(float cx, float cy, float radius, SDL_Color c);
	// Radial gradient disc: `inner` at the centre fading to `outer` at the edge.
	void radialDisc(float cx, float cy, float radius, SDL_Color inner, SDL_Color outer);
	void ring(float cx, float cy, float radius, float width, SDL_Color c);
	void line(float x0, float y0, float x1, float y1, float width, SDL_Color c);
	// Convex polygon, filled with one colour, anti-aliased edges.
	void polygon(const std::vector<SDL_FPoint> &pts, SDL_Color c);
	// Quad with a colour per corner (no edge anti-aliasing), corners in order.
	void quad(SDL_FPoint a, SDL_FPoint b, SDL_FPoint c, SDL_FPoint d, SDL_Color ca, SDL_Color cb, SDL_Color cc,
	          SDL_Color cd);
	void roundedRect(float x, float y, float w, float h, float radius, SDL_Color c);
	void texture(SDL_Texture *t, float x, float y, float w, float h, float alpha = 1.f);

	// Pixel text. `px` is the size of one font pixel; a glyph is 5x7 with 1 px spacing.
	float textWidth(const std::string &s, float px) const;
	void text(const std::string &s, float x, float y, float px, SDL_Color c, Align align = Align::Left);
	// Wraps on spaces to fit maxWidth; returns the height used.
	float textWrapped(const std::string &s, float x, float y, float px, float maxWidth, SDL_Color c,
	                  Align align = Align::Center);

private:
	SDL_Renderer *r_;
	std::vector<SDL_Vertex> v_;
	std::vector<int> i_;
	void flush(SDL_Texture *t = nullptr);
};

} // namespace ks
