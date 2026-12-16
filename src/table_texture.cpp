#include "table_texture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ks {
namespace {

float unit(float t) { return std::clamp(t, 0.f, 1.f); }
float smooth(float t) { t = unit(t); return t * t * (3 - 2 * t); }
float band(float x, float center, float width) { return 1 - smooth(std::abs(x - center) / width); }

float grainHash(int x, int y)
{
	uint32_t h = uint32_t(x) * 0x9e3779b1u ^ uint32_t(y) * 0x85ebca77u;
	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	return float((h ^ (h >> 16)) >> 16) / 32767.5f - 1;
}

float valueNoise(float x, float y)
{
	const int ix = (int)std::floor(x), iy = (int)std::floor(y);
	const float fx = smooth(x - ix), fy = smooth(y - iy);
	return std::lerp(std::lerp(grainHash(ix, iy), grainHash(ix + 1, iy), fx),
	                 std::lerp(grainHash(ix, iy + 1), grainHash(ix + 1, iy + 1), fx), fy);
}

struct Rgb {
	float r, g, b;

	Rgb operator*(float s) const { return {r * s, g * s, b * s}; }
};

Rgb rgb(SDL_Color c) { return {float(c.r), float(c.g), float(c.b)}; }
Rgb blend(Rgb a, Rgb b, float t) { return {std::lerp(a.r, b.r, t), std::lerp(a.g, b.g, t), std::lerp(a.b, b.b, t)}; }
uint32_t pixel(Rgb c, float alpha = 1)
{
	auto ch = [](float v) { return (uint32_t)(std::clamp(v, 0.f, 255.f) + 0.5f); };
	return ch(alpha * 255) << 24 | ch(c.r) << 16 | ch(c.g) << 8 | ch(c.b);
}

void paint(uint32_t &dst, Rgb c, float coverage)
{
	// All detail layers are drawn inside the opaque frame.
	if (coverage >= 1) dst = pixel(c);
	else if (coverage > 0) {
		const Rgb base{float((dst >> 16) & 255), float((dst >> 8) & 255), float(dst & 255)};
		dst = pixel(blend(base, c, coverage));
	}
}

struct Canvas {
	int w, h;
	Vec2 origin;
	float scale;
	std::vector<uint32_t> pixels;

