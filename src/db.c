#include "crom.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define GAME_COLUMNS \
    "g.id,l.name,g.platform,g.path,g.filename,g.title,g.region,g.revision," \
    "g.disc,g.year,g.size,g.box_art,g.screenshot,g.marquee,g.fanart,g.video," \
    "g.description,g.developer,g.publisher,g.genre,g.players,g.release_date," \
    "g.rating,COALESCE(u.favorite,0),COALESCE(u.status,'unplayed'),u.rating," \
    "COALESCE(u.notes,''),COALESCE(u.play_count,0)," \
    "COALESCE(u.play_seconds,0),COALESCE(u.last_played,0)," \
    "(SELECT COUNT(*) FROM saves s WHERE s.game_id=g.id),g.library_id"

#define GAME_FROM \
    " FROM games g JOIN libraries l ON l.id=g.library_id" \
    " LEFT JOIN user_data u ON u.game_id=g.id"

static void set_error(char *error, size_t size, const char *message)
{
    if (error && size)
        snprintf(error, size, "%s", message);
}

static void set_db_error(char *error, size_t size, sqlite3 *database,
                         const char *prefix)
{
    if (error && size)
        snprintf(error, size, "%s: %s", prefix, sqlite3_errmsg(database));
}

static int character_dir(const char *environment, const char *fallback_suffix,
                         char *out, size_t capacity)
{
    const char *base = getenv(environment);
    char fallback[CROM_PATH_MAX];
    if (!base || !*base) {
        const char *home = getenv("HOME");
        if (!home || !*home)
            return -1;
        int written = snprintf(fallback, sizeof(fallback), "%s/%s", home,
                               fallback_suffix);
        if (written < 0 || (size_t)written >= sizeof(fallback))
            return -1;
        base = fallback;
    }
    int written = snprintf(out, capacity, "%s/crom", base);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

/* Schema version handled by `migrations`. Version 1 is the original layout;
   version 2 gives save_cores a cascading foreign key; version 3 adds the
   directory stamps that let a rescan skip unchanged files; version 4 adds the
   content key that keeps a game's identity across renames. */
#define CROM_SCHEMA_VERSION 4

static const char *schema =
    "PRAGMA journal_mode=WAL;"
    "PRAGMA synchronous=NORMAL;"
    "PRAGMA foreign_keys=ON;"
    "CREATE TABLE IF NOT EXISTS libraries("
    " id INTEGER PRIMARY KEY,"
    " name TEXT NOT NULL UNIQUE,"
    " path TEXT NOT NULL UNIQUE,"
    " scan_id INTEGER NOT NULL DEFAULT 0,"
    " scanned_at INTEGER NOT NULL DEFAULT 0);"
    "CREATE TABLE IF NOT EXISTS games("
    " id INTEGER PRIMARY KEY,"
    " library_id INTEGER NOT NULL REFERENCES libraries(id) ON DELETE CASCADE,"
    " platform TEXT NOT NULL,"
    " path TEXT NOT NULL,"
    " filename TEXT NOT NULL,"
    " title TEXT NOT NULL,"
    " sort_title TEXT NOT NULL,"
    " region TEXT,"
    " revision TEXT,"
    " disc INTEGER NOT NULL DEFAULT 0,"
    " year INTEGER,"
    " size INTEGER NOT NULL DEFAULT 0,"
    " mtime INTEGER NOT NULL DEFAULT 0,"
    " box_art TEXT,"
    " screenshot TEXT,"
    " marquee TEXT,"
    " fanart TEXT,"
    " video TEXT,"
    " description TEXT,"
    " developer TEXT,"
    " publisher TEXT,"
    " genre TEXT,"
    " players TEXT,"
    " release_date TEXT,"
    " rating REAL,"
    " scan_id INTEGER NOT NULL DEFAULT 0,"
    " UNIQUE(library_id,path));"
    "CREATE INDEX IF NOT EXISTS games_platform ON games(platform);"
    "CREATE INDEX IF NOT EXISTS games_library ON games(library_id);"
    "CREATE INDEX IF NOT EXISTS games_sort ON games(sort_title COLLATE NOCASE);"
    "CREATE TABLE IF NOT EXISTS user_data("
    " game_id INTEGER PRIMARY KEY REFERENCES games(id) ON DELETE CASCADE,"
    " favorite INTEGER NOT NULL DEFAULT 0,"
    " status TEXT NOT NULL DEFAULT 'unplayed',"
    " rating INTEGER,"
    " notes TEXT,"
    " play_count INTEGER NOT NULL DEFAULT 0,"
    " play_seconds INTEGER NOT NULL DEFAULT 0,"
    " last_played INTEGER);"
    "CREATE TABLE IF NOT EXISTS saves("
    " game_id INTEGER NOT NULL REFERENCES games(id) ON DELETE CASCADE,"
    " kind TEXT NOT NULL,"
    " filename TEXT NOT NULL,"
    " size INTEGER NOT NULL DEFAULT 0,"
    " updated_at INTEGER NOT NULL DEFAULT 0,"
    " PRIMARY KEY(game_id,kind,filename));"
    "CREATE TABLE IF NOT EXISTS save_cores("
    " game_id INTEGER NOT NULL REFERENCES games(id) ON DELETE CASCADE,"
    " kind TEXT NOT NULL,"
    " filename TEXT NOT NULL,"
    " core TEXT NOT NULL,"
    " PRIMARY KEY(game_id,kind,filename));"
    "CREATE TABLE IF NOT EXISTS game_cores("
    " game_id INTEGER PRIMARY KEY REFERENCES games(id) ON DELETE CASCADE,"
    " core TEXT NOT NULL);"
    "CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY,value TEXT);";

/* Ordered upgrades applied to databases created by older versions. Each entry
   runs inside a transaction and stamps user_version on success, so an
   interrupted upgrade is retried instead of leaving a half-migrated file. */
typedef struct {
    int version;
    const char *label;
    const char *sql;
} migration_t;

static const migration_t migrations[] = {
    {2, "save cores cascade with their save",
     "PRAGMA foreign_keys=OFF;"
     "BEGIN IMMEDIATE;"
     "CREATE TABLE save_cores_v2("
     " game_id INTEGER NOT NULL,"
     " kind TEXT NOT NULL,"
     " filename TEXT NOT NULL,"
     " core TEXT NOT NULL,"
     " PRIMARY KEY(game_id,kind,filename),"
     " FOREIGN KEY(game_id,kind,filename)"
     " REFERENCES saves(game_id,kind,filename) ON DELETE CASCADE);"
     /* Drop mappings that no longer have a save row. */
     "INSERT INTO save_cores_v2(game_id,kind,filename,core)"
     " SELECT c.game_id,c.kind,c.filename,c.core FROM save_cores c"
     " WHERE EXISTS(SELECT 1 FROM saves s WHERE s.game_id=c.game_id"
     " AND s.kind=c.kind AND s.filename=c.filename);"
     "DROP TABLE save_cores;"
     "ALTER TABLE save_cores_v2 RENAME TO save_cores;"
     "DROP TRIGGER IF EXISTS saves_drop_core;"
     /* Stamp the version in the same transaction, so a crash can never leave
        an upgraded file that still claims to be the old version. */
     "PRAGMA user_version=2;"
     "COMMIT;"
     "PRAGMA foreign_keys=ON;"},
    {3, "directory stamps for incremental scans",
     "BEGIN IMMEDIATE;"
     "CREATE TABLE dir_stamps("
     " library_id INTEGER NOT NULL REFERENCES libraries(id) ON DELETE CASCADE,"
     " path TEXT NOT NULL,"
     " art_signature INTEGER NOT NULL DEFAULT 0,"
     " gamelist_mtime INTEGER NOT NULL DEFAULT 0,"
     " gamelist_size INTEGER NOT NULL DEFAULT 0,"
     " scan_id INTEGER NOT NULL DEFAULT 0,"
     " PRIMARY KEY(library_id,path));"
     "PRAGMA user_version=3;"
     "COMMIT;"},
    {4, "content identity for games",
     "BEGIN IMMEDIATE;"
     "ALTER TABLE games ADD COLUMN content_key TEXT;"
     "CREATE INDEX IF NOT EXISTS games_content ON games(content_key);"
     "PRAGMA user_version=4;"
     "COMMIT;"},
};

#define MIGRATION_COUNT (sizeof(migrations) / sizeof(migrations[0]))

int db_schema_version(crom_db *database)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db, "PRAGMA user_version", -1, &statement,
                           NULL) != SQLITE_OK)
        return -1;
    int version = -1;
    if (sqlite3_step(statement) == SQLITE_ROW)
        version = sqlite3_column_int(statement, 0);
    sqlite3_finalize(statement);
    return version;
}

static int apply_migrations(crom_db *database, int version, char *error,
                            size_t error_size)
{
    for (size_t i = 0; i < MIGRATION_COUNT; ++i) {
        const migration_t *migration = &migrations[i];
        if (migration->version <= version)
            continue;
        char *message = NULL;
        if (sqlite3_exec(database->db, migration->sql, NULL, NULL, &message) !=
            SQLITE_OK) {
            if (error && error_size)
                snprintf(error, error_size, "cannot upgrade database to "
                         "version %d (%s): %s", migration->version,
                         migration->label,
                         message ? message : sqlite3_errmsg(database->db));
            sqlite3_free(message);
            sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
            sqlite3_exec(database->db, "PRAGMA foreign_keys=ON", NULL, NULL,
                         NULL);
            return -1;
        }
        sqlite3_free(message);
        fprintf(stderr, "crom: upgraded database to version %d (%s)\n",
                migration->version, migration->label);
        version = migration->version;
    }
    return 0;
}

