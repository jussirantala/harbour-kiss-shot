#pragma once

// 8-ball rules on top of Physics. No SDL dependency.
//
// Every shot, whoever takes it, is a Shot message, and the whole table can be exported and
// imported as a string. Local play, the bot (step 2) and any later online play all go
// through takeShot().

#include "physics.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ks {

enum class Group { None, Solids, Stripes };

Group groupOf(int ball);  // Solids for 1..7, Stripes for 9..15, None for 0 and 8
const char *groupName(Group g);

constexpr double kHeadStringY = kTableL * 0.75;  // break: cue ball goes below this line
constexpr double kMaxCueSpeed = 7.0;             // m/s at full power

struct Shot {
	bool placeCue = false;  // true when the shooter had ball in hand and placed the cue ball
	Vec2 cuePos;
	double angle = 0;  // radians, direction the cue ball travels
	double power = 0;  // 0..1
	// Cue tip offset, see Physics::strike: spinX side (+ = right english), spinY height
	// (+ = follow, - = draw). Each in -1..1, the radius of the pair at most 1.
	double spinX = 0;
	double spinY = 0;

	// "SHOT place x y angle power spinX spinY". parse() also accepts the older form without
	// the two spin fields, which means a centre hit.
	std::string serialize() const;
	static bool parse(const std::string &text, Shot &out);
};

double cueSpeedForPower(double power);

class Game {
public:
	Physics phys;
	int current = 0;  // player 0 or 1
	Group group[2] = {Group::None, Group::None};
	bool breakShot = true;
	bool ballInHand = true;
	bool kitchenOnly = true;  // ball in hand restricted behind the head string
	bool over = false;
	int winner = -1;
	std::array<std::string, 2> names{"PLAYER 1", "PLAYER 2"};  // as shown in messages
	std::string message;  // summary of the last shot, for the UI
	int messageSerial = 0;  // increments whenever message changes

	void newGame(uint32_t seed);

	bool shotInProgress() const { return shotActive_; }
	bool canPlaceCue(Vec2 p) const;
	// Starts the shot. Returns false (and changes nothing) if the shot isn't allowed now.
	bool takeShot(const Shot &shot);
	// Why takeShot would refuse the shot now, or nullptr if it would take it.
	const char *shotRejection(const Shot &shot) const;
	// Advances the running shot by one physics step. Collision events go to `events`.
	// When the balls come to rest, the shot is judged and the turn passes as the rules say.
	void step(std::vector<PhysicsEvent> &events);
	// Runs the current shot to the end without rendering.
	void finishShot(std::vector<PhysicsEvent> &events);

	bool groupCleared(int player) const;
	bool onEight(int player) const { return group[player] != Group::None && groupCleared(player); }

	std::string exportState() const;
	bool importState(const std::string &text);

private:
	static constexpr int kMaxShotSteps = 1200 * 120;  // two minutes of table time
	bool shotActive_ = false;
	int shotSteps_ = 0;
	bool shooterOnEight_ = false;
	int firstContact_ = -1;
	std::vector<int> potted_;

	void resolveShot();
	void setMessage(const std::string &m);
	Vec2 freeSpotNear(Vec2 wanted, double stepY) const;
};

} // namespace ks
