#include "balls.h"

#include "font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

namespace ks {

namespace {

struct V3 {
	double x, y, z;
};

V3 normalize(V3 v)
{
	const double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
	return {v.x / l, v.y / l, v.z / l};
}

double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Mat3 mul(const Mat3 &a, const Mat3 &b)
{
	Mat3 r;
	for (int i = 0; i < 3; ++i)
		for (int j = 0; j < 3; ++j) r.m[i * 3 + j] = a.m[i * 3] * b.m[j] + a.m[i * 3 + 1] * b.m[3 + j] + a.m[i * 3 + 2] * b.m[6 + j];
	return r;
}

Mat3 rotation(V3 a, double t)
{
	const double c = std::cos(t), s = std::sin(t), k = 1 - c;
	Mat3 r;
	r.m[0] = c + a.x * a.x * k;       r.m[1] = a.x * a.y * k - a.z * s; r.m[2] = a.x * a.z * k + a.y * s;
	r.m[3] = a.y * a.x * k + a.z * s; r.m[4] = c + a.y * a.y * k;       r.m[5] = a.y * a.z * k - a.x * s;
	r.m[6] = a.z * a.x * k - a.y * s; r.m[7] = a.z * a.y * k + a.x * s; r.m[8] = c + a.z * a.z * k;
	return r;
}

// Keeps the matrix a rotation despite accumulated rounding (Gram-Schmidt on the columns).
void orthonormalize(Mat3 &m)
{
	V3 c0{m.m[0], m.m[3], m.m[6]}, c1{m.m[1], m.m[4], m.m[7]};
	c0 = normalize(c0);
	const double d = dot(c0, c1);
	c1 = normalize({c1.x - c0.x * d, c1.y - c0.y * d, c1.z - c0.z * d});
	const V3 c2{c0.y * c1.z - c0.z * c1.y, c0.z * c1.x - c0.x * c1.z, c0.x * c1.y - c0.y * c1.x};
	m.m[0] = c0.x; m.m[3] = c0.y; m.m[6] = c0.z;
	m.m[1] = c1.x; m.m[4] = c1.y; m.m[7] = c1.z;
	m.m[2] = c2.x; m.m[5] = c2.y; m.m[8] = c2.z;
}

struct RGB {
	double r, g, b;
};

// Colour of the ball's surface at body-space point p (unit vector).
RGB surface(int ball, const SDL_Color &base, V3 p)
{
	const RGB white{246, 244, 236};
	const RGB ink{24, 24, 26};
	if (ball == 0) {
		if (std::fabs(p.z) > 0.968 || std::fabs(p.x) > 0.968) return {200, 32, 44};
		return white;
	}
	RGB c{(double)base.r, (double)base.g, (double)base.b};
	if (ball >= 9 && std::fabs(p.x) > 0.60) c = white;

	// Number spot on both poles of the body z axis.
	const double spot2 = p.x * p.x + p.y * p.y;
	if (spot2 > 0.42 * 0.42) return c;
	const double u = p.z > 0 ? p.x : -p.x, v = p.y;
	char digits[4];
	const int n = std::snprintf(digits, sizeof digits, "%d", ball);
	const double cs = n > 1 ? 0.054 : 0.064;
	const double x0 = -(6 * n - 1) * cs / 2, y0 = -3.5 * cs;
	const int col = (int)std::floor((u - x0) / cs), row = (int)std::floor((v - y0) / cs);
	if (row >= 0 && row < 7 && col >= 0 && col < 6 * n) {
		const int k = col / 6, cx = col % 6;
		if (cx < 5 && (glyph5x7(digits[k])[row] & (0x10 >> cx))) return ink;
	}
	return white;
}

} // namespace

BallSprites::~BallSprites()
{
	freeTextures();
	for (SDL_Texture *&t : icons_) {
		if (t) SDL_DestroyTexture(t);
		t = nullptr;
	}
}

void BallSprites::freeTextures()
{
	for (SDL_Texture *&t : tex_) {
		if (t) SDL_DestroyTexture(t);
		t = nullptr;
	}
}

void BallSprites::setRadius(int radiusPx)
{
	radiusPx = std::max(4, radiusPx);
	if (radiusPx == radius_ && tex_[0]) return;
	freeTextures();
	radius_ = radiusPx;
	size_ = 2 * radius_ + 4;
	for (int i = 0; i < kBallCount; ++i) {
		tex_[i] = SDL_CreateTexture(r_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, size_, size_);
		SDL_SetTextureBlendMode(tex_[i], SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(tex_[i], SDL_ScaleModeLinear);
		dirty_[i] = true;
	}
}

void BallSprites::resetOrientation(uint32_t seed)
{
	std::mt19937 rng(seed);
	std::uniform_real_distribution<double> turn(-0.6, 0.6);
	for (int i = 0; i < kBallCount; ++i) {
		orient_[i] = rotation({0, 0, 1}, turn(rng));
		known_[i] = false;
		dirty_[i] = true;
	}
}

void BallSprites::update(const Physics &phys, double dt)
{
	for (int i = 0; i < kBallCount; ++i) {
		const Ball &b = phys.balls[i];
		if (!known_[i]) {
			known_[i] = true;
			dirty_[i] = true;
			continue;
		}
		if (!b.onTable) continue;
		// The highlight leans toward the lamp, so a ball that was moved needs new shading.
		if ((b.pos - litAt_[i]).len2() > 0.004 * 0.004) dirty_[i] = true;
		// The ball turns with its own angular velocity. Physics spin frame: rolling gives
		// omega = (v.y, -v.x, 0) / R, so the sprite axis is (-omega.x, -omega.y, omega.z).
		const double w = std::sqrt(b.omega.x * b.omega.x + b.omega.y * b.omega.y + b.omega.z * b.omega.z);
		if (w < 1e-6) continue;
		const V3 axis{-b.omega.x / w, -b.omega.y / w, b.omega.z / w};
		orient_[i] = mul(rotation(axis, w * dt), orient_[i]);
		orthonormalize(orient_[i]);
		dirty_[i] = true;
	}
	for (int i = 0; i < kBallCount; ++i) {
		if (dirty_[i] && tex_[i] && phys.balls[i].onTable) {
			litAt_[i] = phys.balls[i].pos;
			shade(i, orient_[i], Vec2{kTableW / 2, kTableL / 2} - litAt_[i], radius_, size_, tex_[i]);
			dirty_[i] = false;
		}
	}
}

SDL_Texture *BallSprites::icon(int ball, int radiusPx)
{
	if (radiusPx != iconRadius_) {
		for (SDL_Texture *&t : icons_) {
			if (t) SDL_DestroyTexture(t);
			t = nullptr;
		}
		iconRadius_ = radiusPx;
	}
	if (!icons_[ball]) {
		const int size = 2 * radiusPx + 4;
		icons_[ball] = SDL_CreateTexture(r_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, size, size);
		SDL_SetTextureBlendMode(icons_[ball], SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(icons_[ball], SDL_ScaleModeLinear);
		shade(ball, Mat3{}, {}, radiusPx, size, icons_[ball]);
	}
	return icons_[ball];
}

void BallSprites::shade(int ball, const Mat3 &m, Vec2 towardLamp, int radiusPx, int size, SDL_Texture *t)
{
	pixels_.assign((size_t)size * size, 0);
	const double c = size / 2.0, rp = radiusPx;
	// A slight top-left bias keeps the centre balls from looking flat under the lamp.
	const V3 light = normalize({towardLamp.x * 0.85 - 0.14, towardLamp.y * 0.85 - 0.24, 0.80});
	const double lean = std::max(0.08, std::hypot(light.x, light.y));
	const double awayX = -light.x / lean, awayY = -light.y / lean;
	const V3 half = normalize({light.x, light.y, light.z + 1});
	const SDL_Color base = theme_.balls[ball];
	// Body-space point for a view-space point on the sphere: transpose(m) * w.
	auto toBody = [&](V3 w) {
		return V3{m.m[0] * w.x + m.m[3] * w.y + m.m[6] * w.z, m.m[1] * w.x + m.m[4] * w.y + m.m[7] * w.z,
		          m.m[2] * w.x + m.m[5] * w.y + m.m[8] * w.z};
	};
	for (int py = 0; py < size; ++py) {
		for (int px = 0; px < size; ++px) {
			const double sx = (px + 0.5 - c) / rp, sy = (py + 0.5 - c) / rp;
			const double d = std::sqrt(sx * sx + sy * sy);
			const double cover = std::clamp((1 - d) * rp + 0.5, 0.0, 1.0);
			if (cover <= 0) continue;
			// 2x2 supersampling of the surface pattern keeps numbers and stripe edges smooth.
			RGB acc{0, 0, 0};
			for (int s = 0; s < 4; ++s) {
				double qx = (px + 0.25 + 0.5 * (s & 1) - c) / rp, qy = (py + 0.25 + 0.5 * (s >> 1) - c) / rp;
				double q2 = qx * qx + qy * qy;
				if (q2 > 0.999) {
					const double k = std::sqrt(0.999 / q2);
					qx *= k;
					qy *= k;
					q2 = 0.999;
				}
				const RGB col = surface(ball, base, toBody({qx, qy, std::sqrt(1 - q2)}));
				acc.r += col.r / 4;
				acc.g += col.g / 4;
				acc.b += col.b / 4;
			}
			const double dc = std::min(d, 0.999);
			const double sxn = d > 0 ? sx / d * dc : 0, syn = d > 0 ? sy / d * dc : 0;
			const V3 n{sxn, syn, std::sqrt(1 - dc * dc)};
			const double diffuse = std::max(0.0, dot(n, light));
			const double nh = std::max(0.0, dot(n, half));
			const double spec = std::pow(nh, 36) * 0.45 + std::pow(nh, 160) * 0.40;  // soft sheen + small glint
			const double rim = 0.80 + 0.20 * n.z;
			// Ambient occlusion: the edge turned away from the lamp faces the felt and gets darker.
			const double shaded = n.x * awayX + n.y * awayY;
			const double occlusion = 1 - 0.42 * std::clamp((shaded - 0.1) / 0.9, 0.0, 1.0) * (1 - n.z);
			const double shade = (0.25 + 0.86 * diffuse) * rim * occlusion;
			auto ch = [&](double v) { return (uint32_t)std::clamp(v * shade + 255 * spec, 0.0, 255.0); };
			const uint32_t a = (uint32_t)(cover * 255 + 0.5);
			pixels_[(size_t)py * size + px] = (a << 24) | (ch(acc.r) << 16) | (ch(acc.g) << 8) | ch(acc.b);
		}
	}
	SDL_UpdateTexture(t, nullptr, pixels_.data(), size * 4);
}

} // namespace ks
