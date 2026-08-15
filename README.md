<p align="center">
  <img src="screenshots/universal-downloader.png" alt="Universal Downloader">
</p>
<p align="center">
  <strong>A lightweight GTK3 download manager for Linux supporting YouTube, GitHub, Flathub, torrents, and direct downloads.</strong>
</p>

## Features

- YouTube videos via `yt-dlp`
- GitHub repositories via `git clone`
- Flatpak applications
- Torrents and magnet links via `aria2c`
- Direct downloads via `aria2c`
- Progress bar with percentage
- One-click clipboard paste
- Desktop notifications via `libnotify`

---

## Screenshots

![Main Interface](screenshots/main-interface.png)

![Download Progress](screenshots/download-progress.png)

![Download Complete](screenshots/download-complete.png)

---

## Dependencies

```text
gtk3
aria2
yt-dlp
git
flatpak
libnotify
gcc
pkg-config
glib2
```

## Quick Install

```bash
git clone https://github.com/djkido316/Universal-Downloader-GTK3.git
cd Universal-Downloader-GTK3
chmod +x install.sh
./install.sh
```

## Usage

Launch the application:

```bash
./universal-downloader
```

1. Paste a URL into the text field.
2. Click **Download**.
3. Monitor the download progress using the progress bar.
4. Click **Cancel** to stop a running download.

---

## Supported URL Types

| Type | Example |
|---|---|
| YouTube | `https://youtube.com/watch?v=...` |
| GitHub | `https://github.com/user/repo` |
| Flathub | `https://flathub.org/apps/org.app.id` |
| Torrent | `magnet:?xt=urn:btih:...` |
| Direct | `https://example.com/file.zip` |

---

## License

MIT © [djkido316](https://github.com/djkido316)
