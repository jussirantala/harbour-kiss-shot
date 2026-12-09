// Loads the sound recordings the same way the game does (no audio device needed) and
// prints what was found. Exit status 1 if any sound has no recording.
#include "audio.h"

#include <cstdio>

int main()
{
	ks::Audio audio;
	const std::string dir = audio.loadClips(48000);
	if (dir.empty()) {
		std::printf("no sound files found\n");
		return 1;
	}
	std::printf("sounds from %s\n", dir.c_str());
	const char *const names[ks::kSoundCount] = {"click", "cushion", "pocket", "cue", "break"};
	int missing = 0;
	for (int s = 0; s < ks::kSoundCount; ++s) {
		const int n = audio.clipCount((ks::Sound)s);
		std::printf("%-8s %d clips:", names[s], n);
		for (int i = 0; i < n; ++i) std::printf(" %.3fs", audio.clipSeconds((ks::Sound)s, i));
		std::printf("\n");
		if (n == 0) ++missing;
	}
	return missing ? 1 : 0;
}
