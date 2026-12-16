#include "physics.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace ks {

namespace {

// Cloth. Sliding friction acts against the slip of the contact point and changes both the
// velocity and the spin until the ball rolls. Rolling loses speed to a constant rolling
// resistance plus a speed-proportional cloth/air loss, tuned so the power curve keeps the
// game's earlier feel. Spin about the vertical axis has its own, slower friction.
constexpr double kGravity = 9.81;
constexpr double kSlideFriction = 0.2;        // mu_s, ball on cloth while sliding
constexpr double kRollDecel = 0.16;           // m/s^2 (mu_r ~ 0.016)
constexpr double kRollDrag = 0.12;            // 1/s, speed-proportional rolling loss
constexpr double kSpinFriction = 0.044;       // mu_sp: d(omega_z)/dt = 5 mu_sp g / (2 R)
constexpr double kStopSpeed = 0.004;          // below this a rolling ball is at rest
constexpr double kSlipEpsilon = 1e-9;         // m/s; below this a ball counts as rolling
constexpr double kMaxSpeed = 9.0;

// Ball against ball: normal restitution, and the friction between the balls that throws
// the object ball and trades spin. Friction falls with the slip speed (fit by Alciatore,
// "Throw" TP A.14: mu = a + b exp(-c v)), about 0.06 on average.
constexpr double kBallRestitution = 0.94;
constexpr double kBallFrictionA = 9.951e-3;
constexpr double kBallFrictionB = 0.108;
constexpr double kBallFrictionC = 1.088;

// Cushion (after Han 2005): the nose touches the ball above its centre, at the WPA height of
// 63.5% of the ball diameter, so the contact normal tilts down by theta with
// sin(theta) = h / R - 1. Restitution along that normal falls with the impact speed;
// friction at the nose turns spin into rebound angle (running and check english).
constexpr double kCushionNoseHeight = 0.635 * 2 * kBallR;
constexpr double kCushionFriction = 0.2;
constexpr double kCushionRestitutionSlow = 0.98;  // at zero normal speed
constexpr double kCushionRestitutionPerMps = 0.04;  // lost per m/s of normal speed
constexpr double kCushionRestitutionMin = 0.80;

// Solid sphere: I = 2/5 m R^2, so an impulse P (per unit mass) at arm r changes the spin by
// r x P * 5 / (2 R^2).
constexpr double kSpinPerImpulse = 5.0 / (2.0 * kBallR * kBallR);

// Corner pocket mouth: each cushion stops this far from the corner.
constexpr double kCornerMouth = 0.082;  // 116 mm mouth (WPA 114-117 mm)
// Side pocket: half of the opening along the long cushion.
constexpr double kSideHalf = 0.065;  // 130 mm mouth (WPA 127-130 mm)

Vec2 closestOnSegment(Vec2 p, Vec2 a, Vec2 b)
{
	const Vec2 ab = b - a;
	const double l2 = ab.len2();
	if (l2 <= 0) return a;
	const double t = std::clamp((p - a).dot(ab) / l2, 0.0, 1.0);
	return a + ab * t;
}

} // namespace

TableGeometry::TableGeometry()
{
	const double W = kTableW, L = kTableL, c = kCornerMouth, s = kSideHalf, d = kCushionDepth;
	// Jaws angle back toward the pocket, so the cushion is longer at the back than at the nose.
	const double cj = 0.038;  // corner jaw: sideways run over the cushion depth (WPA 142 deg)
	const double sj = 0.0075;  // side jaw (WPA 104 deg)

	rails[0] = {{c, 0}, {W - c, 0}, {c - cj, -d}, {W - c + cj, -d}};                      // top
	rails[1] = {{W, c}, {W, L / 2 - s}, {W + d, c - cj}, {W + d, L / 2 - s + sj}};        // right upper
	rails[2] = {{W, L / 2 + s}, {W, L - c}, {W + d, L / 2 + s - sj}, {W + d, L - c + cj}};  // right lower
	rails[3] = {{W - c, L}, {c, L}, {W - c + cj, L + d}, {c - cj, L + d}};                // bottom
	rails[4] = {{0, L - c}, {0, L / 2 + s}, {-d, L - c + cj}, {-d, L / 2 + s - sj}};      // left lower
	rails[5] = {{0, L / 2 - s}, {0, c}, {-d, L / 2 - s + sj}, {-d, c - cj}};              // left upper

	const double co = 0.020, cr = 0.0656;
	pockets[0] = {{-co, -co}, cr};
	pockets[1] = {{W + co, -co}, cr};
	pockets[2] = {{-co, L + co}, cr};
	pockets[3] = {{W + co, L + co}, cr};
	pockets[4] = {{-0.048, L / 2}, 0.059};
	pockets[5] = {{W + 0.048, L / 2}, 0.059};

	for (const Rail &r : rails) {
		segments.push_back({r.a, r.b});
		segments.push_back({r.a, r.ja});
		segments.push_back({r.b, r.jb});
	}
}

