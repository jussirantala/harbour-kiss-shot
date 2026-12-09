#pragma once

// Sound effects played through SDL's audio API (PulseAudio). They are recordings of real
// billiard balls (sounds/*.wav, see sounds/CREDITS.txt); if those files cannot be found
// the sounds are synthesised in code instead.

#include <SDL2/SDL.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ks {

enum class Sound { Click, Cushion, Pocket, Cue, Break };
constexpr int kSoundCount = 5;

class Audio {
public:
	bool init();
	void shutdown();
	void setPaused(bool paused);
	// volume 0..1
	void play(Sound s, float volume);

	// Loads the recordings, converted to mono float at `rate`. Called by init(); public so
	// that the sound check can run without an audio device. Returns the directory the files
	// came from, or an empty string when none were found (then the synthesised fallback is used).
	std::string loadClips(int rate);
	int clipCount(Sound s) const { return (int)clips_[(int)s].size(); }
	float clipSeconds(Sound s, int i) const { return clips_[(int)s][i].seconds; }

private:
	struct Clip {
		std::vector<float> samples;
		float seconds = 0;
		float hardness = 0;  // share of high-frequency energy at the start; clips are kept soft to hard
	};
	struct Voice {
		bool active = false;
		Sound sound = Sound::Click;
		const Clip *clip = nullptr;  // null: synthesised
		float pos = 0, step = 1;
		float t = 0, delay = 0, amp = 0, freq = 0;
		uint32_t noise = 1;
		float lp = 0;  // low-pass state for filtered noise
	};

	SDL_AudioDeviceID dev_ = 0;
	int rate_ = 48000;
	std::array<Voice, 32> voices_{};
	uint32_t rng_ = 0x9E3779B9u;
	std::array<std::vector<Clip>, kSoundCount> clips_;

	static void callback(void *self, Uint8 *stream, int len);
	void mix(float *out, int frames);
	void start(Sound s, float amp, float delay);
	bool startClip(Sound s, float volume);
	float random01();
};

} // namespace ks