/* A quick sanity check that catches a corrupt file before it shows up as
   strange runtime errors. quick_check skips index verification, so it stays
   fast even on a large catalogue. */
static int database_is_sound(crom_db *database)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db, "PRAGMA quick_check", -1, &statement,
                           NULL) != SQLITE_OK)
        return 0;
    int sound = 0;
    if (sqlite3_step(statement) == SQLITE_ROW) {
        const unsigned char *result = sqlite3_column_text(statement, 0);
        sound = result && strcmp((const char *)result, "ok") == 0;
    }
    sqlite3_finalize(statement);
    return sound;
}

/* Copy the database before an upgrade touches it. VACUUM INTO writes a
   consistent snapshot, including anything still in the WAL. */
static int backup_before_upgrade(crom_db *database, int version, char *out,
                                 size_t capacity, char *error,
                                 size_t error_size)
{
    char path[CROM_PATH_MAX + 32];
    int written = snprintf(path, sizeof(path), "%s.pre-v%d.bak",
                           database->db_path, version);
    if (written < 0 || (size_t)written >= sizeof(path)) {
        set_error(error, error_size, "backup path too long");
        return -1;
    }
    unlink(path);
    strbuf sql;
    sb_init(&sql);
    sb_puts(&sql, "VACUUM INTO '");
    for (const char *p = path; *p; ++p) {
        if (*p == '\'')
            sb_putc(&sql, '\'');
        sb_putc(&sql, *p);
    }
    sb_puts(&sql, "'");
    char *message = NULL;
    int result = sqlite3_exec(database->db, sb_cstr(&sql), NULL, NULL,
                              &message);
    sb_free(&sql);
    if (result != SQLITE_OK) {
        if (error && error_size)
            snprintf(error, error_size, "cannot back up database: %s",
                     message ? message : sqlite3_errmsg(database->db));
        sqlite3_free(message);
        return -1;
    }
    sqlite3_free(message);
    if (out && capacity) {
        snprintf(out, capacity, "%s", path);
    }
    return 0;
}

int db_open(crom_db *database, char *error, size_t error_size)
{
    memset(database, 0, sizeof(*database));
    if (character_dir("XDG_STATE_HOME", ".local/state", database->state_dir,
                      sizeof(database->state_dir)) != 0 ||
        character_dir("XDG_CONFIG_HOME", ".config", database->config_dir,
                      sizeof(database->config_dir)) != 0) {
        set_error(error, error_size, "cannot locate home directory");
        return -1;
    }
    if (mkdir_p(database->state_dir, error, error_size) != 0)
        return -1;
    if (mkdir_p(database->config_dir, error, error_size) != 0)
        return -1;
    int written = snprintf(database->db_path, sizeof(database->db_path),
                           "%s/crom.db", database->state_dir);
    if (written < 0 || (size_t)written >= sizeof(database->db_path)) {
        set_error(error, error_size, "database path too long");
        return -1;
    }
    int result = sqlite3_open_v2(database->db_path, &database->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        NULL);
    if (result != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot open database");
        db_close(database);
        return -1;
    }
    sqlite3_busy_timeout(database->db, 10000);
    if (!database_is_sound(database)) {
        if (error && error_size)
            snprintf(error, error_size,
                     "database failed its integrity check (%s); restore a "
                     "backup or move it aside", database->db_path);
        db_close(database);
        return -1;
    }
    int version = db_schema_version(database);
    if (version < 0) {
        if (error && error_size)
            snprintf(error, error_size, "cannot read database version: %s",
                     sqlite3_errmsg(database->db));
        db_close(database);
        return -1;
    }
    if (version > CROM_SCHEMA_VERSION) {
        if (error && error_size)
            snprintf(error, error_size,
                     "database was upgraded by a newer crom (version %d, this "
                     "build understands %d)", version, CROM_SCHEMA_VERSION);
        db_close(database);
        return -1;
    }
    if (version >= 1 && version < CROM_SCHEMA_VERSION) {
        char backup[CROM_PATH_MAX + 32] = {0};
        if (backup_before_upgrade(database, version, backup, sizeof(backup),
                                  error, error_size) != 0) {
            db_close(database);
            return -1;
        }
        fprintf(stderr, "crom: backed up database to %s\n", backup);
    }
    char *message = NULL;
    if (sqlite3_exec(database->db, schema, NULL, NULL, &message) != SQLITE_OK) {
        if (error && error_size)
            snprintf(error, error_size, "cannot initialize database: %s",
                     message ? message : sqlite3_errmsg(database->db));
        sqlite3_free(message);
        db_close(database);
        return -1;
    }
    sqlite3_free(message);
    message = NULL;
    /* The baseline above always creates the version 1 layout, so a brand-new
       file starts at 1 and every later version arrives through migrations. */
    if (version < 1) {
        version = 1;
        if (sqlite3_exec(database->db, "PRAGMA user_version=1", NULL, NULL,
                         NULL) != SQLITE_OK) {
            if (error && error_size)
                snprintf(error, error_size, "cannot record database version");
            db_close(database);
            return -1;
        }
    }
    if (apply_migrations(database, version, error, error_size) != 0) {
        db_close(database);
        return -1;
    }
    /* The scanner gets its own connection so its long write transaction
       stays isolated from request writes. WAL is already enabled on the
       database file; foreign keys must be re-enabled per connection. */
    result = sqlite3_open_v2(database->db_path, &database->scan_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        NULL);
    if (result != SQLITE_OK) {
        if (error && error_size)
            snprintf(error, error_size, "cannot open scan database: %s",
                     database->scan_db
                         ? sqlite3_errmsg(database->scan_db)
                         : sqlite3_errstr(result));
        db_close(database);
        return -1;
    }
    sqlite3_busy_timeout(database->scan_db, 10000);
    if (sqlite3_exec(database->scan_db,
                     "PRAGMA foreign_keys=ON;PRAGMA synchronous=NORMAL;",
                     NULL, NULL, &message) != SQLITE_OK) {
        if (error && error_size)
            snprintf(error, error_size, "cannot configure scan database: %s",
                     message ? message : sqlite3_errmsg(database->scan_db));
        sqlite3_free(message);
        db_close(database);
        return -1;
    }
    sqlite3_free(message);
    return 0;
}

void db_close(crom_db *database)
{
    if (database->db) {
        sqlite3_close(database->db);
        database->db = NULL;
    }
    if (database->scan_db) {
        sqlite3_close(database->scan_db);
        database->scan_db = NULL;
    }
}

int db_sync_library(crom_db *database, const char *name, const char *path,
                    long *id, int *created, char *error, size_t error_size)
{
    char canonical[CROM_PATH_MAX];
    if (!realpath(path, canonical)) {
        if (error && error_size)
            snprintf(error, error_size, "cannot access %s: %s", path,
                     strerror(errno));
        return -1;
    }
    struct stat info;
    if (stat(canonical, &info) != 0 || !S_ISDIR(info.st_mode)) {
        if (error && error_size)
            snprintf(error, error_size, "not a directory: %s", path);
        return -1;
    }
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT id,name FROM libraries WHERE path=?1", -1, &statement,
            NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read libraries");
        return -1;
    }
    sqlite3_bind_text(statement, 1, canonical, -1, SQLITE_TRANSIENT);
    int step = sqlite3_step(statement);
    long existing_id = 0;
    char existing_name[160] = {0};
    if (step == SQLITE_ROW) {
        existing_id = (long)sqlite3_column_int64(statement, 0);
        const char *text = (const char *)sqlite3_column_text(statement, 1);
        if (text)
            snprintf(existing_name, sizeof(existing_name), "%s", text);
    }
    sqlite3_finalize(statement);
    if (step != SQLITE_ROW && step != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot read libraries");
        return -1;
    }
    if (existing_id) {
        if (strcmp(existing_name, name) != 0) {
            sqlite3_stmt *update = NULL;
            if (sqlite3_prepare_v2(database->db,
                    "UPDATE libraries SET name=?1 WHERE id=?2", -1, &update,
                    NULL) != SQLITE_OK) {
                set_db_error(error, error_size, database->db,
                             "cannot update library");
                return -1;
            }
            sqlite3_bind_text(update, 1, name, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(update, 2, existing_id);
            int result = sqlite3_step(update);
            sqlite3_finalize(update);
            if (result != SQLITE_DONE) {
                set_db_error(error, error_size, database->db,
                             "cannot rename library");
                return -1;
            }
        }
        if (id)
            *id = existing_id;
        if (created)
            *created = 0;
        return 0;
    }
    if (sqlite3_prepare_v2(database->db,
            "INSERT INTO libraries(name,path) VALUES(?1,?2)", -1, &statement,
            NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot add library");
        return -1;
    }
    sqlite3_bind_text(statement, 1, name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 2, canonical, -1, SQLITE_TRANSIENT);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        if (error && error_size)
            snprintf(error, error_size, "cannot add library: %s",
                     sqlite3_errmsg(database->db));
        return -1;
    }
    if (id)
        *id = (long)sqlite3_last_insert_rowid(database->db);
    if (created)
        *created = 1;
    return 0;
}

int db_remove_library(crom_db *database, long id)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "DELETE FROM libraries WHERE id=?1", -1, &statement, NULL) !=
        SQLITE_OK)
        return -1;
    sqlite3_bind_int64(statement, 1, id);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

