# Third-party notices

crom is licensed under the GNU Affero General Public License, version 3 or
later. The full text is in [LICENSE](LICENSE).

## EmulatorJS

Release archives and container images include [EmulatorJS]
(https://github.com/EmulatorJS/EmulatorJS) under the GNU General Public
License, version 3. EmulatorJS runs in the browser and keeps its own notices.

The libretro cores downloaded under `web/emulatorjs/cores/` are separate works
with their own upstream licenses. Run `make emulatorjs` to fetch them, and
check the corresponding upstream projects before redistributing a modified
build.

## Platform icons

The platform icons in `web/icons/platforms/` are covered by
[web/icons/ATTRIBUTIONS](web/icons/ATTRIBUTIONS). Some are adapted from the
Libretro/RetroArch assets project under CC BY 4.0; others are distributed under
AGPL-3.0.

## Runtime dependencies

crom links against libraries provided by the system or the container base
image:

- libmicrohttpd — LGPL-2.1-or-later
- SQLite — public domain
- libxml2 — MIT
- zlib — Zlib

None of these are modified by this project.
