#include "painter.h"

#include "font.h"

#include <algorithm>
#include <cmath>

namespace ks {

SDL_Color mix(SDL_Color a, SDL_Color b, float t)
{
	t = std::clamp(t, 0.f, 1.f);
	return {(Uint8)(a.r + (b.r - a.r) * t), (Uint8)(a.g + (b.g - a.g) * t), (Uint8)(a.b + (b.b - a.b) * t),
	        (Uint8)(a.a + (b.a - a.a) * t)};
}

namespace {

SDL_Vertex vert(float x, float y, SDL_Color c, float u = 0, float v = 0) { return {{x, y}, c, {u, v}}; }

int segmentsFor(float radius) { return std::clamp((int)(radius * 0.9f), 16, 96); }

} // namespace

void Painter::flush(SDL_Texture *t)
{
	if (!v_.empty()) {
		SDL_RenderGeometry(r_, t, v_.data(), (int)v_.size(), i_.empty() ? nullptr : i_.data(), (int)i_.size());
	}
	v_.clear();
	i_.clear();
}

void Painter::radialDisc(float cx, float cy, float radius, SDL_Color inner, SDL_Color outer)
{
	if (radius <= 0) return;
	const int n = segmentsFor(radius);
	v_.push_back(vert(cx, cy, inner));
	const SDL_Color fade = withAlpha(outer, 0);
	for (int k = 0; k < n; ++k) {
		const float a = (float)k / n * 6.2831853f;
		const float ca = std::cos(a), sa = std::sin(a);
		const float ri = std::max(0.f, radius - 0.6f), ro = radius + 0.6f;
		v_.push_back(vert(cx + ca * ri, cy + sa * ri, outer));
		v_.push_back(vert(cx + ca * ro, cy + sa * ro, fade));
	}
	for (int k = 0; k < n; ++k) {
		const int i0 = 1 + 2 * k, i1 = 1 + 2 * ((k + 1) % n);
		i_.insert(i_.end(), {0, i0, i1, i0, i0 + 1, i1 + 1, i0, i1 + 1, i1});
	}
	flush();
}

void Painter::circle(float cx, float cy, float radius, SDL_Color c) { radialDisc(cx, cy, radius, c, c); }

void Painter::ring(float cx, float cy, float radius, float width, SDL_Color c)
{
	const int n = segmentsFor(radius);
	const SDL_Color fade = withAlpha(c, 0);
	const float h = width * 0.5f;
	const float r[4] = {radius - h - 0.6f, radius - h + 0.6f, radius + h - 0.6f, radius + h + 0.6f};
	const SDL_Color col[4] = {fade, c, c, fade};
	for (int k = 0; k < n; ++k) {
		const float a = (float)k / n * 6.2831853f;
		for (int j = 0; j < 4; ++j) v_.push_back(vert(cx + std::cos(a) * r[j], cy + std::sin(a) * r[j], col[j]));
	}
	for (int k = 0; k < n; ++k) {
		const int a = 4 * k, b = 4 * ((k + 1) % n);
		for (int j = 0; j < 3; ++j) i_.insert(i_.end(), {a + j, a + j + 1, b + j + 1, a + j, b + j + 1, b + j});
	}
	flush();
}

void Painter::line(float x0, float y0, float x1, float y1, float width, SDL_Color c)
{
	const float dx = x1 - x0, dy = y1 - y0;
	const float len = std::sqrt(dx * dx + dy * dy);
	if (len < 0.01f) return;
	const float nx = -dy / len, ny = dx / len;
	float core = width * 0.5f - 0.5f;
	SDL_Color cc = c;
	if (core < 0) {
		cc.a = (Uint8)(c.a * std::clamp(width, 0.f, 1.f));
		core = 0;
	}
	const float outer = core + 1.0f;
	const SDL_Color fade = withAlpha(cc, 0);
	const float off[4] = {-outer, -core, core, outer};
	const SDL_Color col[4] = {fade, cc, cc, fade};
	for (int j = 0; j < 4; ++j) {
		v_.push_back(vert(x0 + nx * off[j], y0 + ny * off[j], col[j]));
		v_.push_back(vert(x1 + nx * off[j], y1 + ny * off[j], col[j]));
	}
	for (int j = 0; j < 3; ++j) {
		const int a = 2 * j, b = 2 * (j + 1);
		i_.insert(i_.end(), {a, a + 1, b + 1, a, b + 1, b});
	}
	flush();
}

void Painter::polygon(const std::vector<SDL_FPoint> &p, SDL_Color c)
{
	const int n = (int)p.size();
	if (n < 3) return;
	float area = 0;
	for (int k = 0; k < n; ++k) {
		const SDL_FPoint &a = p[k], &b = p[(k + 1) % n];
		area += a.x * b.y - b.x * a.y;
	}
	const float sign = area > 0 ? 1.f : -1.f;
	const SDL_Color fade = withAlpha(c, 0);
	for (int k = 0; k < n; ++k) {
		const SDL_FPoint &prev = p[(k + n - 1) % n], &cur = p[k], &next = p[(k + 1) % n];
		auto outward = [&](SDL_FPoint a, SDL_FPoint b) {
			float ex = b.x - a.x, ey = b.y - a.y;
			const float l = std::sqrt(ex * ex + ey * ey);
			if (l > 0) { ex /= l; ey /= l; }
			return SDL_FPoint{ey * sign, -ex * sign};
		};
		const SDL_FPoint n0 = outward(prev, cur), n1 = outward(cur, next);
		float mx = n0.x + n1.x, my = n0.y + n1.y;
		const float ml = std::sqrt(mx * mx + my * my);
		if (ml > 0.001f) {
			const float d = std::max(0.3f, (mx * n0.x + my * n0.y) / ml);
			mx = mx / ml / d;
			my = my / ml / d;
		}
		v_.push_back(vert(cur.x - mx * 0.5f, cur.y - my * 0.5f, c));
		v_.push_back(vert(cur.x + mx * 0.6f, cur.y + my * 0.6f, fade));
	}
	for (int k = 1; k + 1 < n; ++k) i_.insert(i_.end(), {0, 2 * k, 2 * (k + 1)});
	for (int k = 0; k < n; ++k) {
		const int a = 2 * k, b = 2 * ((k + 1) % n);
		i_.insert(i_.end(), {a, a + 1, b + 1, a, b + 1, b});
	}
	flush();
}

void Painter::quad(SDL_FPoint a, SDL_FPoint b, SDL_FPoint c, SDL_FPoint d, SDL_Color ca, SDL_Color cb, SDL_Color cc,
                   SDL_Color cd)
{
	v_.push_back(vert(a.x, a.y, ca));
	v_.push_back(vert(b.x, b.y, cb));
	v_.push_back(vert(c.x, c.y, cc));
	v_.push_back(vert(d.x, d.y, cd));
	i_.insert(i_.end(), {0, 1, 2, 0, 2, 3});
	flush();
}

void Painter::roundedRect(float x, float y, float w, float h, float radius, SDL_Color c)
{
	radius = std::min({radius, w / 2, h / 2});
	std::vector<SDL_FPoint> pts;
	const int steps = 8;
	const float cx[4] = {x + w - radius, x + w - radius, x + radius, x + radius};
	const float cy[4] = {y + radius, y + h - radius, y + h - radius, y + radius};
	for (int corner = 0; corner < 4; ++corner) {
		const float start = -1.5707963f + corner * 1.5707963f;
		for (int s = 0; s <= steps; ++s) {
			const float a = start + 1.5707963f * s / steps;
			pts.push_back({cx[corner] + std::cos(a) * radius, cy[corner] + std::sin(a) * radius});
		}
	}
	polygon(pts, c);
}

void Painter::texture(SDL_Texture *t, float x, float y, float w, float h, float alpha)
{
	const SDL_Color c = {255, 255, 255, (Uint8)(255 * std::clamp(alpha, 0.f, 1.f))};
	v_.push_back(vert(x, y, c, 0, 0));
	v_.push_back(vert(x + w, y, c, 1, 0));
	v_.push_back(vert(x + w, y + h, c, 1, 1));
	v_.push_back(vert(x, y + h, c, 0, 1));
	i_.insert(i_.end(), {0, 1, 2, 0, 2, 3});
	flush(t);
}

float Painter::textWidth(const std::string &s, float px) const
{
	return s.empty() ? 0 : (6.f * s.size() - 1.f) * px;
}

void Painter::text(const std::string &s, float x, float y, float px, SDL_Color c, Align align)
{
	const float w = textWidth(s, px);
	if (align == Align::Center) x -= w / 2;
	if (align == Align::Right) x -= w;
	x = std::round(x);
	y = std::round(y);
	std::vector<SDL_FRect> rects;
	for (size_t k = 0; k < s.size(); ++k) {
		const uint8_t *g = glyph5x7(s[k]);
		const float gx = x + k * 6 * px;
		for (int row = 0; row < 7; ++row) {
			for (int col = 0; col < 5; ++col) {
				if (g[row] & (0x10 >> col)) rects.push_back({gx + col * px, y + row * px, px, px});
			}
		}
	}
	SDL_SetRenderDrawColor(r_, c.r, c.g, c.b, c.a);
	if (!rects.empty()) SDL_RenderFillRectsF(r_, rects.data(), (int)rects.size());
}

float Painter::textWrapped(const std::string &s, float x, float y, float px, float maxWidth, SDL_Color c, Align align)
{
	std::vector<std::string> lines;
	std::string line, word;
	auto flushWord = [&]() {
		if (word.empty()) return;
		const std::string candidate = line.empty() ? word : line + " " + word;
		if (!line.empty() && textWidth(candidate, px) > maxWidth) {
			lines.push_back(line);
			line = word;
		} else {
			line = candidate;
		}
		word.clear();
	};
	for (char ch : s) {
		if (ch == ' ') flushWord();
		else word += ch;
	}
	flushWord();
	if (!line.empty()) lines.push_back(line);
	const float lineH = 10 * px;
	for (size_t k = 0; k < lines.size(); ++k) text(lines[k], x, y + k * lineH, px, c, align);
	return lines.empty() ? 0 : lines.size() * lineH - 3 * px;
}

} // namespace ks