static const char *scan_upsert_sql =
    "INSERT INTO games(library_id,platform,path,filename,title,sort_title,"
    "region,revision,disc,year,size,mtime,box_art,screenshot,marquee,"
    "fanart,video,description,developer,publisher,genre,players,"
    "release_date,rating,scan_id,content_key)"
    " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,"
    "?17,?18,?19,?20,?21,?22,?23,?24,?25,?26)"
    " ON CONFLICT(library_id,path) DO UPDATE SET"
    " platform=excluded.platform,filename=excluded.filename,"
    " title=excluded.title,sort_title=excluded.sort_title,"
    " region=excluded.region,revision=excluded.revision,disc=excluded.disc,"
    " year=excluded.year,size=excluded.size,mtime=excluded.mtime,"
    " box_art=excluded.box_art,screenshot=excluded.screenshot,"
    " marquee=excluded.marquee,fanart=excluded.fanart,video=excluded.video,"
    " description=excluded.description,developer=excluded.developer,"
    " publisher=excluded.publisher,genre=excluded.genre,"
    " players=excluded.players,release_date=excluded.release_date,"
    " rating=excluded.rating,scan_id=excluded.scan_id,"
    " content_key=excluded.content_key";

int db_begin_scan(crom_db *database, long library_id, long *scan_id,
                  sqlite3_stmt **statement, char *error, size_t error_size)
{
    if (sqlite3_exec(database->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot start scan");
        return -1;
    }
    sqlite3_stmt *read = NULL;
    long current = 0;
    if (sqlite3_prepare_v2(database->db,
            "SELECT scan_id FROM libraries WHERE id=?1", -1, &read, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read scan state");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    sqlite3_bind_int64(read, 1, library_id);
    if (sqlite3_step(read) == SQLITE_ROW)
        current = (long)sqlite3_column_int64(read, 0);
    sqlite3_finalize(read);
    long next = current + 1;
    sqlite3_stmt *update = NULL;
    if (sqlite3_prepare_v2(database->db,
            "UPDATE libraries SET scan_id=?1,scanned_at=?2 WHERE id=?3", -1,
            &update, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot update scan state");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    sqlite3_bind_int64(update, 1, next);
    sqlite3_bind_int64(update, 2, (sqlite3_int64)time(NULL));
    sqlite3_bind_int64(update, 3, library_id);
    int result = sqlite3_step(update);
    sqlite3_finalize(update);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot update scan state");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    if (sqlite3_prepare_v2(database->db, scan_upsert_sql, -1, statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot prepare scan");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    if (scan_id)
        *scan_id = next;
    return 0;
}

static void bind_optional_text(sqlite3_stmt *statement, int index,
                               const char *value)
{
    if (value && *value)
        sqlite3_bind_text(statement, index, value, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(statement, index);
}

static void bind_optional_number(sqlite3_stmt *statement, int index,
                                 long long value)
{
    if (value)
        sqlite3_bind_int64(statement, index, value);
    else
        sqlite3_bind_null(statement, index);
}

int db_write_game(sqlite3_stmt *statement, long library_id, long scan_id,
                  const game_t *game)
{
    sqlite3_reset(statement);
    sqlite3_clear_bindings(statement);
    sqlite3_bind_int64(statement, 1, library_id);
    sqlite3_bind_text(statement, 2, game->platform ? game->platform : "unknown",
                      -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, game->path ? game->path : "", -1,
                      SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 4, game->filename ? game->filename : "", -1,
                      SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 5, game->title ? game->title : "", -1,
                      SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 6, game->sort_title ? game->sort_title : "",
                      -1, SQLITE_TRANSIENT);
    bind_optional_text(statement, 7, game->region);
    bind_optional_text(statement, 8, game->revision);
    sqlite3_bind_int(statement, 9, game->disc);
    bind_optional_number(statement, 10, game->year);
    sqlite3_bind_int64(statement, 11, game->size);
    sqlite3_bind_int64(statement, 12, game->mtime);
    bind_optional_text(statement, 13, game->box_art);
    bind_optional_text(statement, 14, game->screenshot);
    bind_optional_text(statement, 15, game->marquee);
    bind_optional_text(statement, 16, game->fanart);
    bind_optional_text(statement, 17, game->video);
    bind_optional_text(statement, 18, game->description);
    bind_optional_text(statement, 19, game->developer);
    bind_optional_text(statement, 20, game->publisher);
    bind_optional_text(statement, 21, game->genre);
    bind_optional_text(statement, 22, game->players);
    bind_optional_text(statement, 23, game->release_date);
    if (game->has_rating)
        sqlite3_bind_double(statement, 24, game->rating);
    else
        sqlite3_bind_null(statement, 24);
    sqlite3_bind_int64(statement, 25, scan_id);
    bind_optional_text(statement, 26, game->content_key);
    return sqlite3_step(statement) == SQLITE_DONE ? 0 : -1;
}

/* Update an existing row in place. Used when a renamed file adopts the row it
   used to have, so its id, saves and user data survive. */
int db_prepare_game_update(crom_db *database, sqlite3_stmt **statement,
                           char *error, size_t error_size)
{
    const char *sql =
        "UPDATE games SET platform=?1,path=?2,filename=?3,title=?4,"
        "sort_title=?5,region=?6,revision=?7,disc=?8,year=?9,size=?10,"
        "mtime=?11,box_art=?12,screenshot=?13,marquee=?14,fanart=?15,"
        "video=?16,description=?17,developer=?18,publisher=?19,genre=?20,"
        "players=?21,release_date=?22,rating=?23,scan_id=?24,"
        "content_key=?25 WHERE id=?26";
    if (sqlite3_prepare_v2(database->db, sql, -1, statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db,
                     "cannot prepare game update");
        return -1;
    }
    return 0;
}

int db_update_game_row(sqlite3_stmt *statement, long id, long scan_id,
                       const game_t *game)
{
    sqlite3_reset(statement);
    sqlite3_clear_bindings(statement);
    sqlite3_bind_text(statement, 1,
                      game->platform ? game->platform : "unknown", -1,
                      SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 2, game->path ? game->path : "", -1,
                      SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, game->filename ? game->filename : "", -1,
                      SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 4, game->title ? game->title : "", -1,
                      SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 5,
                      game->sort_title ? game->sort_title : "", -1,
                      SQLITE_TRANSIENT);
    bind_optional_text(statement, 6, game->region);
    bind_optional_text(statement, 7, game->revision);
    sqlite3_bind_int(statement, 8, game->disc);
    bind_optional_number(statement, 9, game->year);
    sqlite3_bind_int64(statement, 10, game->size);
    sqlite3_bind_int64(statement, 11, game->mtime);
    bind_optional_text(statement, 12, game->box_art);
    bind_optional_text(statement, 13, game->screenshot);
    bind_optional_text(statement, 14, game->marquee);
    bind_optional_text(statement, 15, game->fanart);
    bind_optional_text(statement, 16, game->video);
    bind_optional_text(statement, 17, game->description);
    bind_optional_text(statement, 18, game->developer);
    bind_optional_text(statement, 19, game->publisher);
    bind_optional_text(statement, 20, game->genre);
    bind_optional_text(statement, 21, game->players);
    bind_optional_text(statement, 22, game->release_date);
    if (game->has_rating)
        sqlite3_bind_double(statement, 23, game->rating);
    else
        sqlite3_bind_null(statement, 23);
    sqlite3_bind_int64(statement, 24, scan_id);
    bind_optional_text(statement, 25, game->content_key);
    sqlite3_bind_int64(statement, 26, id);
    return sqlite3_step(statement) == SQLITE_DONE ? 0 : -1;
}

int db_find_content_key(crom_db *database, long library_id, const char *key,
                        content_match **matches, size_t *count, char *error,
                        size_t error_size)
{
    *matches = NULL;
    *count = 0;
    if (!key || !*key)
        return 0;
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT id,path,mtime FROM games"
            " WHERE library_id=?1 AND content_key=?2 ORDER BY id", -1,
            &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot match content");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, library_id);
    sqlite3_bind_text(statement, 2, key, -1, SQLITE_TRANSIENT);
    content_match *list = NULL;
    size_t used = 0;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        content_match *grown = realloc(list, (used + 1) * sizeof(*grown));
        if (!grown) {
            db_content_matches_free(list, used);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        list = grown;
        memset(&list[used], 0, sizeof(list[used]));
        list[used].id = (long)sqlite3_column_int64(statement, 0);
        list[used].mtime = sqlite3_column_int64(statement, 2);
        const unsigned char *path = sqlite3_column_text(statement, 1);
        list[used].path = strdup(path ? (const char *)path : "");
        if (!list[used].path) {
            db_content_matches_free(list, used);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        ++used;
    }
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE) {
        db_content_matches_free(list, used);
        set_db_error(error, error_size, database->db, "cannot match content");
        return -1;
    }
    *matches = list;
    *count = used;
    return 0;
}

void db_content_matches_free(content_match *matches, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        free(matches[i].path);
    free(matches);
}

int db_end_scan(crom_db *database, sqlite3_stmt *statement, long library_id,
                long scan_id, long *removed, char *error, size_t error_size)
{
    sqlite3_finalize(statement);
    sqlite3_stmt *cleanup = NULL;
    long deleted = 0;
    if (sqlite3_prepare_v2(database->db,
            "DELETE FROM games WHERE library_id=?1 AND scan_id<>?2", -1,
            &cleanup, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot clean index");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    sqlite3_bind_int64(cleanup, 1, library_id);
    sqlite3_bind_int64(cleanup, 2, scan_id);
    int result = sqlite3_step(cleanup);
    if (result == SQLITE_DONE)
        deleted = sqlite3_changes(database->db);
    sqlite3_finalize(cleanup);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot clean index");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    /* Stamps for directories that no longer exist go away with the games. */
    if (sqlite3_prepare_v2(database->db,
            "DELETE FROM dir_stamps WHERE library_id=?1 AND scan_id<>?2", -1,
            &cleanup, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot clean index");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    sqlite3_bind_int64(cleanup, 1, library_id);
    sqlite3_bind_int64(cleanup, 2, scan_id);
    result = sqlite3_step(cleanup);
    sqlite3_finalize(cleanup);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot clean index");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    sqlite3_stmt *stamp = NULL;
    if (sqlite3_prepare_v2(database->db,
            "UPDATE libraries SET scanned_at=?1 WHERE id=?2", -1, &stamp,
            NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot finish scan");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    sqlite3_bind_int64(stamp, 1, (sqlite3_int64)time(NULL));
    sqlite3_bind_int64(stamp, 2, library_id);
    result = sqlite3_step(stamp);
    sqlite3_finalize(stamp);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot finish scan");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    if (sqlite3_exec(database->db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot commit scan");
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    if (removed)
        *removed = deleted;
    return 0;
}

int db_abort_scan(crom_db *database, sqlite3_stmt *statement)
{
    if (statement)
        sqlite3_finalize(statement);
    sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
    return 0;
}

static char *column_dup(sqlite3_stmt *statement, int column)
{
    const unsigned char *text = sqlite3_column_text(statement, column);
    return text ? strdup((const char *)text) : NULL;
}

void game_init(game_t *game)
{
    memset(game, 0, sizeof(*game));
}

void game_free(game_t *game)
{
    free(game->platform);
    free(game->path);
    free(game->filename);
    free(game->title);
    free(game->sort_title);
    free(game->region);
    free(game->revision);
    free(game->box_art);
    free(game->screenshot);
    free(game->marquee);
    free(game->fanart);
    free(game->video);
    free(game->description);
    free(game->developer);
    free(game->publisher);
    free(game->genre);
    free(game->players);
    free(game->release_date);
    free(game->content_key);
    memset(game, 0, sizeof(*game));
}

int db_get_game(crom_db *database, long id, game_t *game,
                char *error, size_t error_size)
{
    game_init(game);
    sqlite3_stmt *statement = NULL;
    const char *sql =
        "SELECT platform,path,filename,title,sort_title,region,revision,disc,"
        "year,size,mtime,box_art,screenshot,marquee,fanart,video,description,"
        "developer,publisher,genre,players,release_date,rating,library_id"
        " FROM games WHERE id=?1";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read game");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, id);
    int step = sqlite3_step(statement);
    if (step == SQLITE_DONE) {
        sqlite3_finalize(statement);
        return 1;
    }
    if (step != SQLITE_ROW) {
        set_db_error(error, error_size, database->db, "cannot read game");
        sqlite3_finalize(statement);
        return -1;
    }
    game->id = id;
    game->platform = column_dup(statement, 0);
    game->path = column_dup(statement, 1);
    game->filename = column_dup(statement, 2);
    game->title = column_dup(statement, 3);
    game->sort_title = column_dup(statement, 4);
    game->region = column_dup(statement, 5);
    game->revision = column_dup(statement, 6);
    game->disc = sqlite3_column_int(statement, 7);
    game->year = sqlite3_column_int(statement, 8);
    game->size = sqlite3_column_int64(statement, 9);
    game->mtime = sqlite3_column_int64(statement, 10);
    game->box_art = column_dup(statement, 11);
    game->screenshot = column_dup(statement, 12);
    game->marquee = column_dup(statement, 13);
    game->fanart = column_dup(statement, 14);
    game->video = column_dup(statement, 15);
    game->description = column_dup(statement, 16);
    game->developer = column_dup(statement, 17);
    game->publisher = column_dup(statement, 18);
    game->genre = column_dup(statement, 19);
    game->players = column_dup(statement, 20);
    game->release_date = column_dup(statement, 21);
    if (sqlite3_column_type(statement, 22) != SQLITE_NULL) {
        game->rating = sqlite3_column_double(statement, 22);
        game->has_rating = 1;
    }
    game->library_id = (long)sqlite3_column_int64(statement, 23);
    sqlite3_finalize(statement);
    return 0;
}

int db_game_exists(crom_db *database, long id)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT 1 FROM games WHERE id=?1", -1, &statement, NULL) !=
        SQLITE_OK)
        return 0;
    sqlite3_bind_int64(statement, 1, id);
    int exists = sqlite3_step(statement) == SQLITE_ROW;
    sqlite3_finalize(statement);
    return exists;
}

static void append_json_text(strbuf *out, sqlite3_stmt *statement, int column)
{
    if (sqlite3_column_type(statement, column) == SQLITE_NULL)
        sb_puts(out, "null");
    else
        sb_json_string(out, (const char *)sqlite3_column_text(statement, column));
}

static void append_game_row(strbuf *out, sqlite3_stmt *statement, int detail)
{
    long id = (long)sqlite3_column_int64(statement, 0);
    const char *platform = (const char *)sqlite3_column_text(statement, 2);
    sb_puts(out, "{\"id\":");
    sb_printf(out, "%ld", id);
    sb_puts(out, ",\"library\":");
    append_json_text(out, statement, 1);
    sb_puts(out, ",\"libraryId\":");
    sb_printf(out, "%ld", (long)sqlite3_column_int64(statement, 31));
    sb_puts(out, ",\"platform\":");
    append_json_text(out, statement, 2);
    sb_puts(out, ",\"platformName\":");
    sb_json_string(out, platform_name(platform));
    sb_puts(out, ",\"path\":");
    append_json_text(out, statement, 3);
    sb_puts(out, ",\"filename\":");
    append_json_text(out, statement, 4);
    sb_puts(out, ",\"title\":");
    append_json_text(out, statement, 5);
    sb_puts(out, ",\"region\":");
    append_json_text(out, statement, 6);
    sb_puts(out, ",\"revision\":");
    append_json_text(out, statement, 7);
    sb_puts(out, ",\"disc\":");
    sb_printf(out, "%d", sqlite3_column_int(statement, 8));
    sb_puts(out, ",\"year\":");
    if (sqlite3_column_type(statement, 9) == SQLITE_NULL)
        sb_puts(out, "null");
    else
        sb_printf(out, "%d", sqlite3_column_int(statement, 9));
    sb_puts(out, ",\"size\":");
    sb_printf(out, "%lld", (long long)sqlite3_column_int64(statement, 10));
    sb_puts(out, ",\"art\":{\"box\":");
    sb_puts(out, sqlite3_column_type(statement, 11) == SQLITE_NULL ? "false" : "true");
    sb_puts(out, ",\"screenshot\":");
    sb_puts(out, sqlite3_column_type(statement, 12) == SQLITE_NULL ? "false" : "true");
    sb_puts(out, ",\"marquee\":");
    sb_puts(out, sqlite3_column_type(statement, 13) == SQLITE_NULL ? "false" : "true");
    sb_puts(out, ",\"fanart\":");
    sb_puts(out, sqlite3_column_type(statement, 14) == SQLITE_NULL ? "false" : "true");
    sb_puts(out, ",\"video\":");
    sb_puts(out, sqlite3_column_type(statement, 15) == SQLITE_NULL ? "false" : "true");
    sb_putc(out, '}');
    if (detail) {
        sb_puts(out, ",\"description\":");
        append_json_text(out, statement, 16);
        sb_puts(out, ",\"developer\":");
        append_json_text(out, statement, 17);
        sb_puts(out, ",\"publisher\":");
        append_json_text(out, statement, 18);
        sb_puts(out, ",\"genre\":");
        append_json_text(out, statement, 19);
        sb_puts(out, ",\"players\":");
        append_json_text(out, statement, 20);
        sb_puts(out, ",\"releaseDate\":");
        append_json_text(out, statement, 21);
    }
    sb_puts(out, ",\"rating\":");
    if (sqlite3_column_type(statement, 22) == SQLITE_NULL)
        sb_puts(out, "null");
    else
        sb_printf(out, "%.2f", sqlite3_column_double(statement, 22));
    sb_puts(out, ",\"favorite\":");
    sb_puts(out, sqlite3_column_int(statement, 23) ? "true" : "false");
    sb_puts(out, ",\"status\":");
    append_json_text(out, statement, 24);
    sb_puts(out, ",\"userRating\":");
    if (sqlite3_column_type(statement, 25) == SQLITE_NULL)
        sb_puts(out, "null");
    else
        sb_printf(out, "%d", sqlite3_column_int(statement, 25));
    sb_puts(out, ",\"notes\":");
    append_json_text(out, statement, 26);
    sb_puts(out, ",\"playCount\":");
    sb_printf(out, "%d", sqlite3_column_int(statement, 27));
    sb_puts(out, ",\"playSeconds\":");
    sb_printf(out, "%lld", (long long)sqlite3_column_int64(statement, 28));
    sb_puts(out, ",\"lastPlayed\":");
    sb_printf(out, "%lld", (long long)sqlite3_column_int64(statement, 29));
    sb_puts(out, ",\"saveCount\":");
    sb_printf(out, "%d", sqlite3_column_int(statement, 30));
    sb_puts(out, ",\"core\":");
    const char *core = platform_core(platform);
    if (core)
        sb_json_string(out, core);
    else
        sb_puts(out, "null");
    sb_puts(out, ",\"playUrl\":\"/play/");
    sb_printf(out, "%ld", id);
    sb_puts(out, "\",\"downloadUrl\":\"/api/games/");
    sb_printf(out, "%ld", id);
    sb_puts(out, "/rom\"}");
}

struct binding {
    int is_integer;
    long long integer;
    const char *text;
};

static int append_filters(strbuf *where, struct binding *bindings,
                          int *binding_count, const char *platform,
                          const char *query, int favorite, const char *status,
                          long library_id)
{
    int first = 1;
#define ADD_CONDITION(condition) do { \
    sb_puts(where, first ? " WHERE " : " AND "); \
    sb_puts(where, condition); \
    first = 0; \
} while (0)
    if (platform && *platform) {
        ADD_CONDITION("g.platform=?");
        bindings[*binding_count].is_integer = 0;
        bindings[*binding_count].text = platform;
        ++*binding_count;
    }
    if (query && *query) {
        /* Titles and filenames plus any platform the text names, so
           "gameboy" or "snes" behaves like the search box says it will. */
        const char *slugs[24];
        int slug_count = platform_slugs_for_query(query, slugs, 24);
        strbuf condition;
        sb_init(&condition);
        sb_puts(&condition,
                "(instr(lower(g.title),lower(?))>0 OR "
                "instr(lower(g.filename),lower(?))>0");
        for (int i = 0; i < slug_count; ++i)
            sb_puts(&condition, " OR g.platform=?");
        sb_putc(&condition, ')');
        ADD_CONDITION(sb_cstr(&condition));
        sb_free(&condition);
        bindings[*binding_count].is_integer = 0;
        bindings[*binding_count].text = query;
        ++*binding_count;
        bindings[*binding_count].is_integer = 0;
        bindings[*binding_count].text = query;
        ++*binding_count;
        for (int i = 0; i < slug_count; ++i) {
            bindings[*binding_count].is_integer = 0;
            bindings[*binding_count].text = slugs[i];
            ++*binding_count;
        }
    }
    if (favorite) {
        ADD_CONDITION("COALESCE(u.favorite,0)=1");
    }
    if (status && *status) {
        ADD_CONDITION("COALESCE(u.status,'unplayed')=?");
        bindings[*binding_count].is_integer = 0;
        bindings[*binding_count].text = status;
        ++*binding_count;
    }
    if (library_id > 0) {
        ADD_CONDITION("g.library_id=?");
        bindings[*binding_count].is_integer = 1;
        bindings[*binding_count].integer = library_id;
        ++*binding_count;
    }
#undef ADD_CONDITION
    return 0;
}

static void bind_all(sqlite3_stmt *statement, struct binding *bindings,
                     int count)
{
    for (int i = 0; i < count; ++i) {
        if (bindings[i].is_integer)
            sqlite3_bind_int64(statement, i + 1, bindings[i].integer);
        else
            sqlite3_bind_text(statement, i + 1, bindings[i].text, -1,
                              SQLITE_TRANSIENT);
    }
}

int db_games_json(crom_db *database, const char *platform, const char *query,
                  int favorite, const char *status, long library_id,
                  const char *sort, int limit, int offset, strbuf *out,
                  char *error, size_t error_size)
{
    strbuf where;
    sb_init(&where);
    struct binding bindings[40];
    int binding_count = 0;
    memset(bindings, 0, sizeof(bindings));
    append_filters(&where, bindings, &binding_count, platform, query, favorite,
                   status, library_id);
    long long total = 0;
    {
        strbuf sql;
        sb_init(&sql);
        sb_puts(&sql, "SELECT COUNT(*)");
        sb_puts(&sql, GAME_FROM);
        sb_puts(&sql, sb_cstr(&where));
        sqlite3_stmt *count_statement = NULL;
        if (sqlite3_prepare_v2(database->db, sb_cstr(&sql), -1, &count_statement,
                               NULL) != SQLITE_OK) {
            set_db_error(error, error_size, database->db, "cannot count games");
            sb_free(&sql);
            sb_free(&where);
            return -1;
        }
        bind_all(count_statement, bindings, binding_count);
        if (sqlite3_step(count_statement) == SQLITE_ROW)
            total = (long long)sqlite3_column_int64(count_statement, 0);
        sqlite3_finalize(count_statement);
        sb_free(&sql);
    }
    if (limit <= 0)
        limit = 60;
    if (limit > 1000)
        limit = 1000;
    if (offset < 0)
        offset = 0;
    strbuf sql;
    sb_init(&sql);
    sb_puts(&sql, "SELECT ");
    sb_puts(&sql, GAME_COLUMNS);
    sb_puts(&sql, GAME_FROM);
    sb_puts(&sql, sb_cstr(&where));
    const char *order = " ORDER BY g.sort_title COLLATE NOCASE,g.title COLLATE NOCASE";
    if (sort) {
        if (strcmp(sort, "year") == 0)
            order = " ORDER BY g.year IS NULL,g.year DESC,"
                    "g.sort_title COLLATE NOCASE";
        else if (strcmp(sort, "rating") == 0)
            order = " ORDER BY g.rating IS NULL,g.rating DESC,"
                    "g.sort_title COLLATE NOCASE";
        else if (strcmp(sort, "recent") == 0)
            order = " ORDER BY COALESCE(u.last_played,0) DESC,"
                    "g.sort_title COLLATE NOCASE";
        else if (strcmp(sort, "added") == 0)
            order = " ORDER BY g.id DESC";
        else if (strcmp(sort, "size") == 0)
            order = " ORDER BY g.size DESC";
    }
    sb_puts(&sql, order);
    sb_puts(&sql, " LIMIT ? OFFSET ?");
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db, sb_cstr(&sql), -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read games");
        sb_free(&sql);
        sb_free(&where);
        return -1;
    }
    bind_all(statement, bindings, binding_count);
    sqlite3_bind_int(statement, binding_count + 1, limit);
    sqlite3_bind_int(statement, binding_count + 2, offset);
    sb_puts(out, "{\"total\":");
    sb_printf(out, "%lld,\"offset\":%d,\"limit\":%d,\"games\":[", total,
              offset, limit);
    int first = 1;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        if (!first)
            sb_putc(out, ',');
        append_game_row(out, statement, 0);
        first = 0;
    }
    sb_puts(out, "]}");
    sqlite3_finalize(statement);
    sb_free(&sql);
    sb_free(&where);
    if (step != SQLITE_DONE || out->failed) {
        set_error(error, error_size, "cannot read games");
        return -1;
    }
    return 0;
}

static int append_saves_array(crom_db *database, long game_id, strbuf *out,
                              char *error, size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    const char *sql =
        "SELECT s.kind,s.filename,s.size,s.updated_at,COALESCE(c.core,'')"
        " FROM saves s"
        " LEFT JOIN save_cores c ON c.game_id=s.game_id AND c.kind=s.kind"
        " AND c.filename=s.filename"
        " WHERE s.game_id=?1"
        " ORDER BY s.kind,s.updated_at DESC,s.filename";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read saves");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, game_id);
    sb_putc(out, '[');
    int first = 1;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        if (!first)
            sb_putc(out, ',');
        sb_puts(out, "{\"kind\":");
        append_json_text(out, statement, 0);
        sb_puts(out, ",\"filename\":");
        append_json_text(out, statement, 1);
        sb_puts(out, ",\"size\":");
        sb_printf(out, "%lld", (long long)sqlite3_column_int64(statement, 2));
        sb_puts(out, ",\"updatedAt\":");
        sb_printf(out, "%lld", (long long)sqlite3_column_int64(statement, 3));
        if (sqlite3_column_text(statement, 4) &&
            sqlite3_column_bytes(statement, 4) > 0) {
            sb_puts(out, ",\"core\":");
            append_json_text(out, statement, 4);
        }
        sb_putc(out, '}');
        first = 0;
    }
    sb_putc(out, ']');
    sqlite3_finalize(statement);
    return step == SQLITE_DONE ? 0 : -1;
}

int db_game_json(crom_db *database, long id, strbuf *out, char *error,
                 size_t error_size)
{
    strbuf sql;
    sb_init(&sql);
    sb_puts(&sql, "SELECT ");
    sb_puts(&sql, GAME_COLUMNS);
    sb_puts(&sql, GAME_FROM " WHERE g.id=?1");
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db, sb_cstr(&sql), -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read game");
        sb_free(&sql);
        return -1;
    }
    sb_free(&sql);
    sqlite3_bind_int64(statement, 1, id);
    int step = sqlite3_step(statement);
    if (step == SQLITE_DONE) {
        sqlite3_finalize(statement);
        return 1;
    }
    if (step != SQLITE_ROW) {
        set_db_error(error, error_size, database->db, "cannot read game");
        sqlite3_finalize(statement);
        return -1;
    }
    /* append_game_row closes its object; build the envelope around a
       temporary object body instead. */
    strbuf body;
    sb_init(&body);
    append_game_row(&body, statement, 1);
    sqlite3_finalize(statement);
    if (body.len < 2 || body.data[body.len - 1] != '}') {
        sb_free(&body);
        set_error(error, error_size, "cannot encode game");
        return -1;
    }
    body.data[--body.len] = '\0';
    sb_putc(out, '{');
    sb_puts(out, body.data + 1);
    sb_puts(out, ",\"saves\":");
    if (append_saves_array(database, id, out, error, error_size) != 0) {
        sb_free(&body);
        return -1;
    }
    sb_putc(out, '}');
    sb_free(&body);
    return out->failed ? -1 : 0;
}

int db_platforms_json(crom_db *database, strbuf *out, char *error,
                      size_t error_size)
{
    long total = 0, favorites = 0, playing = 0;
    sqlite3_stmt *summary = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT COUNT(*),COALESCE(SUM(COALESCE(u.favorite,0)),0),"
            "COALESCE(SUM(CASE WHEN u.status='playing' THEN 1 ELSE 0 END),0)"
            " FROM games g LEFT JOIN user_data u ON u.game_id=g.id", -1,
            &summary, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot summarize games");
        return -1;
    }
    if (sqlite3_step(summary) == SQLITE_ROW) {
        total = (long)sqlite3_column_int64(summary, 0);
        favorites = (long)sqlite3_column_int64(summary, 1);
        playing = (long)sqlite3_column_int64(summary, 2);
    }
    sqlite3_finalize(summary);

    sqlite3_stmt *counts = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT platform,COUNT(*) FROM games GROUP BY platform", -1,
            &counts, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot count platforms");
        return -1;
    }
    struct platform_count {
        char slug[64];
        long count;
    } found[128];
    size_t found_count = 0;
    int step;
    while ((step = sqlite3_step(counts)) == SQLITE_ROW) {
        const char *slug = (const char *)sqlite3_column_text(counts, 0);
        if (found_count >= sizeof(found) / sizeof(found[0]))
            continue;
        snprintf(found[found_count].slug, sizeof(found[found_count].slug), "%s",
                 slug ? slug : "");
        found[found_count].count = (long)sqlite3_column_int64(counts, 1);
        ++found_count;
    }
    sqlite3_finalize(counts);
    if (step != SQLITE_DONE) {
        set_error(error, error_size, "cannot count platforms");
        return -1;
    }

    sb_puts(out, "{\"total\":");
    sb_printf(out, "%ld,\"favorites\":%ld,\"playing\":%ld,\"platforms\":[",
              total, favorites, playing);
    int first = 1;
    size_t emitted = 0;
    for (size_t i = 0; i < platform_total(); ++i) {
        const char *slug = platform_slug_at(i);
        long count = 0;
        for (size_t f = 0; f < found_count; ++f) {
            if (strcmp(found[f].slug, slug) == 0) {
                count = found[f].count;
                break;
            }
        }
        if (!first)
            sb_putc(out, ',');
        sb_puts(out, "{\"slug\":");
        sb_json_string(out, slug);
        sb_puts(out, ",\"name\":");
        sb_json_string(out, platform_name(slug));
        sb_puts(out, ",\"core\":");
        const char *core = platform_core(slug);
        if (core)
            sb_json_string(out, core);
        else
            sb_puts(out, "null");
        sb_puts(out, ",\"extensions\":");
        if (platform_extensions_json(out, slug) != 0)
            sb_puts(out, "[]");
        sb_puts(out, ",\"count\":");
        sb_printf(out, "%ld", count);
        sb_putc(out, '}');
        first = 0;
        ++emitted;
    }
    /* Include platforms discovered on disk that crom does not know yet. */
    for (size_t f = 0; f < found_count; ++f) {
        int known = 0;
        for (size_t i = 0; i < platform_total(); ++i) {
            if (strcmp(platform_slug_at(i), found[f].slug) == 0) {
                known = 1;
                break;
            }
        }
        if (known)
            continue;
        if (!first)
            sb_putc(out, ',');
        sb_puts(out, "{\"slug\":");
        sb_json_string(out, found[f].slug);
        sb_puts(out, ",\"name\":");
        sb_json_string(out, platform_name(found[f].slug));
        sb_puts(out, ",\"core\":null,\"extensions\":[],\"count\":");
        sb_printf(out, "%ld", found[f].count);
        sb_putc(out, '}');
        first = 0;
    }
    (void)emitted;
    sb_puts(out, "]}");
    return out->failed ? -1 : 0;
}

static int ensure_user_row(crom_db *database, long game_id, char *error,
                           size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "INSERT OR IGNORE INTO user_data(game_id) VALUES(?1)", -1,
            &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot update game");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, game_id);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot update game");
        return -1;
    }
    return 0;
}

