<p align="center">
  <img src="logo.svg" width="112" height="112" alt="crom logo">
</p>

<h1 align="center">crom</h1>

<p align="center">
  <strong>A small, self-hosted ROM library.</strong><br>
  Run it in Docker. Open it in a browser. Your files stay on disk.
</p>

<p align="center">
  <a href="https://github.com/kenanajkunic/crom/actions/workflows/ci.yml"><img src="https://github.com/kenanajkunic/crom/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-AGPL--3.0-blue.svg" alt="License: AGPL-3.0"></a>
</p>

<p align="center">
  <img src="screenshots/home.jpg" width="880" alt="crom home screen with continue playing and recently added shelves">
</p>

## Quick links

- [Screenshots](#screenshots)
- [Quick start](#quick-start)
- [Add games](#add-games)
- [Organize](#organize)
- [Metadata](#metadata)
- [Play](#play)
- [BIOS](#bios)
- [Settings](#settings)
- [Backups](#backups)
- [Security](#security)
- [API](#api)
- [Build from source](#build-from-source)
- [License](#license)

## Screenshots

| Library | Game details |
| --- | --- |
| <img src="screenshots/library.jpg" width="430" alt="Library grid with platform and status filters"> | <img src="screenshots/game.jpg" width="430" alt="Game page with cover, play button and details"> |
| **Platforms** | **Playing in the browser** |
| <img src="screenshots/platforms.jpg" width="430" alt="Platform list with game counts"> | <img src="screenshots/play.jpg" width="430" alt="A Game Boy Color game running in the browser"> |

## Quick start

Run the Docker image:

```sh
docker run -d --name crom \
  -p 127.0.0.1:8098:8098 \
  -v /path/to/roms:/roms:ro \
  -v crom-state:/state \
  -v crom-config:/config \
  ghcr.io/kenanajkunic/crom:latest
```

Open <http://127.0.0.1:8098>.

Replace `/path/to/roms` with your ROM folder. crom scans it on first start.

The image includes EmulatorJS, so games play in the browser.

To let crom edit metadata, upload files or organize the library, remove `:ro`.

With Compose, save this as `compose.yml` and run `docker compose up -d`:

```yaml
services:
  crom:
    image: ghcr.io/kenanajkunic/crom:latest
    ports:
      - "127.0.0.1:8098:8098"
    volumes:
      - ./roms:/roms:ro
      - crom-state:/state
      - crom-config:/config

volumes:
  crom-state:
  crom-config:
```

Before other machines can connect, add `-e CROM_PASSWORD=change-me` to the
command.

## Add games

Put each system in its own folder:

```text
roms/
  gb/
    Tetris.gb
  snes/
    Super Mario World.sfc
  psx/
    Final Fantasy VII/
      Final Fantasy VII.cue
      Final Fantasy VII (Track 1).bin
```

crom reads the folder name to find the system. Files in the top folder are
identified by their extension instead.

Keep each disc set together in one folder. The `.cue`, `.gdi` or `.m3u` is the
game. The track files belong to it.

Add more folders in **Manage libraries → Add library**.

## Organize

Open **Manage libraries → Organize**.

crom shows a preview first. When you confirm, it moves loose games into system
folders. It moves `gamelist.xml` and artwork with them. It does not overwrite
files, and it leaves BIOS and unknown files alone.

Scans and automatic rescans never move files.

## Metadata

crom reads EmulationStation `gamelist.xml` files. They hold titles,
descriptions and artwork.

To edit one game, open it and click **Edit**. Changes are saved to
`gamelist.xml` and the database.

Two optional buttons fetch data when clicked:

- **Fetch from libretro** downloads box art or a screenshot.
- **Auto-fill details** suggests a date, companies, genre and description.

For bulk work, open **Manage libraries → Bulk tools**. Nothing is saved until
you confirm.

## Play

Open a game and click **Play**. EmulatorJS runs the game in the browser.

Release archives and Docker images include EmulatorJS. A source build needs:

```sh
make emulatorjs
```

That downloads about 160 MB. To install fewer systems, use
`tools/install-emulatorjs.sh`.

Saves and save states stay on the server. If a system offers more than one
emulator core, pick one in the player.

PlayStation and Saturn games with several discs get a disc menu.

## BIOS

Some systems need a BIOS file. Upload it in **Manage libraries → BIOS**, or put
it here:

```text
<library>/bios/<system>/<file>
<library>/bios/<file>
$XDG_STATE_HOME/crom/bios/<system>/<file>
$XDG_STATE_HOME/crom/bios/<file>
```

| System | Required | Files |
| --- | --- | --- |
| PlayStation | optional | `scph5501.bin`, `scph5500.bin`, `scph5502.bin`, `scph1001.bin`, `scph7001.bin` |
| Sega CD | yes | `bios_CD_U.bin`, `bios_CD_E.bin`, `bios_CD_J.bin` |
| PC-FX | yes | `pcfx.rom` |
| Saturn | yes | `sega_101.bin`, `mpr-17933.bin` |
| 3DO | yes | `panafz10.bin`, `panafz1.bin`, `panafz10e.bin` |
| Atari Lynx | yes | `lynxboot.img` |

## Settings

| Option | Default | What it does |
| --- | --- | --- |
| `--library NAME=PATH` | — | Add a library. Repeatable. |
| `--host ADDRESS` | `127.0.0.1` | Address to listen on. |
| `--port PORT` | `8098` | Port to listen on. |
| `--password` / `--password-file` | off | Turn on password login. |
| `--username NAME` | `crom` | Login name. |
| `--watch[=SECONDS]` / `--no-watch` | on, 15 | Rescan when files change. |
| `--no-scan` | off | Skip the scan at startup. |
| `--access-log` | off | Log one line per request. |
| `--allow-remote-writes` | off | Allow writes from other machines without a password. |
| `--web-root PATH` | `web` | Web assets folder. |

Environment variables: `CROM_PASSWORD`, `CROM_USERNAME`, `CROM_PASSWORD_FILE`,
`CROM_ACCESS_LOG`, `CROM_ALLOW_REMOTE_WRITES`, `CROM_WATCH_SECONDS`.

| Path | What is there |
| --- | --- |
| `$XDG_STATE_HOME/crom` | Database, saves, BIOS and the disc cache. Default `~/.local/state/crom`. |
| `$XDG_CONFIG_HOME/crom` | `libraries.conf`. Default `~/.config/crom`. |
| `$PREFIX/share/crom/web` | Web assets. Default `/usr/local/share/crom/web`. |

## Backups

The state folder holds the database, saves and cache:

- Binary: `$XDG_STATE_HOME/crom` (default `~/.local/state/crom`)
- Docker: the `/state` volume

Stop crom and copy the folder. If it must keep running, back up the database
with SQLite and copy `saves/` at the same time:

```sh
sqlite3 ~/.local/state/crom/crom.db \
  ".backup '/path/to/backup/crom.db'"
```

Before a database upgrade, crom writes `crom.db.pre-vN.bak` next to the
database.

If a game disappears, its saves move to `saves/.orphaned/`. They are not
deleted.

## Security

By default crom listens on `127.0.0.1` and only accepts writes from the same
machine.

Set a password before other machines can reach it:

```sh
crom --password-file /etc/crom/password
```

In Docker, use `-e CROM_PASSWORD` instead.

After ten wrong passwords in a minute, crom returns `429 Too Many Requests`.
Correct passwords still work.

Put nginx in front for HTTPS:

```nginx
server {
    listen 443 ssl;
    server_name roms.example.com;

    ssl_certificate     /etc/letsencrypt/live/roms.example.com/fullchain.pem;
    ssl_certificate_key /etc/letsencrypt/live/roms.example.com/privkey.pem;

    client_max_body_size 8g;

    location / {
        proxy_pass http://127.0.0.1:8098;
        proxy_set_header Host $host;
        proxy_request_buffering off;
    }
}
```

Keep `Host` unchanged. crom uses it to block requests from other sites.

## API

The web app uses these URLs:

| Method | Path | What it does |
| --- | --- | --- |
| GET | `/api/health` | Health check. |
| GET | `/api/games` | List games. |
| GET | `/api/games/<id>` | Game details. |
| GET | `/api/games/<id>/rom` | Download the ROM. |
| GET | `/api/games/<id>/saves` | List saves. |
| POST | `/api/scan` | Scan libraries. |
| POST | `/api/scan?sort=1&dry_run=1&library=<id>` | Preview an organize run. |
| GET / POST | `/api/libraries` | List or add libraries. |
| POST | `/api/upload?library=<id>&platform=gb&filename=x.gb` | Upload a ROM. |

Writes are only allowed from the same machine, from a client with the
password, or with `--allow-remote-writes`.

## Build from source

You need a C compiler, `make`, libmicrohttpd, SQLite 3, libxml2, zlib and
`pkg-config`.

```sh
# Debian / Ubuntu
sudo apt install build-essential pkg-config libmicrohttpd-dev \
  libsqlite3-dev libxml2-dev zlib1g-dev

# macOS
brew install libmicrohttpd sqlite libxml2 pkg-config

make
make test
make emulatorjs
sudo make install
```

`make install` puts the binary in `/usr/local/bin` and the web files in
`/usr/local/share/crom/web`.

Linux archives are on the [releases page](https://github.com/kenanajkunic/crom/releases).
macOS builds from source.

## License

crom is licensed under the [GNU Affero General Public License, version 3 or
later](LICENSE). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for bundled
components.
