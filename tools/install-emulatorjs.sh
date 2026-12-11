#!/bin/sh
# Download EmulatorJS stable player assets into web/emulatorjs/.
#
# Usage:
#   tools/install-emulatorjs.sh --all
#   tools/install-emulatorjs.sh gambatte snes9x fceumm
#
# Or from the project root:
#   make emulatorjs
#
# Set EMULATORJS_CDN to use a different channel, for example:
#   EMULATORJS_CDN=https://cdn.emulatorjs.org/4.2.3/data make emulatorjs
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DEST="$ROOT/web/emulatorjs"
BASE=${EMULATORJS_CDN:-https://cdn.emulatorjs.org/stable/data}

ALL_CORES="
a5200 beetle_vb melonds fbneo fceumm gambatte gearcoleco smsplus
genesis_plus_gx handy mednafen_ngp mednafen_pce mednafen_pcfx pcsx_rearmed
mednafen_wswan mgba mupen64plus_next opera ppsspp prosystem snes9x
stella2014 virtualjaguar yabause puae vice_x64sc dosbox_pure
"

usage() {
    cat <<EOF
usage: $0 --all
       $0 CORE [CORE ...]

Downloads the EmulatorJS loader, UI, compression helpers and the requested
cores into web/emulatorjs/. Core names come from EmulatorJS, for example:
gambatte (Game Boy), fceumm (NES), snes9x (SNES), genesis_plus_gx (Genesis),
mgba (GBA), mupen64plus_next (N64), pcsx_rearmed (PlayStation).

Use --all to install every core mapped by crom for offline play (~160 MB).
Missing cores can also be fetched from the EmulatorJS CDN at runtime.
EOF
}

fetch() {
    relative=$1
    mkdir -p "$DEST/$(dirname "$relative")"
    echo "  $relative"
    curl -fsS --retry 3 --retry-delay 1 -o "$DEST/$relative" "$BASE/$relative"
}

download_core() {
    core=$1
    case $core in
        ''|*[!A-Za-z0-9._-]*)
            echo "invalid core name: $core" >&2
            return 1
            ;;
    esac
    for variant in wasm legacy-wasm thread-wasm thread-legacy-wasm; do
        relative="cores/${core}-${variant}.data"
        mkdir -p "$DEST/cores"
        if curl -fsS --retry 2 --retry-delay 1 -o "$DEST/$relative" \
            "$BASE/$relative" 2>/dev/null; then
            echo "  $relative"
        else
            rm -f "$DEST/$relative"
        fi
    done
    relative="cores/reports/${core}.json"
    mkdir -p "$DEST/cores/reports"
    if curl -fsS --retry 2 --retry-delay 1 -o "$DEST/$relative" \
        "$BASE/$relative" 2>/dev/null; then
        echo "  $relative"
    else
        rm -f "$DEST/$relative"
    fi
    # Some cores (PPSSPP) ship an extra asset bundle.
    relative="cores/${core}-assets.zip"
    if curl -fsS --retry 2 --retry-delay 1 -o "$DEST/$relative" \
        "$BASE/$relative" 2>/dev/null; then
        echo "  $relative"
    else
        rm -f "$DEST/$relative"
    fi
}

if [ "$#" -eq 0 ]; then
    usage
    exit 1
fi

cores=
for argument in "$@"; do
    case $argument in
        -h|--help)
            usage
            exit 0
            ;;
        --all)
            cores="$ALL_CORES"
            ;;
        -*)
            echo "unknown option: $argument" >&2
            usage >&2
            exit 1
            ;;
        *)
            cores="$cores $argument"
            ;;
    esac
done

if [ -z "$cores" ]; then
    usage
    exit 1
fi

echo "EmulatorJS assets: $BASE"
echo "Install directory:  $DEST"
mkdir -p "$DEST"

echo "Base files"
for relative in \
    loader.js \
    emulator.min.js \
    emulator.min.css \
    version.json \
    localization/en-US.json \
    cores/cores.json
do
    fetch "$relative"
done

for relative in \
    compression/README.md \
    compression/extract7z.js \
    compression/extractzip.js \
    compression/libunrar.js \
    compression/libunrar.wasm
do
    fetch "$relative"
done

echo "Cores"
for core in $cores; do
    download_core "$core"
done

echo
echo "Done. Reload crom; /api/config should report \"emulatorjs\":true."