static int valid_status(const char *status)
{
    static const char *statuses[] = {
        "unplayed", "playing", "completed", "on_hold", "dropped", "replay",
    };
    for (size_t i = 0; i < sizeof(statuses) / sizeof(statuses[0]); ++i)
        if (strcmp(status, statuses[i]) == 0)
            return 1;
    return 0;
}

int db_update_user(crom_db *database, long game_id, const char *favorite,
                   const char *status, const char *rating, const char *notes,
                   int mark_played, long play_seconds, char *error,
                   size_t error_size)
{
    if (!db_game_exists(database, game_id)) {
        set_error(error, error_size, "game not found");
        return 1;
    }
    if (status && *status && !valid_status(status)) {
        set_error(error, error_size, "invalid status");
        return 2;
    }
    if (ensure_user_row(database, game_id, error, error_size) != 0)
        return -1;
    if (play_seconds < 0)
        play_seconds = 0;
    int has_status = status && *status;
    int has_rating = rating != NULL;
    int rating_value = 0;
    if (has_rating) {
        rating_value = atoi(rating);
        if (rating_value < 0)
            rating_value = 0;
        if (rating_value > 5)
            rating_value = 5;
    }
    int favorite_value =
        favorite && (*favorite == '1' || strcasecmp(favorite, "true") == 0);
    int update_played = mark_played || play_seconds > 0;
    /* One statement keeps the whole update atomic without opening a
       transaction that could collide with the scanner's transaction on the
       shared connection. Unset fields fall back to their stored value. */
    static const char *sql =
        "UPDATE user_data SET"
        " favorite=CASE WHEN ?1=0 THEN favorite ELSE ?2 END,"
        " status=CASE WHEN ?3=0 THEN status ELSE ?4 END,"
        " rating=CASE WHEN ?5=0 THEN rating WHEN ?6=0 THEN NULL ELSE ?6 END,"
        " notes=CASE WHEN ?7=0 THEN notes ELSE ?8 END,"
        " play_count=play_count+?9,"
        " play_seconds=play_seconds+?10,"
        " last_played=CASE WHEN ?11=0 THEN last_played ELSE ?12 END"
        " WHERE game_id=?13";
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot update game");
        return -1;
    }
    sqlite3_bind_int(statement, 1, favorite != NULL);
    sqlite3_bind_int(statement, 2, favorite_value);
    sqlite3_bind_int(statement, 3, has_status);
    if (has_status)
        sqlite3_bind_text(statement, 4, status, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(statement, 4);
    sqlite3_bind_int(statement, 5, has_rating);
    sqlite3_bind_int(statement, 6, rating_value);
    sqlite3_bind_int(statement, 7, notes != NULL);
    if (notes)
        sqlite3_bind_text(statement, 8, notes, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(statement, 8);
    sqlite3_bind_int(statement, 9, mark_played ? 1 : 0);
    sqlite3_bind_int64(statement, 10, (sqlite3_int64)play_seconds);
    sqlite3_bind_int(statement, 11, update_played);
    sqlite3_bind_int64(statement, 12, (sqlite3_int64)time(NULL));
    sqlite3_bind_int64(statement, 13, game_id);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot update game");
        return -1;
    }
    return 0;
}

