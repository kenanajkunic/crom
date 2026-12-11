# crom guide

This guide walks through installing crom, adding a library, and using it day
to day. The [README](../README.md) is the reference for every option, endpoint
and storage path; this page is the shorter path from zero to playing.

## 1. Install

You need a C11 compiler, `make`, libmicrohttpd, SQLite 3, libxml2 and
`pkg-config`.

macOS:

```sh
brew install libmicrohttpd sqlite libxml2 pkg-config
```

Debian / Ubuntu:

```sh
sudo apt install build-essential pkg-config libmicrohttpd-dev \
  libsqlite3-dev libxml2-dev zlib1g-dev
```

Build and install:

```sh
make
sudo make install
```

`make install` puts the binary in `/usr/local/bin/crom` and the web assets in
`/usr/local/share/crom/web`. Use `PREFIX` and `DESTDIR` for another prefix or
for packaging:

```sh
make install PREFIX="$HOME/.local"
```

For a container, see [deployment](deployment.md#docker).

## 2. Start it

Point crom at a folder of ROMs:

```sh
crom --library "Games=$HOME/roms"
```

Then open <http://127.0.0.1:8098>. The library is saved to
`~/.config/crom/libraries.conf`, so later runs only need `crom`.

If you start without `--library`, crom opens with an empty library. Use the
**⋯ → Manage libraries** dialog to add a folder; the path must be absolute and
readable by the user running crom.

Useful first-run options:

```sh
crom --host 0.0.0.0 --port 8098 --library "Games=/srv/roms"
```

Options can also come from the environment (`CROM_PASSWORD`, `CROM_WATCH_SECONDS`,
and others listed in the README).

## 3. Organise the folder

crom understands a plain folder tree. Platform folders are the only structure
it needs:

```text
roms/
  gb/
    Tetris (World).gb
  snes/
    Super Mario World (USA).sfc
  psx/
    Final Fantasy VII (USA)/
      Final Fantasy VII (USA).cue
      Final Fantasy VII (USA) (Track 1).bin
      Final Fantasy VII (USA) (Track 2).bin
```

- Folder names and extensions identify the platform. Common aliases (`nes`,
  `famicom`, `snes`, `super nintendo`, `genesis`, `mega drive`, `gb`, `gba`,
  `psx`, `playstation`, `n64`, `arcade`, …) all work.
- ROMs in the library root are indexed too; their platform comes from the
  extension, or from disc markers for bare `.iso`, `.bin` and `.img` files.
- Keep a disc set together in one platform folder. The `.cue`, `.gdi` or
  `.m3u` is the game; its tracks are sidecars.
- **Manage libraries → Organize** previews every move first, then tidies loose
  games into platform folders. It handles single files, flat `.cue`/`.gdi`/
  `.m3u` sets and self-contained game folders, never overwrites anything, and
  leaves BIOS and unrecognised files where they are.

The watcher notices files copied into the folder and rescans automatically.
The **Rescan libraries** action forces a scan; it runs in the background and
shows progress.

## 4. Find your way around

- **Home** — continue playing, recently added and favourites.
- **Library** — the full grid or list, with platform, status and sort filters.
- **Platforms** — one tile per system.
- **Collections** — favourites, playing, completed, unplayed and recently
  played.
- **Search** — live search over titles, filenames and system names. Press `/`
  or `Ctrl/Cmd-K` anywhere, or `Esc` to leave search.
- **Grid / list** — switch in the toolbar. Cards keep each cover's native
  aspect ratio.
- **Select games** — the check-square in the ⋯ menu enters selection mode for
  bulk favourite, status and metadata actions.

The sun/moon button switches between the light and dark theme. With no stored
choice crom follows the operating system.

## 5. Add metadata and artwork

crom reads EmulationStation `gamelist.xml` files and looks for artwork next to
each ROM (`Game.png`, `Game-boxart.png`, an `art/` or `media/` folder, and so
on). A game with no metadata still gets a cleaned-up title and a
platform-coloured placeholder.

To change one game, open it and choose **Edit** next to Play. The editor covers
the title, console, release date, region, developer, publisher, genre, players,
rating, description and both artwork slots. Saving writes the ROM folder's
`gamelist.xml` and the database, so the edit survives rescans and stays usable
in EmulationStation.

Two optional buttons need an internet connection and only run when clicked:

- **Fetch from libretro** downloads matching box art or a screenshot.
- **Auto-fill details** suggests a date, companies, genre and description from
  Wikidata and Wikipedia. It only fills empty fields; review before saving.

For the whole collection, **Manage libraries → Bulk tools** can fetch missing
artwork or build a review queue of missing details. Nothing is written until
you confirm.

## 6. Play in the browser

In-browser play uses [EmulatorJS](https://emulatorjs.org/). Release archives
and container images include it; it is not committed to the repository, so a
source build installs it once:

```sh
make emulatorjs
```

That downloads about 160 MB, including every core crom maps. Release archives
and images already include it. To save bandwidth, install only what you need:

```sh
tools/install-emulatorjs.sh gambatte          # Game Boy
tools/install-emulatorjs.sh fceumm snes9x     # NES and SNES
tools/install-emulatorjs.sh ppsspp            # PSP
```

Reload the page after installing assets. If a core is missing locally,
EmulatorJS tries its official CDN when the browser is online. Everything except
in-browser play — browsing, downloads, art, metadata, uploads and saves —
works without EmulatorJS.

Open a game's page and press **Play**. The first launch creates a save when the
emulator writes one; later launches pick the newest compatible state and the
saved core. The player sidebar manages saves, states and uploads.

### BIOS files

Some systems need firmware. Upload it from **Manage libraries → BIOS**, or put
it in one of these locations:

```text
<library>/bios/<platform>/<name>
<library>/bios/<name>
$XDG_STATE_HOME/crom/bios/<platform>/<name>
$XDG_STATE_HOME/crom/bios/<name>
```

The player shows a warning when a required file is missing. PlayStation BIOS
is optional; Sega CD, PC-FX, Saturn, 3DO and Atari Lynx need theirs.

### Multi-disc games

When several discs share a platform and title, crom builds a cached ZIP with a
`Playlist.m3u` and one folder per disc. Launching any disc opens the set, and
the core's disc menu can swap discs. Saves and states are shared across the
set.

## 7. Back up and update

Back up the state directory:

```text
~/.local/state/crom/
  crom.db        catalogue, favourites, notes, play time
  saves/         save RAM and save states
  cache/         rebuildable multi-disc archives
```

With the server stopped, a normal copy is enough. While it runs, use SQLite's
backup command:

```sh
sqlite3 ~/.local/state/crom/crom.db \
  ".backup '/path/to/backup/crom.db'"
```

Your ROM folder is separate. crom only writes there when you edit metadata,
upload artwork or ROMs, or organize a library.

To update, stop crom, replace the binary (or rebuild and `make install`) and
start it again. The database is upgraded automatically; before a schema
upgrade crom writes `crom.db.pre-vN.bak` next to it. A database written by a
newer crom is refused rather than modified. Startup runs `PRAGMA quick_check`
and will not open a corrupt database.

If a scan or a removal makes a game disappear, its saves move to
`saves/.orphaned/` instead of being deleted. Clear them deliberately from
**Manage libraries → Maintenance → Clear orphaned saves**.

## 8. Troubleshooting

| Symptom | Check |
| --- | --- |
| Empty library | Is the path absolute, and readable by the user running crom? Run **Rescan libraries**. |
| A platform is wrong | Put the ROM in a folder named for the system, or upload it with the platform selector. |
| Play says "EmulatorJS not installed" | Run `make emulatorjs`, then reload the page. |
| Play says "No emulator for this platform" | EmulatorJS has no core for that system. |
| A game needs firmware | Upload the BIOS under **Manage libraries → BIOS**. |
| Saves do not appear on another device | Saves live on the server in the state directory, not in the browser. |
| Uploads or edits fail remotely | crom allows writes from loopback only unless a password is set. See [security](../README.md#security). |
| Edits vanish after a rescan | Check that the ROM folder is writable; otherwise `gamelist.xml` cannot be saved. |
| Port already in use | Start with `--port 8099` or another free port. |

Logs go to stderr; run with `--access-log` for one line per request when
diagnosing a proxy or auth problem.

## Where to go next

- [Deployment](deployment.md) — services, TLS, Docker, backups and permissions.
- [Architecture](architecture.md) — how the scanner, database and web app fit
  together.
- [README](../README.md) — every option, environment variable and API route.
- [Changelog](../CHANGELOG.md) — what changed in each release.
