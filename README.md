# Kiss Shot

8-ball pool for Sailfish OS, written in C++20 on plain SDL2 with OpenGL ES. All graphics and sounds
are generated in code, and the physics is our own.

- Two players on one phone
- Play against the computer (easy, normal, hard)
- Online play is planned (relay server: `harbour-kiss-shot-server`)

## Build on the phone

```sh
python3 -m pip install --user cmake ninja      # cmake is not in the Jolla repos
export PATH=~/.local/bin:$PATH
cmake -S . -B build -G Ninja -DKS_SELFTEST=ON
cmake --build build && ./build/ks-selftest && ./build/harbour-kiss-shot
```

RPM: see `TECH_STACK.md`.

## License

[PolyForm Noncommercial 1.0.0](LICENSE.md). Free for noncommercial use.
