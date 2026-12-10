#include "crom.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const char *slug;
    const char *name;
    const char *core;
    const char *extensions;
    const char *aliases;
} platform_def;

static const platform_def platforms[] = {
    {"nes", "Nintendo Entertainment System", "nes",
     ".nes .unf .unif",
     "nes|famicom|nintendo entertainment system|nintendo|fc"},
    {"snes", "Super Nintendo", "snes",
     ".sfc .smc .swc .fig",
     "snes|super nintendo|super nes|super famicom|sfc"},
    {"n64", "Nintendo 64", "n64",
     ".n64 .z64 .v64 .ndd",
     "n64|nintendo 64"},
    {"gc", "Nintendo GameCube", NULL,
     ".gcm",
     "gamecube|game cube|gc|ngc"},
    {"wii", "Nintendo Wii", NULL,
     ".wbfs .wia",
     "wii|nintendo wii"},
    {"wiiu", "Nintendo Wii U", NULL,
     ".wud .wux .rpx",
     "wii u|wiiu|nintendo wii u"},
    {"switch", "Nintendo Switch", NULL,
     ".nsp .xci",
     "switch|nintendo switch"},
    {"gb", "Game Boy", "gb",
     ".gb",
     "gb|game boy|gameboy|nintendo"},
    {"gbc", "Game Boy Color", "gb",
     ".gbc",
     "gbc|game boy color|gameboy color|nintendo"},
    {"gba", "Game Boy Advance", "gba",
     ".gba",
     "gba|game boy advance|gameboy advance|nintendo"},
    {"nds", "Nintendo DS", "nds",
     ".nds",
     "nds|nintendo ds|ds"},
    {"n3ds", "Nintendo 3DS", NULL,
     ".3ds .cia .cci .cxi",
     "3ds|nintendo 3ds|n3ds"},
    {"vb", "Virtual Boy", "vb",
     ".vb .vboy",
     "virtual boy|vb|nintendo"},
    {"sms", "Sega Master System", "segaMS",
     ".sms",
     "master system|sega master system|sms"},
    {"genesis", "Sega Genesis / Mega Drive", "segaMD",
     ".md .gen .smd",
     "genesis|mega drive|megadrive|sega genesis|sega mega drive"},
    {"gamegear", "Sega Game Gear", "segaGG",
     ".gg",
     "game gear|gamegear|sega game gear|gg"},
    {"segacd", "Sega CD", "segaCD",
     "",
     "sega cd|mega cd|segacd|megacd"},
    {"saturn", "Sega Saturn", "segaSaturn",
     "",
     "saturn|sega saturn"},
    {"dreamcast", "Sega Dreamcast", NULL,
     "",
     "dreamcast|sega dreamcast|dc"},
    {"psx", "Sony PlayStation", "psx",
     ".pbp",
     "ps1|psx|playstation|sony playstation|playstation 1"},
    {"ps2", "Sony PlayStation 2", NULL,
     "",
     "ps2|playstation 2|sony playstation 2"},
    {"ps3", "Sony PlayStation 3", NULL,
     "",
     "ps3|playstation 3|sony playstation 3"},
    {"psp", "PlayStation Portable", "psp",
     ".cso",
     "psp|playstation portable|sony playstation portable|sony"},
    {"psvita", "PlayStation Vita", NULL,
     ".vpk",
     "ps vita|psvita|vita|sony playstation vita|sony"},
    {"xbox", "Microsoft Xbox", NULL,
     "",
     "xbox|microsoft xbox"},
    {"xbox360", "Xbox 360", NULL,
     "",
     "xbox 360|xbox360"},
    {"atari2600", "Atari 2600", "atari2600",
     ".a26",
     "atari 2600|atari2600|vcs"},
    {"atari5200", "Atari 5200", "atari5200",
     ".a52",
     "atari 5200|atari5200"},
    {"atari7800", "Atari 7800", "atari7800",
     ".a78",
     "atari 7800|atari7800"},
    {"lynx", "Atari Lynx", "lynx",
     ".lnx",
     "atari lynx|lynx"},
    {"jaguar", "Atari Jaguar", "jaguar",
     ".j64 .jag",
     "atari jaguar|jaguar"},
    {"pcengine", "PC Engine / TurboGrafx-16", "pce",
     ".pce .sgx",
     "pc engine|pcengine|turbografx|turbografx 16|turbografx16|tg16|pce"},
    {"pcfx", "PC-FX", "pcfx",
     ".pcfx",
     "pc fx|pc-fx|pcfx"},
    {"neogeo", "SNK Neo Geo", "arcade",
     "",
     "neo geo|neogeo|neo-geo"},
    {"neogeocd", "Neo Geo CD", NULL,
     "",
     "neo geo cd|neogeo cd|neogeocd"},
    {"arcade", "Arcade", "arcade",
     "",
     "arcade|mame|fbneo|fba|final burn neo|coin op"},
    {"c64", "Commodore 64", "c64",
     ".d64 .t64 .prg .crt .tap .d81",
     "c64|commodore 64|commodore64"},
    {"amiga", "Commodore Amiga", "amiga",
     ".adf .adz .ipf .hdf .lha",
     "amiga|commodore amiga"},
    {"atarist", "Atari ST", NULL,
     ".st .stx .msa",
     "atari st|atarist"},
    {"dos", "DOS", "dos",
     "",
     "dos|ms dos|msdos"},
    {"scummvm", "ScummVM", NULL,
     "",
     "scummvm|scumm"},
    {"wonderswan", "WonderSwan", "ws",
     ".ws .wsc",
     "wonderswan|wonder swan|wswan"},
    {"ngp", "Neo Geo Pocket", "ngp",
     ".ngp .ngc",
     "neo geo pocket|neo geo pocket color|ngp|ngpc"},
    {"coleco", "ColecoVision", "coleco",
     ".col",
     "colecovision|coleco vision|coleco"},
    {"intellivision", "Intellivision", NULL,
     ".int",
     "intellivision|intv"},
    {"vectrex", "Vectrex", NULL,
     ".vec",
     "vectrex"},
    {"3do", "3DO", "3do",
     "",
     "3do|panasonic 3do"},
    {"amstradcpc", "Amstrad CPC", NULL,
     "",
     "amstrad cpc|amstradcpc|cpc"},
    {"zxspectrum", "ZX Spectrum", NULL,
     ".tzx .tap .z80 .sna",
     "zx spectrum|zxspectrum|spectrum"},
    {"msx", "MSX", NULL,
     ".mx1 .mx2",
     "msx"},
    {"x68000", "Sharp X68000", NULL,
     ".dim",
     "x68000|sharp x68000"},
    {"apple2", "Apple II", NULL,
     ".dsk .do .po",
     "apple ii|apple2|apple 2"},
    {"pico8", "PICO-8", NULL,
     ".p8 .p8.png",
     "pico 8|pico8"},
    {"gameandwatch", "Game & Watch", NULL,
     ".mgw",
     "game and watch|gameandwatch|g&w"},
    {"pokemini", "Pokemon Mini", NULL,
     ".min",
     "pokemon mini|pokemini"},
    {"supervision", "Watara Supervision", NULL,
     ".sv",
     "watara supervision|supervision"},
};

