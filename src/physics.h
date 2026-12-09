#pragma once

// Ball physics for a pool table. Pure C++ with no SDL dependency, so the same code runs in
// the game and headless (selftest, and the bot in step 2).
//
// Units are metres and seconds. The playing surface spans x = 0..kTableW (across the
// screen) and y = 0..kTableL (down the screen), measured between the cushion noses.

#include "vec.h"

#include <array>
#include <vector>

namespace ks {

constexpr int kBallCount = 16;       // 0 = cue ball, 1..7 solids, 8, 9..15 stripes
constexpr double kBallR = 0.028575;  // 57.15 mm balls
constexpr double kTableW = 1.27;     // 9 ft table playing surface
constexpr double kTableL = 2.54;
constexpr double kCushionDepth = 0.055;  // cushion nose to wood, for drawing

struct Ball {
	Vec2 pos;
	Vec2 vel;
	bool onTable = true;
};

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

struct Physics {
	static constexpr double kStep = 1.0 / 1200.0;

	std::array<Ball, kBallCount> balls{};

	// Advance one fixed time step, appending collision and pocket events.
	void step(std::vector<PhysicsEvent> &events);
	bool moving() const;
	// Step until everything is at rest or maxTime has passed. Returns the simulated time.
	double runToRest(std::vector<PhysicsEvent> &events, double maxTime = 60.0);
};

} // namespace ks
