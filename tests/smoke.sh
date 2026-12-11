#!/bin/sh
# End-to-end smoke test for crom. Uses only POSIX sh, curl, cmp and sed.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

find_free_port() {
    candidate=$1
    while [ "$candidate" -lt 65000 ]; do
        code=$(curl -s -o /dev/null --max-time 0.3 -w '%{http_code}' \
            "http://127.0.0.1:$candidate/" 2>/dev/null || true)
        if [ -z "$code" ] || [ "$code" = "000" ]; then
            printf '%s' "$candidate"
            return 0
        fi
        candidate=$((candidate + 1))
    done
    return 1
}

PORT=${CROM_TEST_PORT:-$(find_free_port 18298)}
AUTH_PORT=$(find_free_port $((PORT + 1)))
WATCH_PORT=$(find_free_port $((AUTH_PORT + 1)))
PW_PORT=$(find_free_port $((WATCH_PORT + 1)))
BASE="http://127.0.0.1:$PORT"
AUTH_BASE="http://127.0.0.1:$AUTH_PORT"
WATCH_BASE="http://127.0.0.1:$WATCH_PORT"

TMP=$(mktemp -d "${TMPDIR:-/tmp}/crom-smoke.XXXXXX")
SERVER_PID=
AUTH_PID=
PW_PID=
WATCH_PID=
PASS=0
FAIL=0

cleanup() {
    [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null || true
    [ -n "$AUTH_PID" ] && kill "$AUTH_PID" 2>/dev/null || true
    [ -n "$PW_PID" ] && kill "$PW_PID" 2>/dev/null || true
    [ -n "$WATCH_PID" ] && kill "$WATCH_PID" 2>/dev/null || true
    wait 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

ok() {
    PASS=$((PASS + 1))
    printf 'ok   %s\n' "$1"
}

bad() {
    FAIL=$((FAIL + 1))
    printf 'FAIL %s\n' "$1"
}

check_contains() {
    label=$1
    body=$2
    needle=$3
    case $body in
        *"$needle"*) ok "$label" ;;
        *)
            bad "$label (missing: $needle)"
            printf '%s\n' "$body" | head -c 1200
            printf '\n'
            ;;
    esac
}

check_status() {
    label=$1
    expected=$2
    actual=$3
    if [ "$expected" = "$actual" ]; then
        ok "$label"
    else
        bad "$label (expected $expected, got $actual)"
    fi
}

wait_for_server() {
    base=$1
    pid=$2
    tries=0
    while [ "$tries" -lt 100 ]; do
        if curl -fsS "$base/api/health" >/dev/null 2>&1; then
            return 0
        fi
        if ! kill -0 "$pid" 2>/dev/null; then
            return 1
        fi
        tries=$((tries + 1))
        sleep 0.1
    done
    return 1
}

stop_pid() {
    [ -n "$1" ] || return 0
    kill "$1" 2>/dev/null || true
    wait "$1" 2>/dev/null || true
}

printf '==> building\n'
make >/dev/null

mkdir -p "$TMP/roms/nes/art" "$TMP/roms/snes" "$TMP/state" "$TMP/config"

printf 'NESROMDATA' > "$TMP/roms/nes/Super Mario Bros. (USA) (Rev 1).nes"
printf 'SNESROMDATA' > "$TMP/roms/snes/Legend of Zelda, The (USA).sfc"
printf 'PNGDATA' > "$TMP/roms/nes/art/Super Mario Bros. (USA) (Rev 1).png"

cat > "$TMP/roms/nes/gamelist.xml" <<'XML'
<?xml version="1.0"?>
<gameList>
  <game>
    <path>./Super Mario Bros. (USA) (Rev 1).nes</path>
    <name>Super Mario Bros.</name>
    <desc>A classic platformer.</desc>
    <image>./art/Super Mario Bros. (USA) (Rev 1).png</image>
    <developer>Nintendo</developer>
    <publisher>Nintendo</publisher>
    <genre>Platformer</genre>
    <players>2</players>
    <releasedate>19850913T000000</releasedate>
    <rating>0.9</rating>
  </game>
</gameList>
XML

printf '==> starting crom\n'
XDG_STATE_HOME="$TMP/state" XDG_CONFIG_HOME="$TMP/config" \
    ./build/crom --library "Smoke=$TMP/roms" --host 127.0.0.1 \
    --port "$PORT" --no-watch >"$TMP/server.log" 2>&1 &
SERVER_PID=$!

if ! wait_for_server "$BASE" "$SERVER_PID" ||
   ! grep -q "listening on http://127.0.0.1:$PORT" "$TMP/server.log"; then
    printf 'server did not start on port %s (is it already in use?):\n' "$PORT"
    cat "$TMP/server.log"
    exit 1
fi

printf '==> api basics\n'
check_contains "health" "$(curl -fsS "$BASE/api/health")" '"ok":true'
config=$(curl -fsS "$BASE/api/config")
check_contains "config reports EmulatorJS state" "$config" '"emulatorjs":'
check_contains "config reports writes" "$config" '"writes":true'
check_contains "config reports auth off" "$config" '"auth":false'

libraries=$(curl -fsS "$BASE/api/libraries")
check_contains "library listed" "$libraries" '"name":"Smoke"'
check_contains "library count" "$libraries" '"count":2'

config=$(curl -fsS "$BASE/api/config")
check_contains "config reports schema version" "$config" '"schema":4'

platforms=$(curl -fsS "$BASE/api/platforms")
check_contains "platform summary total" "$platforms" '"total":2'
check_contains "nes platform" "$platforms" '"slug":"nes"'
check_contains "nes core" "$platforms" '"core":"nes"'
check_contains "snes core" "$platforms" '"core":"snes"'
check_contains "platform extensions" "$platforms" '"extensions":['
check_contains "gba extension" "$platforms" '".gba"'

games=$(curl -fsS "$BASE/api/games")
check_contains "games total" "$games" '"total":2'
check_contains "gamelist title" "$games" '"title":"Super Mario Bros."'
check_contains "platform name" "$games" '"platformName":"Nintendo Entertainment System"'
check_contains "region parsed" "$games" '"region":"USA"'

detail=$(curl -fsS "$BASE/api/games/1")
check_contains "detail description" "$detail" '"description":"A classic platformer."'
check_contains "detail developer" "$detail" '"developer":"Nintendo"'
check_contains "detail year" "$detail" '"year":1985'
check_contains "detail art" "$detail" '"box":true'
check_contains "detail core" "$detail" '"core":"nes"'
check_contains "detail play url" "$detail" '"playUrl":"/play/1"'

printf '==> files\n'
curl -fsS -o "$TMP/rom.bin" "$BASE/api/games/1/rom"
if cmp -s "$TMP/rom.bin" "$TMP/roms/nes/Super Mario Bros. (USA) (Rev 1).nes"; then
    ok "ROM download"
else
    bad "ROM download"
fi

curl -fsS -o "$TMP/art.bin" "$BASE/api/games/1/art?kind=box"
if cmp -s "$TMP/art.bin" "$TMP/roms/nes/art/Super Mario Bros. (USA) (Rev 1).png"; then
    ok "artwork download"
else
    bad "artwork download"
fi

curl -fsS -H 'Range: bytes=2-5' -o "$TMP/range.bin" "$BASE/api/games/1/rom"
printf 'SROM' > "$TMP/range-expected.bin"
if cmp -s "$TMP/range.bin" "$TMP/range-expected.bin"; then
    ok "range request"
else
    bad "range request"
fi

check_status "unknown game is 404" 404 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/api/games/99999")"