const TableGeometry &tableGeometry()
{
	static const TableGeometry geometry;
	return geometry;
}

namespace {

const Vec3 kUp{0, 0, -1};

// Ball on cloth for dt: slides until the contact point stops slipping (switching to rolling
// at the exact moment inside the step), then rolls. Spin about the vertical is handled apart.
void moveOnCloth(Ball &b, double dt)
{
	const Vec2 u = clothSlip(b);
	const double slip = u.len();
	if (slip > kSlipEpsilon) {
		// Friction a = -mu_s g u/|u| on the centre; its torque about the centre changes omega
		// by (5 / 2R) (-a.y, a.x) per second, so the slip shrinks at 7/2 mu_s g along u.
		const double decel = kSlideFriction * kGravity;
		const double rollAfter = slip / (3.5 * decel);
		const double ts = std::min(dt, rollAfter);
		const Vec2 acc = u * (-decel / slip);
		b.pos += b.vel * ts + acc * (0.5 * ts * ts);
		b.vel += acc * ts;
		if (rollAfter > dt) {
			b.omega.x -= 2.5 / kBallR * acc.y * ts;
			b.omega.y += 2.5 / kBallR * acc.x * ts;
			return;
		}
		dt -= ts;
	}
	const double v = b.vel.len();
	const double nv = v - (kRollDecel + kRollDrag * v) * dt;
	if (nv <= kStopSpeed) {
		b.vel = {};
		b.omega.x = b.omega.y = 0;
		return;
	}
	b.pos += b.vel * ((v + nv) * 0.5 / v * dt);
	b.vel = b.vel * (nv / v);
	b.omega.x = b.vel.y / kBallR;
	b.omega.y = -b.vel.x / kBallR;
}

// Ball a hits ball b along unit normal n (a to b), closing at `approach` > 0. The normal
// impulse has restitution kBallRestitution; friction between the surfaces opposes their
// relative slip at the contact (cut and sidespin both slip sideways, follow and draw slip
// vertically), capped by mu times the normal impulse and by the impulse that stops the slip
// (7 per unit impulse: 1 + 5/2 for each ball).
void collideBalls(Ball &a, Ball &b, Vec2 n, double approach)
{
	const double jn = (1 + kBallRestitution) * 0.5 * approach;
	const Vec3 n3(n);
	const Vec3 rel = Vec3(a.vel - b.vel) + (a.omega + b.omega).cross(n3) * kBallR;
	const Vec3 relT = rel - n3 * rel.dot(n3);
	const double slip = relT.len();
	if (slip > kSlipEpsilon) {
		const double mu = kBallFrictionA + kBallFrictionB * std::exp(-kBallFrictionC * slip);
		const double jt = std::min(mu * jn, slip / 7.0);
		const Vec3 p = relT * (-jt / slip);  // on a; b gets -p at the opposite arm
		a.vel += p.xy();
		b.vel -= p.xy();
		const Vec3 dw = n3.cross(p) * (kBallR * kSpinPerImpulse);
		a.omega += dw;
		b.omega += dw;
	}
	a.vel -= n * jn;
	b.vel += n * jn;
}

// Ball hits a cushion whose outward normal (toward the ball) is n, simplified after Han 2005.
// Local frame: X into the cushion, Y along it, Z up. The nose touches the ball at
// r = R (cos t, 0, sin t). The normal impulse (1 + e) X.v cos t acts along -r, and its vertical
// part goes into the slate. The friction impulse in the contact plane, along
// e1 = (sin t, 0, -cos t) and e2 = Y, stops the contact slip (2/7 of it) unless that needs more
// than mu times the normal impulse. Only its horizontal part moves the ball; all of it spins it.
void collideCushion(Ball &b, Vec2 n)
{
	constexpr double sinT = kCushionNoseHeight / kBallR - 1;
	const double cosT = std::sqrt(1 - sinT * sinT);
	const Vec2 X = -n, Y = n.perp();
	const double vx = b.vel.dot(X), vy = b.vel.dot(Y);
	const double wx = b.omega.x * X.x + b.omega.y * X.y;
	const double wy = b.omega.x * Y.x + b.omega.y * Y.y;
	const double wz = -b.omega.z;  // local Z is up, table z is down

	const double e = std::clamp(kCushionRestitutionSlow - kCushionRestitutionPerMps * vx, kCushionRestitutionMin,
	                            kCushionRestitutionSlow);
	const double pn = (1 + e) * vx * cosT;
	const double s1 = vx * sinT + kBallR * wy;
	const double s2 = vy + kBallR * (wz * cosT - wx * sinT);
	double f1 = -s1 * (2.0 / 7.0), f2 = -s2 * (2.0 / 7.0);
	const double f = std::sqrt(f1 * f1 + f2 * f2), fMax = kCushionFriction * pn;
	if (f > fMax) {
		f1 *= fMax / f;
		f2 *= fMax / f;
	}

	const double dvx = -pn * cosT + f1 * sinT, dvy = f2;
	const double k = 2.5 / kBallR;  // r x e1 = R Y, r x e2 = R (-sin t, 0, cos t)
	const double dwx = -k * f2 * sinT, dwy = k * f1, dwz = k * f2 * cosT;
	b.vel += X * dvx + Y * dvy;
	b.omega.x += X.x * dwx + Y.x * dwy;
	b.omega.y += X.y * dwx + Y.y * dwy;
	b.omega.z -= dwz;
}

// Every cushion segment and pocket lies within this distance of the table edge (corner pockets
// reach 0.05 m in, cushion contact kBallR), so a ball further inside touches none of them.
constexpr double kEdgeBand = 0.06;

} // namespace