int db_update_metadata(crom_db *database, long game_id, const game_t *metadata,
                       char *error, size_t error_size)
{
    if (!metadata || !metadata->title || !*metadata->title) {
        set_error(error, error_size, "a title is required");
        return 2;
    }
    /* Check explicitly instead of inspecting sqlite3_changes(): the change
       counter belongs to the shared connection and another request thread can
       update it between the step and the check. */
    if (!db_game_exists(database, game_id)) {
        set_error(error, error_size, "game not found");
        return 1;
    }
    sqlite3_stmt *statement = NULL;
    const char *sql =
        "UPDATE games SET platform=?1,title=?2,sort_title=?3,region=?4,"
        "revision=?5,disc=?6,year=?7,box_art=?8,screenshot=?9,"
        "marquee=?10,fanart=?11,video=?12,description=?13,developer=?14,"
        "publisher=?15,genre=?16,players=?17,release_date=?18,rating=?19"
        " WHERE id=?20";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db,
                     "cannot prepare metadata update");
        return -1;
    }
    sqlite3_bind_text(statement, 1,
                      metadata->platform ? metadata->platform : "unknown",
                      -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 2, metadata->title, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3,
                      metadata->sort_title ? metadata->sort_title
                                           : metadata->title,
                      -1, SQLITE_TRANSIENT);
    bind_optional_text(statement, 4, metadata->region);
    bind_optional_text(statement, 5, metadata->revision);
    sqlite3_bind_int(statement, 6, metadata->disc);
    bind_optional_number(statement, 7, metadata->year);
    bind_optional_text(statement, 8, metadata->box_art);
    bind_optional_text(statement, 9, metadata->screenshot);
    bind_optional_text(statement, 10, metadata->marquee);
    bind_optional_text(statement, 11, metadata->fanart);
    bind_optional_text(statement, 12, metadata->video);
    bind_optional_text(statement, 13, metadata->description);
    bind_optional_text(statement, 14, metadata->developer);
    bind_optional_text(statement, 15, metadata->publisher);
    bind_optional_text(statement, 16, metadata->genre);
    bind_optional_text(statement, 17, metadata->players);
    bind_optional_text(statement, 18, metadata->release_date);
    if (metadata->has_rating)
        sqlite3_bind_double(statement, 19, metadata->rating);
    else
        sqlite3_bind_null(statement, 19);
    sqlite3_bind_int64(statement, 20, game_id);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db,
                     "cannot update metadata");
        return -1;
    }
    return 0;
}

