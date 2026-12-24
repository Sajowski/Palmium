# Palmium Browser

An open-source web browser by **Palmoland** based on Chromium (`161.0.8219.4`).
The `src/` directory contains all modified source files, translations, icons, and installer assets.

## PalmSend

Send files, links, tabs and copied text directly between your own devices on the same network: Windows, Linux and Android. No account, no cloud and no size limit. Click the paper plane in the toolbar (on Android: menu → PalmSend, or the system share sheet), then connect a device once with a 6-digit code or a QR code.

- Everything is encrypted end to end with keys that only the paired devices have.
- **Tabs** shows what is open on a paired device and opens any of those tabs on yours. Incognito tabs stay hidden unless you turn on sharing them on that device, and rules can block a device from seeing tabs at all.
- **Live Clipboard** shares copied text while it is switched on. Android only lets the app in use read the clipboard, so there it is sent when Palmium is opened, or with **Send clipboard** in the notification.
- Rules for each device decide what it may send, where files are saved and whether links open by themselves.
- Devices find each other through UDP port 47820 and connect through TCP port 47820. Allow both if you use a firewall.

## Updates on Windows

Palmium for Windows updates itself in the background. It checks for a new version when it starts and every few hours while it is open, and only installs files signed with Palmium's own update key. An update never closes the browser: the new version is used after you close Palmium or choose to relaunch it from the menu. The only automatic restart happens while the screen is locked, and only if Palmium sees nothing that could be lost, such as typed text, downloads, playing media, incognito windows or an open PDF.

The last number of the version is Chromium's own last number times 100, plus the number of the Palmium release.

## Linux Installation and Updates

Palmium has its own signed package repository, so updates arrive together with the rest of your system. Restart Palmium after an update to use the new version.

**Debian, Ubuntu and derivatives (64-bit)**

    sudo curl -fsSLo /usr/share/keyrings/palmium-browser.gpg https://github.com/Sajowski/Palmium/releases/download/linux/palmium-apt.gpg
    printf 'Types: deb\nURIs: https://github.com/Sajowski/Palmium/releases/download/linux\nSuites: /\nArchitectures: amd64\nSigned-By: /usr/share/keyrings/palmium-browser.gpg\n' | sudo tee /etc/apt/sources.list.d/palmium-browser.sources
    sudo apt update && sudo apt install palmium-browser-stable

If you installed an older `.deb` by hand, run the same commands once. Older packages added Google's Chrome repository by mistake; this replaces it.

**Void Linux (x86_64, glibc)**

    echo 'repository=https://github.com/Sajowski/Palmium/releases/download/linux' | sudo tee /etc/xbps.d/palmium.conf
    sudo xbps-install -S palmium

Accept the key named "Palmium" when asked.

**Other distributions:** download the `.AppImage` from [Releases](https://github.com/Sajowski/Palmium/releases). It does not update itself.

## Windows Installation (SmartScreen)

The `.exe` installer is not signed with a commercial Authenticode certificate, so Windows will display a **"Windows protected your PC"** warning on first launch. To run the installer, click **More info** and then **Run anyway**.

## Building from Source

1. Fetch clean Chromium **161.0.8219.4** sources using `depot_tools`:

       mkdir ~/chromium && cd ~/chromium
       fetch --nohooks chromium
       cd src
       git fetch --tags
       git checkout -b palmium 161.0.8219.4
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