printf '==> conditional requests\n'
rom="$BASE/api/games/1/rom"
etag=$(curl -sSI "$rom" | tr -d '\r' | sed -n 's/^[Ee][Tt]ag: //p')
last_modified=$(curl -sSI "$rom" | tr -d '\r' |
    sed -n 's/^[Ll]ast-[Mm]odified: //p')
if [ -n "$etag" ] && [ -n "$last_modified" ]; then
    ok "validators present"
else
    bad "validators present"
fi
check_status "etag revalidation" 304 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        -H "If-None-Match: $etag" "$rom")"
check_status "weak etag revalidation" 304 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        -H "If-None-Match: W/$etag" "$rom")"
check_status "stale etag refetches" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        -H 'If-None-Match: "stale"' "$rom")"
check_status "if-modified-since revalidation" 304 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        -H "If-Modified-Since: $last_modified" "$rom")"
check_status "if-modified-since stale" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        -H 'If-Modified-Since: Thu, 01 Jan 1970 00:00:00 GMT' "$rom")"
if [ "$(curl -sS -o /dev/null -w '%{size_download}' \
    -H "If-None-Match: $etag" "$rom")" = "0" ]; then
    ok "304 has no body"
else
    bad "304 has no body"
fi
check_status "if-range resumes" 206 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        -H 'Range: bytes=0-3' -H "If-Range: $etag" "$rom")"
check_status "stale if-range sends full file" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        -H 'Range: bytes=0-3' -H 'If-Range: "stale"' "$rom")"

printf '==> user data\n'
curl -fsS -X POST \
    "$BASE/api/games/1/user?favorite=1&status=playing&rating=4&notes=hello%20world" \
    >/dev/null
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "favorite saved" "$detail" '"favorite":true'
check_contains "status saved" "$detail" '"status":"playing"'
check_contains "rating saved" "$detail" '"userRating":4'
check_contains "notes saved" "$detail" '"notes":"hello world"'

curl -fsS -X POST "$BASE/api/games/1/user?play=1" >/dev/null
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "play count" "$detail" '"playCount":1'

printf '==> play time\n'
curl -fsS -X POST "$BASE/api/games/1/user?seconds=90" >/dev/null
curl -fsS -X POST "$BASE/api/games/1/user?seconds=30" >/dev/null
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "play time accumulated" "$detail" '"playSeconds":120'
curl -fsS -X POST "$BASE/api/games/1/user?seconds=-5" >/dev/null
curl -fsS -X POST "$BASE/api/games/1/user?seconds=100000" >/dev/null
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "play time clamped" "$detail" '"playSeconds":86520'

filtered=$(curl -fsS "$BASE/api/games?favorite=1")
check_contains "favorite filter" "$filtered" '"total":1'
filtered=$(curl -fsS "$BASE/api/games?q=zelda")
check_contains "search filter" "$filtered" '"total":1'
check_contains "search result" "$filtered" '"title":"Legend of Zelda, The"'
filtered=$(curl -fsS "$BASE/api/games?q=snes")
check_contains "search by system name" "$filtered" '"total":1'
filtered=$(curl -fsS "$BASE/api/games?q=nintendo")
check_contains "search by vendor" "$filtered" '"total":2'

health=$(curl -fsS "$BASE/api/health")
check_contains "health reports version" "$health" '"version":"'
check_contains "health reports schema" "$health" '"schema":4'
check_contains "health reports games" "$health" '"games":2'
check_contains "health reports libraries" "$health" '"libraries":1'

printf '==> input edge cases\n'
check_status "unknown game id is 404" 404 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/api/games/2147483647")"
check_status "overflowing game id is 404" 404 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        "$BASE/api/games/999999999999999999999")"
check_status "negative limit tolerated" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/api/games?limit=-10")"
check_status "huge offset tolerated" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/api/games?offset=999999999")"

printf '==> core settings\n'
core=$(curl -fsS "$BASE/api/games/1/core")
check_contains "core options" "$core" '"options":["nestopia"]'
check_contains "core starts default" "$core" '"core":""'
curl -fsS -X POST "$BASE/api/games/1/core?core=nestopia" >/dev/null
core=$(curl -fsS "$BASE/api/games/1/core")
check_contains "core saved" "$core" '"core":"nestopia"'
check_status "invalid core rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        "$BASE/api/games/1/core?core=not-a-core")"
curl -fsS -X POST "$BASE/api/games/1/core?core=" >/dev/null
core=$(curl -fsS "$BASE/api/games/1/core")
check_contains "core reset" "$core" '"core":""'

printf '==> metadata editing\n'
metadata=$(curl -fsS -X POST \
    "$BASE/api/games/1/metadata?title=Super%20Mario%20Bros.&release_date=1985-09-13&developer=Nintendo&publisher=Nintendo&genre=Platformer&players=2&rating=9.5&description=Updated%20description.")
check_contains "metadata title" "$metadata" '"title":"Super Mario Bros."'
check_contains "metadata year" "$metadata" '"year":1985'
check_contains "metadata rating" "$metadata" '"rating":9.5'
check_contains "metadata description" "$metadata" '"description":"Updated description."'

if [ -f "$TMP/roms/nes/gamelist.xml" ] &&
   grep -q '<name>Super Mario Bros.</name>' "$TMP/roms/nes/gamelist.xml" &&
   grep -q '<releasedate>1985-09-13</releasedate>' "$TMP/roms/nes/gamelist.xml"; then
    ok "metadata written to gamelist.xml"
else
    bad "metadata written to gamelist.xml"
    cat "$TMP/roms/nes/gamelist.xml" 2>/dev/null || true
fi

check_status "invalid platform rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        "$BASE/api/games/1/metadata?platform=bogus")"
check_status "invalid rating rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        "$BASE/api/games/1/metadata?rating=99")"
check_status "non-numeric rating rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        "$BASE/api/games/1/metadata?rating=8abc")"

printf '\211PNG\r\n\032\nNEWPNGDATA' > "$TMP/newart.png"
art_upload=$(curl -fsS -X POST --data-binary @"$TMP/newart.png" \
    "$BASE/api/games/1/art?kind=box&ext=png")
check_contains "art upload ok" "$art_upload" '"kind":"box"'
curl -fsS -o "$TMP/newart-out.bin" "$BASE/api/games/1/art?kind=box"
if cmp -s "$TMP/newart-out.bin" "$TMP/newart.png"; then
    ok "uploaded art served"
else
    bad "uploaded art served"
fi
check_status "invalid art kind rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        --data-binary @"$TMP/newart.png" "$BASE/api/games/1/art?kind=bogus")"
check_status "invalid art type rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        --data-binary @"$TMP/newart.png" "$BASE/api/games/1/art?kind=box&ext=txt")"
printf 'NOTANIMAGE' > "$TMP/notimage.png"
check_status "non-image art rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        --data-binary @"$TMP/notimage.png" "$BASE/api/games/1/art?kind=box&ext=png")"
check_status "art extension mismatch rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        --data-binary @"$TMP/newart.png" "$BASE/api/games/1/art?kind=box&ext=jpg")"

printf '==> request origin checks\n'
check_status "cross-origin write rejected" 403 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        -H 'Origin: https://evil.example' "$BASE/api/scan")"
check_status "cross-origin delete rejected" 403 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X DELETE \
        -H 'Origin: null' "$BASE/api/games/1/saves/save/none.srm")"
check_status "same-origin write accepted" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        -H "Origin: $BASE" "$BASE/api/scan")"

printf '==> saves\n'
printf 'SAVEDATA123' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=save&filename=smoke.srm" >/dev/null
saves=$(curl -fsS "$BASE/api/games/1/saves")
check_contains "save listed" "$saves" '"filename":"smoke.srm"'