#define PLATFORM_COUNT (sizeof(platforms) / sizeof(platforms[0]))

static void normalize_name(const char *input, char *out, size_t capacity)
{
    size_t used = 0;
    int pending_space = 0;
    for (const unsigned char *p = (const unsigned char *)input; *p; ++p) {
        if (isalnum(*p)) {
            if (pending_space && used && used + 1 < capacity)
                out[used++] = ' ';
            pending_space = 0;
            if (used + 1 < capacity)
                out[used++] = (char)tolower(*p);
        } else {
            pending_space = 1;
        }
    }
    out[used] = '\0';
}

/* Lowercase, drop every separator, keep only letters and digits, so
   "Game Boy Advance", "game-boy advance" and "gameboyadvance" all agree. */
static void compact_name(const char *input, char *out, size_t capacity)
{
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)input; *p; ++p) {
        if (!isalnum(*p))
            continue;
        if (used + 1 < capacity)
            out[used++] = (char)tolower(*p);
    }
    out[used] = '\0';
}

/* Slugs of the platforms a free-text query names, so search can answer
   "gameboy" or "snes" the way the search box promises. */
int platform_slugs_for_query(const char *query, const char **out, int max)
{
    if (!query || !*query || max <= 0)
        return 0;
    char needle[128];
    compact_name(query, needle, sizeof(needle));
    if (strlen(needle) < 2)
        return 0;
    int count = 0;
    for (size_t i = 0; i < PLATFORM_COUNT; ++i) {
        int match = strcmp(platforms[i].slug, needle) == 0;
        if (!match) {
            char compact[256];
            compact_name(platforms[i].name, compact, sizeof(compact));
            match = strstr(compact, needle) != NULL;
        }
        const char *at = platforms[i].aliases;
        while (!match && at && *at) {
            const char *end = strchr(at, '|');
            if (!end)
                end = at + strlen(at);
            char alias[256];
            size_t length = (size_t)(end - at);
            if (length >= sizeof(alias))
                length = sizeof(alias) - 1;
            memcpy(alias, at, length);
            alias[length] = '\0';
            char compact[256];
            compact_name(alias, compact, sizeof(compact));
            match = strstr(compact, needle) != NULL;
            at = *end ? end + 1 : end;
        }
        if (!match)
            continue;
        if (count < max)
            out[count] = platforms[i].slug;
        ++count;
    }
    return count > max ? max : count;
}

