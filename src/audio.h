#pragma once

// Sound effects synthesised in code and played through SDL's audio API (PulseAudio).

#include <SDL2/SDL.h>

#include <array>
#include <cstdint>

namespace ks {

enum class Sound { Click, Cushion, Pocket, Cue };

class Audio {
public:
	bool init();
	void shutdown();
	void setPaused(bool paused);
	// volume 0..1
	void play(Sound s, float volume);

private:
	struct Voice {
		bool active = false;
		Sound sound = Sound::Click;
		float t = 0, delay = 0, amp = 0, freq = 0;
		uint32_t noise = 1;
		float lp = 0;  // low-pass state for filtered noise
	};

	SDL_AudioDeviceID dev_ = 0;
	int rate_ = 48000;
	std::array<Voice, 32> voices_{};
	uint32_t rng_ = 0x9E3779B9u;

	static void callback(void *self, Uint8 *stream, int len);
	void mix(float *out, int frames);
	void start(Sound s, float amp, float delay);
};

} // namespace ks
