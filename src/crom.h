#ifndef CROM_H
#define CROM_H

#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>

#define CROM_VERSION "0.2.0"
#define CROM_PATH_MAX 4096
#define CROM_MAX_LIBRARIES 64

/* ---- dynamic string buffer ------------------------------------------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int failed;
} strbuf;

void sb_init(strbuf *sb);
void sb_free(strbuf *sb);
void sb_reset(strbuf *sb);
int sb_putc(strbuf *sb, char c);
int sb_puts(strbuf *sb, const char *text);
int sb_printf(strbuf *sb, const char *format, ...);
int sb_json_string(strbuf *sb, const char *text);
const char *sb_cstr(strbuf *sb);

/* ---- models ---------------------------------------------------------- */

typedef struct {
    long id;
    char name[160];
    char path[CROM_PATH_MAX];
} library_t;

typedef struct {
    long id;
    long library_id;
    char *platform;
    char *path;       /* relative to the library root */
    char *filename;
    char *title;
    char *sort_title;
    char *region;
    char *revision;
    int disc;
    int year;
    long long size;
    long long mtime;
    char *box_art;    /* paths relative to the library root */
    char *screenshot;
    char *marquee;
    char *fanart;
    char *video;
    char *description;
    char *developer;
    char *publisher;
    char *genre;
    char *players;
    char *release_date;
    double rating;
    int has_rating;
    char *content_key; /* identity of the ROM content, survives renames */
} game_t;

void game_init(game_t *game);
void game_free(game_t *game);

/* ---- database -------------------------------------------------------- */

typedef struct {
    sqlite3 *db;
    /* Dedicated connection for the scanner. Keeping its long write
       transaction off the request connection means an aborted scan cannot
       roll back a user's concurrent update. */
    sqlite3 *scan_db;
    char state_dir[CROM_PATH_MAX];
    char config_dir[CROM_PATH_MAX];
    char db_path[CROM_PATH_MAX];
} crom_db;

int db_open(crom_db *database, char *error, size_t error_size);
void db_close(crom_db *database);
int db_sync_library(crom_db *database, const char *name, const char *path,
                    long *id, int *created, char *error, size_t error_size);
int db_remove_library(crom_db *database, long id);
int db_begin_scan(crom_db *database, long library_id, long *scan_id,
                  sqlite3_stmt **statement, char *error, size_t error_size);
int db_write_game(sqlite3_stmt *statement, long library_id, long scan_id,
                  const game_t *game);
int db_end_scan(crom_db *database, sqlite3_stmt *statement, long library_id,
                long scan_id, long *removed, char *error, size_t error_size);
int db_abort_scan(crom_db *database, sqlite3_stmt *statement);
int db_get_game(crom_db *database, long id, game_t *game,
                char *error, size_t error_size);
int db_game_exists(crom_db *database, long id);
int db_games_json(crom_db *database, const char *platform, const char *query,
                  int favorite, const char *status, long library_id,
                  const char *sort, int limit, int offset, strbuf *out,
                  char *error, size_t error_size);
int db_platforms_json(crom_db *database, strbuf *out, char *error,
                      size_t error_size);
int db_game_json(crom_db *database, long id, strbuf *out, char *error,
                 size_t error_size);
int db_update_user(crom_db *database, long game_id, const char *favorite,
                   const char *status, const char *rating, const char *notes,
                   int mark_played, long play_seconds, char *error,
                   size_t error_size);
int db_update_metadata(crom_db *database, long game_id, const game_t *metadata,
                       char *error, size_t error_size);
int db_game_disc_ids(crom_db *database, long game_id, long **ids,
                     size_t *count, char *error, size_t error_size);
int db_game_discs_json(crom_db *database, long game_id, strbuf *out,
                       char *error, size_t error_size);
int db_list_saves(crom_db *database, long game_id, strbuf *out, char *error,
                  size_t error_size);
int db_add_save(crom_db *database, long game_id, const char *kind,
                const char *filename, long long size, char *error,
                size_t error_size);
int db_remove_save(crom_db *database, long game_id, const char *kind,
                   const char *filename, char *error, size_t error_size);
int db_get_save(crom_db *database, long game_id, const char *kind,
                const char *filename, long long *size,
                long long *updated_at);
int db_get_game_core(crom_db *database, long game_id, char *out,
                     size_t capacity);
int db_set_game_core(crom_db *database, long game_id, const char *core);
int db_set_save_core(crom_db *database, long game_id, const char *kind,
                     const char *filename, const char *core);
int db_library_game_count(crom_db *database, long library_id, long *count);
int db_game_count(crom_db *database, long *count);
int db_last_scan(crom_db *database, long long *when);
int db_clear_dir_stamps(crom_db *database);
int db_reset(crom_db *database, char *error, size_t error_size);

/* A previously indexed file, used to skip unchanged files on a rescan. */
typedef struct {
    long id;
    long long mtime;
    long long size;
    char *path;
    char *content_key;
} game_index_entry;

typedef struct {
    long id;
    long long mtime;
    char *path;
} content_match;

/* Hashed timestamps for one directory, so a rescan can tell at a glance that
   nothing inside it needs re-reading. */
typedef struct {
    char *path;
    unsigned long long art_signature;
    long long gamelist_mtime;
    long long gamelist_size;
} dir_stamp_entry;

int db_load_game_index(crom_db *database, long library_id,
                       game_index_entry **entries, size_t *count, char *error,
                       size_t error_size);
