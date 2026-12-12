# Changelog

All notable changes to crom are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and crom uses
[semantic versioning](https://semver.org/): a minor release may add endpoints
or options, a major release may change the database schema in a way that needs
a manual step.

## [Unreleased]

### Fixed

- The play page no longer reuses another game's cached ROM when two ROMs have
  the same file size. EmulatorJS cached every download under the last URL
  segment, which is `/rom` for every game. Browser-side caching is now off;
  crom already serves cores, BIOS files and ROMs from the server.
- The systemd unit now points `XDG_STATE_HOME` at `/var/lib` and
  `XDG_CONFIG_HOME` at `/etc`, so crom uses `/var/lib/crom` and `/etc/crom` as
  documented. If you ran the old unit, stop the service and move the contents
  of `/var/lib/crom/crom` up one level (and `/etc/crom/crom` likewise) before
  starting the new version.

## [0.2.0] - 2026-12-11

### Added

- Library organizer with a per-library preview. It moves loose single-file
  games, flat `.cue`/`.gdi`/`.m3u` sets and self-contained game folders into
  platform folders, carries `gamelist.xml`/`media` along, reports conflicts and
  unidentifiable files, and keeps game ids, saves and play time. The plan is
  also available from `POST /api/scan?sort=1&dry_run=1&library=<id>`.
- Release automation: a tag runs the smoke tests, builds Linux amd64 and
  arm64 archives, publishes `SHA256SUMS`, and pushes a multi-arch container
  image to GitHub Container Registry.
- Release archives and container images bundle EmulatorJS.
- `THIRD_PARTY_NOTICES.md` records bundled components and their licenses.

### Changed

- Organizing is always explicit: scans and the watcher never move files, and
  the old global **Sort loose files** action is now an **Organize** action on
  each library.
- crom is licensed under AGPL-3.0-or-later.
- The container image no longer needs a manual `make emulatorjs` step.

## [0.1.0] - 2026-12-11

The first tagged release. crom is a single C binary with a static web front
end; the ROM folders are the source of truth and SQLite is a rebuildable
catalogue.

### Added

- ROM libraries: multiple libraries, recursive scanning, platform detection
  from folder names and extensions, bare-disc sniffing, and EmulationStation
  `gamelist.xml` import.
- Fast rescans: content fingerprints, per-directory stamps, incremental file
  parsing, a directory watcher, and background scans with progress at
  `GET /api/scan`.
- Library tools: loose-file sorting into platform folders, upload with platform
  detection, multi-file and multi-disc sets, and maintenance actions to rebuild
  the index, cache or database.
- Metadata: a per-game editor for title, console, dates, companies, genre,
  players, rating, description, cover art and screenshot; optional
  libretro-thumbnails, Wikipedia and Wikidata helpers; bulk artwork and a
  review queue for missing details.
- Browse and search: Home shelves, live search, platform and status filters,
  grid and list views, favourites, play statuses, bulk selection, and
  keyboard shortcuts.
- Play: EmulatorJS integration, per-game core choice, multi-disc playlists,
  BIOS management, save RAM and save states with ten-version history,
  automatic sync, and play-time tracking.
- Deployment: `make install`, a Dockerfile and Compose file, a systemd unit and
  a launchd agent.
- Security: optional HTTP Basic auth, `--password-file`, per-address throttling
  of wrong passwords, `--access-log`, a loopback-only write default, CSRF
  origin checks, path validation, upload size limits and image type detection.
- UI: dark and light themes that follow the system, an accessibility pass
  (one target per card, labelled dialogs, visible focus, reduced motion),
  100/100/100 Lighthouse on the main pages, lazy-loaded artwork, and short
  page transitions.

### Changed

- Rescans are incremental and the library watcher tracks directories instead
  of every file.
- Static scripts, styles, pages and SVG are served `no-cache`; artwork and
  media keep validators and range support. Scripts and styles are gzipped.
- Metadata edits are written both to `gamelist.xml` and to SQLite, so a
  library remains usable outside crom.

### Fixed

- Scanner writes are isolated from user writes, so a failed scan cannot roll
  back favourites, notes or uploads.
- Save deletion is atomic, shutdown waits for active requests, and save
  directories follow renamed games through their content fingerprint.
- Broken `gamelist.xml` files are renamed rather than overwritten; XML escaping
  and percent signs in save filenames are handled correctly.
- Coverless cards no longer inherit empty-state panel styles, and the layout no
  longer shifts when the scrollbar appears.

### Security

- The database is checked with `PRAGMA quick_check` at startup and backed up
  with `VACUUM INTO` before a schema upgrade.
- Removing a game or library moves saves to `saves/.orphaned/` instead of
  deleting them; clearing them is explicit.
