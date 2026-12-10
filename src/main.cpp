// Kiss Shot: native pool for Sailfish OS. Step 1: two players on one phone. Step 2: play
// against the computer, chosen on a start menu.

#include "audio.h"
#include "balls.h"
#include "bot.h"
#include "game.h"
#include "mce.h"
#include "painter.h"
#include "theme.h"

#include <SDL2/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

// libhybris / bionic TLS compatibility (aarch64).
//
// The Android GL stack that libhybris loads into this process (its bionic linker and the
// vendor EGL/GLES driver) uses fixed TLS slots at TPIDR_EL0 + 0..63. glibc places the main
// executable's own TLS block right after its 16-byte TCB, at TP + 16, so any thread_local in
// this binary would overlap those slots and crash inside SDL_CreateRenderer(). Sailfish's
// /etc/ld.so.preload libtls-padding.so only protects executables without a TLS segment.
// Raising this executable's PT_TLS alignment to 64 makes glibc start the block at TP + 64.
// Don't use thread_local anywhere else.
#if defined(__aarch64__)
alignas(64) thread_local volatile unsigned char ks_bionic_tls_reserve = 0;
#endif

namespace ks {
namespace {

constexpr double kRailOuter = kCushionDepth + 0.075;  // cushion + wood, metres
constexpr double kPi = 3.14159265358979323846;

// The levels chooseShot() takes, easiest first. The menu and KS_AUTOSTART name them the
// same way, so one level has one spelling.
constexpr const char *kLevelName[kBotLevels] = {"EASY", "NORMAL", "HARD", "EXPERT"};
constexpr const char *kLevelStart[kBotLevels] = {"bot-easy", "bot-normal", "bot-hard", "bot-expert"};
constexpr const char *kComputerMatchStart[kBotLevels] = {"cvc-easy", "cvc-normal", "cvc-hard", "cvc-expert"};

double nowSeconds()
{
	using namespace std::chrono;
	return duration<double>(steady_clock::now().time_since_epoch()).count();
}

struct Layout {
	int w = 0, h = 0;
	float u = 1;      // 1% of the screen width
	float scale = 1;  // pixels per metre
	float ox = 0, oy = 0;  // screen position of table point (0,0)
	SDL_FRect panel[2]{};
	SDL_FRect newButton{};
	SDL_FRect bottom{};  // touch zone for the power bar
	SDL_FRect bar{};
	SDL_FPoint spinCenter{};  // the cue-ball icon next to the power bar
	float spinRadius = 0;

	SDL_FPoint toScreen(Vec2 p) const { return {ox + (float)(p.x * scale), oy + (float)(p.y * scale)}; }
	Vec2 toTable(float x, float y) const { return {(x - ox) / scale, (y - oy) / scale}; }
	float px(double metres) const { return (float)(metres * scale); }
};

Layout computeLayout(int w, int h)
{
	Layout L;
	L.w = w;
	L.h = h;
	L.u = w / 100.f;
	const float u = L.u;
	const float top = 16 * u, bottom = 17 * u;
	const float availW = w - 3 * u, availH = h - top - bottom;
	const double tw = kTableW + 2 * kRailOuter, tl = kTableL + 2 * kRailOuter;
	L.scale = (float)std::min(availW / tw, availH / tl);
	const float tableW = (float)(tw * L.scale), tableH = (float)(tl * L.scale);
	const float tableTop = top + (availH - tableH) / 2;
	L.ox = (w - tableW) / 2 + L.px(kRailOuter);
	L.oy = tableTop + L.px(kRailOuter);

	const float buttonW = 15 * u, gap = 1.5f * u;
	const float panelW = (w - 3 * u - buttonW - 2 * gap) / 2;
	const float panelY = std::max(2.f * u, tableTop - 14 * u), panelH = 12 * u;
	L.panel[0] = {1.5f * u, panelY, panelW, panelH};
	L.panel[1] = {w - 1.5f * u - panelW, panelY, panelW, panelH};
	L.newButton = {(w - buttonW) / 2, panelY + 2 * u, buttonW, panelH - 4 * u};

	const float tableBottom = tableTop + tableH;
	L.bottom = {0, tableBottom, (float)w, h - tableBottom};
	L.spinRadius = 4.5f * u;
	L.spinCenter = {w - 9.5f * u, tableBottom + 10 * u};
	L.bar = {6 * u, tableBottom + 7 * u, w - 22.5f * u, 6 * u};
	return L;
}

enum class Drag { None, Aim, Power, Place, Spin };

// The computer's turn, step by step. Thinking runs on another thread; the rest is animation.
enum class BotPhase { Idle, Thinking, Pause, Place, Rotate, Spin, Power };

// Which screen is up. The menu picks the opponent first; the computer then picks its level.
enum class Screen { Opponents, Difficulty, Play };

// Who plays: two people, a person against the computer (the computer is player 2), or the
// computer against itself.
enum class Mode { TwoPlayers, VsComputer, ComputerVsComputer };

struct PotAnim {
	double start = -1;
	Vec2 from, to;
};

class App {
public:
	~App() { joinBot(); }
	int run();

private:
	SDL_Window *window_ = nullptr;
	SDL_Renderer *renderer_ = nullptr;
	const Theme &theme_ = classicTheme();
	Painter *paint_ = nullptr;
	BallSprites *sprites_ = nullptr;
	Audio audio_;
	Layout L_;
	SDL_Texture *felt_ = nullptr;

	Game game_;
	bool running_ = true, paused_ = false;
	MceWatch mce_;
	bool debugEvents_ = std::getenv("KS_DEBUG_EVENTS") != nullptr;
	double aim_ = -kPi / 2;
	double power_ = 0;
	Drag drag_ = Drag::None;
	bool aimFromBehind_ = false; // aim mode chosen at touch-down
	SDL_FingerID finger_ = 0;
	float powerStartX_ = 0;
	SDL_FPoint placeOffset_{};
	Vec2 place_;
	bool placeSynced_ = false;
	double newConfirmUntil_ = 0;
	std::string banner_;
	double bannerTime_ = -100;
	int seenSerial_ = -1;
	double overSince_ = 0;
	std::array<PotAnim, kBallCount> pots_{};
	std::array<Vec2, kBallCount> lastDraw_{};
	std::vector<PhysicsEvent> events_;
	double accum_ = 0;
	std::string testShot_, testSpin_;
	double startTime_ = 0;
	// The computer opponent; mode_ also decides the names of the players.
	Mode mode_ = Mode::TwoPlayers;
	int botLevel_ = 0;
	Screen screen_ = Screen::Opponents;
	std::array<SDL_FRect, kBotLevels> menuBtn_{};  // the opponent screen uses the first three
	// The cue tip offset the human sets in the spin control (same meaning as Shot::spinX/Y).
	double spinX_ = 0, spinY_ = 0;
	double lastSpinTap_ = -100;
	// The computer's thinking thread and the shot it animates.
	std::thread botThread_;
	std::atomic<bool> botDone_{false};
	std::atomic<bool> botCancel_{false};  // tells the thinking thread to stop early
	int botRejects_ = 0;  // takeShot refusals of the computer's shot in a row
	Shot botResult_;
	BotPhase botPhase_ = BotPhase::Idle;
	double botPhaseStart_ = 0;
	double botAimFrom_ = 0;
	Vec2 botPlaceFrom_;

