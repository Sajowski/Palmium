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
