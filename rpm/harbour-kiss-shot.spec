Name:           harbour-kiss-shot
Version:        0.1.0
Release:        1
Summary:        Kiss Shot - a simple SDL2 arcade game for Sailfish OS
License:        MIT
BuildRequires:  pkgconfig(sdl2)
Requires:       SDL2

%description
Kiss Shot is a plain SDL2 arcade game.

%build
# cmake/ninja live in ~/.local/bin, not as system packages; no %%cmake macro.
~/.local/bin/cmake -S %{_sourcedir}/.. -B build -G Ninja \
  -DCMAKE_MAKE_PROGRAM=$HOME/.local/bin/ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=%{_prefix} \
  -DKS_SELFTEST=OFF
~/.local/bin/cmake --build build

%install
DESTDIR=%{buildroot} ~/.local/bin/cmake --install build

%files
%{_bindir}/harbour-kiss-shot
%{_datadir}/applications/harbour-kiss-shot.desktop
%{_datadir}/icons/hicolor/*/apps/harbour-kiss-shot.png