	bool initVideo();
	void loop();
	void relayout();
	void makeFelt();
	void newGame();
	void syncPlacement();
	Vec2 cuePos() const;
	void joinBot();
	void shiftClocks(double seconds);
	bool isBot(int player) const;
	bool botTurn() const;
	bool fire(const Shot &s);
	void fireBot(const Shot &s);
	void startBotThinking();
	void botTick(double now);
	void setSpinFromTouch(float x, float y);
	void toMenu();
	void startGame();
	void menuTap(float x, float y);

	void handleEvent(const SDL_Event &e);
	void fingerDown(float x, float y);
	void fingerMove(float x, float y);
	void fingerUp();
	void shoot();
	void advance(double dt);
	void playEvents(size_t from);

	void draw(double now, double dt);
	void drawTable();
	void drawBalls(double now);
	void drawGuide();
	void drawCue();
	void drawHud();
	void drawMenu();
	void menuButton(const SDL_FRect &b, const char *label);
	void drawBottom(double now);
	void drawBanner(double now);
};

bool App::initVideo()
{
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
	SDL_SetHint(SDL_HINT_QTWAYLAND_CONTENT_ORIENTATION, "portrait");
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "Portrait");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
		std::fprintf(stderr, "[kiss-shot] SDL_Init failed: %s\n", SDL_GetError());
		return false;
	}
	window_ = SDL_CreateWindow("Kiss Shot", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 540, 1200,
	                           SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_ALLOW_HIGHDPI |
	                               SDL_WINDOW_RESIZABLE);
	if (!window_) {
		std::fprintf(stderr, "[kiss-shot] SDL_CreateWindow failed: %s\n", SDL_GetError());
		return false;
	}
	renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
	if (!renderer_) {
		std::fprintf(stderr, "[kiss-shot] accelerated renderer failed (%s), using software\n", SDL_GetError());
		renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
	}
	if (!renderer_) {
		std::fprintf(stderr, "[kiss-shot] SDL_CreateRenderer failed: %s\n", SDL_GetError());
		return false;
	}
	SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
	SDL_RendererInfo info{};
	SDL_GetRendererInfo(renderer_, &info);
	int w = 0, h = 0;
	SDL_GetRendererOutputSize(renderer_, &w, &h);
	std::fprintf(stderr, "[kiss-shot] renderer %s, output %dx%d\n", info.name, w, h);
	return true;
}

void App::relayout()
{
	int w = 0, h = 0;
	SDL_GetRendererOutputSize(renderer_, &w, &h);
	if (w <= 0 || h <= 0) return;
	if (w == L_.w && h == L_.h && felt_) return;
	L_ = computeLayout(w, h);
	sprites_->setRadius((int)std::lround(kBallR * L_.scale));
	makeFelt();
}

// Cloth texture: slight noise and a vignette towards the cushions.
void App::makeFelt()
{
	if (felt_) SDL_DestroyTexture(felt_);
	const int tw = std::max(16, (int)(L_.px(kTableW) / 2)), th = std::max(32, (int)(L_.px(kTableL) / 2));
	std::vector<uint32_t> px((size_t)tw * th);
	uint32_t seed = 0x12345678u;
	const SDL_Color a = theme_.felt, b = theme_.feltEdge;
	for (int y = 0; y < th; ++y) {
		for (int x = 0; x < tw; ++x) {
			const double nx = (x + 0.5) / tw * 2 - 1, ny = (y + 0.5) / th * 2 - 1;
			const double edge = std::pow(std::max(std::fabs(nx), std::fabs(ny) * 0.9) * 0.55 + (nx * nx + ny * ny) * 0.25, 2.0);
			seed = seed * 1664525u + 1013904223u;
			const double noise = ((seed >> 16) & 0xFF) / 255.0 - 0.5;
			const double t = std::clamp(edge, 0.0, 1.0);
			auto ch = [&](int ca, int cb) {
				return (uint32_t)std::clamp(ca + (cb - ca) * t + noise * 7, 0.0, 255.0);
			};
			px[(size_t)y * tw + x] = 0xFF000000u | (ch(a.r, b.r) << 16) | (ch(a.g, b.g) << 8) | ch(a.b, b.b);
		}
	}
	felt_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, tw, th);
	SDL_SetTextureScaleMode(felt_, SDL_ScaleModeLinear);
	SDL_UpdateTexture(felt_, nullptr, px.data(), tw * 4);
}

void App::newGame()
{
	joinBot();
	botPhase_ = BotPhase::Idle;
	botRejects_ = 0;
	switch (mode_) {
	case Mode::TwoPlayers: game_.names = {"PLAYER 1", "PLAYER 2"}; break;
	case Mode::VsComputer: game_.names = {"PLAYER 1", "COMPUTER"}; break;
	case Mode::ComputerVsComputer: game_.names = {"COMPUTER 1", "COMPUTER 2"}; break;
	}
	spinX_ = spinY_ = 0;
	const uint32_t seed = (uint32_t)(nowSeconds() * 1000.0);
	game_.newGame(seed);
	sprites_->resetOrientation(seed);
	aim_ = -kPi / 2;
	power_ = 0;
	drag_ = Drag::None;
	placeSynced_ = false;
	for (PotAnim &p : pots_) p.start = -1;
	syncPlacement();
}

// A new game always starts from the menu; the menu is what decides the opponent.
void App::startGame()
{
	newConfirmUntil_ = 0;
	newGame();
	screen_ = Screen::Play;
}

void App::toMenu()
{
	joinBot();
	botPhase_ = BotPhase::Idle;
	spinX_ = spinY_ = 0;
	newConfirmUntil_ = 0;
	power_ = 0;
	drag_ = Drag::None;
	screen_ = Screen::Opponents;
}

void App::syncPlacement()
{
	if (game_.ballInHand && !placeSynced_) {
		place_ = game_.phys.balls[0].pos;
		placeSynced_ = true;
	}
	if (!game_.ballInHand) placeSynced_ = false;
}

// Waits for the thinking thread and throws its answer away.
void App::joinBot()
{
	botCancel_.store(true, std::memory_order_relaxed);
	if (botThread_.joinable()) botThread_.join();
	botCancel_.store(false, std::memory_order_relaxed);
	botDone_ = false;
}

bool App::isBot(int player) const
{
	return mode_ == Mode::ComputerVsComputer || (mode_ == Mode::VsComputer && player == 1);
}

bool App::botTurn() const { return isBot(game_.current) && !game_.over; }

void App::startBotThinking()
{
	const int level = botLevel_;
	const uint32_t seed = (uint32_t)(nowSeconds() * 1000.0);
	std::fprintf(stderr, "[kiss-shot] bot thinking level %d\n", level);
	botDone_ = false;
	botPhase_ = BotPhase::Thinking;
	botPhaseStart_ = nowSeconds();
	// The thread works on its own copy of the game, so the UI never shares state with it.
	botThread_ = std::thread([this, copy = game_, level, seed]() {
		const double t0 = nowSeconds();
		botResult_ = chooseShot(copy, level, seed, &botCancel_);
		std::fprintf(stderr, "[kiss-shot] bot shot %s after %.0f ms\n", botResult_.serialize().c_str(),
		             (nowSeconds() - t0) * 1000.0);
		botDone_.store(true, std::memory_order_release);
	});
}