int db_game_disc_ids(crom_db *database, long game_id, long **ids,
                     size_t *count, char *error, size_t error_size)
{
    *ids = NULL;
    *count = 0;
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT library_id,platform,title,disc FROM games WHERE id=?1",
            -1, &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read game");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, game_id);
    if (sqlite3_step(statement) != SQLITE_ROW) {
        sqlite3_finalize(statement);
        set_error(error, error_size, "game not found");
        return 1;
    }
    long library_id = (long)sqlite3_column_int64(statement, 0);
    char platform[32];
    snprintf(platform, sizeof(platform), "%s",
             (const char *)sqlite3_column_text(statement, 1));
    char title[512];
    snprintf(title, sizeof(title), "%s",
             (const char *)sqlite3_column_text(statement, 2));
    int disc = sqlite3_column_int(statement, 3);
    sqlite3_finalize(statement);

    if (disc <= 0) {
        long *single = malloc(sizeof(long));
        if (!single) {
            set_error(error, error_size, "out of memory");
            return -1;
        }
        single[0] = game_id;
        *ids = single;
        *count = 1;
        return 0;
    }

    if (sqlite3_prepare_v2(database->db,
            "SELECT id FROM games"
            " WHERE library_id=?1 AND platform=?2 AND title=?3 AND disc>0"
            " ORDER BY disc,id", -1, &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read discs");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, library_id);
    sqlite3_bind_text(statement, 2, platform, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, title, -1, SQLITE_TRANSIENT);
    long *list = NULL;
    size_t used = 0;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        long *grown = realloc(list, (used + 1) * sizeof(long));
        if (!grown) {
            free(list);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        list = grown;
        list[used++] = (long)sqlite3_column_int64(statement, 0);
    }
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE) {
        free(list);
        set_db_error(error, error_size, database->db, "cannot read discs");
        return -1;
    }
    if (!used) {
        long *single = malloc(sizeof(long));
        if (!single) {
            set_error(error, error_size, "out of memory");
            return -1;
        }
        single[0] = game_id;
        *ids = single;
        *count = 1;
        return 0;
    }
    *ids = list;
    *count = used;
    return 0;
}

int db_game_discs_json(crom_db *database, long game_id, strbuf *out,
                       char *error, size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT library_id,platform,title,disc,filename FROM games"
            " WHERE id=?1", -1, &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read game");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, game_id);
    if (sqlite3_step(statement) != SQLITE_ROW) {
        sqlite3_finalize(statement);
        set_error(error, error_size, "game not found");
        return 1;
    }
    long library_id = (long)sqlite3_column_int64(statement, 0);
    char platform[32];
    snprintf(platform, sizeof(platform), "%s",
             (const char *)sqlite3_column_text(statement, 1));
    char title[512];
    snprintf(title, sizeof(title), "%s",
             (const char *)sqlite3_column_text(statement, 2));
    int disc = sqlite3_column_int(statement, 3);
    char filename[256];
    snprintf(filename, sizeof(filename), "%s",
             (const char *)sqlite3_column_text(statement, 4));
    sqlite3_finalize(statement);

    if (disc <= 0) {
        sb_printf(out, "{\"primary\":%ld,\"discs\":[{\"id\":%ld,\"disc\":0,"
                  "\"filename\":", game_id, game_id);
        sb_json_string(out, filename);
        sb_puts(out, "}]}");
        return 0;
    }

    if (sqlite3_prepare_v2(database->db,
            "SELECT id,disc,filename FROM games"
            " WHERE library_id=?1 AND platform=?2 AND title=?3 AND disc>0"
            " ORDER BY disc,id", -1, &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read discs");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, library_id);
    sqlite3_bind_text(statement, 2, platform, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, title, -1, SQLITE_TRANSIENT);
    strbuf list;
    sb_init(&list);
    long primary = game_id;
    long count = 0;
    int first = 1;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        if (!first)
            sb_putc(&list, ',');
        first = 0;
        if (count == 0)
            primary = (long)sqlite3_column_int64(statement, 0);
        sb_printf(&list, "{\"id\":%ld,\"disc\":%d,\"filename\":",
                  (long)sqlite3_column_int64(statement, 0),
                  sqlite3_column_int(statement, 1));
        sb_json_string(&list,
                       (const char *)sqlite3_column_text(statement, 2));
        sb_putc(&list, '}');
        ++count;
    }
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot read discs");
        sb_free(&list);
        return -1;
    }
    if (count <= 1) {
        sb_printf(out, "{\"primary\":%ld,\"discs\":[{\"id\":%ld,\"disc\":%d,"
                  "\"filename\":", game_id, game_id, disc);
        sb_json_string(out, filename);
        sb_puts(out, "}]}");
    } else {
        sb_printf(out, "{\"primary\":%ld,\"discs\":[%s]}", primary,
                  sb_cstr(&list));
    }
    sb_free(&list);
    return 0;
}

int db_list_saves(crom_db *database, long game_id, strbuf *out, char *error,
                  size_t error_size)
{
    return append_saves_array(database, game_id, out, error, error_size);
}

int db_add_save(crom_db *database, long game_id, const char *kind,
                const char *filename, long long size, char *error,
                size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    const char *sql =
        "INSERT INTO saves(game_id,kind,filename,size,updated_at)"
        " VALUES(?1,?2,?3,?4,?5)"
        " ON CONFLICT(game_id,kind,filename) DO UPDATE SET"
        " size=excluded.size,updated_at=excluded.updated_at";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot save");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, game_id);
    sqlite3_bind_text(statement, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, filename, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(statement, 4, size);
    sqlite3_bind_int64(statement, 5, (sqlite3_int64)time(NULL));
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot save");
        return -1;
    }
    return 0;
}

int db_remove_save(crom_db *database, long game_id, const char *kind,
                   const char *filename, char *error, size_t error_size)
{
    /* The after-delete trigger drops the matching save_cores row in the same
       statement, so the two tables cannot drift apart. */
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "DELETE FROM saves WHERE game_id=?1 AND kind=?2 AND filename=?3",
            -1, &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot remove save");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, game_id);
    sqlite3_bind_text(statement, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, filename, -1, SQLITE_TRANSIENT);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        set_db_error(error, error_size, database->db, "cannot remove save");
        return -1;
    }
    return 0;
}