	template<class Shade>
	void fill(Vec2 lo, Vec2 hi, Shade shade)
	{
		const int x0 = std::max(0, (int)std::floor(origin.x + lo.x * scale));
		const int y0 = std::max(0, (int)std::floor(origin.y + lo.y * scale));
		const int x1 = std::min(w, (int)std::ceil(origin.x + hi.x * scale));
		const int y1 = std::min(h, (int)std::ceil(origin.y + hi.y * scale));
		for (int y = y0; y < y1; ++y) {
			for (int x = x0; x < x1; ++x) {
				shade(pixels[(size_t)y * w + x], Vec2{(x + 0.5 - origin.x) / scale, (y + 0.5 - origin.y) / scale}, x, y);
			}
		}
	}
};

// Signed distance, positive inside the rounded frame.
float frameDistance(Vec2 p)
{
	constexpr float radius = 0.05f;
	const float x = std::abs(p.x - kTableLamp.x) - (kTableW / 2 + kRailOuter - radius);
	const float y = std::abs(p.y - kTableLamp.y) - (kTableL / 2 + kRailOuter - radius);
	return radius - std::hypot(std::max(x, 0.f), std::max(y, 0.f)) - std::min(std::max(x, y), 0.f);
}

float segmentDistance(Vec2 p, Vec2 a, Vec2 b)
{
	const Vec2 ab = b - a;
	const double t = std::clamp((p - a).dot(ab) / ab.len2(), 0.0, 1.0);
	return (float)(p - (a + ab * t)).len();
}

// Overhead lamp: 0 directly under it, 1 in the far corners of the cloth.
float lampFalloff(Vec2 p)
{
	const float nx = (p.x - kTableLamp.x) / kTableLamp.x, ny = (p.y - kTableLamp.y) / kTableLamp.y;
	return smooth(std::pow((nx * nx + ny * ny) / 2, 0.8f));
}

float holeRadius(int pocket) { return pocket < 4 ? 0.060f : 0.054f; }
float rimRadius(int pocket) { return holeRadius(pocket) + (pocket < 4 ? 0.010f : 0.008f); }

// Unit vector from the pocket out through its mouth onto the cloth.
Vec2 pocketMouth(int pocket)
{
	const Vec2 center = pocketOpeningCenter(pocket);
	if (pocket >= 4) return {center.x < kTableLamp.x ? 1.0 : -1.0, 0.0};
	return Vec2{center.x < kTableLamp.x ? 1.0 : -1.0, center.y < kTableLamp.y ? 1.0 : -1.0}.norm();
}

// Lipstick print in the middle of the cloth: 0 off the print, up to 1 where it took fully.
float kissPrint(Vec2 p)
{
	constexpr float halfWidth = 0.20f, tilt = -0.13f;  // metres; radians, about -7.5 degrees
	const Vec2 q = p - kTableLamp;
	if (q.len2() > halfWidth * halfWidth * 1.1) return 0;
	const float cs = std::cos(tilt), sn = std::sin(tilt);
	const float u = float(q.x * cs + q.y * sn) / halfWidth;
	const float v = -float(q.y * cs - q.x * sn) / halfWidth;  // up the screen
	if (std::abs(u) >= 1) return 0;
	const float arch = 1 - u * u;
	// Upper lip with its cupid's bow, the parting between the lips, and the fuller lower lip.
	const float peak = (std::abs(u) - 0.27f) / 0.18f, dip = u / 0.12f;
	const float top = 0.46f * std::pow(arch, 0.75f) * (1 + 0.14f * std::exp(-peak * peak) - 0.24f * std::exp(-dip * dip));
	const float parting = 0.03f * std::cos(2.2f * u) - 0.06f * std::exp(-(u / 0.18f) * (u / 0.18f));
	const float gap = 0.008f + 0.040f * std::sqrt(arch);
	const float bottom = -0.52f * std::pow(arch, 0.62f);
	constexpr float soft = 0.030f;
	const float upper = smooth((top - v) / soft) * smooth((v - parting - gap) / soft);
	const float lower = smooth((v - bottom) / soft) * smooth((parting - gap - v) / soft);
	const float lips = std::max(upper, lower);
	if (lips <= 0) return 0;
	// The creases of the lips leave thin unprinted lines fanning out from the mouth.
	const float crease = valueNoise(u * 34 + v * u * 9, v * 2.3f + 11);
	const float took = 0.45f + 0.55f * smooth((crease + 0.62f) / 0.45f);
	const float pressure = 0.82f + 0.18f * valueNoise(u * 4.5f + 3, v * 4.5f);
	return lips * took * pressure;
}

Rgb feltColor(const Theme &theme, Vec2 p, int x, int y)
{
	const TableGeometry &table = tableGeometry();
	const float fall = lampFalloff(p);
	// Broadcast lighting: the far corners stay within about a fifth of the centre.
	float light = 1.10f - 0.15f * fall;

	// Contact shadow of the cushions: a wide soft band plus a tight dark line under the nose.
	if (std::min({p.x, p.y, kTableW - p.x, kTableL - p.y}) < 0.075) {
		for (const Rail &rail : table.rails) {
			const float d = std::min({segmentDistance(p, rail.a, rail.b), segmentDistance(p, rail.a, rail.ja),
			                          segmentDistance(p, rail.b, rail.jb)});
			light *= 1 - 0.34f * (1 - smooth(d / 0.070f)) - 0.26f * (1 - smooth(d / 0.014f));
		}
	}
	// The cloth rolls off into each pocket.
	for (int i = 0; i < (int)table.pockets.size(); ++i) {
		const float r = (float)(p - pocketOpeningCenter(i)).len() - holeRadius(i);
		if (r < 0.040f) light *= 1 - 0.24f * (1 - smooth(r / 0.040f));
	}

	// Offset the octave grids so the fibres don't resolve into square clumps.
	const float fibre = 0.050f * valueNoise((x + 0.24f * y) / 4.1f, (y - 0.24f * x) / 4.1f)
	                  + 0.036f * valueNoise(x / 2.2f, y / 2.2f);
	const float streak = 0.032f * valueNoise(x / 3.1f, y / 46.f) + 0.022f * valueNoise(x / 9.f + 40, y / 170.f);
	const float worn = 0.042f * valueNoise(p.x / 0.124f, p.y / 0.124f)
	                 + 0.030f * valueNoise(p.x / 0.052f + 7, p.y / 0.052f + 3);
	light *= 1 + fibre + streak + worn;

	// Warm pool of light under the lamp, cooler in the shade.
	const Rgb felt = rgb(theme.felt);
	const float warm = 1 - fall;
	Rgb cloth = Rgb{felt.r * (1 + 0.05f * warm - 0.02f * fall), felt.g * (1 + 0.01f * warm),
	                felt.b * (1 - 0.05f * warm + 0.03f * fall)} * light;
	// The print is the cloth's own colour, deeper and richer, so it follows any cloth.
	if (const float kiss = kissPrint(p); kiss > 0) {
		const float luma = 0.30f * cloth.r + 0.59f * cloth.g + 0.11f * cloth.b;
		const float saturation = 1 + 0.30f * kiss, gain = 1 - 0.20f * kiss;
		cloth = Rgb{luma + (cloth.r - luma) * saturation, luma + (cloth.g - luma) * saturation,
		            luma + (cloth.b - luma) * saturation} * gain;
	}
	return cloth;
}

Rgb woodColor(const Theme &theme, Vec2 p, float clothEdge, float frameEdge, float scale)
{
	const float ex = std::abs(p.x - kTableLamp.x) - kTableLamp.x, ey = std::abs(p.y - kTableLamp.y) - kTableLamp.y;
	const bool side = ex > ey;
	const float along = side ? p.y : p.x;
	const float across = -clothEdge;
	// Separate boards either side of the pockets, with grain running along each board.
	const int plank = side ? 2 + 2 * (p.x > kTableLamp.x) + (p.y > kTableLamp.y) : (p.y > kTableLamp.y);
	const float seed = plank * 19.7f;
	// Two octaves bend the growth rings so they wander instead of running ruler-straight.
	const float warp = valueNoise(along * 2.3f + seed, across * 14) + 0.5f * valueNoise(along * 7.1f + seed, across * 45 + 5);
	const float ring = std::pow(0.5f + 0.5f * std::sin(across * 610 + 7.5f * warp + seed), 6.f);
	const float strength = 0.25f + 0.75f * (0.5f + 0.5f * valueNoise(along * 4.3f + seed, across * 30 + 9));
	const float tone = 0.060f * valueNoise(along * 1.7f + seed, across * 9)
	                 + 0.030f * valueNoise(along * 42 + seed, across * 520);
	const float figuring = tone - 0.13f * ring * strength;

	// Varnish: one broad diagonal sheen per board and a soft glow along the crown of the rail.
	const float boardCenter = side ? kTableL * (p.y > kTableLamp.y ? 0.71f : 0.29f) : kTableW * (plank ? 0.64f : 0.36f);
	const float sheen = 0.24f * band(along + across * 1.6f, boardCenter, side ? 0.30f : 0.24f)
	                  + 0.09f * band(across, 0.030f, 0.028f);
	const float roundOver = std::lerp(0.38f, 1.f, smooth(frameEdge / 0.026f));
	const float mitre = std::min(ex, ey) > float(kCushionDepth) ? 0.30f * band(ex - ey, 0, 1.3f / scale) : 0.f;
	const float lamp = 1.06f - 0.30f * lampFalloff(p);
	const Rgb timber = blend(rgb(theme.woodDark), rgb(theme.woodLight), unit(0.80f + 2.2f * figuring))
	                   * ((1 + figuring + 0.05f * grainHash(plank + 1, 23)) * (1 + sheen) * roundOver * (1 - mitre) * lamp);
	// Polished bevel catching the lamp where the wood meets the cushion.
	const float bevel = 1 - smooth((across * scale - 0.4f) / 1.5f);
	return blend(timber, Rgb{246, 208, 158} * lamp, 0.80f * bevel);
}

void bakeFrame(Canvas &canvas, const Theme &theme)
{
	canvas.fill({-kRailOuter - 0.025, -kRailOuter - 0.025}, {kTableW + kRailOuter + 0.025, kTableL + kRailOuter + 0.025},
	            [&](uint32_t &dst, Vec2 p, int x, int y) {
		const float clothEdge = std::min({p.x, p.y, kTableW - p.x, kTableL - p.y}) + kCushionDepth;
		if (clothEdge > 0) {
			dst = pixel(feltColor(theme, p, x, y));
			return;
		}
		const float outer = frameDistance(p);
		const float coverage = unit(outer * canvas.scale + 0.5f);
		if (coverage == 1) {
			dst = pixel(woodColor(theme, p, clothEdge, outer, canvas.scale));
		} else {
			const float shadow = 0.62f * smooth((frameDistance(p - Vec2{0, 0.008}) + 0.014f) / 0.017f);
			const float alpha = coverage + (1 - coverage) * shadow;
			if (alpha > 0) {
				const Rgb color = coverage > 0 ? woodColor(theme, p, clothEdge, outer, canvas.scale) * (coverage / alpha) : Rgb{};
				dst = pixel(color, alpha);
			}
		}
	});
}

void bakeCushion(Canvas &canvas, const Theme &theme, const Rail &rail)
{
	const Vec2 nose = (rail.b - rail.a).norm().perp();  // inward-facing
	const Vec2 jawA = (rail.ja - rail.a).norm().perp();
	const Vec2 jawB = (rail.b - rail.jb).norm().perp();
	const Vec2 lo{std::min({rail.a.x, rail.b.x, rail.ja.x, rail.jb.x}), std::min({rail.a.y, rail.b.y, rail.ja.y, rail.jb.y})};
	const Vec2 hi{std::max({rail.a.x, rail.b.x, rail.ja.x, rail.jb.x}), std::max({rail.a.y, rail.b.y, rail.ja.y, rail.jb.y})};
	const Vec2 aa{1.f / canvas.scale, 1.f / canvas.scale};
	canvas.fill(lo - aa, hi + aa, [&](uint32_t &dst, Vec2 p, int x, int y) {
		const float depth = -nose.dot(p - rail.a);
		const float jaw = std::min(jawA.dot(p - rail.a), jawB.dot(p - rail.b));
		const float coverage = unit(std::min({depth, float(kCushionDepth) - depth, jaw}) * canvas.scale + 0.5f);
		if (coverage == 0) return;
		const float t = unit(depth / kCushionDepth);
		// The rubber slopes from the wood down to the nose: lit crown, dark crease at the wood,
		// and the nose itself rolling under into shadow.
		const float face = std::lerp(1.22f, 0.62f, smooth((t - 0.15f) / 0.85f));
		const float crease = 1 - 0.45f * smooth((t - 0.86f) / 0.14f);
		const float under = std::lerp(0.50f, 1.f, smooth(depth * canvas.scale / 1.6f));
		const float specular = band(depth * canvas.scale, 3.0f, 1.9f);
		// The cut face of the jaw is a separate plane, a clear step darker.
		const float facing = smooth((jaw - 0.0075f) * canvas.scale / 1.5f);
		const float nap = 1 + 0.045f * grainHash(x, y) + 0.04f * valueNoise(x / 3.f, y / 3.f);
		const float lamp = 1.12f - 0.36f * lampFalloff(p);
		const Rgb top = blend(rgb(theme.cushion) * (face * crease * under), rgb(theme.cushionNose) * 1.12f, 0.80f * specular);
		const Rgb cut = rgb(theme.cushion) * (0.50f * std::lerp(0.75f, 1.f, smooth(jaw / 0.0075f)));
		paint(dst, blend(cut, top, facing) * (nap * lamp), coverage);
	});
}

void bakePocket(Canvas &canvas, const Theme &theme, int pocket)
{
	const Vec2 center = pocketOpeningCenter(pocket);
	const Vec2 lampward = (kTableLamp - center).norm();
	const Vec2 mouthward = pocketMouth(pocket);
	const float mouthEdge = pocket < 4 ? 0.36f : 0.14f;  // cosine of the half-angle between the jaws
	const float hole = holeRadius(pocket), rim = rimRadius(pocket);
	const Vec2 bounds{rim + 0.016, rim + 0.016};
	canvas.fill(center - bounds, center + bounds, [&](uint32_t &dst, Vec2 p, int x, int y) {
		if ((dst >> 24) != 255) return;
		const Vec2 radial = p - center;
		const float r = radial.len();
		const Vec2 dir = r > 0 ? radial * (1 / r) : Vec2{};
		// Rails and cushions darken slightly toward the liner; the cloth already has its own roll-off.
		// Kept light so lit felt and the cushion jaws stay readable next to each hole.
		paint(dst, {0, 0, 0}, 0.32f * (1 - smooth((r - rim) / 0.020f)));
		const float coverage = unit((rim - r) * canvas.scale + 0.5f);
		if (coverage == 0) return;

		const float mouth = smooth(((float)dir.dot(mouthward) - mouthEdge) / 0.14f);
		// The liner wall opposite the lamp is the one the light reaches.
		const float lit = smooth((0.25f - (float)dir.dot(lampward)) / 1.1f);
		const float u = unit((r - hole) / (rim - hole));

		// Leather liner: a rounded bead, with a crescent glint where it faces the lamp.
		const float bead = std::sin(3.14159f * std::pow(u, 0.8f));
		const float leather = 1 + 0.22f * grainHash(x, y) + 0.20f * valueNoise(x / 2.6f, y / 2.6f);
		const float glint = lit * lit * band(u, 0.42f, 0.30f);
		const Rgb liner = blend(rgb(theme.pocket) * ((0.22f + 0.78f * bead) * (0.55f + 0.75f * lit) * leather),
		                        Rgb{214, 188, 156}, 0.62f * glint);
		// In the mouth there is no liner: the cloth just falls away over the slate edge.
		const Rgb base{float((dst >> 16) & 255), float((dst >> 8) & 255), float(dst & 255)};
		const Rgb drop = base * (0.42f + 0.52f * smooth(u));
		const Rgb ring = blend(liner, drop, mouth);

		// Inside: a short lit stretch of wall, then nothing. Pure black from mid-radius in.
		const float depth = smooth((r / hole - 0.42f) / 0.58f);
		const Rgb wallColor = blend(rgb(theme.pocket), rgb(theme.cushion) * 0.8f, mouth);
		const Rgb wall = wallColor * (depth * (0.10f + 1.05f * lit) * (1 + 0.10f * grainHash(x, y)));
		paint(dst, blend(wall, ring, unit((r - hole) * canvas.scale + 0.5f)), coverage);
	});
}

void bakeSight(Canvas &canvas, const Theme &theme, Vec2 at)
{
	const float radius = std::max(2.f / canvas.scale, 0.0072f);
	const Vec2 bounds{radius + 2.f / canvas.scale, radius + 2.f / canvas.scale};
	const Vec2 lampward = (kTableLamp - at).norm();
	canvas.fill(at - bounds, at + bounds, [&](uint32_t &dst, Vec2 p, int, int) {
		const Vec2 d = (p - at) * (1 / radius);
		const float r = d.len();
		const float px = radius * canvas.scale;
		paint(dst, {46, 26, 17}, unit((1.17f - r) * px + 0.5f));
		const Rgb pearl = blend(rgb(theme.sight) * 0.77f, {231, 240, 233}, smooth(0.68f + d.dot(lampward) * 0.57f));
		paint(dst, pearl, unit((1 - r) * px + 0.5f));
	});
}

} // namespace

