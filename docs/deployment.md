# Deploying crom

crom is designed to sit on your own machine or home server. This page covers
running it as a service, putting it behind TLS, containers, permissions and
upgrades. The [README](../README.md) documents the individual options and the
[guide](guide.md) covers everyday use.

## Before exposing it

- Keep crom bound to `127.0.0.1` and terminate TLS in a reverse proxy.
- Set a password with `--password-file` (or `CROM_PASSWORD_FILE`) before it can
  be reached from another machine.
- Back up the state directory before upgrades.
- Decide whether the ROM folder should be writable. Browsing, downloads and
  play only need read access; metadata editing, artwork/ROM uploads and
  **Organize** need write access.

## Run as a systemd service

Build and install first:

```sh
make
sudo make install
```

Create the service user and password file:

```sh
sudo useradd --system --home /var/lib/crom --shell /usr/sbin/nologin crom
sudo install -d -o crom -g crom -m 0750 /var/lib/crom /etc/crom
sudo install -o crom -g crom -m 0600 /dev/null /etc/crom/password
printf '%s\n' 'choose-a-long-password' | sudo tee /etc/crom/password >/dev/null
sudo chown crom:crom /etc/crom/password
```

The service user needs read access to the ROM folder. If you want metadata
edits or uploads, it needs write access there too:

```sh
sudo chown -R root:crom /srv/roms
sudo chmod -R g+rX /srv/roms
sudo chmod -R g+w /srv/roms          # only for a writable library
```

Install the unit:

```sh
sudo cp packaging/crom.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now crom
```

The shipped unit binds to loopback and keeps state in `/var/lib/crom` and
configuration in `/etc/crom`. Edit its `ExecStart` to add the password and
access log:

```ini
ExecStart=/usr/local/bin/crom --host 127.0.0.1 --port 8098 \
    --password-file=/etc/crom/password --access-log
```

If you prefer a drop-in (`systemctl edit crom`), clear the old command first:

```ini
[Service]
ExecStart=
ExecStart=/usr/local/bin/crom --host 127.0.0.1 --port 8098 \
    --password-file=/etc/crom/password --access-log
```

For a read-only library, harden the unit further:

```ini
ProtectSystem=strict
ProtectHome=read-only
ReadWritePaths=/var/lib/crom
PrivateTmp=true
NoNewPrivileges=true
```

For a writable library, replace `ReadWritePaths` with the ROM path (multiple
paths are allowed):

```ini
ReadWritePaths=/var/lib/crom /srv/roms
```

Then:

```sh
sudo systemctl restart crom
systemctl status crom
journalctl -u crom -f
```

## Run with launchd (macOS)

Install the binary and assets, then copy the agent:

```sh
sudo make install
cp packaging/app.crom.server.plist ~/Library/LaunchAgents/
```

Edit the plist and replace `CHANGE_ME` with your user name. Add
`EnvironmentVariables` so state and configuration have a predictable home:

```xml
<key>EnvironmentVariables</key>
<dict>
  <key>XDG_STATE_HOME</key>
  <string>/Users/YOURNAME/.local/state</string>
  <key>XDG_CONFIG_HOME</key>
  <string>/Users/YOURNAME/.config</string>
</dict>
```

Then load it:

```sh
launchctl bootstrap gui/$(id -u) ~/Library/LaunchAgents/app.crom.server.plist
```

Logs go to the path in `StandardOutPath` / `StandardErrorPath`.

## Docker

Published images bundle EmulatorJS, so in-browser play works without a separate
download. Replace `OWNER` with the GitHub user or organisation that publishes
the image:

```sh
docker pull ghcr.io/OWNER/crom:latest
docker run -d --name crom -p 127.0.0.1:8098:8098 \
  -v "$PWD/roms:/roms:ro" \
  -v crom-state:/state -v crom-config:/config \
  ghcr.io/OWNER/crom:latest
```

To build from source instead, run `docker compose up -d --build`; the image
build fetches EmulatorJS itself.

The compose file publishes `8098`, mounts `./roms` read-only and keeps state
and configuration in named volumes.

The image runs as root, which matters in two ways:

- With `./roms:/roms:ro`, metadata edits, uploads and organizing fail with a
  permission error. That is the safe default for a library you manage on the
  host.
- To edit and upload from crom, mount the folder read-write and make sure the
  container user can write to it. The simplest option is to match your host
  user:

```yaml
services:
  crom:
    user: "1000:1000"
    volumes:
      - ./roms:/roms
      - ./state:/state
      - ./config:/config
```

Create `state/` and `config/` first and `chown` them to the same uid. Otherwise
Docker creates root-owned volumes and crom cannot write its database.

Set a password before publishing the port beyond localhost:

```yaml
    environment:
      CROM_PASSWORD: change-me
```

The container starts on `0.0.0.0`, so either keep the published port bound to
`127.0.0.1`:

```yaml
    ports:
      - "127.0.0.1:8098:8098"
```

