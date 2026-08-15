# Universal Downloader

A lightweight GUI download manager for Linux supporting YouTube, GitHub, Flathub, torrents, and direct downloads.

![Universal Downloader](screenshots/universal-downloader.png)

---

## Features

- YouTube videos (yt-dlp)
- GitHub repos (git clone)
- Flatpak apps
- Torrents/magnets (aria2c)
- Direct downloads (aria2c)
- Progress bar with percentage
- One-click clipboard paste
- Desktop notifications (libnotify)

---

## Screenshots

![Main Interface](screenshots/main-interface.png)
![Download Progress](screenshots/download-progress.png)
![Download Complete](screenshots/download-complete.png)

---

## Dependencies

```bash
sudo pacman -S gtk3 aria2 yt-dlp git flatpak libnotify gcc pkg-config glib2

## Installation

git clone https://github.com/djkido316/universal-downloader.git
cd universal-downloader

chmod +x install.sh
./install.sh

## Manual Installation

git clone https://github.com/djkido316/universal-downloader.git
cd universal-downloader

make -j"$(nproc)"

./universal-downloader


## License
MIT © djkido316