int db_get_game_core(crom_db *database, long game_id, char *out,
                     size_t capacity)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT core FROM game_cores WHERE game_id=?1", -1, &statement,
            NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_int64(statement, 1, game_id);
    int result = 0;
    if (sqlite3_step(statement) == SQLITE_ROW) {
        const char *core = (const char *)sqlite3_column_text(statement, 0);
        if (core && *core) {
            snprintf(out, capacity, "%s", core);
            result = 1;
        }
    }
    sqlite3_finalize(statement);
    return result;
}

int db_set_game_core(crom_db *database, long game_id, const char *core)
{
    sqlite3_stmt *statement = NULL;
    const char *sql = (core && *core)
        ? "INSERT INTO game_cores(game_id,core) VALUES(?1,?2)"
          " ON CONFLICT(game_id) DO UPDATE SET core=excluded.core"
        : "DELETE FROM game_cores WHERE game_id=?1";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK)
        return -1;
    sqlite3_bind_int64(statement, 1, game_id);
    if (core && *core)
        sqlite3_bind_text(statement, 2, core, -1, SQLITE_TRANSIENT);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int db_set_save_core(crom_db *database, long game_id, const char *kind,
                     const char *filename, const char *core)
{
    sqlite3_stmt *statement = NULL;
    const char *sql = (core && *core)
        ? "INSERT INTO save_cores(game_id,kind,filename,core)"
          " VALUES(?1,?2,?3,?4)"
          " ON CONFLICT(game_id,kind,filename) DO UPDATE SET core=excluded.core"
        : "DELETE FROM save_cores WHERE game_id=?1 AND kind=?2"
          " AND filename=?3";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK)
        return -1;
    sqlite3_bind_int64(statement, 1, game_id);
    sqlite3_bind_text(statement, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, filename, -1, SQLITE_TRANSIENT);
    if (core && *core)
        sqlite3_bind_text(statement, 4, core, -1, SQLITE_TRANSIENT);
    int result = sqlite3_step(statement);
    sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int db_get_save(crom_db *database, long game_id, const char *kind,
                const char *filename, long long *size, long long *updated_at)
{
    sqlite3_stmt *statement = NULL;
    const char *sql =
        "SELECT size,updated_at FROM saves"
        " WHERE game_id=?1 AND kind=?2 AND filename=?3";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK)
        return -1;
    sqlite3_bind_int64(statement, 1, game_id);
    sqlite3_bind_text(statement, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, filename, -1, SQLITE_TRANSIENT);
    int step = sqlite3_step(statement);
    if (step == SQLITE_ROW) {
        if (size)
            *size = sqlite3_column_int64(statement, 0);
        if (updated_at)
            *updated_at = sqlite3_column_int64(statement, 1);
    }
    sqlite3_finalize(statement);
    return step == SQLITE_ROW ? 0 : 1;
}

int db_library_game_count(crom_db *database, long library_id, long *count)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT COUNT(*) FROM games WHERE library_id=?1", -1, &statement,
            NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_int64(statement, 1, library_id);
    *count = 0;
    if (sqlite3_step(statement) == SQLITE_ROW)
        *count = (long)sqlite3_column_int64(statement, 0);
    sqlite3_finalize(statement);
    return 0;
}