curl -fsS -o "$TMP/save.bin" "$BASE/api/games/1/saves/save/smoke.srm"
printf 'SAVEDATA123' > "$TMP/save-expected.bin"
if cmp -s "$TMP/save.bin" "$TMP/save-expected.bin"; then
    ok "save download"
else
    bad "save download"
fi

printf '==> save history\n'
printf 'SAVEDATA456' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=save&filename=smoke.srm" >/dev/null
versions=$(curl -fsS "$BASE/api/games/1/saves/save/smoke.srm?versions=1")
check_contains "save version listed" "$versions" '"version":'
version=$(printf '%s' "$versions" |
    sed -n 's/.*"version":\([0-9][0-9]*\).*/\1/p' | head -n 1)
if [ -n "$version" ]; then
    ok "save version extracted"
else
    bad "save version extracted"
fi
curl -fsS -o "$TMP/save-version.bin" \
    "$BASE/api/games/1/saves/save/smoke.srm?version=$version"
printf 'SAVEDATA123' > "$TMP/save-version-expected.bin"
if cmp -s "$TMP/save-version.bin" "$TMP/save-version-expected.bin"; then
    ok "old save version downloadable"
else
    bad "old save version downloadable"
fi
check_status "save version restore" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        "$BASE/api/games/1/saves/save/smoke.srm?restore=$version")"
curl -fsS -o "$TMP/save-restored.bin" \
    "$BASE/api/games/1/saves/save/smoke.srm"
if cmp -s "$TMP/save-restored.bin" "$TMP/save-expected.bin"; then
    ok "save version restored"
else
    bad "save version restored"
fi
curl -fsS -X DELETE "$BASE/api/games/1/saves/save/smoke.srm" >/dev/null
check_status "save history deleted with save" 404 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        "$BASE/api/games/1/saves/save/smoke.srm?versions=1")"
printf 'SAVEDATA123' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=save&filename=smoke.srm" >/dev/null

printf '==> save retention\n'
version=1
while [ "$version" -le 12 ]; do
    printf 'VERSION%s' "$version" | curl -fsS -X POST --data-binary @- \
        "$BASE/api/games/1/saves?kind=save&filename=smoke.srm" >/dev/null
    version=$((version + 1))
done
versions=$(curl -fsS "$BASE/api/games/1/saves/save/smoke.srm?versions=1")
count=$(printf '%s' "$versions" | grep -o '"version":' | wc -l | tr -d ' ')
check_status "save history capped" 10 "$count"
printf 'VERSION12' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=save&filename=smoke.srm" >/dev/null
versions=$(curl -fsS "$BASE/api/games/1/saves/save/smoke.srm?versions=1")
count=$(printf '%s' "$versions" | grep -o '"version":' | wc -l | tr -d ' ')
check_status "identical save not versioned" 10 "$count"

check_status "save traversal rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        "$BASE/api/games/1/saves/save/..%2F..%2Fetc%2Fpasswd")"

printf '==> save cores\n'
printf 'STATE1' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=state&filename=slot.state&core=nestopia" \
    >/dev/null
saves=$(curl -fsS "$BASE/api/games/1/saves")
check_contains "state core recorded" "$saves" '"core":"nestopia"'
curl -fsS -X DELETE "$BASE/api/games/1/saves/state/slot.state" >/dev/null
# A new state under the same name must not inherit the deleted one's core.
printf 'STATE2' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=state&filename=slot.state" >/dev/null
saves=$(curl -fsS "$BASE/api/games/1/saves")
if [ "$(printf '%s' "$saves" | grep -c '"core":"nestopia"')" = "0" ]; then
    ok "deleted save leaves no core behind"
else
    bad "deleted save leaves no core behind"
fi
curl -fsS -X DELETE "$BASE/api/games/1/saves/state/slot.state" >/dev/null

printf 'PERCENT' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=save&filename=100%2525.srm" >/dev/null
curl -fsS -o "$TMP/percent.bin" \
    "$BASE/api/games/1/saves/save/100%2525.srm"
printf 'PERCENT' > "$TMP/percent-expected.bin"
if cmp -s "$TMP/percent.bin" "$TMP/percent-expected.bin"; then
    ok "save filename with percent sign"
else
    bad "save filename with percent sign"
fi
curl -fsS -X DELETE "$BASE/api/games/1/saves/save/100%2525.srm" >/dev/null

printf 'SAVE5' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=state&filename=slot%201.state" >/dev/null
saves=$(curl -fsS "$BASE/api/games/1/saves")
check_contains "state with space listed" "$saves" '"filename":"slot 1.state"'

printf 'CORESTATE' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/1/saves?kind=state&filename=core.state&core=nestopia" >/dev/null
saves=$(curl -fsS "$BASE/api/games/1/saves")
check_contains "state core listed" "$saves" '"core":"nestopia"'
curl -fsS -X DELETE "$BASE/api/games/1/saves/state/core.state" >/dev/null

curl -fsS -X DELETE "$BASE/api/games/1/saves/state/slot%201.state" >/dev/null
saves=$(curl -fsS "$BASE/api/games/1/saves")
check_contains "save still listed" "$saves" '"filename":"smoke.srm"'
if [ "$(printf '%s' "$saves" | grep -c 'slot 1.state')" = "0" ]; then
    ok "deleted state absent"
else
    bad "deleted state absent"
fi