Vec2 pocketOpeningCenter(int pocket)
{
	Vec2 at = tableGeometry().pockets[pocket].center;
	if (pocket >= 4) at.x += at.x < 0 ? 0.002 : -0.002;
	else at = at * 0.60 + Vec2{at.x < 0 ? 0.0 : kTableW, at.y < 0 ? 0.0 : kTableL} * 0.40;
	return at;
}

SDL_Texture *bakeBallShadowTexture(SDL_Renderer *renderer, int size)
{
	// A shadow on lamp-lit red cloth should read as deep reddish-brown, not neutral black: derive
	// the tint from the cloth constant the same way the cushions do.
	const Rgb shadow = rgb(shade(kClothColor, 1.0f, 0.34f));
	std::vector<uint32_t> pixels((size_t)size * size);
	for (int y = 0; y < size; ++y) {
		for (int x = 0; x < size; ++x) {
			const float d = std::hypot(x + 0.5f - size / 2.f, y + 0.5f - size / 2.f) / (size / 2.f);
			pixels[(size_t)y * size + x] = pixel(shadow, 1 - smooth((d - kBallShadowCore) / (1 - kBallShadowCore)));
		}
	}
	SDL_Texture *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
	if (!texture) return nullptr;
	SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
	SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
	SDL_UpdateTexture(texture, nullptr, pixels.data(), size * sizeof(uint32_t));
	return texture;
}

