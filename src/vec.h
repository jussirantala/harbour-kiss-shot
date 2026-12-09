#pragma once

#include <cmath>

namespace ks {

struct Vec2 {
	double x = 0, y = 0;

	Vec2() = default;
	constexpr Vec2(double x_, double y_) : x(x_), y(y_) {}

	Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
	Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
	Vec2 operator*(double s) const { return {x * s, y * s}; }
	Vec2 operator-() const { return {-x, -y}; }
	Vec2 &operator+=(Vec2 o) { x += o.x; y += o.y; return *this; }
	Vec2 &operator-=(Vec2 o) { x -= o.x; y -= o.y; return *this; }

	double dot(Vec2 o) const { return x * o.x + y * o.y; }
	double cross(Vec2 o) const { return x * o.y - y * o.x; }
	double len2() const { return x * x + y * y; }
	double len() const { return std::sqrt(len2()); }
	Vec2 norm() const { const double l = len(); return l > 0 ? Vec2{x / l, y / l} : Vec2{}; }
	Vec2 perp() const { return {-y, x}; }
};

} // namespace ks
