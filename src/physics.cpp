#include "physics.h"

#include <algorithm>
#include <cmath>

namespace ks {

namespace {

// Tuned for a lively but readable game rather than tournament-cloth realism.
constexpr double kRollDecel = 0.30;    // m/s^2, constant rolling resistance
constexpr double kDrag = 0.12;         // 1/s, speed-proportional loss
constexpr double kStopSpeed = 0.004;   // below this a ball is at rest
constexpr double kBallRestitution = 0.95;
constexpr double kCushionRestitution = 0.78;
constexpr double kCushionFriction = 0.96;  // tangential speed kept per cushion hit
constexpr double kMaxSpeed = 9.0;

// Corner pocket mouth: each cushion stops this far from the corner.
constexpr double kCornerMouth = 0.090;
// Side pocket: half of the opening along the long cushion.
constexpr double kSideHalf = 0.068;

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
	const double cj = 0.028;  // corner jaw: sideways run over the cushion depth
	const double sj = 0.012;  // side jaw

	rails[0] = {{c, 0}, {W - c, 0}, {c - cj, -d}, {W - c + cj, -d}};                      // top
	rails[1] = {{W, c}, {W, L / 2 - s}, {W + d, c - cj}, {W + d, L / 2 - s + sj}};        // right upper
	rails[2] = {{W, L / 2 + s}, {W, L - c}, {W + d, L / 2 + s - sj}, {W + d, L - c + cj}};  // right lower
	rails[3] = {{W - c, L}, {c, L}, {W - c + cj, L + d}, {c - cj, L + d}};                // bottom
	rails[4] = {{0, L - c}, {0, L / 2 + s}, {-d, L - c + cj}, {-d, L / 2 + s - sj}};      // left lower
	rails[5] = {{0, L / 2 - s}, {0, c}, {-d, L / 2 - s + sj}, {-d, c - cj}};              // left upper

	const double co = 0.022, cr = 0.072;
	pockets[0] = {{-co, -co}, cr};
	pockets[1] = {{W + co, -co}, cr};
	pockets[2] = {{-co, L + co}, cr};
	pockets[3] = {{W + co, L + co}, cr};
	pockets[4] = {{-0.050, L / 2}, 0.062};
	pockets[5] = {{W + 0.050, L / 2}, 0.062};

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

void Physics::step(std::vector<PhysicsEvent> &events)
{
	const double dt = kStep;
	const TableGeometry &g = tableGeometry();

	// Friction and movement.
	for (Ball &b : balls) {
		if (!b.onTable) continue;
		const double v = b.vel.len();
		if (v <= 0) continue;
		const double dv = (kRollDecel + kDrag * v) * dt;
		if (v - dv <= kStopSpeed) {
			b.vel = {};
			continue;
		}
		b.vel = b.vel * ((v - dv) / v);
		b.pos += b.vel * dt;
	}

	// Ball against ball.
	const double minDist = 2 * kBallR;
	for (int i = 0; i < kBallCount; ++i) {
		Ball &a = balls[i];
		if (!a.onTable) continue;
		for (int j = i + 1; j < kBallCount; ++j) {
			Ball &b = balls[j];
			if (!b.onTable) continue;
			const Vec2 d = b.pos - a.pos;
			const double dist2 = d.len2();
			if (dist2 >= minDist * minDist || dist2 <= 1e-18) continue;
			const double dist = std::sqrt(dist2);
			const Vec2 n = d * (1.0 / dist);
			const double approach = (a.vel - b.vel).dot(n);
			if (approach > 0) {
				const double impulse = (1 + kBallRestitution) * 0.5 * approach;
				a.vel -= n * impulse;
				b.vel += n * impulse;
				events.push_back({EventType::BallBall, i, j, approach});
			}
			const double push = (minDist - dist) * 0.5;
			a.pos -= n * push;
			b.pos += n * push;
		}
	}

	// Cushions, then pockets.
	for (int i = 0; i < kBallCount; ++i) {
		Ball &b = balls[i];
		if (!b.onTable) continue;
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
				const Vec2 vt = b.vel - n * vn;
				b.vel = vt * kCushionFriction - n * (vn * kCushionRestitution);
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
			b.pos = g.pockets[pocket].center;
		}

		const double v = b.vel.len();
		if (v > kMaxSpeed) b.vel = b.vel * (kMaxSpeed / v);
	}
}

bool Physics::moving() const
{
	for (const Ball &b : balls) {
		if (b.onTable && (b.vel.x != 0 || b.vel.y != 0)) return true;
	}
	return false;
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
