#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 ]]; then
  echo "Użycie: ./apply.sh <ścieżka_do_chromium/src> [linux|win|android]"
  exit 1
fi

TARGET_SRC="$(realpath "$1")"
PLATFORM="${2:-linux}"
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ ! -f "$TARGET_SRC/chrome/VERSION" ]]; then
  echo "Błąd: $TARGET_SRC nie zawiera pliku chrome/VERSION."
  exit 1
fi

echo "[1/2] Kopiowanie zmodyfikowanych plików i ikon Palmium do $TARGET_SRC..."
cp -rf "$DIR/src/." "$TARGET_SRC/"

echo "[2/2] Konfiguracja args.gn ($PLATFORM)..."
if [[ "$PLATFORM" == "win" ]]; then
  mkdir -p "$TARGET_SRC/out/WinRelease"
  cp "$DIR/configs/win-x64.args.gn" "$TARGET_SRC/out/WinRelease/args.gn"
  echo "Gotowe! Uruchom: cd \"$TARGET_SRC\" && DEPOT_TOOLS_WIN_TOOLCHAIN=1 gn gen out/WinRelease && DEPOT_TOOLS_WIN_TOOLCHAIN=1 autoninja -j 4 -C out/WinRelease mini_installer"
elif [[ "$PLATFORM" == "android" ]]; then
  mkdir -p "$TARGET_SRC/out/Android"
  cp "$DIR/configs/android-arm64.args.gn" "$TARGET_SRC/out/Android/args.gn"
  echo "Gotowe! Uruchom: cd \"$TARGET_SRC\" && gn gen out/Android && autoninja -j 4 -C out/Android chrome_public_apk"
else
  mkdir -p "$TARGET_SRC/out/Release"
  cp "$DIR/configs/linux-x64.args.gn" "$TARGET_SRC/out/Release/args.gn"
  echo "Gotowe! Uruchom: cd \"$TARGET_SRC\" && gn gen out/Release && autoninja -j 4 -C out/Release chrome chrome/installer/linux:stable_deb"
fi
