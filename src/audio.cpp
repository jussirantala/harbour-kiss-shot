#include "audio.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace ks {

namespace {

constexpr float kTwoPi = 6.2831853f;

float noiseSample(uint32_t &s)
{
	s ^= s << 13;
	s ^= s >> 17;
	s ^= s << 5;
	return (float)(s & 0xFFFF) / 32768.f - 1.f;
}

} // namespace

bool Audio::init()
{
	// Sailfish's PulseAudio policy only applies the system volume to streams with a known role.
	setenv("PULSE_PROP_media.role", "x-maemo", 0);
	setenv("PULSE_PROP_application.name", "Kiss Shot", 0);
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
		std::fprintf(stderr, "[kiss-shot] audio unavailable: %s\n", SDL_GetError());
		return false;
	}
	SDL_AudioSpec want{}, have{};
	want.freq = 48000;
	want.format = AUDIO_F32SYS;
	want.channels = 1;
	want.samples = 512;
	want.callback = &Audio::callback;
	want.userdata = this;
	dev_ = SDL_OpenAudioDevice(nullptr, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
	if (!dev_) {
		std::fprintf(stderr, "[kiss-shot] no audio device: %s\n", SDL_GetError());
		return false;
	}
	rate_ = have.freq;
	SDL_PauseAudioDevice(dev_, 0);
	return true;
}

void Audio::shutdown()
{
	if (dev_) SDL_CloseAudioDevice(dev_);
	dev_ = 0;
}

void Audio::setPaused(bool paused)
{
	if (dev_) SDL_PauseAudioDevice(dev_, paused ? 1 : 0);
}

void Audio::start(Sound s, float amp, float delay)
{
	Voice *slot = nullptr;
	for (Voice &v : voices_) {
		if (!v.active) { slot = &v; break; }
	}
	if (!slot) {
		// Steal the quietest voice.
		slot = &voices_[0];
		for (Voice &v : voices_) {
			if (v.amp < slot->amp) slot = &v;
		}
	}
	rng_ = rng_ * 1664525u + 1013904223u;
	Voice v;
	v.active = true;
	v.sound = s;
	v.amp = amp;
	v.delay = delay;
	v.noise = rng_ | 1;
	const float jitter = (float)((rng_ >> 8) & 0xFFFF) / 65535.f;
	switch (s) {
	case Sound::Click: v.freq = 750 + 350 * jitter; break;
	case Sound::Cushion: v.freq = 120 + 50 * jitter; break;
	case Sound::Pocket: v.freq = 80 + 20 * jitter; break;
	case Sound::Cue: v.freq = 380 + 120 * jitter; break;
	}
	*slot = v;
}

void Audio::play(Sound s, float volume)
{
	if (!dev_) return;
	volume = std::clamp(volume, 0.f, 1.f);
	if (volume < 0.02f) return;
	SDL_LockAudioDevice(dev_);
	start(s, volume, 0);
	if (s == Sound::Pocket) {
		// The ball rattling down the pocket.
		start(Sound::Click, volume * 0.35f, 0.045f);
		start(Sound::Click, volume * 0.20f, 0.110f);
	}
	SDL_UnlockAudioDevice(dev_);
}

void Audio::callback(void *self, Uint8 *stream, int len)
{
	static_cast<Audio *>(self)->mix(reinterpret_cast<float *>(stream), len / (int)sizeof(float));
}

void Audio::mix(float *out, int frames)
{
	std::fill(out, out + frames, 0.f);
	const float dt = 1.f / rate_;
	for (Voice &v : voices_) {
		if (!v.active) continue;
		for (int i = 0; i < frames; ++i) {
			if (v.delay > 0) {
				v.delay -= dt;
				continue;
			}
			const float t = v.t;
			const float n = noiseSample(v.noise);
			float s = 0;
			switch (v.sound) {
			case Sound::Click:
				// Short, dull knock: damped low-mid body, an inharmonic partial, a thump and
				// low-passed noise. No long ringing (that is what made it sound like glass).
				v.lp += (n - v.lp) * 0.35f;
				s = std::sin(kTwoPi * v.freq * t) * std::exp(-t / 0.0045f) * 0.45f +
				    std::sin(kTwoPi * v.freq * 1.48f * t) * std::exp(-t / 0.0025f) * 0.20f +
				    std::sin(kTwoPi * 220.f * t) * std::exp(-t / 0.006f) * 0.30f + v.lp * std::exp(-t / 0.003f) * 0.70f;
				break;
			case Sound::Cushion:
				v.lp += (n - v.lp) * 0.08f;
				s = std::sin(kTwoPi * v.freq * t) * std::exp(-t / 0.045f) * 0.8f + v.lp * std::exp(-t / 0.012f) * 0.9f;
				break;
			case Sound::Pocket:
				v.lp += (n - v.lp) * 0.05f;
				s = std::sin(kTwoPi * v.freq * t) * std::exp(-t / 0.11f) * 0.9f +
				    std::sin(kTwoPi * v.freq * 2.1f * t) * std::exp(-t / 0.05f) * 0.4f + v.lp * std::exp(-t / 0.03f);
				break;
			case Sound::Cue:
				v.lp += (n - v.lp) * 0.25f;
				s = std::sin(kTwoPi * v.freq * t) * std::exp(-t / 0.006f) * 0.6f + v.lp * std::exp(-t / 0.004f) * 0.7f;
				break;
			}
			out[i] += s * v.amp * 0.45f;
			v.t += dt;
		}
		if (v.t > 0.6f) v.active = false;
	}
	for (int i = 0; i < frames; ++i) out[i] = std::tanh(out[i]);
}

} // namespace ks
