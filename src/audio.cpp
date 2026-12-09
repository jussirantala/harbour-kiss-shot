#include "audio.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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

// File name stem of each sound's recordings: sounds/<stem>1.wav, <stem>2.wav, ...
const char *const kClipStem[kSoundCount] = {"click", "cushion", "pocket", "cue", "break"};
constexpr int kMaxClipsPerSound = 8;

// Clicks and cushion hits are picked by hit strength (soft clips for soft hits); the others
// are picked at random.
bool pickedByStrength(Sound s) { return s == Sound::Click || s == Sound::Cushion; }

// Reads one WAV file and converts it to mono float at `rate`. Empty on failure.
std::vector<float> loadWav(const std::string &path, int rate)
{
	SDL_AudioSpec spec{};
	Uint8 *buf = nullptr;
	Uint32 len = 0;
	if (!SDL_LoadWAV(path.c_str(), &spec, &buf, &len)) return {};
	std::vector<float> out;
	SDL_AudioCVT cvt;
	const int need = SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_F32SYS, 1, rate);
	if (need == 0 && spec.format == AUDIO_F32SYS) {
		out.resize(len / sizeof(float));
		std::memcpy(out.data(), buf, out.size() * sizeof(float));
	} else if (need > 0) {
		cvt.len = (int)len;
		cvt.buf = static_cast<Uint8 *>(SDL_malloc((size_t)len * (size_t)cvt.len_mult));
		if (cvt.buf) {
			std::memcpy(cvt.buf, buf, len);
			if (SDL_ConvertAudio(&cvt) == 0) {
				out.resize((size_t)cvt.len_cvt / sizeof(float));
				std::memcpy(out.data(), cvt.buf, out.size() * sizeof(float));
			}
			SDL_free(cvt.buf);
		}
	}
	SDL_FreeWAV(buf);
	return out;
}

} // namespace

std::string Audio::loadClips(int rate)
{
	// Installed: <prefix>/bin/../share/harbour-kiss-shot/sounds. In a build tree inside the
	// source tree (build/, build-test/): <source>/sounds.
	char *base = SDL_GetBasePath();
	const std::string exeDir = base ? base : "./";
	SDL_free(base);
	const std::string dirs[] = {exeDir + "../share/harbour-kiss-shot/sounds/", exeDir + "../sounds/",
	                            exeDir + "sounds/"};
	for (const std::string &dir : dirs) {
		bool any = false;
		for (int s = 0; s < kSoundCount; ++s) {
			clips_[s].clear();
			for (int i = 1; i <= kMaxClipsPerSound; ++i) {
				Clip clip;
				clip.samples = loadWav(dir + kClipStem[s] + std::to_string(i) + ".wav", rate);
				if (clip.samples.empty()) break;
				clip.seconds = (float)clip.samples.size() / (float)rate;
				const size_t n = std::min(clip.samples.size(), (size_t)(rate * 0.03f));
				double total = 1e-9, diff = 0;
				for (size_t k = 1; k < n; ++k) {
					const double x = clip.samples[k], d = x - clip.samples[k - 1];
					total += x * x;
					diff += d * d;
				}
				clip.hardness = (float)(diff / total);
				clips_[s].push_back(std::move(clip));
				any = true;
			}
			std::stable_sort(clips_[s].begin(), clips_[s].end(),
			                 [](const Clip &a, const Clip &b) { return a.hardness < b.hardness; });
		}
		if (any) return dir;
	}
	for (auto &list : clips_) list.clear();
	return {};
}

float Audio::random01()
{
	rng_ = rng_ * 1664525u + 1013904223u;
	return (float)((rng_ >> 8) & 0xFFFF) / 65535.f;
}

