# Changelog

All notable changes to crom are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and crom uses
[semantic versioning](https://semver.org/): a minor release may add endpoints
or options, a major release may change the database schema in a way that needs
a manual step.

## [Unreleased]

### Changed

- The whole interface now shares one surface language: pill buttons and toggles,
  consistent input and card radii, one section-head style, larger platform and
  collection tiles, library filters in the page header, and a left-aligned
  search field. The README screenshots were refreshed to match.
- Page names now appear only in the top bar. Home, Library, Platforms,
  Collections and Search keep a single summary line (game count, filter
  description or result count) instead of repeating the page name above the
  content.
- Pages and filters now live in the URL. Refresh, bookmark or share a filtered
  library, use the browser's Back and Forward buttons, and get a per-page tab
  title. A game's Back link returns to the exact page and filters it came from,
  including a filtered library, search results, platforms or collections.
- On phones the section links move out of the top bar into a bottom tab bar:
  one large icon above a small label per section, within thumb reach. The
  header keeps the brand and the actions, and the active tab is marked for
  assistive tech.
- Selecting games is faster: shift-click selects a range, "Select all" covers
  the whole filtered library, bulk favorite/status updates travel in batches,
  and the action bar stays on screen while you scroll.
- A rescan now shows a progress bar with a Cancel button and reports what
  changed (added, removed, moved, skipped) instead of only the final count.
- The library toolbar can scope to one library, and a title-sorted library is
  grouped under A–Z headings with a fixed letter index beside the scrollbar.
  The index appears while scrolling, magnifies the hovered letter, and supports
  dragging along it. Home shelves gained scroll arrows.
- The Play button says when it will resume a save, with a Start fresh action
  next to it. Saves and states can be downloaded together as one zip.
- crom is installable from the browser on HTTPS: it ships a web manifest,
  app icons and a small service worker. Dropping a ROM anywhere on the library
  opens the upload dialog, and an in-flight upload can be cancelled.
- Keyboard navigation uses one tab stop per card grid, list and home shelf:
  arrow keys move between covers, Home/End jump to the ends, Space opens the
  focused game and F toggles its favorite. The A–Z index is one tab stop with
  arrow keys. A skip link jumps to the content, and page changes move focus to
  the page name or the search field.
- Notifications can be dismissed, pause while hovered or focused, and keep
  errors on screen longer. Destructive actions use a styled confirmation
  dialog instead of the browser's native prompt.

### Fixed

- Search always covers the whole collection. Entering Search from a filtered
  library no longer carries the platform, status, favorite or library filter
  into the results.

- Select mode no longer survives navigation: opening Platforms, Collections
  or Search clears the selection and hides the bulk bar.
- The library grid is no longer an ARIA live region; result counts are
  announced instead of re-reading every card after a filter change.

### Fixed

- Selecting games no longer paints a native button background over the cover
  and hides the title; the selection checkbox now sits on the cover.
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
