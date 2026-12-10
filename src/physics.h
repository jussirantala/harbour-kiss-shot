#pragma once

// Ball physics for a pool table. Pure C++ with no SDL dependency, so the same code runs in
// the game and headless (selftest, and the bot in step 2).
//
// Units are metres and seconds. The playing surface spans x = 0..kTableW (across the
// screen) and y = 0..kTableL (down the screen), measured between the cushion noses.
//
// Spin frame: angular velocity is a 3D vector in the right-handed frame (x, y, z = x cross y).
// Because y points down the screen, z points down into the cloth, so "up" is -z. A ball
// rolling without slip at velocity v has omega = up x v / R, i.e. (v.y / R, -v.x / R, 0);
// omega.z > 0 turns the ball clockwise as seen on screen (from above).

#include "vec.h"

#include <array>
#include <vector>

namespace ks {

constexpr int kBallCount = 16;       // 0 = cue ball, 1..7 solids, 8, 9..15 stripes
constexpr double kBallR = 0.028575;  // 57.15 mm balls
constexpr double kTableW = 0.991;    // 7 ft bar table playing surface, 39 in
constexpr double kTableL = 1.981;    // 78 in
constexpr double kCushionDepth = 0.030;  // cushion nose to wood, for drawing

struct Ball {
	Vec2 pos;
	Vec2 vel;
	bool onTable = true;
	Vec3 omega;  // angular velocity, rad/s, in the spin frame described above
};

// Velocity of the ball's surface where it touches the cloth: zero while it rolls, and the
// direction the cloth friction opposes while it slides.
Vec2 clothSlip(const Ball &b);

struct Pocket {
	Vec2 center;
	double radius;  // a ball whose centre gets this close drops
};

// One cushion: the nose a..b, and the jaw points where the cushion meets the pocket.
// Balls bounce off a..b, a..ja and b..jb. The quad a, b, jb, ja is what gets drawn.
struct Rail {
	Vec2 a, b, ja, jb;
};

struct Segment {
	Vec2 a, b;
};

struct TableGeometry {
	std::array<Rail, 6> rails;
	std::array<Pocket, 6> pockets;  // 0..3 corners (TL, TR, BL, BR), 4..5 sides (L, R)
	std::vector<Segment> segments;
	TableGeometry();
};

const TableGeometry &tableGeometry();

enum class EventType { BallBall, Cushion, Pocket };

struct PhysicsEvent {
	EventType type;
	int ball;    // the ball (for BallBall the lower index)
	int other;   // other ball, or pocket index; -1 for cushions
	double speed;  // impact speed along the contact normal, m/s
};

// Largest cue tip offset from the ball centre, as a fraction of kBallR. A spin of
// (spinX, spinY) = (1, 0) puts the tip this far right of centre.
constexpr double kMaxTipOffset = 0.5;

struct Physics {
	static constexpr double kStep = 1.0 / 1200.0;

	std::array<Ball, kBallCount> balls{};

	// Strikes `ball` with a level cue so it leaves at `speed` along `angle`. spinX is side
	// (+ = right english from the shooter's view), spinY is height (+ = follow, - = draw);
	// the radius of (spinX, spinY) is clamped to 1, which is a tip offset of kMaxTipOffset.
	void strike(int ball, double angle, double speed, double spinX, double spinY);
	// Advance one fixed time step, appending collision and pocket events.
	void step(std::vector<PhysicsEvent> &events);
	// True while any ball travels or slides. A ball only spinning in place does not count.
	bool moving() const;
	// Clears the spin left on balls that have stopped (spinning in place), e.g. when a shot ends.
	void clearResidualSpin();
	// Brings every ball to a dead stop (velocity and spin).
	void settle();
	// Step until everything is at rest or maxTime has passed. Returns the simulated time.
	double runToRest(std::vector<PhysicsEvent> &events, double maxTime = 60.0);
};

} // namespace ks
