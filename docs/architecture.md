# Architecture

crom is a small C server that indexes ROM folders and serves a static web app.
This page is for people changing the code or deciding how to operate it; the
[guide](guide.md) covers using it and [deployment](deployment.md) covers running
it in production.

## Principles

1. **Files are authoritative.** ROMs, artwork, saves, BIOS files and
   `gamelist.xml` live on disk. SQLite is an index plus user data. Deleting the
   database and rescanning should give the same library back (favourites,
   notes, play time and save files are the exception, which is why they have
   their own backup story).
2. **No build step for the front end.** `web/` contains plain HTML, CSS and
   JavaScript that a browser can run directly. There is no bundler, package
   manager or transpiler, and third-party player assets are installed locally
   on demand.
3. **One long-running process.** No separate scanner daemon, job queue or
   database server. SQLite runs in the process; background work is a thread.
4. **Safe by default.** Bind to loopback, allow writes only from loopback, and
   make destruction explicit.

## Source map

| File | Responsibility |
| --- | --- |
| `src/server.c` | HTTP routing, auth, request parsing, media serving, uploads, library management, background scan job, directory watcher, shutdown |
| `src/scan.c` | Library walk, platform detection, gamelist merge, artwork discovery, fingerprints, renames, the library organizer |
| `src/db.c` | Schema, migrations, SQLite queries, JSON serialisation of records |
| `src/gamelist.c` | Reading and writing EmulationStation `gamelist.xml` |
| `src/platforms.c` | Platform aliases, extensions, display names and EmulatorJS system IDs |
| `src/json.c` | JSON string escaping helpers |
| `src/util.c` | Paths, string buffers, filesystem helpers, content fingerprints |
| `src/zip.c` | Minimal ZIP writer for multi-disc playlists |
| `src/sha256.c` | SHA-256 used by content fingerprints |
| `web/app.js` | Library, home, platforms, collections, search, metadata editor |
| `web/play.js` | Game overview, emulator launch, saves and BIOS |
| `web/style.css`, `web/play.css` | Shared tokens, themes and page styles |
| `web/theme.js` | Early theme choice, before first paint |
| `tests/smoke.sh` | End-to-end HTTP test suite |

`src/crom.h` holds the shared data model and function declarations. There is no
generated code and no hidden dependency beyond the C libraries in the README.

## Request lifecycle

The server uses libmicrohttpd with one thread per connection, so requests can
run concurrently. SQLite is opened in serialised mode (`SQLITE_OPEN_FULLMUTEX`)
and busy waits for up to 10 seconds; the schema enables WAL and foreign keys.

A request:

1. Is authenticated if a password is configured.
2. Is checked for write permission (loopback, or authenticated, or
   `--allow-remote-writes`).
3. Has its path and query parsed. Paths are validated against the library or
   state directory before any filesystem access.
4. Either reads from SQLite, streams a file, or writes through a temporary file
   that is renamed into place.

JSON endpoints build a `strbuf`, serialise with `db_*_json`, and queue one
response. There is no template layer.

## Scanner

A scan processes one library at a time:

1. **Snapshot the tree.** Walk the library, reading directory names once and
   reusing them for artwork lookups.
2. **Load `gamelist.xml`.** Parse it into a table keyed by ROM path. A file that
   does not parse is renamed to `gamelist.xml.broken` and treated as empty.
3. **Match files.** Detect the platform from the folder, extension or disc
   markers. Clean the filename into a title, region, revision and disc number.
   Merge gamelist fields and find artwork by filename and known media folders.
4. **Fingerprint.** Hash the whole file when it is at most 8 MB; for larger
   files hash the size plus a 4 MB sample from each end. The key is stored with
   the game.
5. **Reconcile.** A known path is updated in place. A missing path whose
   fingerprint now appears elsewhere is treated as a rename and keeps its game
   id, so saves, states, notes, favourites and play time follow the file.
   A copy is a new game.
6. **Commit.** The scan runs in one immediate transaction on a dedicated
   SQLite connection (`database.scan_db`). Request writes use the other
   connection, so a failed scan cannot roll back a user write.

Incremental behaviour comes from directory stamps and file stamps: a directory
whose modification time and gamelist state are unchanged is not re-read, and a
file whose size and mtime still match is not parsed again. The watcher compares
the tree every 15 seconds by default (one `stat` per directory) and re-reads all
files every 20 ticks to catch in-place edits.

`--watch` and the watcher thread only schedule scans; the HTTP endpoints and
the startup scan call the same `scan_libraries` path.