double smooth(double t)
{
	t = std::clamp(t, 0.0, 1.0);
	return t * t * (3 - 2 * t);
}

// Drives the computer's turn: think, then show the aim like a human would, then shoot.
void App::botTick(double now)
{
	if (screen_ != Screen::Play || !botTurn() || game_.shotInProgress()) return;
	constexpr double kPause = 0.4, kPlace = 0.5, kRotate = 0.8, kSpin = 0.4, kPower = 0.5;
	auto phaseDone = [&](double length) { return now - botPhaseStart_ >= length; };
	auto next = [&](BotPhase p) {
		botPhase_ = p;
		botPhaseStart_ = now;
	};
	const Shot &s = botResult_;
	const double t = now - botPhaseStart_;
	switch (botPhase_) {
	case BotPhase::Idle:
		startBotThinking();
		break;
	case BotPhase::Thinking:
		if (!botDone_.load(std::memory_order_acquire)) break;
		joinBot();
		botAimFrom_ = aim_;
		botPlaceFrom_ = place_;
		next(BotPhase::Pause);
		break;
	case BotPhase::Pause:
		if (phaseDone(kPause)) next(s.placeCue && game_.ballInHand ? BotPhase::Place : BotPhase::Rotate);
		break;
	case BotPhase::Place:
		place_ = botPlaceFrom_ + (s.cuePos - botPlaceFrom_) * smooth(t / kPlace);
		if (phaseDone(kPlace)) {
			place_ = s.cuePos;
			next(BotPhase::Rotate);
		}
		break;
	case BotPhase::Rotate: {
		// The shortest way round to the chosen angle.
		const double delta = std::remainder(s.angle - botAimFrom_, 2 * kPi);
		aim_ = botAimFrom_ + delta * smooth(t / kRotate);
		if (phaseDone(kRotate)) {
			aim_ = s.angle;
			next(BotPhase::Spin);
		}
		break;
	}
	case BotPhase::Spin:
		spinX_ = s.spinX * smooth(t / kSpin);
		spinY_ = s.spinY * smooth(t / kSpin);
		if (phaseDone(kSpin)) {
			spinX_ = s.spinX;
			spinY_ = s.spinY;
			next(BotPhase::Power);
		}
		break;
	case BotPhase::Power:
		power_ = s.power * smooth(t / kPower);
		if (phaseDone(kPower)) {
			power_ = s.power;
			fireBot(s);
			power_ = 0;
			botPhase_ = BotPhase::Idle;
		}
		break;
	}
}

Vec2 App::cuePos() const { return game_.ballInHand ? place_ : game_.phys.balls[0].pos; }

// Moves every stored timestamp on by the time the game stood still, so animations, the
// bot's phases and timeouts carry on from where they stopped.
void App::shiftClocks(double seconds)
{
	if (botPhase_ != BotPhase::Idle) botPhaseStart_ += seconds;
	newConfirmUntil_ += seconds;
	overSince_ += seconds;
	startTime_ += seconds;
	bannerTime_ += seconds;
	lastSpinTap_ += seconds;
	for (PotAnim &p : pots_)
		if (p.start >= 0) p.start += seconds;
}

void App::handleEvent(const SDL_Event &e)
{
	// SDL_FINGER*/SDL_MOUSE* and the like are not window state; leave them out.
	if (debugEvents_ && (e.type == SDL_WINDOWEVENT || e.type < SDL_KEYDOWN || e.type == SDL_DISPLAYEVENT))
		std::fprintf(stderr, "[kiss-shot] event type 0x%x window-event %d t=%.3f\n", e.type,
		             e.type == SDL_WINDOWEVENT ? e.window.event : -1, nowSeconds() - startTime_);
	switch (e.type) {
	case SDL_QUIT:
		running_ = false;
		break;
	case SDL_APP_WILLENTERBACKGROUND:
		paused_ = true;
		break;
	case SDL_APP_DIDENTERFOREGROUND:
		paused_ = false;
		break;
	case SDL_WINDOWEVENT:
		switch (e.window.event) {
		case SDL_WINDOWEVENT_FOCUS_LOST:
		case SDL_WINDOWEVENT_MINIMIZED:
		case SDL_WINDOWEVENT_HIDDEN:
			paused_ = true;
			break;
		case SDL_WINDOWEVENT_FOCUS_GAINED:
		case SDL_WINDOWEVENT_RESTORED:
		case SDL_WINDOWEVENT_SHOWN:
		case SDL_WINDOWEVENT_EXPOSED:
			paused_ = false;
			break;
		case SDL_WINDOWEVENT_SIZE_CHANGED:
		case SDL_WINDOWEVENT_RESIZED:
			relayout();
			break;
		}
		break;
	case SDL_FINGERDOWN:
		paused_ = false;
		if (drag_ == Drag::None) {
			finger_ = e.tfinger.fingerId;
			fingerDown(e.tfinger.x * L_.w, e.tfinger.y * L_.h);
		}
		break;
	case SDL_FINGERMOTION:
		if (drag_ != Drag::None && e.tfinger.fingerId == finger_) fingerMove(e.tfinger.x * L_.w, e.tfinger.y * L_.h);
		break;
	case SDL_FINGERUP:
		if (drag_ != Drag::None && e.tfinger.fingerId == finger_) fingerUp();
		break;
	case SDL_KEYDOWN:
		if (e.key.keysym.sym == SDLK_ESCAPE || e.key.keysym.sym == SDLK_AC_BACK) running_ = false;
		break;
	}
}

bool inside(const SDL_FRect &r, float x, float y) { return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h; }

void App::menuTap(float x, float y)
{
	// The button rects only exist once the menu has been drawn.
	if (menuBtn_[0].w <= 0) return;
	if (screen_ == Screen::Opponents) {
		if (inside(menuBtn_[0], x, y)) {
			mode_ = Mode::TwoPlayers;
			startGame();
		} else if (inside(menuBtn_[1], x, y)) {
			// The level is the next choice on the screen.
			mode_ = Mode::VsComputer;
			screen_ = Screen::Difficulty;
		} else if (inside(menuBtn_[2], x, y)) {
			mode_ = Mode::ComputerVsComputer;
			screen_ = Screen::Difficulty;
		}
		return;
	}
	for (int i = 0; i < kBotLevels; ++i) {
		if (!inside(menuBtn_[i], x, y)) continue;
		botLevel_ = i;
		startGame();
		break;
	}
}