printf '==> ROM upload\n'
upload=$(printf 'GBROM' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/upload?platform=gb&filename=Tetris%20(World).gb")
check_contains "upload scanned" "$upload" '"scanned":true'
check_contains "upload game count" "$upload" '"games":3'

gb=$(curl -fsS "$BASE/api/games?platform=gb")
check_contains "gb game indexed" "$gb" '"title":"Tetris"'
check_contains "gb platform" "$gb" '"platform":"gb"'

check_status "duplicate ROM rejected" 409 \
    "$(printf 'GBROM' | curl -sS -o /dev/null -w '%{http_code}' -X POST \
        --data-binary @- "$BASE/api/upload?platform=gb&filename=Tetris%20(World).gb")"

printf '==> libraries\n'
mkdir -p "$TMP/roms2/genesis"
printf 'GENROM' > "$TMP/roms2/genesis/Sonic (USA).md"
cat > "$TMP/roms2/gamelist.xml" <<'XML'
<?xml version="1.0"?>
<gameList>
  <game>
    <path>./genesis/Sonic (USA).md</path>
    <name>Sonic</name>
  </game>
</gameList>
XML
curl -fsS -X POST \
    "$BASE/api/libraries?name=Second&path=$TMP/roms2" >/dev/null
libraries=$(curl -fsS "$BASE/api/libraries")
check_contains "second library added" "$libraries" '"name":"Second"'
sonic=$(curl -fsS "$BASE/api/games?q=sonic")
check_contains "second library scanned" "$sonic" '"title":"Sonic"'
library_id=$(printf '%s' "$sonic" | sed -n 's/.*"libraryId":\([0-9][0-9]*\).*/\1/p' | head -n 1)
if [ -n "$library_id" ]; then
    ok "library id extracted"
else
    bad "library id extracted"
fi

sonic_id=$(printf '%s' "$sonic" | sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
curl -fsS -X POST \
    "$BASE/api/games/$sonic_id/metadata?developer=Sega" >/dev/null
if grep -q '<developer>Sega</developer>' "$TMP/roms2/gamelist.xml" &&
   [ ! -f "$TMP/roms2/genesis/gamelist.xml" ]; then
    ok "root gamelist updated in place"
else
    bad "root gamelist updated in place"
    cat "$TMP/roms2/gamelist.xml" 2>/dev/null || true
fi

printf 'SONICSAVE' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/$sonic_id/saves?kind=save&filename=sonic.srm" >/dev/null
SONIC_SAVES="$TMP/state/crom/saves/$sonic_id"
if [ -d "$SONIC_SAVES" ]; then
    ok "save directory created"
else
    bad "save directory created"
fi

printf '==> orphan cleanup\n'
mkdir -p "$TMP/state/crom/saves/99999/save"
printf 'ORPHAN' > "$TMP/state/crom/saves/99999/save/orphan.srm"
mkdir -p "$TMP/state/crom/cache/romsets"
printf 'ZIP' > "$TMP/state/crom/cache/romsets/99999-0000000000000000.zip"
printf 'ZIP' > "$TMP/state/crom/cache/romsets/$sonic_id-0000000000000000.zip"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
if [ ! -d "$TMP/state/crom/saves/99999" ]; then
    ok "scan removes saves for missing games"
else
    bad "scan removes saves for missing games"
fi
if [ ! -f "$TMP/state/crom/cache/romsets/99999-0000000000000000.zip" ]; then
    ok "scan removes cached discs for missing games"
else
    bad "scan removes cached discs for missing games"
fi
if [ -f "$TMP/state/crom/cache/romsets/$sonic_id-0000000000000000.zip" ]; then
    ok "scan keeps cached discs for existing games"
else
    bad "scan keeps cached discs for existing games"
fi

curl -fsS -X DELETE "$BASE/api/libraries/$library_id" >/dev/null
if [ ! -d "$SONIC_SAVES" ]; then
    ok "library removal deletes its saves"
else
    bad "library removal deletes its saves"
fi
if [ ! -f "$TMP/state/crom/cache/romsets/$sonic_id-0000000000000000.zip" ]; then
    ok "library removal deletes its cached discs"
else
    bad "library removal deletes its cached discs"
fi

libraries=$(curl -fsS "$BASE/api/libraries")
if [ "$(printf '%s' "$libraries" | grep -c '"name":"Second"')" = "0" ]; then
    ok "library removed"
else
    bad "library removed"
fi
sonic=$(curl -fsS "$BASE/api/games?q=sonic")
check_contains "removed library games gone" "$sonic" '"total":0'

printf '==> rescan\n'
rescan=$(curl -fsS -X POST "$BASE/api/scan")
check_contains "rescan ok" "$rescan" '"ok":true'
check_contains "rescan count" "$rescan" '"games":3'
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "metadata survives rescan" "$detail" '"rating":9.5'
check_contains "uploaded art survives rescan" "$detail" '"box":true'

printf '==> concurrency\n'
# User writes issued while a scan runs must land in the database. The scanner
# uses its own connection so an aborted scan cannot roll them back.
scan_code=0
curl -sS -o /dev/null -X POST "$BASE/api/scan" &
scan_job=$!
write_code=$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
    "$BASE/api/games/1/user?favorite=1&status=completed&notes=concurrent" \
    2>/dev/null) || scan_code=1
wait "$scan_job" || scan_code=1
check_status "concurrent user write accepted" 200 "$write_code"
check_status "concurrent scan completed" 0 "$scan_code"
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "concurrent favorite kept" "$detail" '"favorite":true'
check_contains "concurrent status kept" "$detail" '"status":"completed"'
check_contains "concurrent notes kept" "$detail" '"notes":"concurrent"'

# Repeated scans must reuse the scanner connection without leaking or
# wedging the database.
scan_ok=1
for _ in 1 2 3; do
    curl -fsS -X POST "$BASE/api/scan" >/dev/null || scan_ok=0
done
check_status "repeated scans complete" 1 "$scan_ok"
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "user data survives repeated scans" "$detail" \
    '"notes":"concurrent"'
curl -fsS -X POST "$BASE/api/games/1/user?favorite=0&status=unplayed&notes=" \
    >/dev/null

printf '==> BIOS\n'
printf 'CUEDATA' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/upload?platform=psx&filename=BIOS%20Test.cue" >/dev/null
psx=$(curl -fsS "$BASE/api/games?q=BIOS%20Test")
check_contains "bios game indexed" "$psx" '"platform":"psx"'
psx_id=$(printf '%s' "$psx" | sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
bios=$(curl -fsS "$BASE/api/bios?library=1")
check_contains "bios list includes psx" "$bios" '"platform":"psx"'
printf 'BIOSDATA' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/bios?platform=psx&library=1&filename=scph5501.bin" >/dev/null
bios=$(curl -fsS "$BASE/api/bios?library=1")
check_contains "bios installed" "$bios" '"filename":"scph5501.bin"'
curl -fsS -o "$TMP/bios.bin" "$BASE/api/games/$psx_id/bios"
printf 'BIOSDATA' > "$TMP/bios-expected.bin"
if cmp -s "$TMP/bios.bin" "$TMP/bios-expected.bin"; then
    ok "bios served"
else
    bad "bios served"
fi
curl -fsS -o "$TMP/bios-named.bin" \
    "$BASE/api/games/$psx_id/bios/scph5501.bin"
if cmp -s "$TMP/bios-named.bin" "$TMP/bios-expected.bin"; then
    ok "bios served by filename"
else
    bad "bios served by filename"
fi
check_status "bios unknown filename" 404 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        "$BASE/api/games/$psx_id/bios/other.bin")"
check_status "bios head" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -I \
        "$BASE/api/games/$psx_id/bios/scph5501.bin")"
check_status "bios filename validated" 400 \
    "$(printf 'x' | curl -sS -o /dev/null -w '%{http_code}' -X POST \
        --data-binary @- "$BASE/api/bios?platform=psx&library=1&filename=junk.bin")"
check_status "bios platform validated" 400 \
    "$(printf 'x' | curl -sS -o /dev/null -w '%{http_code}' -X POST \
        --data-binary @- "$BASE/api/bios?platform=nes&library=1&filename=scph5501.bin")"
curl -fsS -X DELETE "$BASE/api/bios?platform=psx&library=1" >/dev/null
check_status "bios deleted" 404 \
    "$(curl -sS -o /dev/null -w '%{http_code}' \
        "$BASE/api/games/$psx_id/bios")"

