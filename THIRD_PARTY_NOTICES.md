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

## Logo

The logo in `logo.svg`, the in-app brand mark and the favicon use the
`game-controller` icon from [Phosphor Icons](https://phosphoricons.com),
adapted to the crom palette.

```text
MIT License

Copyright (c) 2023 Phosphor Icons

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Runtime dependencies

crom links against libraries provided by the system or the container base
image:

- libmicrohttpd — LGPL-2.1-or-later
- SQLite — public domain
- libxml2 — MIT
- zlib — Zlib

None of these are modified by this project.
