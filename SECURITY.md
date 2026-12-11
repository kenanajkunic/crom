# Security policy

## Supported versions

crom is pre-1.0. Security fixes land on `main` and in the latest release. Older
tags are not maintained; upgrade to the newest release before reporting.

## Reporting a vulnerability

Please do not open a public issue for a security problem.

Use GitHub's private vulnerability reporting on this repository:
**Security → Advisories → Report a vulnerability**. That opens a private
discussion with the maintainer and gives you a place to attach a proof of
concept and patches.

Useful details:

- crom version (`/api/health`) and how it is deployed (systemd, Docker, proxy)
- whether authentication and TLS are enabled
- the affected endpoint or file type and the steps to reproduce
- the impact you expect, for example path traversal, code execution, or access
  to files outside the library

You can expect an acknowledgement within a few days. Please give the fix a
reasonable amount of time to ship before disclosing the issue publicly.

## Scope

crom runs with the permissions of its service user and reads untrusted files
from the library, uploads, and `gamelist.xml`. Reports are especially welcome
for:

- path traversal or access outside a library or the state directory
- request handling in `src/server.c`, including authentication and CSRF checks
- archive and disc-set parsing (`src/zip.c`, `src/scan.c`)
- XML parsing of `gamelist.xml` (`src/gamelist.c`)
- upload handling, image type detection and size limits

The bundled EmulatorJS assets are third-party code; report those upstream first.
Issues in how crom serves or isolates them are still in scope here.