void db_game_index_free(game_index_entry *entries, size_t count);
int db_prepare_game_update(crom_db *database, sqlite3_stmt **statement,
                           char *error, size_t error_size);
int db_update_game_row(sqlite3_stmt *statement, long id, long scan_id,
                       const game_t *game);
int db_find_content_key(crom_db *database, long library_id, const char *key,
                        content_match **matches, size_t *count, char *error,
                        size_t error_size);
void db_content_matches_free(content_match *matches, size_t count);
int db_touch_games(crom_db *database, long scan_id, const long *ids,
                   size_t count, char *error, size_t error_size);
int db_load_dir_stamps(crom_db *database, long library_id,
                       dir_stamp_entry **entries, size_t *count, char *error,
                       size_t error_size);
void db_dir_stamps_free(dir_stamp_entry *entries, size_t count);
int db_save_dir_stamps(crom_db *database, long library_id, long scan_id,
                       const dir_stamp_entry *entries, size_t count, char *error,
                       size_t error_size);
int db_schema_version(crom_db *database);
int db_library_game_ids(crom_db *database, long library_id, long **ids,
                        size_t *count, char *error, size_t error_size);
int db_libraries_json(crom_db *database, strbuf *out, char *error,
                      size_t error_size);

/* ---- scanner --------------------------------------------------------- */

/* Optional hooks for a scan running in the background: cancellation from the
   shutdown path and a progress counter for the status endpoint. */
typedef struct {
    volatile sig_atomic_t *cancel;
    void (*progress)(long games, void *user);
    void *user;
} scan_progress;

int scan_library(crom_db *database, long library_id, const char *root,
                 int sort, const scan_progress *progress, long *games,
                 long *moved, long *skipped, long *added, long *removed,
                 char *error, size_t error_size);
int scan_library_signature(const char *root, unsigned long long *signature);

/* ---- library organizer ----------------------------------------------- */

/* One file move. A move can carry several pairs: a cue/gdi/m3u set moves as
   one unit, and artwork is an optional pair that must not fail the game. */
typedef struct {
    char *from;      /* relative to the library root */
    char *to;        /* relative to the library root */
    int optional;
    int directory;   /* the pair moves a folder rather than a file */
    int applied;     /* set by the executor; used to roll a move back */
} organize_pair_t;

typedef struct {
    char *kind;      /* "file", "set", "folder" or "metadata" */
    char *platform;  /* NULL for metadata moves */
    organize_pair_t *pairs;
    size_t pair_count;
    size_t pair_capacity;
    int applied;
} organize_move_t;

typedef struct {
    char *path;
    char *reason;
} organize_skip_t;

typedef struct {
    organize_move_t *moves;
    size_t move_count;
    size_t move_capacity;
    organize_skip_t *skips;
    size_t skip_count;
    size_t skip_capacity;
    int failed;
} organize_plan_t;

void organize_plan_init(organize_plan_t *plan);
void organize_plan_free(organize_plan_t *plan);

/* Walk one library and either report or perform the moves that put loose
   games into their platform folder. `dry_run` never touches the filesystem. */
int organize_library(const char *root, int dry_run, organize_plan_t *plan,
                     long *moved, long *skipped, char *error,
                     size_t error_size);
int scan_skip_directory(const char *name);
char *metadata_sort_title(const char *title);
int metadata_year_from_date(const char *text);

/* ---- gamelist -------------------------------------------------------- */

/* Write or update this game's entry in the ROM folder's gamelist.xml.
   Artwork paths in game are relative to the library root. */
int gamelist_write_game(const char *library_root, const game_t *game,
                        char *error, size_t error_size);
const char *gamelist_media_dir(const char *kind);

/* ---- platforms ------------------------------------------------------- */

const char *platform_name(const char *slug);
const char *platform_core(const char *slug);
size_t platform_extra_core_count(const char *slug);
const char *platform_extra_core_at(const char *slug, size_t index);
int platform_extra_core_valid(const char *slug, const char *core);
const char *platform_slug_for_dir(const char *dirname);
const char *platform_slug_for_ext(const char *extension);
int platform_valid(const char *slug);
int platform_rom_extension(const char *extension, int has_folder_platform);
int platform_extensions_json(strbuf *out, const char *slug);
int platform_json_all(strbuf *out);
size_t platform_total(void);
const char *platform_slug_at(size_t index);
int platform_slugs_for_query(const char *query, const char **out, int max);

/* ---- sha256 ---------------------------------------------------------- */

typedef struct {
    uint32_t state[8];
    uint64_t length;
    unsigned char buffer[64];
    size_t used;
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const void *data, size_t length);
void sha256_final(sha256_ctx *ctx, unsigned char out[32]);

/* ---- utilities ------------------------------------------------------- */

int make_path(const char *base, const char *relative, char *out,
              size_t capacity);
int path_within(const char *root, const char *candidate);
int mkdir_p(const char *path, char *error, size_t error_size);
int rm_rf(const char *path);
int move_no_clobber(const char *source, const char *target, int directory);
int file_content_key(const char *path, long long size, char out[65]);
char *read_file(const char *path, size_t *size);
int write_file_atomic(const char *path, const char *data, size_t size);
void sanitize_filename(const char *input, char *out, size_t capacity);
const char *mime_type(const char *path);
const char *content_type_for_rom(const char *path);

/* ---- zip writer ------------------------------------------------------ */

typedef struct {
    const char *path;
    const char *name;
} zip_entry_t;

int zip_create(const char *output, const zip_entry_t *entries, size_t count,
               char *error, size_t error_size);

#endif
