#!/bin/bash
# Twirl on Apple platforms, in one go (apple/CMakeLists.txt does the work).
#
#   apple/build.sh                macOS: CLAP, VST3, AUv2, installed in ~/Library/Audio/Plug-Ins,
#                                 and Twirl.app (build-mac/Twirl.app)
#   apple/build.sh --no-install   macOS, built only (build-mac/)
#   apple/build.sh --ios          iPadOS: the app with its AUv3, signed, installed on the iPad
#
# For --ios: IOS_TEAM (or TWIRL_IOS_TEAM), the Apple team that signs it, and
# IPAD, the iPad's name or UDID (xcrun devicectl list devices); without IPAD,
# or with --no-install, the app is built only (build-ios/Release-iphoneos).
# MTILT_SUITE (or MUSIC_SUITE): the suite checkout with apps/twirl (default: a
# sibling named mtilt-suite, else music-suite).
# enkerli-juce's tools/suite-build runs this for `twirl`.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
INSTALL=1; IOS=0
for a in "$@"; do
  case "$a" in
    --no-install) INSTALL=0 ;;
    --ios) IOS=1 ;;
    -h|--help) sed -n '2,14p' "$0"; exit 0 ;;
    *) echo "unknown option: $a" >&2; exit 2 ;;
  esac
done
SUITE=()
SUITE_DIR="${MTILT_SUITE:-${MUSIC_SUITE:-}}"
[ -n "$SUITE_DIR" ] && SUITE=(-DMUSIC_SUITE="$SUITE_DIR")
die() { echo "FAIL: $*" >&2; exit 1; }

# DPF and enkerli-dpf (the shared glue) are submodules, with DPF patched.
[ -f "$ROOT/dpf/distrho/DistrhoPluginMain.cpp" ] || git -C "$ROOT" submodule update --init --recursive dpf
[ -f "$ROOT/enkerli-dpf/apple/EnkerliDpf.cmake" ] || git -C "$ROOT" submodule update --init enkerli-dpf
"$ROOT/enkerli-dpf/patch-dpf.sh" "$ROOT/dpf"

if [ $IOS = 0 ]; then
  B="$ROOT/build-mac"; mkdir -p "$B"
  echo "== Twirl for macOS"
  cmake -S "$ROOT/apple" -B "$B" -DCMAKE_BUILD_TYPE=Release -DTWIRL_INSTALL=$([ $INSTALL = 1 ] && echo ON || echo OFF) \
        ${SUITE[@]+"${SUITE[@]}"} > "$B/configure.log" 2>&1 || die "configure failed (see $B/configure.log)"
  cmake --build "$B" --config Release -j "$(sysctl -n hw.ncpu)" > "$B/build.log" 2>&1 || die "build failed (see $B/build.log)"
  # The AUv2 just changed: have macOS look at it again.
  [ $INSTALL = 1 ] && { killall -9 AudioComponentRegistrar 2>/dev/null || true; echo "  installed Twirl.clap, Twirl.vst3, Twirl.component"; }
  APP="$(find "$B" -maxdepth 3 -name Twirl.app -not -path '*/CMakeFiles/*' | head -1)"
  [ -n "$APP" ] && echo "  built: $APP"
  exit 0
fi

TEAM="${IOS_TEAM:-${TWIRL_IOS_TEAM:-}}"
[ -n "$TEAM" ] || die "--ios needs IOS_TEAM (the Apple team that signs the app)"
B="$ROOT/build-ios"; mkdir -p "$B"
echo "== Twirl for iPadOS (team $TEAM)"
cmake -S "$ROOT/apple" -B "$B" -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DTWIRL_IOS_TEAM="$TEAM" \
      ${SUITE[@]+"${SUITE[@]}"} > "$B/configure.log" 2>&1 || die "configure failed (see $B/configure.log)"
xcodebuild -project "$B/Twirl.xcodeproj" -target twirl_ios_host -configuration Release -sdk iphoneos \
           -allowProvisioningUpdates DEVELOPMENT_TEAM="$TEAM" > "$B/build.log" 2>&1 || die "xcodebuild failed (see $B/build.log)"
APP="$B/Release-iphoneos/Twirl.app"
[ -d "$APP/PlugIns/Twirl.appex" ] || die "no Twirl.app with its AUv3 in $B/Release-iphoneos"
if [ $INSTALL = 1 ] && [ -n "${IPAD:-}" ]; then
  echo "  installing Twirl.app on $IPAD"
  xcrun devicectl device install app --device "$IPAD" "$APP" 2>&1 | grep -E "App installed|rejecting|ERROR" || true
  xcrun devicectl device info apps --device "$IPAD" --bundle-id com.enkerli.twirl 2>/dev/null | grep -q com.enkerli.twirl \
    || die "Twirl.app is not on $IPAD (an install signed by another team is the usual cause)"
else
  echo "  built: $APP"
fi