printf '==> special characters\n'
printf 'SPECIALROM' > "$TMP/roms/gb/Rock & Roll \"Live\" <GB>.gb"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
special=$(curl -fsS "$BASE/api/games?q=Rock%20%26%20Roll")
check_contains "special filename indexed" "$special" 'Rock & Roll'
special_id=$(printf '%s' "$special" | sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
if [ -n "$special_id" ]; then
    ok "special game id extracted"
else
    bad "special game id extracted"
fi
curl -fsS -X POST \
    "$BASE/api/games/$special_id/metadata?description=A%20%26%20B%20%3Ctag%3E%20%22quoted%22" \
    >/dev/null
if grep -q 'A &amp; B &lt;tag&gt; "quoted"' \
    "$TMP/roms/gb/gamelist.xml"; then
    ok "gamelist escapes special characters"
else
    bad "gamelist escapes special characters"
    cat "$TMP/roms/gb/gamelist.xml" 2>/dev/null || true
fi
curl -fsS -X POST "$BASE/api/scan" >/dev/null
special_detail=$(curl -fsS "$BASE/api/games/$special_id")
check_contains "special characters survive rescan" "$special_detail" \
    'A & B <tag> \"quoted\"'

printf '==> root disc image detection\n'
printf 'ISO9660..........PSP_GAME/SYSDIR/EBOOT.BIN' > "$TMP/roms/Fake PSP Game.iso"
printf 'CD001..........SYSTEM.CNF;1..........' > "$TMP/roms/Fake PS1 Game.bin"
printf 'CD001..........BOOT2=cdrom0:\\SLUS_000.00;1' > "$TMP/roms/Fake PS2 Game.iso"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
iso=$(curl -fsS "$BASE/api/games?q=Fake%20PSP")
check_contains "root ISO detected as PSP" "$iso" '"platform":"psp"'
check_contains "root ISO core" "$iso" '"core":"psp"'
check_contains "root ISO title" "$iso" '"title":"Fake PSP Game"'
ps1=$(curl -fsS "$BASE/api/games?q=Fake%20PS1")
check_contains "root BIN detected as PSX" "$ps1" '"platform":"psx"'
check_contains "root BIN title" "$ps1" '"title":"Fake PS1 Game"'
ps2=$(curl -fsS "$BASE/api/games?q=Fake%20PS2")
check_contains "root ISO detected as PS2" "$ps2" '"platform":"ps2"'

printf '==> disc sets\n'
printf 'FILE "Cue Single.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' \
    > "$TMP/roms/psx/Cue Single.cue"
printf 'SINGLEBIN' > "$TMP/roms/psx/Cue Single.bin"
printf 'FILE "Cue Multi (Track 1).bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\nFILE "Cue Multi (Track 2).bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:02:00\n' \
    > "$TMP/roms/psx/Cue Multi.cue"
printf 'TRACKONE' > "$TMP/roms/psx/Cue Multi (Track 1).bin"
printf 'TRACKTWO' > "$TMP/roms/psx/Cue Multi (Track 2).bin"
printf 'FILE "Two Discs (Disc 1).bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' \
    > "$TMP/roms/psx/Two Discs (Disc 1).cue"
printf 'DISC1DATA' > "$TMP/roms/psx/Two Discs (Disc 1).bin"
printf 'FILE "Two Discs (Disc 2).bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' \
    > "$TMP/roms/psx/Two Discs (Disc 2).cue"
printf 'DISC2DATA' > "$TMP/roms/psx/Two Discs (Disc 2).bin"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
cues=$(curl -fsS "$BASE/api/games?q=Cue")
check_contains "single cue indexed" "$cues" '"title":"Cue Single"'
check_contains "multi cue indexed" "$cues" '"title":"Cue Multi"'
if printf '%s' "$cues" | grep -q '"path":"psx/Cue Single.bin"'; then
    bad "cue bin is not a separate game"
else
    ok "cue bin is not a separate game"
fi
single_id=$(curl -fsS "$BASE/api/games?q=Cue%20Single" |
    sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
multi_id=$(curl -fsS "$BASE/api/games?q=Cue%20Multi" |
    sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
curl -fsS -o "$TMP/cue-single.bin" "$BASE/api/games/$single_id/rom"
if cmp -s "$TMP/cue-single.bin" "$TMP/roms/psx/Cue Single.bin"; then
    ok "single-track cue serves its bin"
else
    bad "single-track cue serves its bin"
fi
curl -fsS -D "$TMP/cue-multi.headers" -o "$TMP/cue-multi.zip" \
    "$BASE/api/games/$multi_id/rom"
check_contains "multi-track cue serves a zip" \
    "$(cat "$TMP/cue-multi.headers")" 'Content-Type: application/zip'
printf 'PK' > "$TMP/zip-magic.bin"
head -c 2 "$TMP/cue-multi.zip" > "$TMP/zip-start.bin"
if cmp -s "$TMP/zip-start.bin" "$TMP/zip-magic.bin"; then
    ok "multi-track archive is a zip"
else
    bad "multi-track archive is a zip"
fi

two_discs=$(curl -fsS "$BASE/api/games?q=Two%20Discs")
check_contains "two-disc set indexed" "$two_discs" '"total":2'
disc_id=$(printf '%s' "$two_discs" |
    sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
disc_set=$(curl -fsS "$BASE/api/games/$disc_id/discs")
disc_count=$(printf '%s' "$disc_set" | grep -o '"id":' | wc -l | tr -d ' ')
check_status "disc set grouped" 2 "$disc_count"
check_contains "second disc listed" "$disc_set" '"disc":2'
curl -fsS -D "$TMP/discset.headers" -o "$TMP/discset.zip" \
    "$BASE/api/games/$disc_id/discset"
check_contains "disc set archive" "$(cat "$TMP/discset.headers")" \
    'Content-Type: application/zip'
head -c 2 "$TMP/discset.zip" > "$TMP/discset-start.bin"
if cmp -s "$TMP/discset-start.bin" "$TMP/zip-magic.bin"; then
    ok "disc set archive is a zip"
else
    bad "disc set archive is a zip"
fi

printf '==> version tags\n'
printf 'GBROM' > "$TMP/roms/gb/Version Test (v1.2).gb"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
versioned=$(curl -fsS "$BASE/api/games?q=Version%20Test")
check_contains "version tag stripped from title" "$versioned" '"title":"Version Test"'

printf '==> damaged gamelist\n'
printf '<gameList><game>' > "$TMP/roms/gb/gamelist.xml"
curl -fsS -X POST \
    "$BASE/api/games/$special_id/metadata?developer=BackupDev" >/dev/null
if [ -f "$TMP/roms/gb/gamelist.xml.broken" ] &&
   grep -q '<developer>BackupDev</developer>' \
       "$TMP/roms/gb/gamelist.xml"; then
    ok "damaged gamelist preserved and replaced"
else
    bad "damaged gamelist preserved and replaced"
    ls -la "$TMP/roms/gb"
fi

printf '==> watcher\n'
mkdir -p "$TMP/watch/roms/nes"
XDG_STATE_HOME="$TMP/watch-state" XDG_CONFIG_HOME="$TMP/watch-config" \
    ./build/crom --library "Watch=$TMP/watch/roms" --host 127.0.0.1 \
    --port "$WATCH_PORT" --watch=1 >"$TMP/watch.log" 2>&1 &
WATCH_PID=$!

if ! wait_for_server "$WATCH_BASE" "$WATCH_PID"; then
    bad "watch server started"
    cat "$TMP/watch.log"
else
    ok "watch server started"
    printf 'WATCHROM' > "$TMP/watch/roms/nes/Watched.nes"
    watched=0
    tries=0
    while [ "$tries" -lt 40 ]; do
        watched=$(curl -fsS "$WATCH_BASE/api/games?q=Watched" |
            sed -n 's/.*"total":\([0-9][0-9]*\).*/\1/p')
        [ "$watched" = "1" ] && break
        sleep 0.25
        tries=$((tries + 1))
    done
    if [ "$watched" = "1" ]; then
        ok "watcher indexes new file"
    else
        bad "watcher indexes new file"
    fi
    rm "$TMP/watch/roms/nes/Watched.nes"
    watched=1
    tries=0
    while [ "$tries" -lt 40 ]; do
        watched=$(curl -fsS "$WATCH_BASE/api/games?q=Watched" |
            sed -n 's/.*"total":\([0-9][0-9]*\).*/\1/p')
        [ "$watched" = "0" ] && break
        sleep 0.25
        tries=$((tries + 1))
    done
    if [ "$watched" = "0" ]; then
        ok "watcher removes deleted file"
    else
        bad "watcher removes deleted file"
    fi
fi
stop_pid "$WATCH_PID"
WATCH_PID=

printf '==> incremental rescan\n'
mkdir -p "$TMP/inc/roms/gb"
printf 'AAAA' > "$TMP/inc/roms/gb/One.gb"
printf 'AAAA' > "$TMP/inc/roms/gb/Two.gb"
cat > "$TMP/inc/roms/gb/gamelist.xml" <<'XML'
<?xml version="1.0"?>
<gameList>
  <game><path>./One.gb</path><name>First Name</name></game>
</gameList>
XML
curl -fsS -X POST \
    "$BASE/api/libraries?name=Inc&path=$TMP/inc/roms" >/dev/null
inc_lib=$(curl -fsS "$BASE/api/libraries" |
    sed -n 's/.*"id":\([0-9][0-9]*\),"name":"Inc".*/\1/p' | head -n 1)
inc=$(curl -fsS "$BASE/api/games?q=First%20Name")
check_contains "incremental library scanned" "$inc" '"total":1'

curl -fsS -X POST "$BASE/api/scan" >/dev/null
inc=$(curl -fsS "$BASE/api/games?q=First%20Name")
check_contains "unchanged rescan keeps titles" "$inc" '"total":1'

cat > "$TMP/inc/roms/gb/gamelist.xml" <<'XML'
<?xml version="1.0"?>
<gameList>
  <game><path>./One.gb</path><name>Second Name</name></game>
</gameList>
XML
curl -fsS -X POST "$BASE/api/scan" >/dev/null
inc=$(curl -fsS "$BASE/api/games?q=Second%20Name")
check_contains "rescan re-reads a changed gamelist" "$inc" '"total":1'

printf 'PNGDATA' > "$TMP/inc/roms/gb/Two-boxart.png"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
inc=$(curl -fsS "$BASE/api/games?q=Two")
check_contains "rescan picks up new artwork" "$inc" '"box":true'

printf 'AAAA-BB' > "$TMP/inc/roms/gb/Two.gb"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
inc=$(curl -fsS "$BASE/api/games?q=Two")
check_contains "rescan picks up a changed file" "$inc" '"size":7'

inc_two=$(curl -fsS "$BASE/api/games?q=Two.gb" |
    sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
curl -fsS -X POST \
    "$BASE/api/games/$inc_two/user?favorite=1&notes=keep%20me" >/dev/null
printf 'INCSAVE' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/$inc_two/saves?kind=save&filename=inc.srm" >/dev/null
mv "$TMP/inc/roms/gb/Two.gb" "$TMP/inc/roms/gb/Two Renamed.gb"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
moved=$(curl -fsS "$BASE/api/games?q=Two%20Renamed")
if [ -n "$inc_two" ]; then
    check_contains "rename keeps the game id" "$moved" "\"id\":$inc_two,"
else
    bad "rename keeps the game id (no id)"
fi
check_contains "rename keeps favorites" "$moved" '"favorite":true'
check_contains "rename keeps notes" "$moved" '"notes":"keep me"'
check_contains "rename keeps saves" "$moved" '"saveCount":1'
if [ -n "$inc_two" ] && [ -d "$TMP/state/crom/saves/$inc_two" ]; then
    ok "rename keeps save files"
else
    bad "rename keeps save files"
fi

rm "$TMP/inc/roms/gb/One.gb"
curl -fsS -X POST "$BASE/api/scan" >/dev/null
inc=$(curl -fsS "$BASE/api/games?q=Second%20Name")
check_contains "rescan drops a deleted file" "$inc" '"total":0'

if [ -n "$inc_lib" ]; then
    curl -fsS -X DELETE "$BASE/api/libraries/$inc_lib" >/dev/null
    ok "incremental library removed"
else
    bad "incremental library id"
fi

printf '==> sorting loose files\n'
mkdir -p "$TMP/sort/roms/Downloads" "$TMP/sort/roms/gb"
printf 'GBLOOSE' > "$TMP/sort/roms/Loose.gb"
printf 'NESLOOSE' > "$TMP/sort/roms/Downloads/Loose.nes"
printf 'DUPROOT' > "$TMP/sort/roms/Dup.gb"
printf 'DUPPLAT' > "$TMP/sort/roms/gb/Dup.gb"
curl -fsS -X POST \
    "$BASE/api/libraries?name=Sort&path=$TMP/sort/roms" >/dev/null
sort_lib=$(curl -fsS "$BASE/api/libraries" |
    sed -n 's/.*"id":\([0-9][0-9]*\),"name":"Sort".*/\1/p' | head -n 1)
sorted=$(curl -fsS -X POST "$BASE/api/scan?sort=1&library=$sort_lib")
check_contains "sort reports moved files" "$sorted" '"moved":2'
check_contains "sort reports skipped files" "$sorted" '"skipped":1'
if [ -f "$TMP/sort/roms/gb/Loose.gb" ] &&
   [ -f "$TMP/sort/roms/nes/Loose.nes" ]; then
    ok "loose files moved into platform folders"
else
    bad "loose files moved into platform folders"
    find "$TMP/sort/roms" -type f
fi
if [ -f "$TMP/sort/roms/Dup.gb" ]; then
    ok "collision left in place"
else
    bad "collision left in place"
fi
sorted=$(curl -fsS "$BASE/api/games?q=Loose")
check_contains "moved files stay indexed" "$sorted" '"path":"gb/Loose.gb"'
if [ -n "$sort_lib" ]; then
    curl -fsS -X DELETE "$BASE/api/libraries/$sort_lib" >/dev/null
fi

printf '==> sorting a loose directory with metadata\n'
mkdir -p "$TMP/sort2/roms/media/box2d" "$TMP/sort2/roms/gbc"
printf 'ALPHA' > "$TMP/sort2/roms/Alpha.gbc"
printf 'PNGDATA' > "$TMP/sort2/roms/media/box2d/Alpha.png"
cat > "$TMP/sort2/roms/gamelist.xml" <<'XML'
<?xml version="1.0"?>
<gameList>
  <game>
    <path>./Alpha.gbc</path>
    <name>Alpha Adventure</name>
    <image>./media/box2d/Alpha.png</image>
  </game>
</gameList>
XML
curl -fsS -X POST \
    "$BASE/api/libraries?name=SortMeta&path=$TMP/sort2/roms" >/dev/null
sort2_lib=$(curl -fsS "$BASE/api/libraries" |
    sed -n 's/.*"id":\([0-9][0-9]*\),"name":"SortMeta".*/\1/p' | head -n 1)
sorted=$(curl -fsS -X POST "$BASE/api/scan?sort=1&library=$sort2_lib")
check_contains "metadata sort moved the ROM" "$sorted" '"moved":1'
if [ -f "$TMP/sort2/roms/gbc/Alpha.gbc" ] &&
   [ -f "$TMP/sort2/roms/gbc/gamelist.xml" ] &&
   [ -f "$TMP/sort2/roms/gbc/media/box2d/Alpha.png" ]; then
    ok "gamelist and media moved with the ROM"
else
    bad "gamelist and media moved with the ROM"
    find "$TMP/sort2/roms" -type f
fi
alpha=$(curl -fsS "$BASE/api/games?q=Alpha%20Adventure")
check_contains "moved metadata keeps the title" "$alpha" '"title":"Alpha Adventure"'
check_contains "moved artwork still resolves" "$alpha" '"box":true'
if [ -n "$sort2_lib" ]; then
    curl -fsS -X DELETE "$BASE/api/libraries/$sort2_lib" >/dev/null
fi

printf '==> organizing preview\n'
mkdir -p "$TMP/org/roms/Downloads" "$TMP/org/roms/gb" "$TMP/org/roms/bios/psx"
printf 'GBORG' > "$TMP/org/roms/Downloads/Preview.gb"
printf 'UNKNOWN' > "$TMP/org/roms/Downloads/Readme.xyz"
printf 'BIOS' > "$TMP/org/roms/bios/psx/scph5501.bin"
curl -fsS -X POST \
    "$BASE/api/libraries?name=Organize&path=$TMP/org/roms" >/dev/null
org_lib=$(curl -fsS "$BASE/api/libraries" |
    sed -n 's/.*"id":\([0-9][0-9]*\),"name":"Organize".*/\1/p' | head -n 1)
org_id=$(curl -fsS "$BASE/api/games?q=Preview" |
    sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
printf 'SAVE' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/$org_id/saves?kind=save&filename=p.srm" >/dev/null
preview=$(curl -fsS -X POST \
    "$BASE/api/scan?sort=1&dry_run=1&library=$org_lib")
check_contains "preview reports dry run" "$preview" '"dryRun":true'
check_contains "preview reports planned moves" "$preview" '"moved":1'
check_contains "preview lists the move" "$preview" \
    '"from":"Downloads/Preview.gb","to":"gb/Preview.gb"'
if [ -f "$TMP/org/roms/Downloads/Preview.gb" ] &&
   [ ! -e "$TMP/org/roms/gb/Preview.gb" ]; then
    ok "preview leaves files in place"
else
    bad "preview leaves files in place"
fi
organized=$(curl -fsS -X POST "$BASE/api/scan?sort=1&library=$org_lib")
check_contains "organize moves the game" "$organized" '"moved":1'
if [ -f "$TMP/org/roms/gb/Preview.gb" ] &&
   [ -f "$TMP/org/roms/Downloads/Readme.xyz" ] &&
   [ -f "$TMP/org/roms/bios/psx/scph5501.bin" ]; then
    ok "unknown files and BIOS stay in place"
else
    bad "unknown files and BIOS stay in place"
fi
detail=$(curl -fsS "$BASE/api/games/$org_id")
check_contains "organize keeps the game id" "$detail" "\"id\":$org_id"
check_contains "organize keeps the save" "$detail" '"saveCount":1'
repeat=$(curl -fsS -X POST "$BASE/api/scan?sort=1&library=$org_lib")
check_contains "organize is a no-op the second time" "$repeat" '"moved":0,"skipped":0'
if [ -n "$org_lib" ]; then
    curl -fsS -X DELETE "$BASE/api/libraries/$org_lib" >/dev/null
fi

printf '==> organizing multi-file sets\n'
mkdir -p "$TMP/sets/roms/psx" "$TMP/sets/roms/Games/Crash"
printf 'SYSTEM.CNFDATA' > "$TMP/sets/roms/Sonic.bin"
printf 'PNGDATA' > "$TMP/sets/roms/Sonic.png"
cat > "$TMP/sets/roms/Sonic.cue" <<'CUE'
FILE "Sonic.bin" BINARY
  TRACK 01 MODE2/2352
CUE
printf 'SYSTEM.CNFDATA' > "$TMP/sets/roms/Games/Crash/Crash.bin"
cat > "$TMP/sets/roms/Games/Crash/Crash.cue" <<'CUE'
FILE "Crash.bin" BINARY
  TRACK 01 MODE2/2352
CUE
curl -fsS -X POST \
    "$BASE/api/libraries?name=Sets&path=$TMP/sets/roms" >/dev/null
sets_lib=$(curl -fsS "$BASE/api/libraries" |
    sed -n 's/.*"id":\([0-9][0-9]*\),"name":"Sets".*/\1/p' | head -n 1)
organized=$(curl -fsS -X POST "$BASE/api/scan?sort=1&library=$sets_lib")
check_contains "sets report two moves" "$organized" '"moved":2'
if [ -f "$TMP/sets/roms/psx/Sonic.cue" ] &&
   [ -f "$TMP/sets/roms/psx/Sonic.bin" ] &&
   [ -f "$TMP/sets/roms/psx/Sonic.png" ] &&
   [ ! -e "$TMP/sets/roms/Sonic.cue" ]; then
    ok "cue set moves flat with its artwork"
else
    bad "cue set moves flat with its artwork"
    find "$TMP/sets/roms" -type f
fi
if [ -f "$TMP/sets/roms/psx/Crash/Crash.cue" ] &&
   [ -f "$TMP/sets/roms/psx/Crash/Crash.bin" ] &&
   [ ! -e "$TMP/sets/roms/Games/Crash/Crash.cue" ]; then
    ok "self-contained game folder moves as a unit"
else
    bad "self-contained game folder moves as a unit"
    find "$TMP/sets/roms" -type f
fi
sets=$(curl -fsS "$BASE/api/games?library=$sets_lib")
check_contains "moved sets stay indexed" "$sets" '"path":"psx/Sonic.cue"'
if [ -n "$sets_lib" ]; then
    curl -fsS -X DELETE "$BASE/api/libraries/$sets_lib" >/dev/null
fi

printf '==> organizing a platform-root library\n'
mkdir -p "$TMP/rootplat/roms/gb"
printf 'GBROOT' > "$TMP/rootplat/roms/gb/Root.gb"
curl -fsS -X POST \
    "$BASE/api/libraries?name=RootPlat&path=$TMP/rootplat/roms/gb" >/dev/null
rootplat_lib=$(curl -fsS "$BASE/api/libraries" |
    sed -n 's/.*"id":\([0-9][0-9]*\),"name":"RootPlat".*/\1/p' | head -n 1)
organized=$(curl -fsS -X POST \
    "$BASE/api/scan?sort=1&library=$rootplat_lib")
check_contains "platform-root library stays put" "$organized" \
    '"moved":0,"skipped":0'
if [ -f "$TMP/rootplat/roms/gb/Root.gb" ] &&
   [ ! -e "$TMP/rootplat/roms/gb/gb/Root.gb" ]; then
    ok "platform-root library is not nested again"
else
    bad "platform-root library is not nested again"
fi
if [ -n "$rootplat_lib" ]; then
    curl -fsS -X DELETE "$BASE/api/libraries/$rootplat_lib" >/dev/null
fi

printf '==> maintenance\n'
curl -fsS -X POST "$BASE/api/games/1/user?favorite=1&notes=keep%20me" >/dev/null
rebuilt=$(curl -fsS -X POST "$BASE/api/reset?target=index")
check_contains "index rebuild ok" "$rebuilt" '"ok":true'
check_contains "index rebuild reports games" "$rebuilt" '"games":'
detail=$(curl -fsS "$BASE/api/games/1")
check_contains "index rebuild keeps favorites" "$detail" '"favorite":true'
check_contains "index rebuild keeps notes" "$detail" '"notes":"keep me"'

mkdir -p "$TMP/state/crom/cache/romsets"
printf 'ZIP' > "$TMP/state/crom/cache/romsets/stale.zip"
check_status "cache reset accepted" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST "$BASE/api/reset?target=cache")"
if [ ! -e "$TMP/state/crom/cache/romsets/stale.zip" ]; then
    ok "cache reset removes archives"
else
    bad "cache reset removes archives"
fi

before=$(curl -fsS "$BASE/api/games?limit=1" |
    sed -n 's/.*"total":\([0-9][0-9]*\).*/\1/p')
check_status "database reset accepted" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST "$BASE/api/reset?target=db")"
after=$(curl -fsS "$BASE/api/games?limit=1" |
    sed -n 's/.*"total":\([0-9][0-9]*\).*/\1/p')
check_status "database reset re-indexes every game" "$before" "$after"
favorites=$(curl -fsS "$BASE/api/games?favorite=1")
check_contains "database reset clears favorites" "$favorites" '"total":0'
if [ ! -d "$TMP/state/crom/saves" ]; then
    ok "database reset clears save files"
else
    bad "database reset clears save files"
fi
check_status "unknown reset target rejected" 400 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST "$BASE/api/reset?target=nope")"

printf '==> orphaned saves\n'
mkdir -p "$TMP/orph/roms/gb"
printf 'ORPHAN' > "$TMP/orph/roms/gb/Orphan.gb"
curl -fsS -X POST \
    "$BASE/api/libraries?name=Orph&path=$TMP/orph/roms" >/dev/null
orph_lib=$(curl -fsS "$BASE/api/libraries" |
    sed -n 's/.*"id":\([0-9][0-9]*\),"name":"Orph".*/\1/p' | head -n 1)
orph_id=$(curl -fsS "$BASE/api/games?q=Orphan" |
    sed -n 's/.*"id":\([0-9][0-9]*\).*/\1/p' | head -n 1)
printf 'SAVE' | curl -fsS -X POST --data-binary @- \
    "$BASE/api/games/$orph_id/saves?kind=save&filename=x.srm" >/dev/null
rm "$TMP/orph/roms/gb/Orphan.gb"
curl -fsS -X POST "$BASE/api/scan?library=$orph_lib" >/dev/null
if [ -d "$TMP/state/crom/saves/.orphaned/$orph_id" ] &&
   [ ! -d "$TMP/state/crom/saves/$orph_id" ]; then
    ok "missing game moves its saves aside"
else
    bad "missing game moves its saves aside"
fi
check_status "orphaned saves cleared" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        "$BASE/api/reset?target=orphans")"
if [ ! -d "$TMP/state/crom/saves/.orphaned" ]; then
    ok "orphaned saves removed"
else
    bad "orphaned saves removed"
fi
if [ -n "$orph_lib" ]; then
    curl -fsS -X DELETE "$BASE/api/libraries/$orph_lib" >/dev/null
fi

printf '==> background scan\n'
started=$(curl -fsS -X POST "$BASE/api/scan?background=1")
check_contains "background scan starts" "$started" '"started":true'
running=true
tries=0
while [ "$tries" -lt 200 ]; do
    status=$(curl -fsS "$BASE/api/scan")
    case $status in
        *'"running":false'*) running=false; break ;;
    esac
    sleep 0.1
    tries=$((tries + 1))
done
check_status "background scan finishes" false "$running"
check_contains "background scan reports games" "$status" '"games":'
check_contains "background index reset starts" \
    "$(curl -fsS -X POST "$BASE/api/reset?target=index&background=1")" \
    '"started":true'
tries=0
while [ "$tries" -lt 200 ]; do
    status=$(curl -fsS "$BASE/api/scan")
    case $status in
        *'"running":false'*) break ;;
    esac
    sleep 0.1
    tries=$((tries + 1))