void App::fingerDown(float x, float y)
{
	const double now = nowSeconds();
	if (screen_ != Screen::Play) {
		menuTap(x, y);
		return;
	}
	if (inside(L_.newButton, x, y)) {
		if (now < newConfirmUntil_) {
			newConfirmUntil_ = 0;
			toMenu();
		} else {
			newConfirmUntil_ = now + 3.0;
		}
		return;
	}
	if (game_.over) {
		if (mode_ != Mode::ComputerVsComputer && now - overSince_ > 1.0) startGame();
		return;
	}
	if (game_.shotInProgress() || botTurn()) return;
	if (std::hypot(x - L_.spinCenter.x, y - L_.spinCenter.y) <= L_.spinRadius * 1.3f) {
		if (now - lastSpinTap_ < 0.35) {
			spinX_ = spinY_ = 0;
			lastSpinTap_ = -100;
			return;
		}
		lastSpinTap_ = now;
		drag_ = Drag::Spin;
		setSpinFromTouch(x, y);
		return;
	}
	if (y >= L_.bottom.y) {
		drag_ = Drag::Power;
		powerStartX_ = x;
		power_ = 0;
		return;
	}
	if (game_.ballInHand) {
		const SDL_FPoint c = L_.toScreen(place_);
		const float grab = std::max(L_.px(kBallR) * 3.f, 7 * L_.u);
		if (std::hypot(c.x - x, c.y - y) < grab) {
			drag_ = Drag::Place;
			placeOffset_ = {c.x - x, c.y - y};
			return;
		}
	}
	drag_ = Drag::Aim;
	// Decided once per drag: a touch behind the cue ball (the cue stick's side) pulls the cue
	// like a real one; a touch in front points at the target, for when a cushion leaves no
	// room behind the ball.
	const Vec2 touch = L_.toTable(x, y) - cuePos();
	aimFromBehind_ = touch.dot({std::cos(aim_), std::sin(aim_)}) < 0;
	fingerMove(x, y);
}

void App::fingerMove(float x, float y)
{
	switch (drag_) {
	case Drag::Aim: {
		const Vec2 d = aimFromBehind_ ? cuePos() - L_.toTable(x, y) : L_.toTable(x, y) - cuePos();
		if (d.len() > kBallR * 0.5) aim_ = std::atan2(d.y, d.x);
		break;
	}
	case Drag::Power:
		power_ = std::clamp(std::fabs(x - powerStartX_) / (L_.bar.w * 0.75f), 0.f, 1.f);
		break;
	case Drag::Place: {
		Vec2 p = L_.toTable(x + placeOffset_.x, y + placeOffset_.y);
		const double m = kBallR + 0.002;
		p.x = std::clamp(p.x, m, kTableW - m);
		p.y = std::clamp(p.y, game_.kitchenOnly ? kHeadStringY + 0.001 : m, kTableL - m);
		if (game_.canPlaceCue(p)) place_ = p;
		break;
	}
	case Drag::Spin:
		setSpinFromTouch(x, y);
		break;
	case Drag::None:
		break;
	}
}

// The icon's edge is the largest offset, and the dot is drawn at 80% of the radius at most,
// so a touch is scaled the same way. A touch near the centre means no spin.
void App::setSpinFromTouch(float x, float y)
{
	const double reach = L_.spinRadius * 0.8;
	double sx = (x - L_.spinCenter.x) / reach, sy = -(y - L_.spinCenter.y) / reach;
	const double len = std::hypot(sx, sy);
	if (len > 1) {
		sx /= len;
		sy /= len;
	} else if (len < 0.15) {
		sx = sy = 0;
	}
	spinX_ = sx;
	spinY_ = sy;
}

void App::fingerUp()
{
	if (drag_ == Drag::Power && power_ > 0.015) shoot();
	power_ = 0;
	drag_ = Drag::None;
}

void App::shoot()
{
	Shot s;
	s.angle = aim_;
	s.power = power_;
	s.spinX = spinX_;
	s.spinY = spinY_;
	spinX_ = spinY_ = 0;
	if (game_.ballInHand) {
		s.placeCue = true;
		s.cuePos = place_;
	}
	fire(s);
}

bool App::fire(const Shot &s)
{
	if (!game_.takeShot(s)) return false;
	audio_.play(Sound::Cue, 0.25f + 0.75f * (float)s.power);
	accum_ = 0;
	return true;
}

// The computer's shot goes in exactly as chosen (it may keep the cue ball where it lies even
// with ball in hand). A refusal is logged; the second one in a row settles the table and
// tries again, so a stuck state cannot make the computer think forever.
void App::fireBot(const Shot &s)
{
	spinX_ = spinY_ = 0;
	if (fire(s)) {
		botRejects_ = 0;
		return;
	}
	if (++botRejects_ == 1)
		std::fprintf(stderr, "[kiss-shot] bot shot rejected: %s (current %d, in hand %d, moving %d)\n",
		             game_.shotRejection(s), game_.current, game_.ballInHand ? 1 : 0, game_.phys.moving() ? 1 : 0);
	if (botRejects_ < 2) return;
	game_.phys.settle();
	Shot retry = s;
	if (!fire(retry)) {
		retry.placeCue = false;
		if (!fire(retry)) {
			std::fprintf(stderr, "[kiss-shot] bot shot still rejected after settling: %s\n", game_.shotRejection(s));
			return;
		}
	}
	botRejects_ = 0;
}

void App::playEvents(size_t from)
{
	float click = 0, cushion = 0;
	for (size_t i = from; i < events_.size(); ++i) {
		const PhysicsEvent &e = events_[i];
		switch (e.type) {
		case EventType::BallBall: click = std::max(click, (float)(e.speed / 3.5)); break;
		case EventType::Cushion: cushion = std::max(cushion, (float)(e.speed / 4.0)); break;
		case EventType::Pocket:
			audio_.play(Sound::Pocket, 0.45f + (float)e.speed / 4.f);
			pots_[e.ball] = {nowSeconds(), lastDraw_[e.ball], game_.phys.balls[e.ball].pos};
			break;
		}
	}
	if (click > 0) audio_.play(Sound::Click, click);
	if (cushion > 0) audio_.play(Sound::Cushion, cushion);
}

void App::advance(double dt)
{
	if (!game_.shotInProgress()) return;
	accum_ += std::min(dt, 0.05);
	const size_t from = events_.size();
	while (accum_ >= Physics::kStep && game_.shotInProgress()) {
		game_.step(events_);
		accum_ -= Physics::kStep;
	}
	playEvents(from);
	events_.clear();
	if (!game_.shotInProgress()) {
		accum_ = 0;
		syncPlacement();
		if (game_.over) overSince_ = nowSeconds();
	}
}

// ---------------------------------------------------------------- drawing

