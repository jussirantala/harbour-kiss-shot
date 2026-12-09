#include "game.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <sstream>

namespace ks {

Group groupOf(int ball)
{
	if (ball >= 1 && ball <= 7) return Group::Solids;
	if (ball >= 9 && ball <= 15) return Group::Stripes;
	return Group::None;
}

const char *groupName(Group g)
{
	switch (g) {
	case Group::Solids: return "SOLIDS";
	case Group::Stripes: return "STRIPES";
	default: return "OPEN";
	}
}

double cueSpeedForPower(double power)
{
	power = std::clamp(power, 0.0, 1.0);
	// Gentle low end so soft position shots are easy to dose.
	return 0.12 + (kMaxCueSpeed - 0.12) * std::pow(power, 1.6);
}

std::string Shot::serialize() const
{
	char buf[200];
	std::snprintf(buf, sizeof buf, "SHOT %d %.6f %.6f %.6f %.6f %.6f %.6f", placeCue ? 1 : 0, cuePos.x, cuePos.y,
	              angle, power, spinX, spinY);
	return buf;
}

bool Shot::parse(const std::string &text, Shot &out)
{
	std::istringstream in(text);
	std::string tag;
	int place = 0;
	Shot s;
	if (!(in >> tag >> place >> s.cuePos.x >> s.cuePos.y >> s.angle >> s.power) || tag != "SHOT") return false;
	// The spin fields are optional (older senders omit both), but one without the other is not a shot.
	if (in >> s.spinX) {
		if (!(in >> s.spinY)) return false;
	} else {
		if (!in.eof()) return false;
		s.spinX = s.spinY = 0;
	}
	if (!std::isfinite(s.angle) || !std::isfinite(s.power) || !std::isfinite(s.cuePos.x) ||
	    !std::isfinite(s.cuePos.y) || !std::isfinite(s.spinX) || !std::isfinite(s.spinY))
		return false;
	s.placeCue = place != 0;
	s.power = std::clamp(s.power, 0.0, 1.0);
	const double spin = std::sqrt(s.spinX * s.spinX + s.spinY * s.spinY);
	if (spin > 1) {
		s.spinX /= spin;
		s.spinY /= spin;
	}
	out = s;
	return true;
}

void Game::setMessage(const std::string &m)
{
	message = m;
	++messageSerial;
}

void Game::newGame(uint32_t seed)
{
	std::mt19937 rng(seed);
	phys = Physics{};
	current = 0;
	group[0] = group[1] = Group::None;
	breakShot = true;
	ballInHand = true;
	kitchenOnly = true;
	over = false;
	winner = -1;
	shotActive_ = false;
	potted_.clear();

	// Rack: apex on the foot spot pointing at the cue ball, 8 in the middle of the third row,
	// one solid and one stripe in the back corners, the rest shuffled.
	std::vector<int> solids = {1, 2, 3, 4, 5, 6, 7};
	std::vector<int> stripes = {9, 10, 11, 12, 13, 14, 15};
	std::shuffle(solids.begin(), solids.end(), rng);
	std::shuffle(stripes.begin(), stripes.end(), rng);
	const bool solidLeft = (rng() & 1) != 0;
	const int cornerA = solids.back(), cornerB = stripes.back();
	solids.pop_back();
	stripes.pop_back();
	std::vector<int> rest;
	rest.insert(rest.end(), solids.begin(), solids.end());
	rest.insert(rest.end(), stripes.begin(), stripes.end());
	std::shuffle(rest.begin(), rest.end(), rng);

	const double footY = kTableL * 0.25;
	const double gap = 0.0004;
	const double dx = 2 * kBallR + gap;
	const double dy = dx * std::sqrt(3.0) / 2;
	size_t next = 0;
	for (int row = 0; row < 5; ++row) {
		for (int k = 0; k <= row; ++k) {
			int ball;
			if (row == 2 && k == 1) {
				ball = 8;
			} else if (row == 4 && k == 0) {
				ball = solidLeft ? cornerA : cornerB;
			} else if (row == 4 && k == 4) {
				ball = solidLeft ? cornerB : cornerA;
			} else {
				ball = rest[next++];
			}
			Ball &b = phys.balls[ball];
			b.pos = {kTableW / 2 + (k - row / 2.0) * dx, footY - row * dy};
			b.vel = {};
			b.onTable = true;
		}
	}
	phys.balls[0] = Ball{};
	phys.balls[0].pos = {kTableW / 2, kTableL * 0.80};
	setMessage(names[0] + " BREAKS");
}

bool Game::canPlaceCue(Vec2 p) const
{
	const double m = kBallR + 0.001;
	if (p.x < m || p.x > kTableW - m || p.y < m || p.y > kTableL - m) return false;
	if (kitchenOnly && p.y < kHeadStringY) return false;
	for (int i = 1; i < kBallCount; ++i) {
		const Ball &b = phys.balls[i];
		if (b.onTable && (b.pos - p).len2() < (2 * kBallR + 0.001) * (2 * kBallR + 0.001)) return false;
	}
	return true;
}

Vec2 Game::freeSpotNear(Vec2 wanted, double stepY) const
{
	for (int i = 0; i < 400; ++i) {
		const Vec2 p{wanted.x, wanted.y + stepY * i};
		bool free = p.y > kBallR && p.y < kTableL - kBallR;
		for (int b = 0; b < kBallCount && free; ++b) {
			const Ball &o = phys.balls[b];
			if (o.onTable && (o.pos - p).len2() < (2 * kBallR + 0.001) * (2 * kBallR + 0.001)) free = false;
		}
		if (free) return p;
	}
	return wanted;
}

// Leaving the cue ball where it already lies is always fine, even touching another ball
// (the table's contact distance is below canPlaceCue's margin).
const char *Game::shotRejection(const Shot &shot) const
{
	if (over) return "game over";
	if (shotActive_) return "shot in progress";
	if (phys.moving()) return "balls moving";
	if (shot.placeCue) {
		if (!ballInHand) return "no ball in hand";
		const bool stays = phys.balls[0].onTable && (shot.cuePos - phys.balls[0].pos).len2() < 1e-12;
		if (!stays && !canPlaceCue(shot.cuePos)) return "cue ball cannot go there";
	} else if (!phys.balls[0].onTable) {
		return "cue ball off the table";
	}
	if (!std::isfinite(shot.angle)) return "angle not finite";
	if (!std::isfinite(shot.spinX) || !std::isfinite(shot.spinY)) return "spin not finite";
	return nullptr;
}

bool Game::takeShot(const Shot &shot)
{
	if (shotRejection(shot)) return false;
	if (shot.placeCue) {
		phys.balls[0].pos = shot.cuePos;
		phys.balls[0].onTable = true;
	}
	phys.clearResidualSpin();
	phys.strike(0, shot.angle, cueSpeedForPower(shot.power), shot.spinX, shot.spinY);
	shotActive_ = true;
	shotSteps_ = 0;
	shooterOnEight_ = onEight(current);
	firstContact_ = -1;
	potted_.clear();
	ballInHand = false;
	return true;
}

void Game::step(std::vector<PhysicsEvent> &events)
{
	if (!shotActive_) return;
	const size_t first = events.size();
	phys.step(events);
	for (size_t i = first; i < events.size(); ++i) {
		const PhysicsEvent &e = events[i];
		if (e.type == EventType::BallBall && firstContact_ < 0 && e.ball == 0) firstContact_ = e.other;
		if (e.type == EventType::Pocket) potted_.push_back(e.ball);
	}
	// A shot that is still going after kMaxShotSteps (balls jittering against each other) is
	// ended as if everything had stopped, so the table is always left at rest.
	if (!phys.moving() || ++shotSteps_ >= kMaxShotSteps) {
		phys.settle();
		resolveShot();
	}
}

void Game::finishShot(std::vector<PhysicsEvent> &events)
{
	while (shotActive_) step(events);
}

bool Game::groupCleared(int player) const
{
	const Group g = group[player];
	if (g == Group::None) return false;
	for (int i = 1; i < kBallCount; ++i) {
		if (groupOf(i) == g && phys.balls[i].onTable) return false;
	}
	return true;
}

void Game::resolveShot()
{
	shotActive_ = false;
	const int me = current, other = 1 - current;
	const auto potted = [&](int b) { return std::find(potted_.begin(), potted_.end(), b) != potted_.end(); };
	const std::string &name = names[me];
	const std::string &otherName = names[other];

	std::string foul;
	if (potted(0)) foul = "SCRATCH";
	if (firstContact_ < 0) {
		if (foul.empty()) foul = "NO BALL HIT";
	} else if (!breakShot && foul.empty()) {
		const Group g = group[me];
		if (g == Group::None) {
			if (firstContact_ == 8) foul = "HIT THE 8 FIRST";
		} else if (shooterOnEight_) {
			if (firstContact_ != 8) foul = "HIT THE 8 FIRST NEXT TIME";
		} else if (groupOf(firstContact_) != g) {
			foul = "WRONG BALL FIRST";
		}
	}

	std::string respot;
	if (potted(8)) {
		if (breakShot) {
			Ball &eight = phys.balls[8];
			eight.onTable = true;
			eight.vel = {};
			eight.pos = freeSpotNear({kTableW / 2, kTableL * 0.25}, -0.01);
			respot = "8 RESPOTTED. ";
		} else {
			over = true;
			const bool won = shooterOnEight_ && foul.empty();
			winner = won ? me : other;
			if (won) {
				setMessage(std::string(name) + " WINS!");
			} else {
				setMessage(std::string(name) + (foul.empty() ? " SANK THE 8 TOO EARLY. " : " FOULED ON THE 8. ") +
				           otherName + " WINS!");
			}
			if (potted(0)) {
				phys.balls[0].onTable = true;
				phys.balls[0].pos = freeSpotNear({kTableW / 2, kTableL * 0.80}, 0.01);
			}
			breakShot = false;
			return;
		}
	}

	std::string assigned;
	if (!breakShot && group[me] == Group::None && foul.empty()) {
		for (int b : potted_) {
			const Group g = groupOf(b);
			if (g == Group::None) continue;
			group[me] = g;
			group[other] = g == Group::Solids ? Group::Stripes : Group::Solids;
			assigned = std::string(name) + " IS " + groupName(g) + ". ";
			break;
		}
	}

	bool pottedOwn = false;
	for (int b : potted_) {
		const Group g = groupOf(b);
		if (g == Group::None) continue;
		if (group[me] == Group::None || g == group[me]) pottedOwn = true;
	}

	breakShot = false;
	if (!foul.empty()) {
		if (potted(0)) {
			phys.balls[0].onTable = true;
			phys.balls[0].vel = {};
			phys.balls[0].pos = freeSpotNear({kTableW / 2, kTableL * 0.80}, 0.01);
		}
		current = other;
		ballInHand = true;
		kitchenOnly = false;
		setMessage(respot + "FOUL: " + foul + ". " + otherName + " HAS BALL IN HAND");
	} else if (pottedOwn) {
		ballInHand = false;
		setMessage(respot + assigned + std::string(name) + " SHOOTS AGAIN");
	} else {
		current = other;
		ballInHand = false;
		setMessage(respot + assigned + std::string(otherName) + "'S TURN");
	}
}

std::string Game::exportState() const
{
	std::ostringstream out;
	out << "KS1 " << current << ' ' << (int)group[0] << ' ' << (int)group[1] << ' ' << breakShot << ' '
	    << ballInHand << ' ' << kitchenOnly << ' ' << over << ' ' << winner;
	char buf[64];
	for (const Ball &b : phys.balls) {
		std::snprintf(buf, sizeof buf, " %d %.6f %.6f", b.onTable ? 1 : 0, b.pos.x, b.pos.y);
		out << buf;
	}
	return out.str();
}

bool Game::importState(const std::string &text)
{
	std::istringstream in(text);
	std::string tag;
	int cur, g0, g1, brk, bih, kitchen, ov, win;
	if (!(in >> tag >> cur >> g0 >> g1 >> brk >> bih >> kitchen >> ov >> win) || tag != "KS1") return false;
	if (cur < 0 || cur > 1 || g0 < 0 || g0 > 2 || g1 < 0 || g1 > 2 || win < -1 || win > 1) return false;
	Physics p;
	for (Ball &b : p.balls) {
		int on;
		if (!(in >> on >> b.pos.x >> b.pos.y)) return false;
		if (!std::isfinite(b.pos.x) || !std::isfinite(b.pos.y)) return false;
		b.onTable = on != 0;
		b.vel = {};
	}
	phys = p;
	current = cur;
	group[0] = (Group)g0;
	group[1] = (Group)g1;
	breakShot = brk != 0;
	ballInHand = bih != 0;
	kitchenOnly = kitchen != 0;
	over = ov != 0;
	winner = win;
	shotActive_ = false;
	potted_.clear();
	return true;
}

} // namespace ks
