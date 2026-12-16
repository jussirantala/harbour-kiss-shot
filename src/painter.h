#pragma once

// Anti-aliased 2D primitives on top of SDL_RenderGeometry, and text in the system font.

#include <SDL2/SDL.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <SDL2/SDL_ttf.h>

namespace ks {

enum class Align { Left, Center, Right };

inline SDL_Color withAlpha(SDL_Color c, int a) { return {c.r, c.g, c.b, (Uint8)a}; }
SDL_Color mix(SDL_Color a, SDL_Color b, float t);

class Painter {
public:
	explicit Painter(SDL_Renderer *r);
	~Painter();
	Painter(const Painter &) = delete;
	Painter &operator=(const Painter &) = delete;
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
	void texture(SDL_Texture *t, float x, float y, float w, float h, SDL_Color tint);

	// Text. Sizes come from the 5x7 pixel font the layout was drawn for: `px` is one font pixel
	// and `y` the top of a 7 px tall line of capitals. The system font is fitted to that line;
	// the pixel font itself is drawn only when the system font cannot be loaded.
	float textWidth(std::string_view s, float px);
	void text(std::string_view s, float x, float y, float px, SDL_Color c, Align align = Align::Left);
	// Wraps on spaces to fit maxWidth; returns the height used.
	float textWrapped(std::string_view s, float x, float y, float px, float maxWidth, SDL_Color c,
	                  Align align = Align::Center);

private:
	// The system font opened at one size.
	struct SizedFont {
		int size;
		TTF_Font *font;
		int capMiddle;  // from the top of a rendered line to the middle of its capitals, pixels
	};
	// One rendered string, white, tinted when drawn.
	struct TextTexture {
		int size;
		std::string s;
		SDL_Texture *texture;
		int w, h;
		uint64_t lastUse;
	};

	SDL_Renderer *r_;
	std::vector<SDL_Vertex> v_;
	std::vector<int> i_;
	bool ttf_ = false;
	float capRatio_ = 0;  // height of a capital over the font size
	std::vector<SizedFont> fonts_;
	std::vector<TextTexture> texts_;
	uint64_t useCounter_ = 0;
	std::string scratch_;  // NUL-terminated copy for SDL_ttf, reused
	std::vector<SDL_FRect> pixelRects_;

	void flush(SDL_Texture *t = nullptr);
	const SizedFont *fontFor(float px);
	const TextTexture *textTexture(const SizedFont &font, std::string_view s);
	void pixelText(std::string_view s, float x, float y, float px, SDL_Color c, Align align);
};

} // namespace ks