done
check_contains "background index reset finishes" "$status" '"games":'
check_status "second scan while idle accepted" 202 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -X POST \
        "$BASE/api/scan?background=1")"
tries=0
while [ "$tries" -lt 200 ]; do
    status=$(curl -fsS "$BASE/api/scan")
    case $status in
        *'"running":false'*) break ;;
    esac
    sleep 0.1
    tries=$((tries + 1))
done

printf '==> static files\n'
check_contains "scripts gzip when accepted" \
    "$(curl -sSI -H 'Accept-Encoding: gzip' "$BASE/app.js")" \
    'Content-Encoding: gzip'
check_status "range requests skip compression" 206 \
    "$(curl -sS -o /dev/null -w '%{http_code}' -H 'Accept-Encoding: gzip' \
        -H 'Range: bytes=0-9' "$BASE/app.js")"
check_status "index served" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/")"
check_status "play page served" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/play/1")"
check_status "game overview served" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/game/1")"
check_contains "overview uses player shell" "$(curl -sS "$BASE/game/1")" \
    'id="play-lobby"'
check_status "play script served" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/play.js")"
check_status "platform icon served" 200 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/icons/platforms/nes.svg")"
check_status "path traversal rejected" 404 \
    "$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/../Makefile")"
check_contains "scripts revalidate" "$(curl -sSI "$BASE/app.js")" \
    'Cache-Control: no-cache'

