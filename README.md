# MusicRip

Rip CDs to FLAC or MP3, burn an album to a blank CD in proper Audio CD format for older stereos and cars, and search YouTube to download a track as MP3.

![MusicRip](screenshot-rip.png)

One window, with these modes:

- **Rip** — scans the CD, picks FLAC or MP3 (with a High/Standard/Low MP3 quality selector), and saves the tracks under `<output folder>/<artist>/<album>/` — the output folder defaults to `~/Music` and can be changed in the row above the format buttons. Track names are `track-XX - <title>.<ext>` when the album has titles (see below), otherwise `track-XX.<ext>`.
- **Burn** — picks an album folder, converts its tracks to stereo 44.1 kHz audio, and writes an Audio CD (via `wodim`) that plays in older stereos.
- **Download** — searches YouTube (via `yt-dlp`) for lyric videos (the word `lyric` is added to the search unless the query already mentions lyrics) to avoid long music videos with extra audio, lists the results with channel and duration, and saves the chosen one as MP3 under `<output folder>/<channel>/<title>.mp3`. The MP3 bitrate is selectable (128, 192, 256 or 320 kbps). **Choose file…** reads a plain text file with one song per line (blank lines and `#` comments are ignored), downloads the first result whose title mentions lyrics for each line (falling back to the top result), and saves them together in a folder named after the text file inside the Music folder (`~/Music/<file name>/`); songs that fail are skipped. Only download videos you have the right to use; the bitrate is a transcode setting — YouTube's source audio is typically lower bitrate than 320 kbps.

FLAC and MP3 use `ffmpeg`; ripping reads the disc with `cdparanoia` and downloading and converting uses `yt-dlp` (with `ffmpeg`). Ripping refuses to overwrite an existing album folder; downloads that would collide get a `(2)` suffix instead.

## Track metadata

After a scan, MusicRip can look up the album on MusicBrainz by the disc's exact TOC (track count and sector begins). The match is shown in the panel and applied on **Use** — the artist and album folder names, and the track titles above. It is only informational until you confirm it: the album name field still gates the overwrite check, and a manual album name stays as usual. **Skip** ignores the lookup and leaves the manual name field as-is. Nothing is ripped without a scan, and the lookup requires network access.

No drive connected? The window stays usable — it tells you to connect one and waits for you to plug it in.

## Install (another Omarchy device)

MusicRip is a regular Qt 6 / CMake app, built and installed by hand — it is not an Omarchy package yet. Everything below assumes an Omarchy machine (Arch-based Linux) with a CD drive connected. The app ships, the first install, from a clone of this repository.

1. **Get the code**

   ```sh
   gh repo clone davidmessenger123/musicrip ~/Work/musicrip
   cd ~/Work/musicrip
   ```

   (or `git clone https://github.com/davidmessenger123/musicrip.git ~/Work/musicrip`; `gh` just follows the credential helper you already have).