Vec2 clothSlip(const Ball &b)
{
	// Contact point at -R up = (0, 0, R) from the centre: u = v + omega x (0, 0, R).
	return {b.vel.x + kBallR * b.omega.y, b.vel.y - kBallR * b.omega.x};
}

void Physics::strike(int ball, double angle, double speed, double spinX, double spinY)
{
	Ball &b = balls[ball];
	const double r = std::sqrt(spinX * spinX + spinY * spinY);
	if (r > 1) {
		spinX /= r;
		spinY /= r;
	}
	const Vec2 d{std::cos(angle), std::sin(angle)};
	const Vec3 dir(d), right(d.perp());  // perp() is the shooter's right with y down the screen
	const double side = spinX * kMaxTipOffset * kBallR, height = spinY * kMaxTipOffset * kBallR;
	const Vec3 arm = right * side + kUp * height - dir * std::sqrt(kBallR * kBallR - side * side - height * height);
	b.vel = d * speed;
	b.omega = arm.cross(dir * speed) * kSpinPerImpulse;
}

void Physics::step(std::vector<PhysicsEvent> &events)
{
	const double dt = kStep;
	const TableGeometry &g = tableGeometry();
	// Balls that travel or slide this step, and those on the table, as bit masks (bit i = ball i).
	// Resting balls skip the pair, cushion and pocket tests unless something hits or pushes them.
	uint32_t active = 0, onTable = 0;

	for (int i = 0; i < kBallCount; ++i) {
		Ball &b = balls[i];
		if (!b.onTable) continue;
		onTable |= 1u << i;
		if (b.omega.z != 0) {
			const double dw = 2.5 * kSpinFriction * kGravity / kBallR * dt;
			b.omega.z = std::fabs(b.omega.z) <= dw ? 0 : b.omega.z - std::copysign(dw, b.omega.z);
		}
		if (b.vel.x == 0 && b.vel.y == 0 && b.omega.x == 0 && b.omega.y == 0) continue;
		active |= 1u << i;
		moveOnCloth(b, dt);
	}

	// Ball against ball, pairs in index order. A pair needs one moving ball; a resting ball i
	// that gets hit starts moving and from then on is tested against every later ball.
	const double minDist = 2 * kBallR;
	for (int i = 0; i < kBallCount; ++i) {
		if (!(onTable >> i & 1)) continue;
		Ball &a = balls[i];
		uint32_t partners = ((active >> i & 1) ? onTable : active) & ~((2u << i) - 1);
		while (partners) {
			const int j = std::countr_zero(partners);
			partners &= partners - 1;
			Ball &b = balls[j];
			const Vec2 d = b.pos - a.pos;
			const double dist2 = d.len2();
			if (dist2 >= minDist * minDist || dist2 <= 1e-18) continue;
			const double dist = std::sqrt(dist2);
			const Vec2 n = d * (1.0 / dist);
			const double approach = (a.vel - b.vel).dot(n);
			if (approach > 0) {
				collideBalls(a, b, n, approach);
				events.push_back({EventType::BallBall, i, j, approach});
			}
			const double push = (minDist - dist) * 0.5;
			a.pos -= n * push;
			b.pos += n * push;
			active |= (1u << i) | (1u << j);
			partners = onTable & ~((2u << j) - 1);
		}
	}

	// Cushions, then pockets.
	for (int i = 0; i < kBallCount; ++i) {
		Ball &b = balls[i];
		if (!(active >> i & 1)) continue;
		if (b.pos.x < kEdgeBand || b.pos.x > kTableW - kEdgeBand || b.pos.y < kEdgeBand ||
		    b.pos.y > kTableL - kEdgeBand) {
			for (const Segment &s : g.segments) {
				const Vec2 c = closestOnSegment(b.pos, s.a, s.b);
				const Vec2 d = b.pos - c;
				const double dist2 = d.len2();
				if (dist2 >= kBallR * kBallR) continue;
				Vec2 n;
				if (dist2 > 1e-14) {
					n = d * (1.0 / std::sqrt(dist2));
				} else {
					n = (s.b - s.a).perp().norm();
				}
				const double vn = b.vel.dot(n);
				if (vn < 0) {
					collideCushion(b, n);
					events.push_back({EventType::Cushion, i, -1, -vn});
				}
				b.pos = c + n * kBallR;
			}

			int pocket = -1;
			for (int p = 0; p < (int)g.pockets.size(); ++p) {
				if ((b.pos - g.pockets[p].center).len2() < g.pockets[p].radius * g.pockets[p].radius) {
					pocket = p;
					break;
				}
			}
			// Safety net: a ball that somehow got behind a cushion drops into the nearest pocket.
			const double m = 0.12;
			if (pocket < 0 && (b.pos.x < -m || b.pos.x > kTableW + m || b.pos.y < -m || b.pos.y > kTableL + m)) {
				double best = 1e9;
				for (int p = 0; p < (int)g.pockets.size(); ++p) {
					const double d2 = (b.pos - g.pockets[p].center).len2();
					if (d2 < best) { best = d2; pocket = p; }
				}
			}
			if (pocket >= 0) {
				events.push_back({EventType::Pocket, i, pocket, b.vel.len()});
				b.onTable = false;
				b.vel = {};
				b.omega = {};
				b.pos = g.pockets[pocket].center;
				continue;
			}
		}

		const double v2 = b.vel.len2();
		if (v2 > kMaxSpeed * kMaxSpeed) b.vel = b.vel * (kMaxSpeed / std::sqrt(v2));
	}
}

bool Physics::moving() const
{
	for (const Ball &b : balls) {
		if (b.onTable && (b.vel.x != 0 || b.vel.y != 0 || b.omega.x != 0 || b.omega.y != 0)) return true;
	}
	return false;
}

void Physics::clearResidualSpin()
{
	for (Ball &b : balls) b.omega = {};
}

void Physics::settle()
{
	for (Ball &b : balls) {
		b.vel = {};
		b.omega = {};
	}
}

double Physics::runToRest(std::vector<PhysicsEvent> &events, double maxTime)
{
	double t = 0;
	while (moving() && t < maxTime) {
		step(events);
		t += kStep;
	}
	return t;
}

} // namespace ks