SDL_Texture *bakeHeartTexture(SDL_Renderer *renderer, int size)
{
	constexpr int samples = 4;
	std::vector<uint32_t> pixels((size_t)size * size);
	for (int y = 0; y < size; ++y) {
		for (int x = 0; x < size; ++x) {
			int inside = 0;
			for (int k = 0; k < samples * samples; ++k) {
				// The curve (x^2 + y^2 - 1)^3 = x^2 y^3 spans about 2.3 x 2.2 units, y upwards.
				const float hx = ((x + (k % samples + 0.5f) / samples) / size * 2 - 1) * 1.22f;
				const float hy = 0.12f - ((y + (k / samples + 0.5f) / samples) / size * 2 - 1) * 1.22f;
				const float a = hx * hx + hy * hy - 1;
				inside += a * a * a - hx * hx * hy * hy * hy <= 0;
			}
			pixels[(size_t)y * size + x] = pixel({255, 255, 255}, float(inside) / (samples * samples));
		}
	}
	SDL_Texture *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
	if (!texture) return nullptr;
	SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
	SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
	SDL_UpdateTexture(texture, nullptr, pixels.data(), size * sizeof(uint32_t));
	return texture;
}

SDL_Texture *bakeTableTexture(SDL_Renderer *renderer, const Theme &theme, SDL_FPoint origin,
                              float scale, SDL_Rect &destination)
{
	constexpr double extent = kRailOuter + 0.025;
	const int left = (int)std::floor(origin.x - extent * scale), top = (int)std::floor(origin.y - extent * scale);
	const int w = (int)std::ceil(origin.x + (kTableW + extent) * scale) - left;
	const int h = (int)std::ceil(origin.y + (kTableL + extent) * scale) - top;
	Canvas canvas{w, h, {double(origin.x) - left, double(origin.y) - top}, scale, std::vector<uint32_t>((size_t)w * h)};
	bakeFrame(canvas, theme);
	const TableGeometry &table = tableGeometry();
	for (const Rail &rail : table.rails) bakeCushion(canvas, theme, rail);
	for (int i = 0; i < (int)table.pockets.size(); ++i) bakePocket(canvas, theme, i);

	constexpr double wood = (kCushionDepth + kRailOuter) / 2;
	for (int k = 1; k <= 3; ++k) {
		bakeSight(canvas, theme, {kTableW * k / 4, -wood});
		bakeSight(canvas, theme, {kTableW * k / 4, kTableL + wood});
	}
	for (int k : {1, 2, 3, 5, 6, 7}) {
		bakeSight(canvas, theme, {-wood, kTableL * k / 8});
		bakeSight(canvas, theme, {kTableW + wood, kTableL * k / 8});
	}

	const Vec2 foot{kTableW / 2, kTableL / 4};
	const float spotRadius = std::max(1.5f / scale, 0.005f);
	const Vec2 spotBounds{spotRadius + 1.f / scale, spotRadius + 1.f / scale};
	canvas.fill(foot - spotBounds, foot + spotBounds, [&](uint32_t &dst, Vec2 p, int, int) {
		paint(dst, rgb(theme.text), (70.f / 255) * unit((spotRadius - (p - foot).len()) * scale + 0.5f));
	});

	SDL_Texture *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
	if (!texture) return nullptr;
	if (SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND) != 0 ||
	    SDL_UpdateTexture(texture, nullptr, canvas.pixels.data(), w * sizeof(uint32_t)) != 0) {
		SDL_DestroyTexture(texture);
		return nullptr;
	}
	destination = {left, top, w, h};
	return texture;
}

} // namespace ks