2. **Install the dependencies**

   These are the tools the app drives, plus the build toolchain and Qt 6:

   - **Ripping:** `cdparanoia`
   - **Encoding, burn input and downloads:** `ffmpeg` (FLAC and MP3 encoders, both included in Arch's `ffmpeg`)
   - **Burning:** `wodim`
   - **YouTube search and download:** `yt-dlp`
   - **Build:** `base-devel`, `cmake`, `qt6-base`, `qt6-declarative`, `qt6-svg`, `ffmpeg`

   On Omarchy:

   ```sh
   omarchy-pkg-add base-devel cmake qt6-base qt6-declarative qt6-svg ffmpeg cdparanoia wodim yt-dlp
   ```

   or with pacman directly:

   ```sh
   sudo pacman -S --needed base-devel cmake qt6-base qt6-declarative qt6-svg ffmpeg cdparanoia wodim yt-dlp
   ```

   Refresh after the package manager finishes, then build and install for your user:

   ```sh
   cd ~/Work/musicrip
   bin/build
   cmake --install build --prefix ~/.local
   ```

   That puts MusicRip in the Omarchy app launcher (`Super + Space`), as `musicrip`, with its icon and `.desktop` entry in `~/.local/share/applications`.

3. **Check it works**

   ```sh
   bin/test
   ```

   Runs the full suite offscreen — the real `Main.qml` window, the real theme and translator, and fake rip/burn tools — so no CD drive is needed. See [Development](#development) below.

4. **Launch it**

   `Super + Space`, search for `MusicRip`. Or run `~/.local/bin/musicrip`.

### Update

```sh
cd ~/Work/musicrip
git pull
bin/build
cmake --install build --prefix ~/.local
```

### Updates and releases

MusicRip updates itself. Once per launch it asks the GitHub releases API of its repository
for the latest release and compares it against the version it was built with. If the latest
release is newer, an **Update to `<tag>`** button appears in the status row; clicking it
runs `bin/update` in the source folder (`git pull` → `bin/build` → `cmake --install build`),
and once that finishes MusicRip quits and relaunches the freshly installed binary.

The automatic update runs in the source folder the app was built from — this build
knows where it came from — so keep the clone of this repository where the app was built,
and the button works. For binaries built without that information it falls back to
`~/Work/musicrip`. If the source folder is missing, or the update fails (a merge conflict,
a build error), the status line reports the reason and the app keeps running; you can
do the steps by hand (see [Update](#update) above) and relaunch.

The check itself is quiet: no button and no dialog when the latest release is not newer
than the built version, and it fails silently when the network or GitHub is unreachable.

### Manual update (installs without the update check)

The automatic check only exists in builds from the current source onward — a copy installed
earlier (e.g. your other machine) has no **Update** button and no way to learn that a newer
version exists. To update such a machine by hand, use the same install steps as whenever
you install:

```sh
cd ~/Work/musicrip            # the clone you installed from (clone it first if missing)
git pull
bin/build
cmake --install build --prefix ~/.local
```

That replaces the installed binary, `.desktop` entry, icon and license in place:

- `~/.local/bin/musicrip`
- `~/.local/share/applications/musicrip.desktop`
- `~/.local/share/icons/hicolor/scalable/apps/musicrip.svg`
- `~/.local/share/licenses/musicrip/LICENSE`

No other files are touched, and the launcher picks up the new version on the next launch —
from then on, that machine also runs the automatic update check.

### Uninstall

```sh
cd ~/Work/musicrip
xargs rm < build/install_manifest.txt   # the files cmake --install installed
rm -rf ~/Work/musicrip                  # optional: the clone
```

The desktop file, icon, and license are removed by the same line; nothing outside the repo is touched.

## Requirements

- `cdparanoia` (ripping)
- `ffmpeg` with FLAC and MP3 encoders (encoding, burn input and MP3 conversion)
- `wodim` (burning)
- `yt-dlp` (YouTube search and download)
- Qt 6 (`qt6-base`, `qt6-declarative`, `qt6-svg`) and CMake at build time
- A CD drive for ripping or burning; without one the window still opens and tells you to connect one

Music folder defaults to `~/Music`. The metadata lookup (MusicBrainz) and YouTube search and download require network access; scanning, ripping, and burning work offline.

## Keyboard

- `Space` — the primary action in the current mode (Scan / Rip / Burn / Search)
- `1` — Home mode (player)
- `2` — Rip mode
- `3` — Burn mode
- `4` — Download mode
- `Q` — quit
- `?` — show the shortcuts

## Development

```sh
bin/build   # configure and build into build/
bin/test    # builds and runs the suite with QT_QPA_PLATFORM=offscreen
```

The tests drive the real `Main.qml` offscreen and stub the rip, burn and download tools, so no CD drive or network is needed; `bin/test -V` shows every Qt test function as it runs.

CI lives in `.github/workflows/test.yml`. It builds and tests on Arch on every push, reading its dependency list from the PKGBUILD in `omacom/omarchy-pkgs` — the app's package recipe is not in this repository yet, so that workflow does not go green until the recipe lands there. The local check is `bin/test`, always.

## License

MIT. See [LICENSE](LICENSE).
