# crom

[![CI](https://github.com/kenanajkunic/crom/actions/workflows/ci.yml/badge.svg)](https://github.com/kenanajkunic/crom/actions/workflows/ci.yml)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-blue.svg)](LICENSE)

A small, self-hosted ROM manager written as a single C binary with a static
vanilla-JS front end. Point it at one or more folders of
ROMs and it gives you a browsable library with a homepage, continue-playing
and recently-added shelves, metadata, artwork, live search that updates as you
type, grid and list views, platform/status filters, downloads, saves, save
states, favorites, play status, uploads and in-browser play through
EmulatorJS.

Everything runs on your machine. There is no account system and no telemetry.
Metadata lives in `gamelist.xml` files next to your ROMs. Optional, click-only
helpers can fetch box art and screenshots from libretro-thumbnails and details
from Wikipedia and Wikidata, as described under
[Metadata](#editing-and-fetching-metadata).

## Documentation

- [Guide](docs/guide.md) — install, first library, metadata, playing and
  backups.
- [Deployment](docs/deployment.md) — systemd, launchd, Docker, TLS reverse
  proxies and permissions.
- [Architecture](docs/architecture.md) — how the scanner, database and web app
  fit together.
- [Contributing](CONTRIBUTING.md) — build, tests and conventions.
- [Changelog](CHANGELOG.md) — what changed in each release.

## Releases

Each tagged release publishes prebuilt archives for Linux (amd64 and arm64).
An archive contains the binary, the web assets, the docs and the packaging
files. A `SHA256SUMS` file covers every archive. macOS builds from source with
Homebrew dependencies, as described under [Requirements](#requirements); use
the `make` flow above.

Container images are published to GitHub Container Registry at
`ghcr.io/OWNER/crom` (replace `OWNER` with the repository owner), tagged with
the release version, the minor version and `latest`. Images and release
archives bundle EmulatorJS, so in-browser play works without a separate
download step.

## Requirements

- C11 compiler and `make`
- [libmicrohttpd](https://www.gnu.org/software/libmicrohttpd/)
- SQLite 3
- libxml2
- `pkg-config` (used to locate the libraries)

On macOS with Homebrew:

```sh
brew install libmicrohttpd sqlite libxml2 pkg-config
```

On Debian/Ubuntu:

```sh
sudo apt install build-essential pkg-config libmicrohttpd-dev libsqlite3-dev libxml2-dev
```

## Build

```sh
make
```

The binary is written to `build/crom`. `make run` starts it against `./games`
if you want a quick test.

## Run

```sh
./build/crom --library "Games=$HOME/roms"
```

Then open <http://127.0.0.1:8098>.

Libraries can also be added from the UI (the gear button) or persisted in
`$XDG_CONFIG_HOME/crom/libraries.conf` (default
`~/.config/crom/libraries.conf`) as tab-separated `name<TAB>path` lines.

Command-line options:

```
--library NAME=PATH      add a ROM library (repeatable)
--host ADDRESS           bind address (default 127.0.0.1)
--port PORT              bind port (default 8098)
--password PASSWORD      enable HTTP Basic authentication
--password-file PATH     read the password from a file instead
--username NAME          Basic auth username (default crom)
--access-log             log one line per request
--web-root PATH          web assets directory (default web)
--no-scan                do not scan libraries at startup
--watch[=SECONDS]        rescan when library files change (default 15)
--no-watch               disable the library watcher
--allow-remote-writes    permit uploads/scans from non-loopback clients
--version                print the version and exit
--help
```

The watcher is on by default. It tracks library directory timestamps and
triggers a rescan when something is added, removed or renamed, so copying a
ROM into the library is enough. A steady tick costs one `stat` per directory
rather than one per file; files are re-fingerprinted every 20 ticks so edits
in place are picked up too. Set `CROM_WATCH_SECONDS` to change the interval,
or to `0` to disable it.

The Rescan button runs the scan in the background and polls `GET /api/scan`,
so a very large library cannot hold a request open past a reverse proxy's
timeout. Scripts can keep using the synchronous form.

Rescans are incremental. A file whose size and modification time still match
the index is not parsed again, and a directory's files are only re-read when
its gamelist or artwork changed. On a 30,000-game library a rescan with
nothing changed takes about 0.15s instead of 1.9s; the first scan after
upgrading is a full one.

Each game also stores a fingerprint of its content (SHA-256 of the file, or of
its size plus a 4 MB sample from each end when it is larger than 8 MB). When a
file is renamed or moved inside its library, the fingerprint lets the scan
recognise it and keep the same game id, so saves, save states, favorites,
notes and play time follow the file instead of being orphaned. A copy of a
file is treated as a new game.

Equivalent environment variables:

- `CROM_PASSWORD`, `CROM_USERNAME` — enable/configure Basic auth
- `CROM_PASSWORD_FILE` — read the password from a file
- `CROM_ACCESS_LOG=1` — log one line per request
- `CROM_ALLOW_REMOTE_WRITES=1` — allow writes from non-loopback clients
- `CROM_WATCH_SECONDS=N` — watcher interval in seconds (`0` disables)

### Theme

crom has a dark and a light theme. It starts in whichever the operating
system reports (`prefers-color-scheme`), and the sun/moon button in the top
bar switches it. The choice is stored in `localStorage` under `crom.theme`
and applies to both the library and play pages. Artwork overlays — the
favourite star, play glyph and status dots — stay light on dark covers in
both themes.

## Library layout

A library is just a directory. crom walks it recursively and detects platforms
from folder names and ROM extensions.

```
roms/
  nes/
    Super Mario Bros. (USA).nes
    gamelist.xml
    art/
      Super Mario Bros. (USA).png
  snes/
    Legend of Zelda, The (USA).sfc
  Sega Genesis/
    Sonic (USA).md
```

Folder aliases are generous: `nes`, `famicom`, `snes`, `super nintendo`,
`genesis`, `mega drive`, `gb`, `gameboy`, `gba`, `psx`, `playstation`, `n64`,
`arcade`, and many more are recognised. Files directly in the library root are
also indexed; their platform is inferred from the extension.

Disc images are shared by several consoles, so a bare `.iso`, `.bin` or `.img`
in the library root is identified from its contents: `PSP_GAME` means PSP,
`BOOT2` means PlayStation 2, `SYSTEM.CNF` means PlayStation, and the
Saturn/Dreamcast boot markers are recognised too. Images that cannot be
identified should live in a platform folder (for example `psp/`), where the
folder name wins.

Loose files can be tidied up with **Manage libraries → Organize**. crom first
shows a read-only plan — every move and everything it will leave in place —
and only moves files after you confirm. Nothing is sorted automatically by a
scan or by the watcher. The same plan is available over HTTP with
`POST /api/scan?dry_run=1&library=<id>`, and
`POST /api/scan?sort=1&library=<id>` performs it.

Organize moves a game that sits outside a platform folder into the folder its
platform calls for (`gb/`, `nes/`, …): single-file ROMs, flat `.cue`/`.gdi`/
`.m3u` sets, and a self-contained game folder that holds a disc set move as
one unit. A `.gdi` is treated as Dreamcast; a cue/bin set is identified by
sniffing its disc image, so a set that cannot be identified is reported and
left alone. Artwork named after the game (`Game-boxart.png` and friends) moves
with it.

A directory that also holds a `gamelist.xml` or a `media/` folder is handled as
a unit: the metadata moves next to the ROMs so titles and covers keep
resolving. That only happens when every ROM in the directory belongs to the
same platform and the platform folder has no metadata of its own yet;
otherwise the directory is reported and left untouched. Existing destinations
are never overwritten, unknown files and BIOS files are left in place, and a
moved game keeps its id, saves and play time because its content fingerprint
is unchanged.

The upload dialog detects the platform from the file extension (`.gba`, `.nes`,
`.sfc`, `.cso`, `.pbp`, `.p8.png`, and so on). For a bare `.iso`, `.bin` or
`.img` it reads the first megabyte and sniffs the same disc markers before
falling back to the platform selector. Archives and multi-file sets stay manual
because the extension alone is ambiguous.

Keep each disc set in one platform folder. A `.cue`, `.gdi` or `.m3u` is the
game entry and its track files are sidecars: crom does not index the tracks as
separate games. A single-track cue is served as its `.bin` directly; multi-track
cues, GDIs and M3Us are packed into a cached ZIP under
`$XDG_STATE_HOME/crom/cache/romsets/` so EmulatorJS receives the descriptor and
all of its tracks together.

### Metadata

crom reads `gamelist.xml` files (the EmulationStation format) for titles,
descriptions, developers, publishers, genres, players, release dates, ratings
and artwork. It also cleans up filenames, extracting region, revision and disc
information. Artwork is discovered next to the ROM by filename and from common
`art/`, `images/`, `boxart/`, `screenshots/` and `media/` folders.

Supported artwork kinds are `box`, `screenshot`, `marquee` and `fanart`, plus
`video` files (`.mp4`, `.webm` and so on). If a game has no metadata, the
cleaned-up filename is used as the title.

Cover art keeps its native aspect ratio. The grid uses a fixed cover height and
each card takes the width its artwork needs, so square Game Boy boxes, jewel
cases and tall PSP cases are never cropped to a common shape.

### Editing and fetching metadata

Open a game and choose **Edit** in its action row. The editor covers the title, console,
release date, region, developer, publisher, genre, players, rating and
description, plus box art and screenshot upload. Every save is written to the ROM folder's
`gamelist.xml` and to the database, so edits survive rescans and stay readable
by EmulationStation and other tools.

Two optional online helpers fill in fields for you, and both run from the
browser only when you click them:

- **Fetch from libretro** looks the game up in the
  [libretro-thumbnails](https://github.com/libretro-thumbnails) project by
  filename and downloads the matching box art or screenshot. If a system has
  no in-game snap, the title screen is used for the screenshot slot.
- **Auto-fill details** queries
  [Wikidata](https://www.wikidata.org/) for release date, developer, publisher
  and genre, and [Wikipedia](https://en.wikipedia.org/) for a description. It
  only fills empty fields; review the text before saving.

No account or API key is needed. If you never use these buttons, crom stays
fully offline. The **Manage libraries** dialog has two bulk tools:

- **Fetch missing artwork** fills in box art and screenshots for the whole
  collection.
- **Fill missing details** looks every game up and shows a review list: one row
  per game with the proposed date, companies, genre, description, a confidence
  badge and a checkbox. High-confidence matches are ticked, medium and low
  matches are left for you to inspect. Nothing is written until you press
  **Apply**, and only fields that are currently empty are changed.

For larger edits, the check-square button in the toolbar switches the grid into
selection mode. Select games, then favorite/unfavorite them, set a play status
in bulk, or send just those games to the metadata review queue.

Because the browser performs the lookups, crom's Content-Security-Policy allows
connections to `api.github.com`, `raw.githubusercontent.com`,
`query.wikidata.org` and `en.wikipedia.org`. Games with no cover still work
fine; crom draws a platform-colored placeholder.

## Playing games in the browser

Clicking a game, or its Play button, opens a game overview at `/game/<game-id>`:
cover, description and metadata, a Save/State picker, core and firmware status,
a multi-disc note, favorite, and a fullscreen-on-launch toggle. The overview
also lists existing saves and lets you upload save files.

The overview's Play button opens `/play/<game-id>`, which is the emulator and
nothing else. EmulatorJS fills the viewport, and its quit button returns to the
game overview. Opening `/play/<game-id>` directly starts the same way, using the
newest save, compatible state, and saved core. Phones keep the full-viewport
stage; on the overview, the saves panel becomes a slide-up sheet with a
**Saves** button in the top bar. Release archives and container images bundle
EmulatorJS. It is not committed to the repository, so a source build installs
the stable assets into `web/emulatorjs/`:

```sh
make emulatorjs
```

That downloads the loader, UI, compression helpers and the cores used by every
platform crom understands (about 160 MB), which makes play work fully offline.
To save bandwidth, install only the systems you need:

```sh
tools/install-emulatorjs.sh gambatte          # Game Boy
tools/install-emulatorjs.sh fceumm snes9x     # NES and SNES
tools/install-emulatorjs.sh genesis_plus_gx   # Genesis / Mega Drive
tools/install-emulatorjs.sh ppsspp            # PSP (threaded core + assets)
```

If a core is missing locally, EmulatorJS automatically tries the official
EmulatorJS CDN at runtime when the browser is online. The UI reports
`emulatorjs: false` from `/api/config` until `loader.js` is present and shows
setup instructions on the player page. Downloads, artwork, metadata, uploads
and save management all work without EmulatorJS.

Each platform is mapped to an EmulatorJS system ID in `src/platforms.c`
(`nes`, `snes`, `n64`, `gb`, `gba`, `nds`, `segaMD`, `segaMS`, `segaGG`,
`segaCD`, `segaSaturn`, `psx`, `psp`, `pce`, `pcfx`, `ws`, `ngp`, `coleco`,
`3do`, `c64`, `amiga`, `dos`, `atari2600`, `atari5200`, `atari7800`,
`lynx`, `jaguar`, `arcade`, `vb`). Platforms EmulatorJS has no core for (3DS,
Intellivision, Dreamcast, and so on) simply show a "no emulator" message
instead of the player.

Where EmulatorJS ships more than one core for a system, the player shows a
**Core** picker. The choice is saved per game and used on later launches.
Save states record the core that created them, so crom only auto-loads a state
with a matching core; switching cores starts from the shared save RAM instead
of risking an incompatible state.

Multi-disc PlayStation and Saturn sets are grouped at launch: when several
discs share a platform and title, crom builds a cached ZIP containing a
`Playlist.m3u` and each disc under `Disc 1/`, `Disc 2/`, and so on. EmulatorJS
loads that set as one game, so the core's disk menu can swap discs. Saves and
states are keyed to the first disc so they are shared across the set. The
library still lists each disc as its own entry; launching any disc opens the
same set.

### BIOS files

Some systems need firmware before they will boot. crom looks for BIOS files in
these places, in order:

- `<library>/bios/<platform>/<name>`
- `<library>/bios/<name>`
- `$XDG_STATE_HOME/crom/bios/<platform>/<name>`
- `$XDG_STATE_HOME/crom/bios/<name>`

Upload them from **Manage libraries → BIOS**, or copy them into place and
reload the player (no rescan needed). The player passes the file to EmulatorJS
via `EJS_biosUrl` and shows a warning when a required BIOS is missing.

| Platform | Required | Accepted filenames |
| --- | --- | --- |
| PlayStation | optional | `scph5501.bin`, `scph5500.bin`, `scph5502.bin`, `scph1001.bin`, `scph7001.bin` |
| Sega CD | yes | `bios_CD_U.bin`, `bios_CD_E.bin`, `bios_CD_J.bin` |
| PC-FX | yes | `pcfx.rom` |
| Saturn | yes | `sega_101.bin`, `mpr-17933.bin` |
| 3DO | yes | `panafz10.bin`, `panafz1.bin`, `panafz10e.bin` |
| Atari Lynx | yes | `lynxboot.img` |

Save RAM and save states are stored on the server under
`$XDG_STATE_HOME/crom/saves/<game-id>/<save|state>/<filename>`. SRAM syncs
automatically when the emulator writes it, every minute as a fallback, and
when the tab is hidden; **Sync saves** forces an immediate upload. Identical
SRAM is skipped in the background so autosave does not churn versions. The
sidebar on the player page also lets you upload, download, load and delete save
files manually.

The newest compatible state file is offered to EmulatorJS when a game starts.
States carry the core that created them; if you switch cores, crom does not
auto-load a state from another core. The sidebar lists each state's core in its
tooltip.

When an upload changes an existing save, crom keeps the previous file under
`<kind>/.history/<filename>.<timestamp>`. The ten most recent versions per file
are retained; identical autosaves are ignored. Use the ↶ button next to a save
to list earlier versions, download one, or restore it. Restoring also keeps the
file it replaces, so a restore can be undone.

The player tracks active play time and reports it in small batches plus on
unload. The game page shows the total and the last played date; no time is
counted while the tab is hidden.

Platform icons live in `web/icons/platforms/` and are covered by
`web/icons/ATTRIBUTIONS`. Platforms without a shipped icon still use the
built-in monochrome glyph set.

## Deployment

The [deployment guide](docs/deployment.md) has complete service, TLS and
permission examples. In short:

`make install` puts the binary in `$(PREFIX)/bin` (default `/usr/local/bin`)
and the web assets in `$(PREFIX)/share/crom/web`. The installed binary finds
its assets there, next to itself, or under `/usr/local/share/crom` and
`/usr/share/crom`, so it can be started from any directory. `DESTDIR` is
honoured for packaging.

**systemd** (Linux): copy `packaging/crom.service` to
`/etc/systemd/system/`, create a `crom` user that can read your ROM folders,
adjust the paths, then `systemctl enable --now crom`. The unit keeps state in
`/var/lib/crom` and configuration in `/etc/crom`.

**launchd** (macOS): copy `packaging/app.crom.server.plist` to
`~/Library/LaunchAgents/`, replace `CHANGE_ME` with your user name, then
`launchctl bootstrap gui/$(id -u) ~/Library/LaunchAgents/app.crom.server.plist`.

**Docker**: build locally with `docker compose up -d --build`, or pull a
published image (`image: ghcr.io/OWNER/crom:latest`, replacing `OWNER`) and
skip the build. The image bundles EmulatorJS, so no extra download is needed. The compose file
mounts `./roms` read-only, keeps state and configuration in named volumes, and
publishes port 8098. The container starts on `0.0.0.0`; set `CROM_PASSWORD`
(or keep the published port bound to `127.0.0.1`) before exposing it.

## State and configuration

- Database: `$XDG_STATE_HOME/crom/crom.db` (default
  `~/.local/state/crom/crom.db`), WAL mode.
- Saves and states: `$XDG_STATE_HOME/crom/saves/`
- Disc archives: `$XDG_STATE_HOME/crom/cache/romsets/` (multi-track sets,
  rebuilt when a source file changes)
- Library list: `$XDG_CONFIG_HOME/crom/libraries.conf`
- Web assets: `web/` relative to the working directory, or `--web-root`

Library paths are canonicalised. Game paths are stored relative to their
library root, so moving a library only requires updating its configured path.

The database is versioned. Older files are upgraded automatically on start
(and a database written by a newer crom is refused rather than modified), so
upgrading the binary is enough.

State files follow their games: removing a library deletes the saves and
cached disc archives of its games, and after a scan any save directory or
cached set whose game no longer exists is swept away.

## Backups

Everything crom knows lives in the state directory
(`$XDG_STATE_HOME/crom`, by default `~/.local/state/crom`):

- `crom.db` — the catalogue and user data (favorites, notes, play time)
- `saves/` — save files and save states
- `cache/` — multi-disc archives, rebuilt from the source files

Back up that directory, either with the server stopped or with a consistent
copy such as `sqlite3 crom.db ".backup /backup/crom.db"`. The ROM library and
its artwork are separate and crom never modifies them.

Before a schema upgrade crom writes `crom.db.pre-vN.bak` next to the database
(using `VACUUM INTO`, so anything still in the WAL is included). If an upgrade
goes wrong, stop the server, replace `crom.db` with that file and start the
previous version. Startup runs `PRAGMA quick_check` and refuses to open a
corrupt database rather than limping on.

A scan never deletes saves. When a game's file disappears, its saves move to
`saves/.orphaned/` and stay there until you clear them from **Libraries →
Maintenance → Clear orphaned saves**. Removing a library does the same.

## Security

By default crom binds to `127.0.0.1` and only allows writes (uploads, scans,
library changes, user-data changes, save deletion) from loopback clients.
Setting a password enables HTTP Basic auth; authenticated requests may write
from any address. Wrong credentials are rate limited per client address: after
10 failures within a minute that address gets `429 Too Many Requests` until the
window passes, while correct credentials are still accepted, so the limiter
cannot lock you out. Keep the secret out of the process list with
`--password-file` or `CROM_PASSWORD_FILE`.

`--access-log` (or `CROM_ACCESS_LOG=1`) writes one line per request — client,
method, path, status and duration — to stderr, which is what systemd and
Docker capture. `CROM_ALLOW_REMOTE_WRITES=1` or `--allow-remote-writes`
disables the loopback restriction without authentication, so use it only on a
trusted network.

Uploads and save writes stream into a temporary file in the destination
directory and are renamed into place only after the body completes. Paths are
validated so requests cannot escape a library or the state directory. Uploads
are capped at 8 GB for ROMs, 128 MB for saves, 32 MB for artwork and 16 MB for
BIOS files, and artwork must actually be a PNG, JPEG, GIF or WebP file.

Write requests that a browser marks as cross-origin (`Origin` header) are
rejected, which blocks CSRF from another site. Non-browser clients such as
`curl` are unaffected. If you put crom behind a reverse proxy, make sure the
proxy preserves the original `Host` header.

Metadata changes are written to `gamelist.xml`. If an existing gamelist cannot
be parsed, crom renames it to `gamelist.xml.broken` instead of overwriting it,
then writes a fresh file.

## HTTP API

| Method | Path | Purpose |
| --- | --- | --- |
| GET | `/api/health` | liveness probe; adds game/library counts, last scan and database size for loopback or authenticated clients |
| GET | `/api/config` | version, EmulatorJS/auth/write availability |
| GET | `/api/games` | paged list; filters `platform`, `q` (titles, filenames and system names), `favorite`, `status`, `library`, `sort`, `limit` (max 10000), `offset` |
| GET | `/api/games/<id>` | full game record, including saves |
| GET | `/api/games/<id>/rom` | ROM download (supports range requests) |
| GET | `/api/games/<id>/discs` | grouped multi-disc metadata for the player |
| GET | `/api/games/<id>/discset` | M3U ZIP containing every disc in the set |
| GET | `/api/games/<id>/core` | emulator core options and the saved choice |
| POST | `/api/games/<id>/core?core=<name>` | choose a per-game core; empty resets to default |
| GET | `/api/games/<id>/bios/<filename>` | BIOS file for the game's system (filename must match the configured BIOS) |
| GET | `/api/bios?library=<id>` | BIOS status for every supported system |
| POST | `/api/bios?platform=psx&library=1&filename=scph5501.bin` | upload a BIOS (raw body) |
| DELETE | `/api/bios?platform=psx&library=1` | remove a BIOS |
| GET | `/api/games/<id>/art?kind=box` | artwork (`box`, `screenshot`, `marquee`, `fanart`, `video`) |
| POST | `/api/games/<id>/art?kind=box&ext=png` | upload artwork (raw body, `png`/`jpg`/`webp`/`gif`) |
| GET | `/api/games/<id>/video` | video download |
| GET | `/api/games/<id>/saves` | list save files |
| GET | `/api/games/<id>/saves/<kind>/<file>` | download a save (`?version=<timestamp>` for an earlier version) |
| GET | `/api/games/<id>/saves/<kind>/<file>?versions=1` | list retained save versions |
| POST | `/api/games/<id>/saves?kind=save&filename=x.srm` | upload a save (raw body) |
| POST | `/api/games/<id>/saves/<kind>/<file>?restore=<timestamp>` | restore a save version |
| DELETE | `/api/games/<id>/saves/<kind>/<file>` | delete a save and its history |
| POST | `/api/games/<id>/user?favorite=1&status=playing&rating=4&notes=...` | update user data; `play=1` records a play, `seconds=N` adds play time |
| POST | `/api/games/<id>/metadata?title=...&platform=...&release_date=...` | update metadata and write `gamelist.xml` |
| POST | `/api/upload?platform=gb&filename=x.gb&library=1&overwrite=1` | upload a ROM (raw body) |
| GET | `/api/scan` | scan status: `running`, `games` found so far, `moved`/`skipped`, start and finish times, `error` when it failed |
| POST | `/api/scan` | rescan libraries (`?library=<id>` for one); `?sort=1` organizes loose games into their platform folders and reports `moved`/`skipped`; `?sort=1&dry_run=1&library=<id>` returns the plan without touching files; `?background=1` starts a scan in the background and returns `202` |
| POST | `/api/reset?target=index` | forget the per-directory stamps and re-read every file; ids, favorites, notes and saves are kept; `?background=1` runs the rescan in the background |
| POST | `/api/reset?target=cache` | delete cached multi-disc archives (rebuilt on demand) |
| POST | `/api/reset?target=db` | delete the index, user data and save files, then rescan; ROMs and artwork stay on disk; `?background=1` for the rescan |
| GET/POST | `/api/libraries` | list libraries, or add one with `?name=...&path=...` |
| DELETE | `/api/libraries/<id>` | remove a library |
| POST | `/api/remove-library?id=<id>` | legacy remove endpoint |

Valid statuses are `unplayed`, `playing`, `completed`, `on_hold`, `dropped`
and `replay`.

Writes are raw request bodies for uploads. Query values are URL-encoded; crom
also accepts `+` as a space.

Downloads, artwork and static assets send `ETag` and `Last-Modified` and honour
`If-None-Match`, `If-Modified-Since` and `If-Range`. Scripts, styles and pages
are sent gzip-compressed when the client accepts it; range requests always get
the identity body. Browsers revalidate
artwork cheaply with `304 Not Modified`, and resumable downloads start over
cleanly if the file changed between requests.

## Tests

```sh
make test
```

`tests/smoke.sh` builds the binary, creates a temporary library, starts crom on
a temporary port and exercises scanning, metadata editing, gamelist escaping
and damaged-file repair, downloads, artwork validation, user updates, save
upload/download/delete (including percent signs in filenames), ROM uploads,
root-level gamelists, BIOS upload/download, cue/bin sidecar handling, on-demand
disc archives, library management, orphan cleanup, database schema upgrades,
cross-origin write rejection, conditional requests and Basic auth. It exits
non-zero on the first failure and cleans up after itself.

## License

crom is licensed under the [GNU Affero General Public License, version 3 or
later](LICENSE). Running a modified crom as a network service means offering
its users the corresponding source, as section 13 of the license describes.

Bundled third-party components and their licenses are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