bool Audio::startClip(Sound s, float volume)
{
	const std::vector<Clip> &list = clips_[(int)s];
	if (list.empty()) return false;
	const int n = (int)list.size();
	int idx;
	if (pickedByStrength(s) && n > 1) {
		// Aim at the clip matching the strength, then wander one step either way so that
		// repeated hits differ.
		const int centre = (int)std::lround(volume * (float)(n - 1));
		idx = std::clamp(centre + (int)(random01() * 3.f) - 1, 0, n - 1);
	} else {
		idx = std::min((int)(random01() * (float)n), n - 1);
	}
	Voice *slot = nullptr;
	for (Voice &v : voices_) {
		if (!v.active) { slot = &v; break; }
	}
	if (!slot) {
		slot = &voices_[0];
		for (Voice &v : voices_) {
			if (v.amp < slot->amp) slot = &v;
		}
	}
	Voice v;
	v.active = true;
	v.sound = s;
	v.clip = &list[idx];
	v.step = 0.94f + 0.12f * random01();  // slight pitch change
	v.amp = std::pow(volume, 0.8f) * 0.9f;
	*slot = v;
	return true;
}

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
	const std::string dir = loadClips(rate_);
	if (dir.empty()) std::fprintf(stderr, "[kiss-shot] sound files not found, using synthesised sounds\n");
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
	case Sound::Click: v.freq = 2200 + 600 * jitter; break;
	case Sound::Cushion: v.freq = 200 + 100 * jitter; break;
	case Sound::Pocket: v.freq = 80 + 20 * jitter; break;
	case Sound::Cue:
	case Sound::Break: v.freq = 380 + 120 * jitter; break;
	}
	*slot = v;
}

void Audio::play(Sound s, float volume)
{
	if (!dev_) return;
	volume = std::clamp(volume, 0.f, 1.f);
	if (volume < 0.02f) return;
	SDL_LockAudioDevice(dev_);
	if (startClip(s, volume)) {
		SDL_UnlockAudioDevice(dev_);
		return;
	}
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
		if (v.clip) {
			const std::vector<float> &data = v.clip->samples;
			const float last = (float)data.size() - 1.f;
			for (int i = 0; i < frames; ++i) {
				if (v.pos >= last) {
					v.active = false;
					break;
				}
				const int k = (int)v.pos;
				const float frac = v.pos - (float)k;
				out[i] += (data[k] + (data[k + 1] - data[k]) * frac) * v.amp;
				v.pos += v.step;
			}
			continue;
		}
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
				// Real ball-ball clacks are a few milliseconds of broadband noise followed by a
				// damped body around 2-3 kHz (measured on the recordings in sounds/), not a ring.
				v.lp += (n - v.lp) * 0.6f;
				s = v.lp * std::exp(-t / 0.0025f) * 0.8f + std::sin(kTwoPi * v.freq * t) * std::exp(-t / 0.008f) * 0.5f +
				    std::sin(kTwoPi * v.freq * 0.5f * t) * std::exp(-t / 0.015f) * 0.3f;
				break;
			case Sound::Cushion:
				// Ball on a cloth-covered rubber rail: a soft, dull thump (damped low sine gliding
				// down, a little cloth body at twice its pitch, low-passed noise), 2 ms attack,
				// nothing sharp. Same recipe as tools/make-cushion.py, which makes the sound files.
				v.lp += (n - v.lp) * 0.05f;
				s = (std::sin(kTwoPi * v.freq * (0.75f + 0.25f * std::exp(-t / 0.03f)) * t) * std::exp(-t / 0.03f) +
				     0.35f * std::sin(kTwoPi * 2 * v.freq * 0.8f * t) * std::exp(-t / 0.014f) +
				     2.5f * v.lp * std::exp(-t / 0.012f)) *
				    (0.5f - 0.5f * std::cos(0.5f * kTwoPi * std::min(1.f, t / 0.002f)));
				break;
			case Sound::Pocket:
				v.lp += (n - v.lp) * 0.05f;
				s = std::sin(kTwoPi * v.freq * t) * std::exp(-t / 0.11f) * 0.9f +
				    std::sin(kTwoPi * v.freq * 2.1f * t) * std::exp(-t / 0.05f) * 0.4f + v.lp * std::exp(-t / 0.03f);
				break;
			case Sound::Cue:
			case Sound::Break:
				v.lp += (n - v.lp) * 0.25f;
				s = std::sin(kTwoPi * v.freq * t) * std::exp(-t / 0.006f) * 0.6f + v.lp * std::exp(-t / 0.004f) * 0.7f;
				break;
			}
			out[i] += s * v.amp * 0.45f;
			v.t += dt;
		}
		if (v.t > 0.6f) v.active = false;
	}
	// Transparent below 0.8, soft limiting above.
	for (int i = 0; i < frames; ++i) {
		const float a = std::fabs(out[i]);
		if (a > 0.8f) out[i] = std::copysign(0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f), out[i]);
	}
}

} // namespace ks
