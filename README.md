# Kiss Shot

8-ball pool for Sailfish OS, written in C++20 on plain SDL2 with OpenGL ES. All graphics and sounds
are generated in code, and the physics is our own.

- Two players on one phone
- Play against the computer (easy, normal, hard, expert)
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

The sound effects are recordings of real billiard balls by other authors, under CC0 or
CC BY licences; see [sounds/CREDITS.txt](sounds/CREDITS.txt).

## License

[PolyForm Noncommercial 1.0.0](LICENSE.md). Free for noncommercial use.