void App::drawTable()
{
	Painter &p = *paint_;
	const TableGeometry &g = tableGeometry();
	const SDL_FPoint o0 = L_.toScreen({-kRailOuter, -kRailOuter});
	const float tw = L_.px(kTableW + 2 * kRailOuter), th = L_.px(kTableL + 2 * kRailOuter);

	// Wood frame with a soft drop shadow, lighter towards the top.
	p.roundedRect(o0.x - 0.6f * L_.u, o0.y + 0.4f * L_.u, tw + 1.2f * L_.u, th + 1.2f * L_.u, L_.px(0.05), {0, 0, 0, 120});
	p.roundedRect(o0.x, o0.y, tw, th, L_.px(0.05), theme_.woodDark);
	const float inset = L_.px(0.012);
	p.roundedRect(o0.x + inset, o0.y + inset, tw - 2 * inset, th - 2 * inset, L_.px(0.042), theme_.woodLight);

	// Cloth under the cushions and pocket mouths, then the playing surface.
	const SDL_FPoint c0 = L_.toScreen({-kCushionDepth, -kCushionDepth});
	const SDL_FPoint c1 = L_.toScreen({kTableW + kCushionDepth, kTableL + kCushionDepth});
	p.polygon({{c0.x, c0.y}, {c1.x, c0.y}, {c1.x, c1.y}, {c0.x, c1.y}}, theme_.feltEdge);
	const SDL_FPoint f0 = L_.toScreen({0, 0});
	p.texture(felt_, f0.x, f0.y, L_.px(kTableW), L_.px(kTableL));

	// Cushions: darker cloth with a lit nose.
	for (const Rail &r : g.rails) {
		p.polygon({L_.toScreen(r.a), L_.toScreen(r.b), L_.toScreen(r.jb), L_.toScreen(r.ja)}, theme_.cushion);
		const SDL_FPoint a = L_.toScreen(r.a), b = L_.toScreen(r.b);
		p.line(a.x, a.y, b.x, b.y, std::max(1.5f, L_.px(0.004)), theme_.cushionNose);
	}

	// Pockets cut into the rails.
	for (int i = 0; i < (int)g.pockets.size(); ++i) {
		// About 2.1 ball widths at the corners and 1.9 at the sides, like real bar tables.
		// Side holes sit back in the rail, just touching the cushion line.
		Vec2 at = g.pockets[i].center;
		if (i >= 4) at.x += at.x < 0 ? 0.002 : -0.002;
		// Corner holes sit right against the jaw ends, so the jaws lead into them.
		else at = at * (0.012 / 0.020) + Vec2{at.x < 0 ? 0.0 : kTableW, at.y < 0 ? 0.0 : kTableL} * (1 - 0.012 / 0.020);
		// Throat: cloth from the back of both jaws to the hole, so no wood shows between.
		std::vector<SDL_FPoint> throat;
		for (const Rail &r : g.rails) {
			for (Vec2 j : {r.ja, r.jb})
				if ((j - at).len() < 0.1) throat.push_back(L_.toScreen(j));
		}
		if (throat.size() == 2) {
			const SDL_FPoint hc = L_.toScreen(at);
			if (i >= 4) {
				throat.push_back({hc.x, throat[1].y});
				throat.push_back({hc.x, throat[0].y});
			} else {
				throat.push_back(hc);
			}
			p.polygon(throat, theme_.feltEdge);
		}
		const SDL_FPoint c = L_.toScreen(at);
		const float r = L_.px(i < 4 ? 0.060 : 0.054);
		p.circle(c.x, c.y, r + L_.px(0.005), mix(theme_.woodDark, {0, 0, 0, 255}, 0.4f));
		p.radialDisc(c.x, c.y, r, {0, 0, 0, 255}, theme_.pocket);
	}

	// Diamonds (sights) on the wood.
	const double wood = kCushionDepth + (kRailOuter - kCushionDepth) / 2;
	auto diamond = [&](Vec2 at) {
		const SDL_FPoint c = L_.toScreen(at);
		const float s = std::max(2.f, L_.px(0.009));
		p.polygon({{c.x, c.y - s}, {c.x + s, c.y}, {c.x, c.y + s}, {c.x - s, c.y}}, theme_.sight);
	};
	for (int k = 1; k <= 3; ++k) {
		diamond({kTableW * k / 4, -wood});
		diamond({kTableW * k / 4, kTableL + wood});
	}
	for (int k : {1, 2, 3, 5, 6, 7}) {
		diamond({-wood, kTableL * k / 8});
		diamond({kTableW + wood, kTableL * k / 8});
	}

	// Foot spot, and the head string while the cue ball must go behind it.
	const SDL_FPoint foot = L_.toScreen({kTableW / 2, kTableL * 0.25});
	p.circle(foot.x, foot.y, std::max(1.5f, L_.px(0.005)), withAlpha(theme_.text, 70));
	if (game_.ballInHand && game_.kitchenOnly) {
		const SDL_FPoint a = L_.toScreen({0, kHeadStringY}), b = L_.toScreen({kTableW, kHeadStringY});
		p.line(a.x, a.y, b.x, b.y, std::max(1.f, L_.u * 0.25f), withAlpha(theme_.text, 60));
	}
}

void App::drawBalls(double now)
{
	Painter &p = *paint_;
	const float r = L_.px(kBallR);
	const float size = (float)sprites_->textureSize();
	const Vec2 shadow{0.006, 0.010};

	for (int i = 0; i < kBallCount; ++i) {
		const Ball &b = game_.phys.balls[i];
		if (!b.onTable) continue;
		const Vec2 pos = i == 0 ? cuePos() : b.pos;
		const SDL_FPoint s = L_.toScreen(pos + shadow);
		p.radialDisc(s.x, s.y, r * 1.2f, {0, 0, 0, 120}, {0, 0, 0, 0});
	}
	// Balls dropping into a pocket shrink and fade.
	for (int i = 0; i < kBallCount; ++i) {
		const PotAnim &a = pots_[i];
		const double t = (now - a.start) / 0.22;
		if (a.start < 0 || t > 1 || game_.phys.balls[i].onTable) continue;
		const Vec2 pos = a.from + (a.to - a.from) * std::min(1.0, t * 1.4);
		const SDL_FPoint c = L_.toScreen(pos);
		const float k = (float)(1 - 0.45 * t);
		p.texture(sprites_->texture(i), c.x - size * k / 2, c.y - size * k / 2, size * k, size * k, (float)(1 - t));
	}
	for (int i = 0; i < kBallCount; ++i) {
		const Ball &b = game_.phys.balls[i];
		if (!b.onTable) continue;
		const Vec2 pos = i == 0 ? cuePos() : b.pos;
		lastDraw_[i] = pos;
		const SDL_FPoint c = L_.toScreen(pos);
		p.texture(sprites_->texture(i), c.x - size / 2, c.y - size / 2, size, size);
	}
	if (game_.ballInHand && !game_.shotInProgress() && !game_.over) {
		const SDL_FPoint c = L_.toScreen(cuePos());
		const float pulse = 0.5f + 0.5f * (float)std::sin(now * 4);
		p.ring(c.x, c.y, r * 1.9f, std::max(2.f, L_.u * 0.35f), withAlpha(theme_.accent, (int)(120 + 100 * pulse)));
	}
}

