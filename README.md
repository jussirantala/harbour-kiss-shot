# Kiss Shot

8-ball pool for Sailfish OS, written in C++20 on plain SDL2 with OpenGL ES. The graphics are drawn
in code, the sound effects are recordings of real billiard balls, and the physics (with spin) is
our own. The table is a 7-ft bar table (1.98 × 0.99 m) with 57 mm balls.

<p><img src="screenshots/levels.png" width="240" alt="Choosing the computer level"> <img src="screenshots/rack.png" width="240" alt="The rack before the break, aiming at it"> <img src="screenshots/spin.png" width="240" alt="Aiming with spin set"></p>

- Two players on one phone
- Play against the computer (easy, normal, hard, expert)
- Watch the computer play itself
- Online play is planned (relay server: `harbour-kiss-shot-server`)

## Build on the phone

```sh
python3 -m pip install --user cmake ninja      # cmake is not in the Jolla repos
export PATH=~/.local/bin:$PATH
cmake -S . -B build -G Ninja -DKS_SELFTEST=ON
cmake --build build && ./build/ks-selftest && ./build/harbour-kiss-shot
```

`KS_TOURNAMENT=1 ./build/ks-selftest` plays more hard and expert games. To measure the computer
levels against each other and against the first bot (`v1-easy`, `v1-normal`, `v1-hard`):

```sh
./build/ks-tournament 20 hard:v1-hard expert:hard   # games per match, then matches
```

RPM (BusyBox `xargs` breaks `brp-strip-static-archive`, hence the override):

```sh
rpmbuild -bb --nodeps --define "_sourcedir $(pwd)/rpm" \
  --define '__os_install_post /usr/lib/rpm/brp-compress; /usr/lib/rpm/brp-strip /usr/bin/strip' \
  --define 'debug_package %{nil}' rpm/harbour-kiss-shot.spec
```

## Sounds

The ball, cue, pocket and break sounds are recordings by other authors from freesound.org, under
CC0 or CC BY licences; see [sounds/CREDITS.txt](sounds/CREDITS.txt). The cushion thump
(`cushion1–4.wav`) is synthesised by [tools/make-cushion.py](tools/make-cushion.py), because no
clean recording of a cushion hit was found.

## License

[PolyForm Noncommercial 1.0.0](LICENSE.md). Free for noncommercial use.
