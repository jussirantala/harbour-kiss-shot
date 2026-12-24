Name:           harbour-kiss-shot
Version:        0.1.5
Release:        1
Summary:        8-ball pool against a friend or the computer
URL:            https://github.com/jussirantala/harbour-kiss-shot
License:        LicenseRef-PolyForm-Noncommercial-1.0.0
BuildRequires:  cmake
BuildRequires:  pkgconfig(sdl2)
BuildRequires:  pkgconfig(SDL2_ttf)
BuildRequires:  pkgconfig(dbus-1)

# The store validator allows libdbus-1.so.3 but not its versioned symbol requirement.
%global __requires_exclude ^libdbus-1\\.so\\.3\\(LIBDBUS_1_3\\).*$

%description
Kiss Shot is an 8-ball pool game for Sailfish OS: two players on one phone, or
one player against the computer (easy, normal, hard, expert or ultra), or watch
the computer play itself. It is written
in C++20 on plain SDL2 with OpenGL ES, with our own physics; the sound effects
are recordings of real billiard balls (see /usr/share/harbour-kiss-shot/sounds/CREDITS.txt).

%build
# Under mb2 the build dir is the source tree itself, so only copy when it is not.
[ -e LICENSE.md ] || cp %{_sourcedir}/../LICENSE.md .
# On the phone cmake is pip-installed to ~/.local/bin; elsewhere use the system one.
CMAKE=$(command -v cmake || echo $HOME/.local/bin/cmake)
if command -v ninja >/dev/null 2>&1; then GEN=Ninja; else GEN="Unix Makefiles"; fi
# A fresh build tree each time: ~/rpmbuild/BUILD is shared between checkouts.
rm -rf build
"$CMAKE" -S %{_sourcedir}/.. -B build -G "$GEN" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=%{_prefix} \
  -DKS_SELFTEST=OFF
"$CMAKE" --build build

%install
CMAKE=$(command -v cmake || echo $HOME/.local/bin/cmake)
DESTDIR=%{buildroot} "$CMAKE" --install build --strip

%files
%{_bindir}/harbour-kiss-shot
%{_datadir}/applications/harbour-kiss-shot.desktop
%{_datadir}/harbour-kiss-shot/LICENSE.md
%{_datadir}/icons/hicolor/86x86/apps/harbour-kiss-shot.png
%{_datadir}/icons/hicolor/108x108/apps/harbour-kiss-shot.png
%{_datadir}/icons/hicolor/128x128/apps/harbour-kiss-shot.png
%{_datadir}/icons/hicolor/172x172/apps/harbour-kiss-shot.png
%{_datadir}/harbour-kiss-shot/sounds/click1.wav
%{_datadir}/harbour-kiss-shot/sounds/click2.wav
%{_datadir}/harbour-kiss-shot/sounds/click3.wav
%{_datadir}/harbour-kiss-shot/sounds/click4.wav
%{_datadir}/harbour-kiss-shot/sounds/click5.wav
%{_datadir}/harbour-kiss-shot/sounds/click6.wav
%{_datadir}/harbour-kiss-shot/sounds/click7.wav
%{_datadir}/harbour-kiss-shot/sounds/cushion1.wav
%{_datadir}/harbour-kiss-shot/sounds/cushion2.wav
%{_datadir}/harbour-kiss-shot/sounds/cushion3.wav
%{_datadir}/harbour-kiss-shot/sounds/cushion4.wav
%{_datadir}/harbour-kiss-shot/sounds/cue1.wav
%{_datadir}/harbour-kiss-shot/sounds/cue2.wav
%{_datadir}/harbour-kiss-shot/sounds/cue3.wav
%{_datadir}/harbour-kiss-shot/sounds/cue4.wav
%{_datadir}/harbour-kiss-shot/sounds/pocket1.wav
%{_datadir}/harbour-kiss-shot/sounds/pocket2.wav
%{_datadir}/harbour-kiss-shot/sounds/pocket3.wav
%{_datadir}/harbour-kiss-shot/sounds/pocket4.wav
%{_datadir}/harbour-kiss-shot/sounds/pocket5.wav
%{_datadir}/harbour-kiss-shot/sounds/break1.wav
%{_datadir}/harbour-kiss-shot/sounds/break2.wav
%{_datadir}/harbour-kiss-shot/sounds/CREDITS.txt