// Where the shot goes: to the first ball or cushion, with the object ball's and the cue
// ball's directions after contact.
void App::drawGuide()
{
	Painter &p = *paint_;
	const Vec2 o = cuePos();
	const Vec2 d{std::cos(aim_), std::sin(aim_)};
	double tHit = 1e9;
	int hit = -1;
	for (int i = 1; i < kBallCount; ++i) {
		const Ball &b = game_.phys.balls[i];
		if (!b.onTable) continue;
		const Vec2 m = o - b.pos;
		const double bq = m.dot(d), c = m.len2() - 4 * kBallR * kBallR;
		const double disc = bq * bq - c;
		if (disc < 0) continue;
		const double t = -bq - std::sqrt(disc);
		if (t > 0 && t < tHit) {
			tHit = t;
			hit = i;
		}
	}
	double tWall = 1e9;
	Vec2 wallNormal;
	const double lo = kBallR, hiX = kTableW - kBallR, hiY = kTableL - kBallR;
	if (d.x > 1e-9 && (hiX - o.x) / d.x < tWall) { tWall = (hiX - o.x) / d.x; wallNormal = {-1, 0}; }
	if (d.x < -1e-9 && (lo - o.x) / d.x < tWall) { tWall = (lo - o.x) / d.x; wallNormal = {1, 0}; }
	if (d.y > 1e-9 && (hiY - o.y) / d.y < tWall) { tWall = (hiY - o.y) / d.y; wallNormal = {0, -1}; }
	if (d.y < -1e-9 && (lo - o.y) / d.y < tWall) { tWall = (lo - o.y) / d.y; wallNormal = {0, 1}; }
	tWall = std::max(0.0, tWall);

	const double tEnd = hit >= 0 && tHit < tWall ? tHit : tWall;
	const Vec2 end = o + d * tEnd;
	const float dot = std::max(1.5f, L_.u * 0.28f);
	const double spacing = std::max(0.02, 2.2 * L_.u / L_.scale);
	for (double t = kBallR * 1.6; t < tEnd - kBallR * 0.8; t += spacing) {
		const SDL_FPoint s = L_.toScreen(o + d * t);
		p.circle(s.x, s.y, dot, theme_.aim);
	}
	const SDL_FPoint e = L_.toScreen(end);
	const float lw = std::max(1.5f, L_.u * 0.3f);
	if (hit >= 0 && tHit < tWall) {
		p.ring(e.x, e.y, L_.px(kBallR), lw, theme_.ghost);
		const Vec2 n = (game_.phys.balls[hit].pos - end).norm();
		const double cut = std::max(0.0, d.dot(n));
		const SDL_FPoint b0 = L_.toScreen(game_.phys.balls[hit].pos);
		const SDL_FPoint b1 = L_.toScreen(game_.phys.balls[hit].pos + n * (0.08 + 0.30 * cut));
		p.line(b0.x, b0.y, b1.x, b1.y, lw, theme_.aim);
		const Vec2 tangent = d - n * d.dot(n);
		if (tangent.len() > 0.02) {
			const SDL_FPoint t1 = L_.toScreen(end + tangent.norm() * (0.05 + 0.20 * tangent.len()));
			p.line(e.x, e.y, t1.x, t1.y, lw * 0.8f, withAlpha(theme_.aim, 110));
		}
	} else {
		const Vec2 r = d - wallNormal * (2 * d.dot(wallNormal));
		const SDL_FPoint r1 = L_.toScreen(end + r * 0.22);
		p.ring(e.x, e.y, L_.px(kBallR), lw, withAlpha(theme_.ghost, 90));
		p.line(e.x, e.y, r1.x, r1.y, lw * 0.8f, withAlpha(theme_.aim, 110));
	}
}

void App::drawCue()
{
	Painter &p = *paint_;
	const Vec2 c = cuePos();
	const Vec2 d{std::cos(aim_), std::sin(aim_)};
	const Vec2 side = d.perp();
	const double pull = kBallR + 0.012 + 0.03 + power_ * 0.24;
	const double length = 1.45;
	struct Part {
		double s0, s1;
		SDL_Color col;
	};
	const Part parts[] = {
		{0.000, 0.008, {70, 120, 190, 255}},   // tip
		{0.008, 0.030, {236, 230, 214, 255}},  // ferrule
		{0.030, 0.840, {222, 190, 136, 255}},  // maple shaft
		{0.840, 0.990, {110, 52, 26, 255}},    // butt
		{0.990, 1.250, {26, 26, 30, 255}},     // wrap
		{1.250, 1.450, {110, 52, 26, 255}},    // butt end
	};
	auto halfWidth = [&](double s) { return 0.0062 + (0.0140 - 0.0062) * (s / length); };
	auto at = [&](double s, double w, Vec2 off = {}) { return L_.toScreen(c - d * (pull + s) + side * w + off); };

	// Shadow on the cloth.
	const Vec2 sh{0.010, 0.016};
	p.quad(at(0, halfWidth(0), sh), at(0, -halfWidth(0), sh), at(length, -halfWidth(length), sh),
	       at(length, halfWidth(length), sh), {0, 0, 0, 70}, {0, 0, 0, 70}, {0, 0, 0, 40}, {0, 0, 0, 40});

	// Each part as two half-width strips, lit in the middle, for a round look.
	for (const Part &part : parts) {
		const SDL_Color edge = mix(part.col, {0, 0, 0, 255}, 0.45f);
		const SDL_Color mid = mix(part.col, {255, 255, 255, 255}, 0.18f);
		const double w0 = halfWidth(part.s0), w1 = halfWidth(part.s1);
		p.quad(at(part.s0, w0), at(part.s0, 0), at(part.s1, 0), at(part.s1, w1), edge, mid, mid, edge);
		p.quad(at(part.s0, 0), at(part.s0, -w0), at(part.s1, -w1), at(part.s1, 0), mid, edge, edge, mid);
	}
}

void App::drawHud()
{
	Painter &p = *paint_;
	const float u = L_.u;
	for (int pl = 0; pl < 2; ++pl) {
		const SDL_FRect &r = L_.panel[pl];
		const bool active = game_.current == pl && !game_.over;
		if (active) p.roundedRect(r.x - 0.4f * u, r.y - 0.4f * u, r.w + 0.8f * u, r.h + 0.8f * u, 2.4f * u, theme_.accent);
		p.roundedRect(r.x, r.y, r.w, r.h, 2 * u, active ? theme_.panelActive : theme_.panel);
		p.text(game_.names[pl], r.x + r.w / 2, r.y + 1.6f * u, 0.62f * u, active ? theme_.text : theme_.textDim, Align::Center);

		const Group g = game_.group[pl];
		const float iconY = r.y + r.h - 3.4f * u;
		if (g == Group::None) {
			p.text(game_.breakShot ? "BREAK" : "OPEN TABLE", r.x + r.w / 2, iconY - 1.2f * u, 0.38f * u, theme_.textDim,
			       Align::Center);
			continue;
		}
		const int iconR = (int)std::lround(1.75f * u);
		SDL_Texture *tex[8];
		bool down[8];
		int n = 0;
		for (int b = 1; b < kBallCount; ++b) {
			if (groupOf(b) != g) continue;
			tex[n] = sprites_->icon(b, iconR);
			down[n] = !game_.phys.balls[b].onTable;
			++n;
		}
		if (game_.groupCleared(pl)) {
			n = 0;
			tex[n] = sprites_->icon(8, iconR);
			down[n++] = false;
		}
		const float step = 2 * iconR + 0.55f * u;
		const float size = 2.f * iconR + 4;
		float x = r.x + r.w / 2 - step * (n - 1) / 2;
		for (int k = 0; k < n; ++k, x += step) p.texture(tex[k], x - size / 2, iconY - size / 2, size, size, down[k] ? 0.22f : 1.f);
	}

	const SDL_FRect &b = L_.newButton;
	const bool confirm = nowSeconds() < newConfirmUntil_;
	p.roundedRect(b.x, b.y, b.w, b.h, 1.6f * u, confirm ? theme_.accent : theme_.panel);
	const SDL_Color tc = confirm ? theme_.background : theme_.textDim;
	// Two lines of 7-pixel text, 0.38u per pixel, centred on the button.
	const float lineTop = b.y + b.h / 2 - 3.0f * u, line2Top = b.y + b.h / 2 + 0.35f * u;
	p.text(confirm ? "TAP" : "NEW", b.x + b.w / 2, lineTop, 0.38f * u, tc, Align::Center);
	p.text(confirm ? "AGAIN" : "GAME", b.x + b.w / 2, line2Top, 0.38f * u, tc, Align::Center);
}