const char *platform_slug_for_dir(const char *dirname)
{
    char normalized[256];
    normalize_name(dirname, normalized, sizeof(normalized));
    if (!normalized[0])
        return NULL;
    for (size_t i = 0; i < PLATFORM_COUNT; ++i) {
        const char *aliases = platforms[i].aliases;
        size_t length = strlen(normalized);
        const char *at = aliases;
        while (*at) {
            const char *end = strchr(at, '|');
            if (!end)
                end = at + strlen(at);
            if ((size_t)(end - at) == length &&
                strncasecmp(at, normalized, length) == 0)
                return platforms[i].slug;
            at = *end ? end + 1 : end;
        }
    }
    return NULL;
}

static int extension_in_list(const char *extension, const char *list)
{
    if (!extension || !*extension || !list)
        return 0;
    size_t length = strlen(extension);
    const char *at = list;
    while (*at) {
        while (*at == ' ')
            ++at;
        if (!*at)
            break;
        const char *end = at;
        while (*end && *end != ' ')
            ++end;
        if ((size_t)(end - at) == length &&
            strncasecmp(at, extension, length) == 0)
            return 1;
        at = end;
    }
    return 0;
}

const char *platform_slug_for_ext(const char *extension)
{
    if (!extension || !*extension)
        return NULL;
    for (size_t i = 0; i < PLATFORM_COUNT; ++i)
        if (extension_in_list(extension, platforms[i].extensions))
            return platforms[i].slug;
    return NULL;
}

const char *platform_name(const char *slug)
{
    if (!slug)
        return "Unknown";
    for (size_t i = 0; i < PLATFORM_COUNT; ++i)
        if (strcmp(platforms[i].slug, slug) == 0)
            return platforms[i].name;
    return slug;
}

const char *platform_core(const char *slug)
{
    if (!slug)
        return NULL;
    for (size_t i = 0; i < PLATFORM_COUNT; ++i)
        if (strcmp(platforms[i].slug, slug) == 0)
            return platforms[i].core;
    return NULL;
}

/* EmulatorJS can load more than one core for several systems. The first core
   in platform_def is the system default; these are the extra choices the
   player offers per game. Single-core systems have no entries. */
typedef struct {
    const char *slug;
    const char *cores[4];
} platform_extra_cores;

static const platform_extra_cores extra_cores[] = {
    {"psx", {"mednafen_psx_hw", NULL}},
    {"nes", {"nestopia", NULL}},
    {"n64", {"parallel_n64", NULL}},
    {"nds", {"desmume", "desmume2015", NULL}},
    {"arcade", {"fbalpha2012_cps1", "fbalpha2012_cps2", NULL}},
    {"genesis", {"picodrive", NULL}},
    {"sms", {"genesis_plus_gx", "picodrive", NULL}},
    {"segacd", {"picodrive", NULL}},
};

#define EXTRA_CORE_COUNT (sizeof(extra_cores) / sizeof(extra_cores[0]))

static const platform_extra_cores *extra_core_entry(const char *slug)
{
    if (!slug)
        return NULL;
    for (size_t i = 0; i < EXTRA_CORE_COUNT; ++i)
        if (strcmp(extra_cores[i].slug, slug) == 0)
            return &extra_cores[i];
    return NULL;
}

size_t platform_extra_core_count(const char *slug)
{
    const platform_extra_cores *entry = extra_core_entry(slug);
    if (!entry)
        return 0;
    size_t count = 0;
    while (count < 4 && entry->cores[count])
        ++count;
    return count;
}

