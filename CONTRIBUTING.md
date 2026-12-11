# Contributing to crom

Thanks for helping. crom is intentionally small: a C server, a static front end
and one end-to-end test script. Keeping it that way is part of the design.

## Before you start

- Read the [architecture](docs/architecture.md) page and the relevant part of
  the [guide](docs/guide.md).
- For anything larger than a fix, open an issue first so the shape of the
  change can be agreed before you write it.
- Never commit ROMs, BIOS files, saves, databases, EmulatorJS downloads or
  personal paths. `.gitignore` covers the usual cases, but check `git status`.

## Build and test

Install the dependencies listed in the [README](README.md#requirements), then:

```sh
make
make test
```

`make test` needs `curl`, `cmp` and `sed`, and starts its own server on free
ports. It must pass before a change is ready. For a quick manual run:

```sh
make run          # serves ./games on http://127.0.0.1:8098
```

Install EmulatorJS assets only if you are testing the player:

```sh
make emulatorjs
```

They are gitignored and must not be added to a commit.

## C changes

- Target C11 and the warnings already in the Makefile
  (`-Wall -Wextra -Wpedantic`). Do not silence a warning; fix the cause.
- Do not add a dependency unless it is already required by the project. The
  build should stay a single `cc` invocation.
- Every fallible call needs a path that reports an error and leaves state
  consistent. Prefer the existing `error`/`error_size` convention.
- Files are written through a temporary file in the destination directory and
  renamed into place. Keep that property for new writes.
- Paths arriving from HTTP must be validated against the library or state
  directory; do not build a path by concatenation and hope.
- Use the existing `strbuf` helpers instead of fixed-size formatting where a
  value can be long.
- A schema change needs a migration in `db.c`, a bump of
  `CROM_SCHEMA_VERSION`, and a test. Old databases must still open.

## Web changes

- Plain HTML, CSS and JavaScript. No bundler, framework, package manager or
  remote runtime dependency. New assets belong under `web/` and ship with
  `make install`.
- Follow the existing tokens in `web/style.css` (`--text`, `--dim`, `--panel`,
  `--accent`, …) and add light-theme rules through the semantic layer, not with
  page-specific colours.
- Keep one interactive target per card or row. Dialogs must move focus in,
  trap Tab and restore the trigger.
- Respect `prefers-reduced-motion` for anything that moves, and never animate
  layout properties such as height or width when a transform or opacity will
  do.
- Load content images with `loading="lazy"` and `decoding="async"`; cover art
  should fade in after decode, not pop in.
- There is no JavaScript test runner. Syntax-check the files and test the
  change in a browser, in both themes, with the keyboard, and at a narrow
  width. Lighthouse should stay at 100 for accessibility, best practices and
  SEO on the pages you touched.
- Do not add unlabelled icon buttons, and do not remove focus outlines.

## License

crom is licensed under AGPL-3.0-or-later. By contributing you agree that your
changes are released under the same terms. New third-party code or assets must
be license-compatible and recorded in `THIRD_PARTY_NOTICES.md`.

## Releases

`main` stays releasable. A release commits the version bump in
`src/crom.h`, turns the `CHANGELOG.md` Unreleased section into a dated version
heading, and gets an annotated `vX.Y.Z` tag. Pushing the tag runs the release
workflow: tests, Linux and macOS archives, `SHA256SUMS`, the GitHub release and
the multi-arch container image.

## Commit messages

Use the style already in the log: a lowercase area, a colon, then a short
imperative summary.

```text
scanner: keep a game's identity when its file is renamed
web: fade page changes and artwork, keep images lazy
backend: run scans in the background with progress
```

Explain the why in the body when it is not obvious, including the failure mode
being fixed and how it was verified. Keep unrelated changes in separate
commits.

## Changelog and versioning

- Add user-visible changes under `[Unreleased]` in [CHANGELOG.md](CHANGELOG.md)
  using the existing Added / Changed / Fixed / Security headings.
- The version lives in `CROM_VERSION` in `src/crom.h`. A release moves the
  unreleased entries into a dated version section, bumps the constant and tags
  the commit.
- A database change that needs manual action is a major version; new endpoints
  or options are a minor version.

## Pull request checklist

- [ ] `make test` passes.
- [ ] New behaviour is covered by a smoke test, or the reason it cannot be is
      explained.
- [ ] `CHANGELOG.md` has an entry for anything users will notice.
- [ ] README/docs are updated for new options, environment variables, routes or
      storage paths.
- [ ] The change works in a browser in light and dark themes, with keyboard
      navigation and `prefers-reduced-motion`.
- [ ] No generated files, personal data, ROMs, saves or EmulatorJS assets are
      included.

## Reporting bugs

Include the crom version (`crom --version`), the platform, the relevant
options or environment variables, and the exact steps to reproduce. A minimal
library layout and the server's stderr output are the most useful attachments.
Do not include passwords, BIOS files or save data. Security issues can be
reported as a normal issue with a minimal reproduction; avoid publishing a
working exploit before a fix is available.