printf '==> password file\n'
printf 'secret\n' > "$TMP/password"
XDG_STATE_HOME="$TMP/pw-state" XDG_CONFIG_HOME="$TMP/pw-config" \
    ./build/crom --library "Smoke=$TMP/roms" --host 127.0.0.1 \
    --port "$PW_PORT" --password-file "$TMP/password" --no-watch \
    >"$TMP/pw.log" 2>&1 &
PW_PID=$!
if wait_for_server "http://127.0.0.1:$PW_PORT" "$PW_PID"; then
    check_status "password file accepted" 200 \
        "$(curl -sS -o /dev/null -w '%{http_code}' -u crom:secret \
            "http://127.0.0.1:$PW_PORT/api/games")"
    check_status "password file still requires auth" 401 \
        "$(curl -sS -o /dev/null -w '%{http_code}' \
            "http://127.0.0.1:$PW_PORT/api/games")"
else
    bad "password file server started"
fi
stop_pid "$PW_PID"
PW_PID=

printf '==> authentication\n'
XDG_STATE_HOME="$TMP/state" XDG_CONFIG_HOME="$TMP/config" \
    ./build/crom --library "Smoke=$TMP/roms" --host 127.0.0.1 \
    --port "$AUTH_PORT" --password secret --no-watch \
    >"$TMP/auth.log" 2>&1 &
