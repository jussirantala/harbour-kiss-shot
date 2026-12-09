// Display and touch-lock state from MCE, the Sailfish power daemon, over the system D-Bus.
// SDL on Sailfish reports nothing when the screen blanks or locks, so this is how the game
// learns that nobody can see it. Without libdbus (or MCE) it never reports "off".
#pragma once

namespace ks {

class MceWatch {
public:
	~MceWatch();
	// Connects and reads the current state; false when the system bus or MCE is unavailable.
	bool init();
	// Handles pending D-Bus traffic without blocking.
	void poll();
	// True while the display is off or the touch screen is locked.
	bool screenHidden() const { return displayOff_ || locked_; }

private:
	struct Impl;
	Impl *impl_ = nullptr;
	bool displayOff_ = false, locked_ = false;
};

} // namespace ks
