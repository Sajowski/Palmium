# Palmium Browser

An open-source web browser by **Palmoland** based on Chromium (`159.0.8154.33`).
The `src/` directory contains all modified source files, translations, icons, and installer assets.

## Windows Installation (SmartScreen)

The `.exe` installer is not signed with a commercial Authenticode certificate, so Windows will display a **"Windows protected your PC"** warning on first launch. To run the installer, click **More info** and then **Run anyway**.

## Building from Source

1. Fetch clean Chromium **159.0.8154.33** sources using `depot_tools`:

       mkdir ~/chromium && cd ~/chromium
       fetch --nohooks chromium
       cd src
       git fetch --tags
       git checkout -b palmium 159.0.8154.33
       gclient sync -D --with_branch_heads --with_tags

2. Clone this repository and apply Palmium files onto the Chromium source tree:

       git clone https://github.com/Sajowski/Palmium.git ~/palmium-repo
       cd ~/palmium-repo
       ./apply.sh ~/chromium/src linux

3. Build the installer:

- Linux (`.deb`):

         cd ~/chromium/src
         gn gen out/Release
         autoninja -j 4 -C out/Release chrome chrome/installer/linux:stable_deb

- Windows (`mini_installer.exe`):

         cd ~/chromium/src
         gn gen out/WinRelease
         autoninja -j 4 -C out/WinRelease mini_installer