### Organizer

Organizing is a separate, explicit step in `scan.c`. It walks a library
outside any platform folder and builds a plan of file, disc-set, folder and
metadata moves together with the paths it refuses to touch. The preview
(`POST /api/scan?sort=1&dry_run=1&library=<id>`) serialises that plan without
changing the filesystem; the real run builds the same plan and executes it
before the normal scan indexes the new paths. Because a move keeps the file
bytes, the scan adopts the existing row through its content fingerprint, so
game ids, saves and user data survive. The organizer never runs during an
automatic or background scan.

## Data model

Roughly:

- `libraries` — id, name, absolute path, last scan, a scan generation counter
  and directory stamps.
- `games` — one row per ROM or disc entry, with library id, relative path,
  platform, title and sort title, metadata, artwork paths, size, mtime, the
  content key and a scan generation.
- User data — favourite flag, status, rating, notes, play count and play time,
  attached to a game id.
- Saves — kind (`save` or `state`), filename, timestamp and originating core.
- Schema migrations — `PRAGMA user_version` from 1 to the current version, each
  migration wrapped in a transaction. Before upgrading, the database is copied
  with `VACUUM INTO` to `crom.db.pre-vN.bak`; startup also runs
  `PRAGMA quick_check`.

Saves and states are files under the state directory and rows in the database.
When a game disappears, its save directory moves to `saves/.orphaned/`; the
files are never silently deleted. Removing a library removes its index and
moves its saves.

## State directory

```text
$XDG_STATE_HOME/crom/
  crom.db                     catalogue and user data (WAL)
  saves/<game-id>/save/...    save RAM
  saves/<game-id>/state/...   save states, with .history/
  saves/.orphaned/            saves whose game disappeared
  bios/<platform>/...         firmware uploads that are not in a library
  cache/romsets/              cached multi-disc ZIPs
```

Configuration is separate: `$XDG_CONFIG_HOME/crom/libraries.conf`, one
tab-separated `name<TAB>path` per library. Paths in the database are relative
to the library root, so moving a library only needs its configured path
updated.

## Web app

`web/app.js` is one file organised by feature: state, API helpers, rendering,
modals, metadata, selection and bulk actions. The page is split into top-level
views (Home, Library, Platforms, Collections, Search) that are all present in
`index.html` and shown or rebuilt in place.

- Rendering creates DOM nodes directly; there is no virtual DOM. Lists use a
  `DocumentFragment`.
- Images are lazy and `decoding="async"`; cover art fades in after decode
  (`loadImage`). The grid reserves space so covers never crop or shift.
- A view change gets a short fade-and-rise (`animateView`), skipped when
  `prefers-reduced-motion` is set.
- Dialogs move focus in, trap Tab, and restore the trigger. Cards and list rows
  have one interactive target.
- `theme.js` runs in `<head>`, reads `localStorage["crom.theme"]`, then falls
  back to `prefers-color-scheme`, and sets `data-theme` before paint.
- The play page is a separate document and script so the library app is not
  loaded while an emulator runs. The metadata editor lives in `app.js`; the
  game page's **Edit** action links to `/?edit=<id>` rather than duplicating it.

Scripts, styles, HTML and SVG are served `no-cache` and revalidated. Artwork,
ROMs and media use validators, `If-Range` and range requests. Text assets are
gzipped when accepted.

## Tests

`make test` runs `tests/smoke.sh`. It builds the binary, starts throwaway
instances on free ports, creates a temporary library and covers scanning,
metadata and gamelist repair, downloads, artwork validation, saves and
versions, uploads, BIOS, cue/bin sets, library management, schema upgrades,
auth, throttling, conditional requests, background scans and cross-origin
write rejection. It uses only POSIX shell, `curl`, `cmp` and `sed`, and exits on
the first failure.

The web app has no unit-test harness. Changes there are checked in a browser
and with Lighthouse; `app.js` and `play.js` can be syntax-checked with any
JavaScript engine, since they are browser scripts rather than modules.

## When adding a feature

- Prefer changing the smallest layer that owns the behaviour. Scanner rules
  belong in `scan.c`, not in an HTTP handler.
- Keep the database rebuildable: a new derived field should be recoverable from
  the files, and a schema change needs a migration and a test.
- Keep writes atomic and temporary-file based where a reader could see a
  partial file.
- Do not add a front-end dependency without a strong reason. The project's
  value is that `web/` runs as-is and ships with the binary.
- Update `CHANGELOG.md` for user-visible changes and the README for new
  options, environment variables or endpoints.