const char *platform_extra_core_at(const char *slug, size_t index)
{
    const platform_extra_cores *entry = extra_core_entry(slug);
    if (!entry || index >= 4)
        return NULL;
    return entry->cores[index];
}

int platform_extra_core_valid(const char *slug, const char *core)
{
    if (!slug || !core || !*core)
        return 0;
    size_t count = platform_extra_core_count(slug);
    for (size_t i = 0; i < count; ++i)
        if (strcmp(platform_extra_core_at(slug, i), core) == 0)
            return 1;
    return 0;
}

int platform_valid(const char *slug)
{
    if (!slug)
        return 0;
    for (size_t i = 0; i < PLATFORM_COUNT; ++i)
        if (strcmp(platforms[i].slug, slug) == 0)
            return 1;
    return 0;
}

static int is_generic_extension(const char *extension)
{
    static const char *generic[] = {
        ".zip", ".7z", ".rar", ".iso", ".cue", ".chd", ".gdi", ".cdi",
        ".m3u", ".wbfs", ".wad", ".rvz", ".gcm", ".nsp", ".xci", ".cso",
        ".pkg", ".dsk", ".hdf", ".rom", ".bin",
    };
    for (size_t i = 0; i < sizeof(generic) / sizeof(generic[0]); ++i)
        if (strcasecmp(extension, generic[i]) == 0)
            return 1;
    return 0;
}

static int is_sidecar_extension(const char *extension)
{
    static const char *sidecar[] = {
        ".txt", ".md", ".nfo", ".xml", ".json", ".dat", ".db", ".sqlite",
        ".sav", ".srm", ".state", ".png", ".jpg", ".jpeg", ".webp", ".gif",
        ".bmp", ".mp4", ".webm", ".mkv", ".avi", ".pdf", ".log", ".bak",
        ".tmp", ".ini", ".cfg", ".conf", ".yaml", ".yml",
    };
    for (size_t i = 0; i < sizeof(sidecar) / sizeof(sidecar[0]); ++i)
        if (strcasecmp(extension, sidecar[i]) == 0)
            return 1;
    return 0;
}

int platform_rom_extension(const char *extension, int has_folder_platform)
{
    if (!extension || !*extension)
        return 0;
    if (is_generic_extension(extension))
        return has_folder_platform;
    if (platform_slug_for_ext(extension)) {
        /* Some ROM extensions collide with documents or media (.md, .dat).
           Inside a platform folder they are unambiguous ROMs. */
        if (is_sidecar_extension(extension) && !has_folder_platform)
            return 0;
        return 1;
    }
    return 0;
}

int platform_extensions_json(strbuf *out, const char *slug)
{
    const platform_def *def = NULL;
    for (size_t i = 0; i < PLATFORM_COUNT; ++i) {
        if (strcmp(platforms[i].slug, slug) == 0) {
            def = &platforms[i];
            break;
        }
    }
    if (!def)
        return -1;
    sb_putc(out, '[');
    const char *p = def->extensions;
    int first = 1;
    while (p && *p) {
        while (*p == ' ')
            ++p;
        if (!*p)
            break;
        const char *end = strchr(p, ' ');
        size_t length = end ? (size_t)(end - p) : strlen(p);
        char token[32];
        if (length >= sizeof(token))
            length = sizeof(token) - 1;
        memcpy(token, p, length);
        token[length] = '\0';
        if (!first)
            sb_putc(out, ',');
        sb_json_string(out, token);
        first = 0;
        p = end ? end : p + strlen(p);
    }
    sb_putc(out, ']');
    return out->failed ? -1 : 0;
}

int platform_json_all(strbuf *out)
{
    sb_putc(out, '[');
    for (size_t i = 0; i < PLATFORM_COUNT; ++i) {
        if (i)
            sb_putc(out, ',');
        sb_puts(out, "{\"slug\":");
        sb_json_string(out, platforms[i].slug);
        sb_puts(out, ",\"name\":");
        sb_json_string(out, platforms[i].name);
        sb_puts(out, ",\"core\":");
        if (platforms[i].core)
            sb_json_string(out, platforms[i].core);
        else
            sb_puts(out, "null");
        sb_putc(out, '}');
    }
    sb_putc(out, ']');
    return out->failed ? -1 : 0;
}

size_t platform_total(void)
{
    return PLATFORM_COUNT;
}

const char *platform_slug_at(size_t index)
{
    return index < PLATFORM_COUNT ? platforms[index].slug : NULL;
}