// The start menu: the game, then the opponent. Buttons in the same style as NEW GAME.
void App::drawMenu()
{
	Painter &p = *paint_;
	const float u = L_.u;
	const float cx = L_.w / 2.f;
	// 1u per font pixel: "KISS SHOT" is 9 glyphs, 54% of the screen wide.
	p.text("KISS SHOT", cx, 12.0f * u, 1.0f * u, theme_.text, Align::Center);

	const float bw = 78.0f * u, bh = 9.0f * u;
	const float bx = cx - bw / 2;
	if (screen_ == Screen::Opponents) {
		menuBtn_[0] = {bx, 42.0f * u, bw, bh};
		menuBtn_[1] = {bx, 54.0f * u, bw, bh};
		menuBtn_[2] = {bx, 66.0f * u, bw, bh};
		menuBtn_[3] = {};
		menuButton(menuBtn_[0], "TWO PLAYERS");
		menuButton(menuBtn_[1], "VS COMPUTER");
		menuButton(menuBtn_[2], "COMPUTER VS COMPUTER");
		return;
	}
	p.text(mode_ == Mode::ComputerVsComputer ? "COMPUTER VS COMPUTER" : "VS COMPUTER", cx, 22.0f * u, (mode_ == Mode::ComputerVsComputer ? 0.55f : 0.7f) * u, theme_.text, Align::Center);
	// Four levels on the same 12u pitch end at 87u, well inside a portrait screen.
	for (int i = 0; i < kBotLevels; ++i) {
		menuBtn_[i] = {bx, (42.0f + 12.0f * i) * u, bw, bh};
		menuButton(menuBtn_[i], kLevelName[i]);
	}
}

void App::menuButton(const SDL_FRect &b, const char *label)
{
	Painter &p = *paint_;
	const float u = L_.u;
	p.roundedRect(b.x, b.y, b.w, b.h, 1.6f * u, theme_.panelActive);
	const float px = 0.55f * u;
	p.text(label, b.x + b.w / 2, b.y + b.h / 2 - 3.5f * px, px, theme_.text, Align::Center);
}

void App::drawBottom(double now)
{
	Painter &p = *paint_;
	const float u = L_.u;
	// One short line; whose turn it is shows in the score panels.
	std::string status = game_.over ? ""
	                     : game_.shotInProgress() ? ""
	                     : botTurn() ? (botPhase_ == BotPhase::Thinking || botPhase_ == BotPhase::Idle ? "THINKING" : "COMPUTER AIMS")
	                     : game_.ballInHand ? "BALL IN HAND: DRAG THE CUE BALL"
	                                        : "DRAG TO AIM, SWIPE THE BAR";
	// The dots are drawn in a fixed-width slot so the text doesn't shift.
	if (status == "THINKING") {
		const float w = p.textWidth("THINKING...", 0.4f * u);
		p.text(status + std::string((size_t)(1 + (int)(now * 3) % 3), '.'), L_.w / 2.f - w / 2, L_.bottom.y + 2.2f * u,
		       0.4f * u, theme_.textDim, Align::Left);
	} else {
		p.text(status, L_.w / 2.f, L_.bottom.y + 2.2f * u, 0.4f * u, theme_.textDim, Align::Center);
	}

	const SDL_FRect &bar = L_.bar;
	p.roundedRect(bar.x, bar.y, bar.w, bar.h, bar.h / 2, theme_.panel);
	if (power_ > 0) {
		const float w = std::max(bar.h, bar.w * (float)power_);
		const SDL_Color hot = mix(mix({70, 200, 110, 255}, {250, 210, 60, 255}, (float)power_ * 2),
		                          {236, 60, 60, 255}, (float)power_ * 2 - 1);
		p.roundedRect(bar.x, bar.y, w, bar.h, bar.h / 2, hot);
	}
	char pct[16];
	std::snprintf(pct, sizeof pct, "%d%%", (int)std::lround(power_ * 100));
	const float textTop = bar.y + bar.h / 2 - 1.4f * u;  // 7 pixels of 0.4u
	if (drag_ == Drag::Power) p.text(pct, bar.x + bar.w / 2, textTop, 0.4f * u, theme_.text, Align::Center);
	else p.text("POWER", bar.x + bar.w / 2, textTop, 0.4f * u, theme_.textDim, Align::Center);

	// Spin control: the cue ball seen from the shooter, the red dot where the tip hits it.
	const SDL_FPoint c = L_.spinCenter;
	const float r = L_.spinRadius;
	p.circle(c.x, c.y, r + 0.3f * u, theme_.panel);
	p.circle(c.x, c.y, r, {246, 244, 236, 255});
	const SDL_Color cross{150, 150, 150, 255};
	p.line(c.x - r * 0.35f, c.y, c.x + r * 0.35f, c.y, std::max(1.f, 0.15f * u), cross);
	p.line(c.x, c.y - r * 0.35f, c.x, c.y + r * 0.35f, std::max(1.f, 0.15f * u), cross);
	p.circle(c.x + (float)spinX_ * r * 0.8f, c.y - (float)spinY_ * r * 0.8f, 0.9f * u, {200, 32, 44, 255});
}

void App::drawBanner(double now)
{
	const double age = now - bannerTime_;
	if (!game_.over && age > 3.0) return;
	const float alpha = game_.over ? 1.f : (float)std::clamp((3.0 - age) / 0.4, 0.0, 1.0);
	Painter &p = *paint_;
	const float u = L_.u;
	const float w = L_.px(kTableW) * 0.9f;
	const float x = L_.ox + L_.px(kTableW) / 2;
	const float y = L_.oy + L_.px(kTableL) * 0.5f;
	const float px = (game_.over ? 0.65f : 0.5f) * u;
	// Measure first by drawing transparent, then draw the box and the text.
	const float textH = p.textWrapped(banner_, x, -10000, px, w - 4 * u, {0, 0, 0, 0});
	const float h = textH + 4 * u + (game_.over ? 4 * u : 0);
	p.roundedRect(x - w / 2, y - h / 2, w, h, 2 * u, withAlpha(theme_.background, (int)(215 * alpha)));
	p.textWrapped(banner_, x, y - h / 2 + 2 * u, px, w - 4 * u, withAlpha(theme_.text, (int)(255 * alpha)));
	if (game_.over) p.text("TAP TO PLAY AGAIN", x, y + h / 2 - 3.6f * u, 0.4f * u, theme_.accent, Align::Center);
}