int db_game_count(crom_db *database, long *count)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db, "SELECT COUNT(*) FROM games", -1,
                           &statement, NULL) != SQLITE_OK)
        return -1;
    *count = 0;
    if (sqlite3_step(statement) == SQLITE_ROW)
        *count = (long)sqlite3_column_int64(statement, 0);
    sqlite3_finalize(statement);
    return 0;
}

int db_load_game_index(crom_db *database, long library_id,
                       game_index_entry **entries, size_t *count, char *error,
                       size_t error_size)
{
    *entries = NULL;
    *count = 0;
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT id,path,mtime,size,content_key FROM games"
            " WHERE library_id=?1", -1,
            &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read games");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, library_id);
    game_index_entry *list = NULL;
    size_t used = 0;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        game_index_entry *grown = realloc(list, (used + 1) * sizeof(*grown));
        if (!grown) {
            db_game_index_free(list, used);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        list = grown;
        memset(&list[used], 0, sizeof(list[used]));
        list[used].id = (long)sqlite3_column_int64(statement, 0);
        list[used].mtime = sqlite3_column_int64(statement, 2);
        list[used].size = sqlite3_column_int64(statement, 3);
        const unsigned char *path = sqlite3_column_text(statement, 1);
        list[used].path = strdup(path ? (const char *)path : "");
        const unsigned char *key = sqlite3_column_text(statement, 4);
        list[used].content_key = key ? strdup((const char *)key) : NULL;
        if (!list[used].path) {
            db_game_index_free(list, used);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        ++used;
    }
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE) {
        db_game_index_free(list, used);
        set_db_error(error, error_size, database->db, "cannot read games");
        return -1;
    }
    *entries = list;
    *count = used;
    return 0;
}

void db_game_index_free(game_index_entry *entries, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        free(entries[i].path);
        free(entries[i].content_key);
    }
    free(entries);
}

int db_touch_games(crom_db *database, long scan_id, const long *ids,
                   size_t count, char *error, size_t error_size)
{
    if (!count)
        return 0;
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "UPDATE games SET scan_id=?1 WHERE id=?2", -1, &statement,
            NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot update index");
        return -1;
    }
    int result = 0;
    for (size_t i = 0; i < count; ++i) {
        sqlite3_reset(statement);
        sqlite3_clear_bindings(statement);
        sqlite3_bind_int64(statement, 1, scan_id);
        sqlite3_bind_int64(statement, 2, ids[i]);
        if (sqlite3_step(statement) != SQLITE_DONE) {
            set_db_error(error, error_size, database->db,
                         "cannot update index");
            result = -1;
            break;
        }
    }
    sqlite3_finalize(statement);
    return result;
}

int db_load_dir_stamps(crom_db *database, long library_id,
                       dir_stamp_entry **entries, size_t *count, char *error,
                       size_t error_size)
{
    *entries = NULL;
    *count = 0;
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT path,art_signature,gamelist_mtime,gamelist_size"
            " FROM dir_stamps"
            " WHERE library_id=?1", -1, &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db,
                     "cannot read directory stamps");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, library_id);
    dir_stamp_entry *list = NULL;
    size_t used = 0;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        dir_stamp_entry *grown = realloc(list, (used + 1) * sizeof(*grown));
        if (!grown) {
            db_dir_stamps_free(list, used);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        list = grown;
        memset(&list[used], 0, sizeof(list[used]));
        const unsigned char *path = sqlite3_column_text(statement, 0);
        list[used].path = strdup(path ? (const char *)path : "");
        list[used].art_signature =
            (unsigned long long)sqlite3_column_int64(statement, 1);
        list[used].gamelist_mtime = sqlite3_column_int64(statement, 2);
        list[used].gamelist_size = sqlite3_column_int64(statement, 3);
        if (!list[used].path) {
            db_dir_stamps_free(list, used);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        ++used;
    }
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE) {
        db_dir_stamps_free(list, used);
        set_db_error(error, error_size, database->db,
                     "cannot read directory stamps");
        return -1;
    }
    *entries = list;
    *count = used;
    return 0;
}

void db_dir_stamps_free(dir_stamp_entry *entries, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        free(entries[i].path);
    free(entries);
}

int db_save_dir_stamps(crom_db *database, long library_id, long scan_id,
                       const dir_stamp_entry *entries, size_t count, char *error,
                       size_t error_size)
{
    if (!count)
        return 0;
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "INSERT INTO dir_stamps(library_id,path,art_signature,"
            "gamelist_mtime,gamelist_size,scan_id)"
            " VALUES(?1,?2,?3,?4,?5,?6)"
            " ON CONFLICT(library_id,path) DO UPDATE SET"
            " art_signature=excluded.art_signature,"
            "gamelist_mtime=excluded.gamelist_mtime,"
            " gamelist_size=excluded.gamelist_size,scan_id=excluded.scan_id",
            -1, &statement, NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db,
                     "cannot save directory stamps");
        return -1;
    }
    int result = 0;
    for (size_t i = 0; i < count; ++i) {
        sqlite3_reset(statement);
        sqlite3_clear_bindings(statement);
        sqlite3_bind_int64(statement, 1, library_id);
        sqlite3_bind_text(statement, 2, entries[i].path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(statement, 3,
                           (sqlite3_int64)entries[i].art_signature);
        sqlite3_bind_int64(statement, 4, entries[i].gamelist_mtime);
        sqlite3_bind_int64(statement, 5, entries[i].gamelist_size);
        sqlite3_bind_int64(statement, 6, scan_id);
        if (sqlite3_step(statement) != SQLITE_DONE) {
            set_db_error(error, error_size, database->db,
                         "cannot save directory stamps");
            result = -1;
            break;
        }
    }
    sqlite3_finalize(statement);
    return result;
}

int db_clear_dir_stamps(crom_db *database)
{
    return sqlite3_exec(database->db, "DELETE FROM dir_stamps", NULL, NULL,
                        NULL) == SQLITE_OK ? 0 : -1;
}

/* Drop the whole catalogue and user data, keeping the configured libraries.
   Game ids restart from 1, so the caller must clear the save directory too or
   an old save folder could be inherited by a different game. */
int db_reset(crom_db *database, char *error, size_t error_size)
{
    static const char *sql =
        "BEGIN IMMEDIATE;"
        "DELETE FROM games;"
        "DELETE FROM dir_stamps;"
        "UPDATE libraries SET scan_id=0,scanned_at=0;"
        "COMMIT;";
    char *message = NULL;
    if (sqlite3_exec(database->db, sql, NULL, NULL, &message) != SQLITE_OK) {
        if (error && error_size)
            snprintf(error, error_size, "cannot reset database: %s",
                     message ? message : sqlite3_errmsg(database->db));
        sqlite3_free(message);
        sqlite3_exec(database->db, "ROLLBACK", NULL, NULL, NULL);
        return -1;
    }
    sqlite3_free(message);
    return 0;
}

int db_last_scan(crom_db *database, long long *when)
{
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
                           "SELECT COALESCE(MAX(scanned_at),0) FROM libraries",
                           -1, &statement, NULL) != SQLITE_OK)
        return -1;
    *when = 0;
    if (sqlite3_step(statement) == SQLITE_ROW)
        *when = sqlite3_column_int64(statement, 0);
    sqlite3_finalize(statement);
    return 0;
}

int db_library_game_ids(crom_db *database, long library_id, long **ids,
                        size_t *count, char *error, size_t error_size)
{
    *ids = NULL;
    *count = 0;
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database->db,
            "SELECT id FROM games WHERE library_id=?1", -1, &statement,
            NULL) != SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read games");
        return -1;
    }
    sqlite3_bind_int64(statement, 1, library_id);
    long *list = NULL;
    size_t used = 0;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        long *grown = realloc(list, (used + 1) * sizeof(*grown));
        if (!grown) {
            free(list);
            sqlite3_finalize(statement);
            set_error(error, error_size, "out of memory");
            return -1;
        }
        list = grown;
        list[used++] = (long)sqlite3_column_int64(statement, 0);
    }
    sqlite3_finalize(statement);
    if (step != SQLITE_DONE) {
        free(list);
        set_db_error(error, error_size, database->db, "cannot read games");
        return -1;
    }
    *ids = list;
    *count = used;
    return 0;
}

int db_libraries_json(crom_db *database, strbuf *out, char *error,
                      size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    const char *sql =
        "SELECT l.id,l.name,l.path,l.scanned_at,"
        "(SELECT COUNT(*) FROM games g WHERE g.library_id=l.id)"
        " FROM libraries l ORDER BY l.name COLLATE NOCASE";
    if (sqlite3_prepare_v2(database->db, sql, -1, &statement, NULL) !=
        SQLITE_OK) {
        set_db_error(error, error_size, database->db, "cannot read libraries");
        return -1;
    }
    sb_putc(out, '[');
    int first = 1;
    int step;
    while ((step = sqlite3_step(statement)) == SQLITE_ROW) {
        if (!first)
            sb_putc(out, ',');
        sb_puts(out, "{\"id\":");
        sb_printf(out, "%ld", (long)sqlite3_column_int64(statement, 0));
        sb_puts(out, ",\"name\":");
        append_json_text(out, statement, 1);
        sb_puts(out, ",\"path\":");
        append_json_text(out, statement, 2);
        sb_puts(out, ",\"scannedAt\":");
        sb_printf(out, "%lld",
                  (long long)sqlite3_column_int64(statement, 3));
        sb_puts(out, ",\"count\":");
        sb_printf(out, "%ld", (long)sqlite3_column_int64(statement, 4));
        sb_putc(out, '}');
        first = 0;
    }
    sb_putc(out, ']');
    sqlite3_finalize(statement);
    return step == SQLITE_DONE ? 0 : -1;
}