AUTH_PID=$!

if ! wait_for_server "$AUTH_BASE" "$AUTH_PID" ||
   ! grep -q "listening on http://127.0.0.1:$AUTH_PORT" "$TMP/auth.log"; then
    bad "auth server started"
    cat "$TMP/auth.log"
else
    ok "auth server started"
    check_status "auth required" 401 \
        "$(curl -sS -o /dev/null -w '%{http_code}' "$AUTH_BASE/api/games")"
    check_status "auth accepted" 200 \
        "$(curl -sS -o /dev/null -w '%{http_code}' -u crom:secret "$AUTH_BASE/api/games")"
    check_contains "config reports auth" \
        "$(curl -fsS -u crom:secret "$AUTH_BASE/api/config")" '"auth":true'
    check_status "wrong password rejected" 401 \
        "$(curl -sS -o /dev/null -w '%{http_code}' -u crom:wrong "$AUTH_BASE/api/games")"
    check_status "malformed authorization rejected" 401 \
        "$(curl -sS -o /dev/null -w '%{http_code}' \
            -H 'Authorization: Basic !!!!' "$AUTH_BASE/api/games")"
    check_status "empty authorization rejected" 401 \
        "$(curl -sS -o /dev/null -w '%{http_code}' \
            -H 'Authorization: Basic ' "$AUTH_BASE/api/games")"
    check_status "non-basic authorization rejected" 401 \
        "$(curl -sS -o /dev/null -w '%{http_code}' \
            -H 'Authorization: Bearer x' "$AUTH_BASE/api/games")"
    check_status "lowercase scheme accepted" 200 \
        "$(curl -sS -o /dev/null -w '%{http_code}' \
            -H 'Authorization: basic Y3JvbTpzZWNyZXQ=' "$AUTH_BASE/api/games")"
    attempts=0
    throttled=0
    while [ "$attempts" -lt 12 ]; do
        throttled=$(curl -sS -o /dev/null -w '%{http_code}' \
            -u crom:wrong "$AUTH_BASE/api/games")
        attempts=$((attempts + 1))
    done
    check_status "repeated failures are throttled" 429 "$throttled"
    check_status "correct password still accepted while throttled" 200 \
        "$(curl -sS -o /dev/null -w '%{http_code}' -u crom:secret \
            "$AUTH_BASE/api/games")"
fi

stop_pid "$AUTH_PID"
AUTH_PID=

printf '\n%d passed, %d failed\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