void App::draw(double now, double dt)
{
	if (game_.messageSerial != seenSerial_) {
		seenSerial_ = game_.messageSerial;
		banner_ = game_.message;
		bannerTime_ = now;
	}
	const SDL_Color bg = theme_.background;
	SDL_SetRenderDrawColor(renderer_, bg.r, bg.g, bg.b, 255);
	SDL_RenderClear(renderer_);
	if (screen_ != Screen::Play) {
		drawMenu();
		SDL_RenderPresent(renderer_);
		return;
	}
	sprites_->update(game_.phys, std::min(dt, 0.05));
	drawTable();
	drawBalls(now);
	const bool aiming = !game_.shotInProgress() && !game_.over && drag_ != Drag::Place;
	if (aiming) {
		drawGuide();
		// Keep the cue on the table so it never covers the score panels or the power bar.
		const SDL_FPoint t0 = L_.toScreen({-kRailOuter, -kRailOuter});
		const SDL_Rect clip = {(int)t0.x, (int)t0.y, (int)L_.px(kTableW + 2 * kRailOuter),
		                       (int)L_.px(kTableL + 2 * kRailOuter)};
		SDL_RenderSetClipRect(renderer_, &clip);
		drawCue();
		SDL_RenderSetClipRect(renderer_, nullptr);
	}
	drawHud();
	drawBottom(now);
	drawBanner(now);
	SDL_RenderPresent(renderer_);
}

int App::run()
{
	if (!initVideo()) return 1;
	{
		// Textures must be freed before the renderer that owns them.
		Painter painter(renderer_);
		BallSprites sprites(renderer_, theme_);
		paint_ = &painter;
		sprites_ = &sprites;
		loop();
		if (felt_) SDL_DestroyTexture(felt_);
		felt_ = nullptr;
		paint_ = nullptr;
		sprites_ = nullptr;
	}
	audio_.shutdown();
	SDL_DestroyRenderer(renderer_);
	SDL_DestroyWindow(window_);
	SDL_Quit();
	return 0;
}

void App::loop()
{
	audio_.init();
	mce_.init();
	relayout();
	// KS_AUTOSTART skips the menu: "two", "bot-easy"/"bot-normal"/"bot-hard"/"bot-expert" or
	// "cvc-easy"/"cvc-normal"/"cvc-hard"/"cvc-expert".
	if (const char *a = std::getenv("KS_AUTOSTART")) {
		if (std::strcmp(a, "two") == 0) {
			mode_ = Mode::TwoPlayers;
			startGame();
		} else {
			for (int i = 0; i < kBotLevels; ++i) {
				const bool vs = std::strcmp(a, kLevelStart[i]) == 0;
				const bool cvc = std::strcmp(a, kComputerMatchStart[i]) == 0;
				if (!vs && !cvc) continue;
				mode_ = cvc ? Mode::ComputerVsComputer : Mode::VsComputer;
				botLevel_ = i;
				startGame();
				break;
			}
		}
	}
	if (const char *t = std::getenv("KS_TEST_SHOT")) testShot_ = t;  // e.g. "SHOT 0 0 0 -1.5708 1"
	// KS_TEST_SPIN="x y [angle]" sets the spin control (and aim) on the human's next turn, for screenshots.
	if (const char *t = std::getenv("KS_TEST_SPIN")) testSpin_ = t;
	const bool showFps = std::getenv("KS_FPS") != nullptr;

	startTime_ = nowSeconds();
	double last = startTime_, fpsSince = startTime_;
	int frames = 0;
	while (running_) {
		SDL_Event e;
		mce_.poll();
		if (paused_ || mce_.screenHidden()) {
			// Nobody sees the game: no drawing, no physics, no audio and no bot search.
			const double since = nowSeconds();
			if (botPhase_ == BotPhase::Thinking) {
				joinBot();
				botPhase_ = BotPhase::Idle;  // thinks again on resume; the game state is unchanged
			}
			audio_.setPaused(true);
			std::fprintf(stderr, "[kiss-shot] paused (sdl %d, screen hidden %d)\n", (int)paused_,
			             (int)mce_.screenHidden());
			while (running_ && (paused_ || mce_.screenHidden())) {
				// Wakes a few times a second to look at the D-Bus; SDL events end the wait at once.
				if (SDL_WaitEventTimeout(&e, 250)) handleEvent(e);
				mce_.poll();
			}
			audio_.setPaused(false);
			last = nowSeconds();
			shiftClocks(last - since);
			accum_ = 0;
			std::fprintf(stderr, "[kiss-shot] resumed after %.1f s\n", last - since);
			continue;
		}
		while (SDL_PollEvent(&e)) handleEvent(e);
		const double now = nowSeconds();
		const double dt = now - last;
		last = now;

		if (screen_ == Screen::Play && !testShot_.empty() && now - startTime_ > 2.0) {
			Shot s;
			if (Shot::parse(testShot_, s)) {
				aim_ = s.angle;
				if (game_.ballInHand && !s.placeCue) {
					s.placeCue = true;
					s.cuePos = place_;
				}
				std::fprintf(stderr, "[kiss-shot] test shot %s: %s\n", s.serialize().c_str(),
				             game_.takeShot(s) ? "taken" : "rejected");
				audio_.play(Sound::Cue, 0.25f + 0.75f * (float)s.power);
			}
			testShot_.clear();
		}

		if (screen_ == Screen::Play && !testSpin_.empty() && testShot_.empty() && !botTurn() &&
		    !game_.shotInProgress() && !game_.over) {
			double sx = 0, sy = 0, a = aim_;
			if (std::sscanf(testSpin_.c_str(), "%lf %lf %lf", &sx, &sy, &a) >= 2) {
				spinX_ = sx;
				spinY_ = sy;
				aim_ = a;
			}
			testSpin_.clear();
		}

		botTick(now);
		advance(dt);
		draw(now, dt);
		++frames;
		if (showFps && now - fpsSince >= 5) {
			std::fprintf(stderr, "[kiss-shot] %.1f fps\n", frames / (now - fpsSince));
			frames = 0;
			fpsSince = now;
		}
	}
}

} // namespace
} // namespace ks

int main(int, char **)
{
#if defined(__aarch64__)
	{
		void *tp = nullptr;
		asm volatile("mrs %0, tpidr_el0" : "=r"(tp));
		const long off = (long)((const char *)&ks_bionic_tls_reserve - (const char *)tp);
		if (off < 64)
			std::fprintf(stderr, "[kiss-shot] warning: executable TLS starts at TP+%ld, overlapping the bionic TLS "
			                     "slots used by libhybris GL drivers; expect a crash in SDL_CreateRenderer\n",
			             off);
		ks_bionic_tls_reserve = 1;
	}
#endif
	setvbuf(stderr, nullptr, _IONBF, 0);
	ks::App app;
	return app.run();
}
