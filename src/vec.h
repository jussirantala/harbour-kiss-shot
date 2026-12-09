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

struct Vec3 {
	double x = 0, y = 0, z = 0;

	Vec3() = default;
	constexpr Vec3(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}
	constexpr Vec3(Vec2 v, double z_ = 0) : x(v.x), y(v.y), z(z_) {}

	Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
	Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
	Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
	Vec3 &operator+=(Vec3 o) { x += o.x; y += o.y; z += o.z; return *this; }
	Vec3 &operator-=(Vec3 o) { x -= o.x; y -= o.y; z -= o.z; return *this; }

	double dot(Vec3 o) const { return x * o.x + y * o.y + z * o.z; }
	Vec3 cross(Vec3 o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
	double len2() const { return x * x + y * y + z * z; }
	double len() const { return std::sqrt(len2()); }
	Vec2 xy() const { return {x, y}; }
};

} // namespace ks
