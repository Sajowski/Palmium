#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CHROMIUM_SRC="${CHROMIUM_SRC:-$HOME/chromium/src}"
COMMIT_MSG="${1:-Update Palmium ($(date '+%Y-%m-%d %H:%M'))}"

if [[ ! -f "$CHROMIUM_SRC/chrome/VERSION" ]]; then
  echo "Błąd: nie znaleziono źródeł Chromium w $CHROMIUM_SRC"
  exit 1
fi

echo "[1/4] Zbieranie zmodyfikowanych i nowych plików z $CHROMIUM_SRC..."
cd "$CHROMIUM_SRC"
git reset -q

python3 - <<'PY'
import shutil
import subprocess
from pathlib import Path

# 1. Przeniesienie paczki uBlocka do drzewa źródeł (żeby działała u każdego użytkownika)
res_dir = Path("chrome/browser/resources/palmium_extensions")
res_dir.mkdir(parents=True, exist_ok=True)
for src_str in ["/home/szymon/chromium/ext/ublock.crx", "/home/szymon/chromium/ext/linux_ubol.json"]:
    sp = Path(src_str)
    if sp.exists():
        shutil.copy2(sp, res_dir / sp.name)

# 2. Zamiana sztywnych ścieżek /home/szymon/... na ścieżki względne w installer.py
inst = Path("chrome/installer/linux/common/installer.py")
if inst.exists():
    it = inst.read_text(encoding="utf-8")
    it = it.replace(
        '"/home/szymon/chromium/ext/ublock.crx"',
        'str(pathlib.Path(__file__).resolve().parents[3] / "browser/resources/palmium_extensions/ublock.crx")',
    )
    it = it.replace(
        '"/home/szymon/chromium/ext/linux_ubol.json"',
        'str(pathlib.Path(__file__).resolve().parents[3] / "browser/resources/palmium_extensions/linux_ubol.json")',
    )
    inst.write_text(it, encoding="utf-8")

# 3. Czysta synchronizacja wyłącznie zmodyfikowanych i nowych plików do ~/palmium-repo/src
dst_root = Path.home() / "palmium-repo/src"
if dst_root.exists():
    shutil.rmtree(dst_root)
dst_root.mkdir(parents=True, exist_ok=True)

raw = subprocess.check_output(["git", "status", "--porcelain", "-uall", "-z"])
entries = raw.split(b"\x00")

copied = 0
total_bytes = 0
i = 0
while i < len(entries):
    entry = entries[i]
    i += 1
    if not entry:
        continue
    status = entry[:2].decode("utf-8", errors="replace")
    rel_path = entry[3:].decode("utf-8")
    if "R" in status:
        i += 1
    if "D" in status:
        continue

    src_file = Path(rel_path)
    if src_file.is_file():
        dst_file = dst_root / rel_path
        dst_file.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src_file, dst_file)
        copied += 1
        total_bytes += src_file.stat().st_size

print(f"  -> Skopiowano {copied} plików ({total_bytes / (1024 * 1024):.2f} MB)")
PY

echo "[2/4] Aktualizacja konfiguracji kompilacji i plików pomocniczych repozytorium..."
mkdir -p "$REPO_DIR/configs" "$REPO_DIR/assets"
echo "159.0.8154.33" > "$REPO_DIR/CHROMIUM_VERSION"
[[ -f "$CHROMIUM_SRC/out/Release/args.gn" ]] && cp "$CHROMIUM_SRC/out/Release/args.gn" "$REPO_DIR/configs/linux-x64.args.gn"
[[ -f "$CHROMIUM_SRC/out/WinRelease/args.gn" ]] && cp "$CHROMIUM_SRC/out/WinRelease/args.gn" "$REPO_DIR/configs/win-x64.args.gn"
[[ -f "$HOME/Palmium/ptk/logo.png" ]] && cp "$HOME/Palmium/ptk/logo.png" "$REPO_DIR/assets/logo.png"

cat <<'APPLY_EOF' > "$REPO_DIR/apply.sh"
#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 ]]; then
  echo "Użycie: ./apply.sh <ścieżka_do_chromium/src> [linux|win]"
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
  echo "Gotowe! Uruchom: cd \"$TARGET_SRC\" && gn gen out/WinRelease && autoninja -j 4 -C out/WinRelease mini_installer"
else
  mkdir -p "$TARGET_SRC/out/Release"
  cp "$DIR/configs/linux-x64.args.gn" "$TARGET_SRC/out/Release/args.gn"
  echo "Gotowe! Uruchom: cd \"$TARGET_SRC\" && gn gen out/Release && autoninja -j 4 -C out/Release chrome chrome/installer/linux:stable_deb"
fi
APPLY_EOF
chmod +x "$REPO_DIR/apply.sh"

cat <<'README_EOF' > "$REPO_DIR/README.md"
# Palmium Browser

Przeglądarka internetowa od **Palmoland** oparta na silniku Chromium (`159.0.8154.33`).
Katalog `src/` zawiera bezpośrednio wszystkie zmodyfikowane pliki źródłowe, tłumaczenia, ikony oraz zasoby instalatora.

## Budowanie ze źródeł

1. Pobierz czyste źródła Chromium **159.0.8154.33** przez `depot_tools`:

       mkdir ~/chromium && cd ~/chromium
       fetch --nohooks chromium
       cd src
       git fetch --tags
       git checkout -b palmium 159.0.8154.33
       gclient sync -D --with_branch_heads --with_tags

2. Sklonuj to repozytorium i skopiuj pliki Palmium na źródła Chromium:

       git clone https://github.com/TWOJ_NICK/palmium.git ~/palmium-repo
       cd ~/palmium-repo
       ./apply.sh ~/chromium/src linux

3. Zbuduj instalator:

   * Linux (`.deb`):

         cd ~/chromium/src
         gn gen out/Release
         autoninja -j 4 -C out/Release chrome chrome/installer/linux:stable_deb

   * Windows (`mini_installer.exe`):

         cd ~/chromium/src
         gn gen out/WinRelease
         autoninja -j 4 -C out/WinRelease mini_installer
README_EOF

cat <<'IGNORE_EOF' > "$REPO_DIR/.gitignore"
*.pem
*.zip
*.deb
*.exe
.DS_Store
IGNORE_EOF

echo "[3/4] Zatwierdzanie zmian w Git..."
cd "$REPO_DIR"
git add -A
if git diff --cached --quiet; then
  echo "Brak nowych zmian do wysłania."
  exit 0
fi
git commit -m "$COMMIT_MSG"

echo "[4/4] Wysyłanie na GitHub..."
git push -u origin main
echo "Gotowe!"