or put a TLS proxy in front of it.

There is no health check in the image because the slim runtime has no HTTP
client. Monitor `/api/health` from outside, from a sidecar, or from the host:

```sh
curl -fsS http://127.0.0.1:8098/api/health
```

## Reverse proxy and TLS

crom speaks plain HTTP and speaks it best on loopback. Give it a hostname in
nginx or Caddy and let the proxy handle certificates.

### nginx

The `http2 on` directive needs nginx 1.25.1 or newer; on older versions use
`listen 443 ssl http2;` instead.

```nginx
server {
    listen 443 ssl;
    http2 on;
    server_name roms.example.com;

    ssl_certificate     /etc/letsencrypt/live/roms.example.com/fullchain.pem;
    ssl_certificate_key /etc/letsencrypt/live/roms.example.com/privkey.pem;

    # ROM uploads can be up to 8 GB.
    client_max_body_size 8g;
    proxy_read_timeout 3600s;
    proxy_send_timeout 3600s;

    location / {
        proxy_pass http://127.0.0.1:8098;
        proxy_http_version 1.1;
        proxy_set_header Host $host;
        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
        proxy_set_header X-Forwarded-Proto $scheme;

        # Stream large uploads instead of buffering them to disk first.
        proxy_request_buffering off;
    }
}

server {
    listen 80;
    server_name roms.example.com;
    return 301 https://$host$request_uri;
}
```

`Host` must reach crom unchanged; it is part of the cross-origin write check.
Range requests for resumable ROM downloads pass through nginx by default.

### Caddy

Caddy obtains and renews certificates automatically (Caddy 2.7 or newer for
`request_body`):

```caddyfile
roms.example.com {
    request_body {
        max_size 8GB
    }

    reverse_proxy 127.0.0.1:8098 {
        flush_interval -1
    }
}
```

If Caddy runs on another host or in another container, bind crom to the
private interface it can reach (`--host 0.0.0.0` or a VPN address) and firewall
port 8098 so only the proxy can connect.

### Where authentication lives

Two models work:

1. **crom does Basic auth** (recommended). Pass `--password-file` and let the
   proxy forward the `Authorization` header. Authenticated clients may write
   from any address, so uploads and edits work through the proxy.
2. **The proxy does auth**, for example Caddy `basic_auth` or nginx
   `auth_basic`, and crom stays on loopback without a password. crom sees every
   request as local and permits writes. This moves user management to the
   proxy, but crom's own password throttling no longer applies to clients. A
   proxy on another host cannot use this model unless crom is started with
   `--allow-remote-writes`, which trusts the network between them.

Do not expose crom directly to the internet without either one.

### Client addresses behind a proxy

crom does not read `X-Forwarded-For`. That has two visible effects:

- `--access-log` records the proxy's address as the client.
- Wrong-password throttling counts all proxied clients in one bucket. Correct
  credentials are still accepted, so this cannot lock you out; it only means a
  burst of failures from one person can temporarily stop another from retrying
  with a wrong password.

If you need per-client addresses, terminate auth at the proxy or wait for a
proxy-aware option. The access log is still useful for method, path, status and
duration.

## Permissions

| Path | Read | Write |
| --- | --- | --- |
| ROM library | required | only for metadata/artwork/ROM uploads and organizing |
| `$XDG_STATE_HOME/crom` | required | required (database, saves, cache, BIOS) |
| `$XDG_CONFIG_HOME/crom` | required | required (library list) |
| `bios/` inside a library or the state directory | required | only when uploading BIOS |

Run crom as a dedicated user, not as root. If the library is on a network
share, make sure SQLite still runs on local disk; the database is not stored in
the library.

## Backups

Back up the state directory (database, saves and rebuildable disc cache) and
your ROM folder. With crom stopped, copy the directory. While it runs, use a
consistent SQLite copy:

```sh
sqlite3 /var/lib/crom/crom.db ".backup '/backup/crom.db'"
```

Copy `saves/` at the same time, or use a filesystem snapshot that includes both.
Before a schema upgrade crom writes `crom.db.pre-vN.bak` next to the database,
so there is always a pre-upgrade copy.

## Upgrades

1. Back up the state directory.
2. Stop the service.
3. `make install` (or pull the new image).
4. Start the service.

Migrations run automatically. A database created by a newer crom is refused
rather than modified, so downgrades need a backup. Startup checks the database
with `PRAGMA quick_check` and refuses to open a corrupt file.

## Operational checklist

- [ ] crom listens on loopback or a firewalled private interface.
- [ ] TLS terminates at the proxy.
- [ ] A password is set, or the proxy authenticates every request.
- [ ] ROM library permissions match your choice of read-only or writable.
- [ ] State and configuration directories are writable by the crom user.
- [ ] Backups cover `crom.db` and `saves/`.
- [ ] `/api/health` is monitored.
- [ ] `--access-log` is on if you need request auditing.
