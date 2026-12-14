#include "crom.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- gamelist.xml index ---------------------------------------------- */

typedef struct gamelist_entry {
    char *path;
    char *name;
    char *description;
    char *image;
    char *thumbnail;
    char *marquee;
    char *fanart;
    char *video;
    char *developer;
    char *publisher;
    char *genre;
    char *players;
    char *region;
    char *release_date;
    double rating;
    int has_rating;
    struct gamelist_entry *next;
} gamelist_entry;

typedef struct {
    gamelist_entry **buckets;
    size_t capacity;
    size_t count;
} gamelist_table;

/* A directory listing kept as a name set. Artwork lookup used to probe every
   candidate suffix and extension with stat(), which cost a few hundred
   syscalls per game. Listing each directory once and answering from memory
   removes almost all of that. */
#define DIR_CACHE_SLOTS 16
#define DIR_CACHE_LIMIT 32768

typedef struct {
    char path[CROM_PATH_MAX];
    char **names;
    size_t capacity;
    size_t count;
    int valid;
} dir_names;

typedef struct {
    crom_db *database;
    long library_id;
    long scan_id;
    sqlite3_stmt *statement;
    sqlite3_stmt *update;
    char root[CROM_PATH_MAX];
    gamelist_table entries;
    game_t *collected;
    size_t collected_count;
    size_t collected_capacity;
    dir_names dirs[DIR_CACHE_SLOTS];
    size_t dir_next;
    /* Everything the previous scan left behind, so unchanged files and
       directories can be recognised without touching them. */
    game_index_entry *index;
    size_t index_count;
    size_t *index_slots;
    size_t index_slot_count;
    dir_stamp_entry *stamps;
    size_t stamp_count;
    size_t *stamp_slots;
    size_t stamp_slot_count;
    dir_stamp_entry *seen_stamps;
    size_t seen_count;
    size_t seen_capacity;
    long *unchanged;
    size_t unchanged_count;
    size_t unchanged_capacity;
    long *adopted;
    size_t adopted_count;
    size_t adopted_capacity;
    struct pending_adopt {
        size_t index;
        long long mtime;
        char *relative;
        char *key;
    } *pending;
    size_t pending_count;
    size_t pending_capacity;
    int gamelist_loaded;
    const scan_progress *progress;
    int sort;
    long moved;
    long skipped;
    long added;
    long removed;
    char **moved_paths;
    size_t moved_path_count;
    size_t moved_path_capacity;
    long games;
    int failed;
    char error[512];
} scan_context;

/* Release the games collected during the walk. */
static void scanned_games_free(scan_context *context)
{
    for (size_t i = 0; i < context->collected_count; ++i) {
        game_free(&context->collected[i]);
    }
    free(context->collected);
    context->collected = NULL;
    context->collected_count = 0;
    context->collected_capacity = 0;
}

static void dir_names_free(dir_names *cache)
{
    if (cache->names) {
        for (size_t i = 0; i < cache->capacity; ++i)
            free(cache->names[i]);
        free(cache->names);
    }
    memset(cache, 0, sizeof(*cache));
}

static void dir_cache_flush(scan_context *context)
{
    for (size_t i = 0; i < DIR_CACHE_SLOTS; ++i)
        dir_names_free(&context->dirs[i]);
    context->dir_next = 0;
}

/* ---- unchanged-file bookkeeping -------------------------------------- */

static uint64_t hash_text(const char *text);

static size_t slot_capacity(size_t count)
{
    size_t capacity = 16;
    while (capacity < count * 2)
        capacity *= 2;
    return capacity;
}

static void index_build(scan_context *context)
{
    if (!context->index_count)
        return;
    size_t capacity = slot_capacity(context->index_count);
    context->index_slots = calloc(capacity, sizeof(*context->index_slots));
    if (!context->index_slots)
        return;
    context->index_slot_count = capacity;
    for (size_t i = 0; i < context->index_count; ++i) {
        size_t at = (size_t)hash_text(context->index[i].path) & (capacity - 1);
        while (context->index_slots[at])
            at = (at + 1) & (capacity - 1);
        context->index_slots[at] = i + 1;
    }
}

static game_index_entry *index_find(scan_context *context, const char *path)
{
    if (!context->index_slot_count)
        return NULL;
    size_t at = (size_t)hash_text(path) & (context->index_slot_count - 1);
    while (context->index_slots[at]) {
        game_index_entry *entry = &context->index[context->index_slots[at] - 1];
        if (strcmp(entry->path, path) == 0)
            return entry;
        at = (at + 1) & (context->index_slot_count - 1);
    }
    return NULL;
}

static void stamps_build(scan_context *context)
{
    if (!context->stamp_count)
        return;
    size_t capacity = slot_capacity(context->stamp_count);
    context->stamp_slots = calloc(capacity, sizeof(*context->stamp_slots));
    if (!context->stamp_slots)
        return;
    context->stamp_slot_count = capacity;
    for (size_t i = 0; i < context->stamp_count; ++i) {
        size_t at = (size_t)hash_text(context->stamps[i].path) & (capacity - 1);
        while (context->stamp_slots[at])
            at = (at + 1) & (capacity - 1);
        context->stamp_slots[at] = i + 1;
    }
}

static dir_stamp_entry *stamp_find(scan_context *context, const char *path)
{
    if (!context->stamp_slot_count)
        return NULL;
    size_t at = (size_t)hash_text(path) & (context->stamp_slot_count - 1);
    while (context->stamp_slots[at]) {
        dir_stamp_entry *entry =
            &context->stamps[context->stamp_slots[at] - 1];
        if (strcmp(entry->path, path) == 0)
            return entry;
        at = (at + 1) & (context->stamp_slot_count - 1);
    }
    return NULL;
}

static int remember_stamp(scan_context *context, const char *path,
                          unsigned long long art_signature,
                          long long gamelist_mtime, long long gamelist_size)
{
    if (context->seen_count == context->seen_capacity) {
        size_t capacity = context->seen_capacity
            ? context->seen_capacity * 2
            : 64;
        dir_stamp_entry *grown = realloc(context->seen_stamps,
                                         capacity * sizeof(*grown));
        if (!grown)
            return -1;
        context->seen_stamps = grown;
        context->seen_capacity = capacity;
    }
    dir_stamp_entry *entry = &context->seen_stamps[context->seen_count];
    memset(entry, 0, sizeof(*entry));
    entry->path = strdup(path);
    if (!entry->path)
        return -1;
    entry->art_signature = art_signature;
    entry->gamelist_mtime = gamelist_mtime;
    entry->gamelist_size = gamelist_size;
    ++context->seen_count;
    return 0;
}

static void remember_unchanged(scan_context *context, long id)
{
    if (context->unchanged_count == context->unchanged_capacity) {
        size_t capacity = context->unchanged_capacity
            ? context->unchanged_capacity * 2
            : 256;
        long *grown = realloc(context->unchanged, capacity * sizeof(*grown));
        if (!grown) {
            context->failed = 1;
            snprintf(context->error, sizeof(context->error), "out of memory");
            return;
        }
        context->unchanged = grown;
        context->unchanged_capacity = capacity;
    }
    context->unchanged[context->unchanged_count++] = id;
}

/* True when this exact file was indexed by the previous scan with the same
   modification time and size, so nothing about it can have changed. */
static int file_unchanged(scan_context *context, const char *relative,
                          const struct stat *info, long *id)
{
    game_index_entry *entry = index_find(context, relative);
    if (!entry)
        return 0;
    if (entry->mtime != (long long)info->st_mtime ||
        entry->size != (long long)info->st_size ||
        !entry->content_key || !*entry->content_key)
        return 0;
    *id = entry->id;
    return 1;
}

/* ---- sorting loose files into platform folders ----------------------- */

static int is_image_extension(const char *extension);

static int is_multi_file_extension(const char *extension)
{
    return strcmp(extension, ".cue") == 0 || strcmp(extension, ".gdi") == 0 ||
           strcmp(extension, ".m3u") == 0;
}

static int directory_has_media(const char *absolute_dir)
{
    char path[CROM_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/media", absolute_dir) >=
        (int)sizeof(path))
        return 0;
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static int is_art_for(const char *name, const char *stem)
{
    size_t stem_length = strlen(stem);
    if (strncmp(name, stem, stem_length) != 0)
        return 0;
    char next = name[stem_length];
    if (next != '-' && next != '.')
        return 0;
    const char *dot = strrchr(name, '.');
    if (!dot)
        return 0;
    return is_image_extension(dot) || strcasecmp(dot, ".mp4") == 0 ||
           strcasecmp(dot, ".webm") == 0;
}

static int was_moved(scan_context *context, const char *relative)
{
    for (size_t i = 0; i < context->moved_path_count; ++i)
        if (strcmp(context->moved_paths[i], relative) == 0)
            return 1;
    return 0;
}

static void remember_moved(scan_context *context, const char *relative)
{
    if (context->moved_path_count == context->moved_path_capacity) {
        size_t capacity = context->moved_path_capacity
            ? context->moved_path_capacity * 2
            : 16;
        char **grown = realloc(context->moved_paths,
                               capacity * sizeof(*grown));
        if (!grown)
            return;
        context->moved_paths = grown;
        context->moved_path_capacity = capacity;
    }
    char *copy = strdup(relative);
    if (!copy)
        return;
    context->moved_paths[context->moved_path_count++] = copy;
}

/* Move one loose ROM (and its artwork) into its platform folder. Returns 0
   when it moved, 1 when it stayed put. */
static int sort_file(scan_context *context, const char *absolute,
                     const char *name, const char *stem, const char *platform,
                     char *new_relative, size_t relative_capacity,
                     char *new_absolute, size_t absolute_capacity)
{
    char target_relative[CROM_PATH_MAX];
    int written = snprintf(target_relative, sizeof(target_relative), "%s/%s",
                           platform, name);
    if (written < 0 || (size_t)written >= sizeof(target_relative))
        return 1;
    char target_absolute[CROM_PATH_MAX];
    if (make_path(context->root, target_relative, target_absolute,
                  sizeof(target_absolute)) != 0)
        return 1;
    if (access(target_absolute, F_OK) == 0) {
        ++context->skipped;
        return 1;
    }
    char directory[CROM_PATH_MAX];
    snprintf(directory, sizeof(directory), "%s", target_absolute);
    char *slash = strrchr(directory, '/');
    if (!slash)
        return 1;
    *slash = '\0';
    if (mkdir_p(directory, NULL, 0) != 0) {
        ++context->skipped;
        return 1;
    }
    if (rename(absolute, target_absolute) != 0) {
        ++context->skipped;
        return 1;
    }

    /* Bring the game's artwork along so the cover does not get orphaned. */
    char source_dir[CROM_PATH_MAX];
    snprintf(source_dir, sizeof(source_dir), "%s", absolute);
    slash = strrchr(source_dir, '/');
    if (slash) {
        *slash = '\0';
        DIR *dir = opendir(source_dir);
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                if (!is_art_for(entry->d_name, stem))
                    continue;
                char art_source[CROM_PATH_MAX];
                char art_target[CROM_PATH_MAX];
                if (snprintf(art_source, sizeof(art_source), "%s/%s",
                             source_dir, entry->d_name) >=
                        (int)sizeof(art_source) ||
                    snprintf(art_target, sizeof(art_target), "%s/%s",
                             directory, entry->d_name) >=
                        (int)sizeof(art_target))
                    continue;
                move_no_clobber(art_source, art_target, 0);
            }
            closedir(dir);
        }
    }

    snprintf(new_relative, relative_capacity, "%s", target_relative);
    snprintf(new_absolute, absolute_capacity, "%s", target_absolute);
    remember_moved(context, target_relative);
    ++context->moved;
    return 0;
}

/* When a file appears at a new path, look for a game with the same content
   whose file is gone. That is a rename or move, so the old row is reused and
   its saves, favorites and notes stay attached. A duplicate whose file still
   exists is left alone. */
static long adopt_renamed(scan_context *context, const char *relative,
                          const char *key, long long mtime, int exact_only)
{
    content_match *matches = NULL;
    size_t count = 0;
    if (db_find_content_key(context->database, context->library_id, key,
                            &matches, &count, NULL, 0) != 0)
        return 0;
    long adopted = 0;
    /* A move keeps the file's modification time while a copy gets a new one,
       so prefer the candidate that still matches it when several new files
       share the same content. */
    int passes = exact_only ? 1 : 2;
    for (int pass = 0; pass < passes && !adopted; ++pass) {
    for (size_t i = 0; i < count && !adopted; ++i) {
        if (strcmp(matches[i].path, relative) == 0)
            continue;
        if (pass == 0 && matches[i].mtime != mtime)
            continue;
        int taken = 0;
        for (size_t j = 0; j < context->adopted_count && !taken; ++j)
            taken = context->adopted[j] == matches[i].id;
        if (taken)
            continue;
        char full[CROM_PATH_MAX];
        if (make_path(context->root, matches[i].path, full, sizeof(full)) != 0)
            continue;
        if (access(full, F_OK) == 0)
            continue;
        adopted = matches[i].id;
        if (context->adopted_count == context->adopted_capacity) {
            size_t capacity = context->adopted_capacity
                ? context->adopted_capacity * 2
                : 8;
            long *grown = realloc(context->adopted, capacity * sizeof(*grown));
            if (!grown) {
                context->failed = 1;
                snprintf(context->error, sizeof(context->error),
                         "out of memory");
                break;
            }
            context->adopted = grown;
            context->adopted_capacity = capacity;
        }
        context->adopted[context->adopted_count++] = adopted;
    }
    }
    db_content_matches_free(matches, count);
    return adopted;
}

static void remember_pending(scan_context *context, size_t index,
                             const char *relative, const char *key,
                             long long mtime)
{
    if (context->pending_count == context->pending_capacity) {
        size_t capacity = context->pending_capacity
            ? context->pending_capacity * 2
            : 8;
        void *grown = realloc(context->pending, capacity * sizeof(*context->pending));
        if (!grown) {
            context->failed = 1;
            snprintf(context->error, sizeof(context->error), "out of memory");
            return;
        }
        context->pending = grown;
        context->pending_capacity = capacity;
    }
    struct pending_adopt *entry = &context->pending[context->pending_count];
    memset(entry, 0, sizeof(*entry));
    entry->index = index;
    entry->mtime = mtime;
    entry->relative = strdup(relative);
    entry->key = strdup(key);
    if (!entry->relative || !entry->key) {
        free(entry->relative);
        free(entry->key);
        context->failed = 1;
        snprintf(context->error, sizeof(context->error), "out of memory");
        return;
    }
    ++context->pending_count;
}

/* Files whose content matched an orphan but not its timestamp are resolved
   here, after the walk, so a moved file wins over a fresh copy of it. */
static void resolve_pending(scan_context *context)
{
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < context->pending_count; ++i) {
            struct pending_adopt *entry = &context->pending[i];
            if (entry->index >= context->collected_count)
                continue;
            if (context->collected[entry->index].id)
                continue;
            long id = adopt_renamed(context, entry->relative, entry->key,
                                    entry->mtime, pass == 0);
            if (id)
                context->collected[entry->index].id = id;
        }
    }
}

static void index_free(scan_context *context)
{
    db_game_index_free(context->index, context->index_count);
    context->index = NULL;
    context->index_count = 0;
    free(context->index_slots);
    context->index_slots = NULL;
    context->index_slot_count = 0;
    db_dir_stamps_free(context->stamps, context->stamp_count);
    context->stamps = NULL;
    context->stamp_count = 0;
    free(context->stamp_slots);
    context->stamp_slots = NULL;
    context->stamp_slot_count = 0;
    db_dir_stamps_free(context->seen_stamps, context->seen_count);
    context->seen_stamps = NULL;
    context->seen_count = 0;
    context->seen_capacity = 0;
    free(context->unchanged);
    context->unchanged = NULL;
    context->unchanged_count = 0;
    context->unchanged_capacity = 0;
    for (size_t i = 0; i < context->moved_path_count; ++i)
        free(context->moved_paths[i]);
    free(context->moved_paths);
    context->moved_paths = NULL;
    context->moved_path_count = 0;
    context->moved_path_capacity = 0;
    free(context->adopted);
    context->adopted = NULL;
    context->adopted_count = 0;
    context->adopted_capacity = 0;
    for (size_t i = 0; i < context->pending_count; ++i) {
        free(context->pending[i].relative);
        free(context->pending[i].key);
    }
    free(context->pending);
    context->pending = NULL;
    context->pending_count = 0;
    context->pending_capacity = 0;
}

static uint64_t hash_text(const char *text)
{
    uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        hash ^= *p;
        hash *= 1099511628211ULL;
    }
    return hash;
}

static gamelist_entry *table_lookup(gamelist_table *table, const char *path)
{
    if (!table->capacity)
        return NULL;
    size_t bucket = (size_t)(hash_text(path) & (table->capacity - 1));
    for (gamelist_entry *entry = table->buckets[bucket]; entry;
         entry = entry->next)
        if (strcmp(entry->path, path) == 0)
            return entry;
    return NULL;
}

static int table_grow(gamelist_table *table)
{
    size_t capacity = table->capacity ? table->capacity * 2 : 1024;
    gamelist_entry **buckets = calloc(capacity, sizeof(*buckets));
    if (!buckets)
        return -1;
    for (size_t i = 0; i < table->capacity; ++i) {
        gamelist_entry *entry = table->buckets[i];
        while (entry) {
            gamelist_entry *next = entry->next;
            size_t bucket = (size_t)(hash_text(entry->path) & (capacity - 1));
            entry->next = buckets[bucket];
            buckets[bucket] = entry;
            entry = next;
        }
    }
    free(table->buckets);
    table->buckets = buckets;
    table->capacity = capacity;
    return 0;
}

static int table_insert(gamelist_table *table, gamelist_entry *entry)
{
    if (!table->capacity || (table->count + 1) * 4 > table->capacity * 3) {
        if (table_grow(table) != 0)
            return -1;
    }
    size_t bucket = (size_t)(hash_text(entry->path) & (table->capacity - 1));
    entry->next = table->buckets[bucket];
    table->buckets[bucket] = entry;
    ++table->count;
    return 0;
}

static void entry_free(gamelist_entry *entry)
{
    if (!entry)
        return;
    free(entry->path);
    free(entry->name);
    free(entry->description);
    free(entry->image);
    free(entry->thumbnail);
    free(entry->marquee);
    free(entry->fanart);
    free(entry->video);
    free(entry->developer);
    free(entry->publisher);
    free(entry->genre);
    free(entry->players);
    free(entry->region);
    free(entry->release_date);
    free(entry);
}

static void table_free(gamelist_table *table)
{
    for (size_t i = 0; i < table->capacity; ++i) {
        gamelist_entry *entry = table->buckets[i];
        while (entry) {
            gamelist_entry *next = entry->next;
            entry_free(entry);
            entry = next;
        }
    }
    free(table->buckets);
    memset(table, 0, sizeof(*table));
}

/* ---- small XML helpers ----------------------------------------------- */

static int tag_is(const xmlNode *node, const char *name)
{
    return node->type == XML_ELEMENT_NODE &&
           strcasecmp((const char *)node->name, name) == 0;
}

static char *trim_copy(const char *value)
{
    if (!value)
        return NULL;
    while (*value == ' ' || *value == '\t' || *value == '\r' || *value == '\n')
        ++value;
    size_t length = strlen(value);
    while (length && (value[length - 1] == ' ' || value[length - 1] == '\t' ||
                      value[length - 1] == '\r' || value[length - 1] == '\n'))
        --length;
    if (!length)
        return NULL;
    return strndup(value, length);
}

static char *node_text(const xmlNode *node)
{
    xmlChar *content = xmlNodeGetContent((xmlNode *)node);
    if (!content)
        return NULL;
    char *trimmed = trim_copy((const char *)content);
    xmlFree(content);
    return trimmed;
}

static char *child_text(const xmlNode *parent, const char *name)
{
    for (const xmlNode *child = parent->children; child; child = child->next)
        if (tag_is(child, name))
            return node_text(child);
    return NULL;
}

/* ---- path helpers ---------------------------------------------------- */

static char *normalise_separators(const char *value)
{
    char *copy = strdup(value ? value : "");
    if (!copy)
        return NULL;
    for (char *p = copy; *p; ++p)
        if (*p == '\\')
            *p = '/';
    char *start = copy;
    while (start[0] == '.' && start[1] == '/')
        start += 2;
    while (*start == '/')
        ++start;
    if (start != copy)
        memmove(copy, start, strlen(start) + 1);
    return copy;
}

/* Resolve a path that does not exist yet. A gamelist entry is read while its
   ROM is still being moved into place, so realpath() would drop the entry. */
static int lexical_relative(const char *root, const char *candidate,
                            char *out, size_t capacity)
{
    size_t root_length = strlen(root);
    if (strncmp(candidate, root, root_length) != 0)
        return -1;
    const char *rest = candidate + root_length;
    if (*rest != '/' && *rest != '\0')
        return -1;
    char buffer[CROM_PATH_MAX];
    size_t used = 0;
    const char *at = rest;
    while (*at) {
        while (*at == '/')
            ++at;
        if (!*at)
            break;
        const char *start = at;
        while (*at && *at != '/')
            ++at;
        size_t length = (size_t)(at - start);
        if (length == 1 && start[0] == '.')
            continue;
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            while (used && buffer[used - 1] != '/')
                --used;
            if (used)
                --used;
            continue;
        }
        if (used + length + 2 > sizeof(buffer))
            return -1;
        if (used)
            buffer[used++] = '/';
        memcpy(buffer + used, start, length);
        used += length;
    }
    buffer[used] = '\0';
    if (!used)
        return -1;
    int written = snprintf(out, capacity, "%s", buffer);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

static int resolved_relative(const char *root, const char *candidate,
                             char *out, size_t capacity)
{
    char resolved[CROM_PATH_MAX];
    if (!realpath(candidate, resolved))
        return lexical_relative(root, candidate, out, capacity);
    if (!path_within(root, resolved))
        return -1;
    const char *relative = resolved + strlen(root);
    while (*relative == '/')
        ++relative;
    if (!*relative)
        return -1;
    int written = snprintf(out, capacity, "%s", relative);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

static int resolve_value(scan_context *context, const char *base_relative,
                         const char *value, char *out, size_t capacity)
{
    char *cleaned = normalise_separators(value);
    if (!cleaned)
        return -1;
    char candidate[CROM_PATH_MAX];
    int written;
    if (cleaned[0] == '/') {
        written = snprintf(candidate, sizeof(candidate), "%s", cleaned);
    } else if (base_relative && *base_relative) {
        written = snprintf(candidate, sizeof(candidate), "%s/%s/%s",
                           context->root, base_relative, cleaned);
    } else {
        written = snprintf(candidate, sizeof(candidate), "%s/%s",
                           context->root, cleaned);
    }
    free(cleaned);
    if (written < 0 || (size_t)written >= sizeof(candidate))
        return -1;
    return resolved_relative(context->root, candidate, out, capacity);
}

static int file_is_regular(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

/* Load (or reuse) the cached listing for a directory. A directory that cannot
   be opened or holds too many entries is still marked valid but empty, which
   is safe: a name that is not in the listing cannot be a regular file. */
static dir_names *dir_cache_for(scan_context *context, const char *absolute)
{
    for (size_t i = 0; i < DIR_CACHE_SLOTS; ++i)
        if (context->dirs[i].valid &&
            strcmp(context->dirs[i].path, absolute) == 0)
            return &context->dirs[i];
    dir_names *slot = &context->dirs[context->dir_next++ % DIR_CACHE_SLOTS];
    dir_names_free(slot);
    snprintf(slot->path, sizeof(slot->path), "%s", absolute);
    slot->valid = 1;
    DIR *directory = opendir(absolute);
    if (!directory)
        return slot;
    char **names = NULL;
    size_t used = 0;
    size_t allocated = 0;
    int overflow = 0;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0)
            continue;
        if (used >= DIR_CACHE_LIMIT) {
            overflow = 1;
            break;
        }
        if (used == allocated) {
            size_t grown = allocated ? allocated * 2 : 256;
            char **bigger = realloc(names, grown * sizeof(*bigger));
            if (!bigger) {
                overflow = 1;
                break;
            }
            names = bigger;
            allocated = grown;
        }
        names[used] = strdup(entry->d_name);
        if (!names[used]) {
            overflow = 1;
            break;
        }
        ++used;
    }
    closedir(directory);
    if (used && !overflow) {
        size_t capacity = 256;
        while (capacity < used * 2)
            capacity *= 2;
        slot->names = calloc(capacity, sizeof(*slot->names));
        if (!slot->names) {
            overflow = 1;
        } else {
            slot->capacity = capacity;
            for (size_t i = 0; i < used; ++i) {
                size_t at = (size_t)hash_text(names[i]) & (capacity - 1);
                while (slot->names[at] &&
                       strcmp(slot->names[at], names[i]) != 0)
                    at = (at + 1) & (capacity - 1);
                if (slot->names[at]) {
                    free(names[i]);
                } else {
                    slot->names[at] = names[i];
                    names[i] = NULL; /* owned by the table from here on */
                }
            }
            slot->count = used;
        }
    }
    /* Anything not handed to the table is released here, including a partial
       listing after running out of memory. */
    for (size_t i = 0; i < used; ++i)
        free(names[i]);
    free(names);
    return slot;
}

/* Does this exact name exist in the directory? Falls back to stat() when the
   cache could not be built for an oversized directory. */
static int dir_has_name(scan_context *context, const char *absolute_dir,
                        const char *name)
{
    dir_names *cache = dir_cache_for(context, absolute_dir);
    if (!cache->valid)
        return 0;
    if (!cache->capacity) {
        /* Empty, unreadable, or intentionally uncached (too big). */
        char probe[CROM_PATH_MAX];
        int written = snprintf(probe, sizeof(probe), "%s/%s", absolute_dir,
                               name);
        if (written < 0 || (size_t)written >= sizeof(probe))
            return 0;
        return file_is_regular(probe);
    }
    size_t at = (size_t)hash_text(name) & (cache->capacity - 1);
    while (cache->names[at]) {
        if (strcmp(cache->names[at], name) == 0) {
            /* A matching name may still be a directory or a dangling link. */
            char probe[CROM_PATH_MAX];
            int written = snprintf(probe, sizeof(probe), "%s/%s", absolute_dir,
                                   name);
            if (written < 0 || (size_t)written >= sizeof(probe))
                return 0;
            return file_is_regular(probe);
        }
        at = (at + 1) & (cache->capacity - 1);
    }
    return 0;
}

/* ---- artwork lookup -------------------------------------------------- */

static const char *image_extensions[] = {
    ".png", ".jpg", ".jpeg", ".webp", ".PNG", ".JPG", ".JPEG", ".WEBP",
};

static int is_image_extension(const char *extension)
{
    for (size_t i = 0; i < sizeof(image_extensions) / sizeof(image_extensions[0]); ++i)
        if (strcasecmp(extension, image_extensions[i]) == 0)
            return 1;
    return 0;
}

/* Build "<stem><suffix><extension>" without the cost of printf formatting;
   this runs a couple of hundred times per game. */
static int art_name(char *out, size_t capacity, const char *stem,
                    const char *suffix, const char *extension)
{
    size_t stem_length = strlen(stem);
    size_t suffix_length = strlen(suffix);
    size_t extension_length = strlen(extension);
    if (stem_length + suffix_length + extension_length + 1 > capacity)
        return -1;
    memcpy(out, stem, stem_length);
    memcpy(out + stem_length, suffix, suffix_length);
    memcpy(out + stem_length + suffix_length, extension, extension_length + 1);
    return 0;
}

static int try_candidate(scan_context *context, const char *relative_base,
                         const char *stem, const char *suffix,
                         const char *extension, char *out, size_t capacity)
{
    char name[512];
    if (art_name(name, sizeof(name), stem, suffix, extension) != 0)
        return -1;
    size_t base_length = relative_base && *relative_base
                             ? strlen(relative_base) : 0;
    size_t name_length = strlen(name);
    if (base_length + name_length + 2 > sizeof(name))
        return -1;
    char relative[512];
    if (base_length) {
        memcpy(relative, relative_base, base_length);
        relative[base_length] = '/';
        memcpy(relative + base_length + 1, name, name_length + 1);
    } else {
        memcpy(relative, name, name_length + 1);
    }
    size_t root_length = strlen(context->root);
    size_t relative_length = strlen(relative);
    if (root_length + relative_length + 2 > CROM_PATH_MAX)
        return -1;
    char directory[CROM_PATH_MAX];
    memcpy(directory, context->root, root_length);
    directory[root_length] = '/';
    memcpy(directory + root_length + 1, relative, relative_length + 1);
    char *slash = strrchr(directory, '/');
    if (!slash)
        return -1;
    *slash = '\0';
    if (!dir_has_name(context, directory, name))
        return -1;
    int written = snprintf(out, capacity, "%s", relative);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

static int find_art(scan_context *context, const char *relative_dir,
                    const char *stem, const char *kind, char *out,
                    size_t capacity)
{
    static const char *box_suffixes[] = {
        "", "-boxart", "-cover", "-box", "-front",
    };
    static const char *screenshot_suffixes[] = {
        "-screenshot", "-screen", "-snap",
    };
    static const char *marquee_suffixes[] = {
        "-marquee", "-logo", "-wheel", "-title",
    };
    static const char *fanart_suffixes[] = {
        "-fanart", "-background", "-backdrop",
    };
    const char **suffixes = NULL;
    size_t suffix_count = 0;
    if (strcmp(kind, "box") == 0) {
        suffixes = box_suffixes;
        suffix_count = sizeof(box_suffixes) / sizeof(box_suffixes[0]);
    } else if (strcmp(kind, "screenshot") == 0) {
        suffixes = screenshot_suffixes;
        suffix_count = sizeof(screenshot_suffixes) / sizeof(screenshot_suffixes[0]);
    } else if (strcmp(kind, "marquee") == 0) {
        suffixes = marquee_suffixes;
        suffix_count = sizeof(marquee_suffixes) / sizeof(marquee_suffixes[0]);
    } else if (strcmp(kind, "fanart") == 0) {
        suffixes = fanart_suffixes;
        suffix_count = sizeof(fanart_suffixes) / sizeof(fanart_suffixes[0]);
    }
    if (suffixes) {
        for (size_t s = 0; s < suffix_count; ++s) {
            for (size_t e = 0; e < sizeof(image_extensions) / sizeof(image_extensions[0]); ++e) {
                if (try_candidate(context, relative_dir, stem, suffixes[s],
                                  image_extensions[e], out, capacity) == 0)
                    return 0;
            }
        }
    }
    if (strcmp(kind, "video") == 0) {
        static const char *video_suffixes[] = {
            "", "-video", "-trailer",
        };
        static const char *video_extensions[] = {
            ".mp4", ".webm", ".MP4", ".WEBM",
        };
        for (size_t s = 0; s < sizeof(video_suffixes) / sizeof(video_suffixes[0]); ++s)
            for (size_t e = 0; e < sizeof(video_extensions) / sizeof(video_extensions[0]); ++e)
                if (try_candidate(context, relative_dir, stem, video_suffixes[s],
                                  video_extensions[e], out, capacity) == 0)
                    return 0;
    }

    /* Per-game folder: allow generic names when the folder is named after
       the game, e.g. "Crash Bandicoot/cover.png". */
    char folder[CROM_PATH_MAX];
    snprintf(folder, sizeof(folder), "%s", relative_dir);
    char *slash = strrchr(folder, '/');
    const char *base = slash ? slash + 1 : folder;
    if (base[0] && strcasecmp(base, stem) == 0) {
        static const char *generic_box[] = {"cover", "boxart", "folder", "front"};
        static const char *generic_shot[] = {"screenshot", "screen", "snap"};
        static const char *generic_marquee[] = {"marquee", "logo", "wheel"};
        static const char *generic_fanart[] = {"fanart", "background", "backdrop"};
        const char **names = NULL;
        size_t name_count = 0;
        if (strcmp(kind, "box") == 0) {
            names = generic_box;
            name_count = sizeof(generic_box) / sizeof(generic_box[0]);
        } else if (strcmp(kind, "screenshot") == 0) {
            names = generic_shot;
            name_count = sizeof(generic_shot) / sizeof(generic_shot[0]);
        } else if (strcmp(kind, "marquee") == 0) {
            names = generic_marquee;
            name_count = sizeof(generic_marquee) / sizeof(generic_marquee[0]);
        } else if (strcmp(kind, "fanart") == 0) {
            names = generic_fanart;
            name_count = sizeof(generic_fanart) / sizeof(generic_fanart[0]);
        }
        for (size_t n = 0; names && n < name_count; ++n)
            for (size_t e = 0; e < sizeof(image_extensions) / sizeof(image_extensions[0]); ++e)
                if (try_candidate(context, relative_dir, names[n], "",
                                  image_extensions[e], out, capacity) == 0)
                    return 0;
    }

    /* ES-DE / Batocera media folders. */
    const char *media_dir = NULL;
    if (strcmp(kind, "box") == 0)
        media_dir = "media/box2d";
    else if (strcmp(kind, "screenshot") == 0)
        media_dir = "media/screenshot";
    else if (strcmp(kind, "marquee") == 0)
        media_dir = "media/marquee";
    else if (strcmp(kind, "fanart") == 0)
        media_dir = "media/fanart";
    else if (strcmp(kind, "video") == 0)
        media_dir = "media/video";
    if (media_dir) {
        char base[CROM_PATH_MAX];
        int written = relative_dir && *relative_dir
            ? snprintf(base, sizeof(base), "%s/%s", relative_dir, media_dir)
            : snprintf(base, sizeof(base), "%s", media_dir);
        if (written < 0 || (size_t)written >= sizeof(base))
            return -1;
        if (strcmp(kind, "video") == 0) {
            static const char *video_extensions[] = {".mp4", ".webm"};
            for (size_t e = 0; e < sizeof(video_extensions) / sizeof(video_extensions[0]); ++e)
                if (try_candidate(context, base, stem, "", video_extensions[e],
                                  out, capacity) == 0)
                    return 0;
        } else {
            for (size_t e = 0; e < sizeof(image_extensions) / sizeof(image_extensions[0]); ++e)
                if (try_candidate(context, base, stem, "", image_extensions[e],
                                  out, capacity) == 0)
                    return 0;
        }
    }
    return -1;
}

/* ---- gamelist.xml loading -------------------------------------------- */

static void store_entry(scan_context *context, gamelist_entry *entry)
{
    if (table_lookup(&context->entries, entry->path)) {
        entry_free(entry);
        return;
    }
    if (table_insert(&context->entries, entry) != 0)
        entry_free(entry);
}

static void load_gamelist(scan_context *context, const char *absolute_dir,
                          const char *relative_dir)
{
    char path[CROM_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/gamelist.xml", absolute_dir);
    if (written < 0 || (size_t)written >= sizeof(path))
        return;
    if (access(path, R_OK) != 0)
        return;
    xmlDocPtr document = xmlReadFile(
        path, NULL,
        XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING |
            XML_PARSE_RECOVER);
    if (!document)
        return;

    xmlNode *root = xmlDocGetRootElement(document);
    for (xmlNode *game = root ? root->children : NULL; game; game = game->next) {
        if (!tag_is(game, "game"))
            continue;
        char *raw_path = child_text(game, "path");
        if (!raw_path) {
            continue;
        }
        gamelist_entry *entry = calloc(1, sizeof(*entry));
        if (!entry) {
            free(raw_path);
            break;
        }
        char resolved[CROM_PATH_MAX];
        if (resolve_value(context, relative_dir, raw_path, resolved,
                          sizeof(resolved)) != 0) {
            free(raw_path);
            entry_free(entry);
            continue;
        }
        free(raw_path);
        entry->path = strdup(resolved);
        entry->name = child_text(game, "name");
        entry->description = child_text(game, "desc");
        if (!entry->description)
            entry->description = child_text(game, "overview");
        char *image = child_text(game, "image");
        if (image && resolve_value(context, relative_dir, image,
                                   resolved, sizeof(resolved)) == 0)
            entry->image = strdup(resolved);
        free(image);
        char *thumbnail = child_text(game, "thumbnail");
        if (thumbnail && resolve_value(context, relative_dir, thumbnail,
                                       resolved, sizeof(resolved)) == 0)
            entry->thumbnail = strdup(resolved);
        free(thumbnail);
        char *marquee = child_text(game, "marquee");
        if (marquee && resolve_value(context, relative_dir, marquee,
                                     resolved, sizeof(resolved)) == 0)
            entry->marquee = strdup(resolved);
        free(marquee);
        char *fanart = child_text(game, "fanart");
        if (fanart && resolve_value(context, relative_dir, fanart,
                                    resolved, sizeof(resolved)) == 0)
            entry->fanart = strdup(resolved);
        free(fanart);
        char *video = child_text(game, "video");
        if (video && resolve_value(context, relative_dir, video,
                                   resolved, sizeof(resolved)) == 0)
            entry->video = strdup(resolved);
        free(video);
        entry->developer = child_text(game, "developer");
        entry->publisher = child_text(game, "publisher");
        entry->genre = child_text(game, "genre");
        entry->players = child_text(game, "players");
        entry->region = child_text(game, "region");
        entry->release_date = child_text(game, "releasedate");
        char *rating = child_text(game, "rating");
        if (rating) {
            char *end = NULL;
            double value = strtod(rating, &end);
            if (end != rating) {
                if (value >= 0.0 && value <= 1.0)
                    value *= 10.0;
                entry->rating = value;
                entry->has_rating = 1;
            }
            free(rating);
        }
        if (!entry->path || !entry->path[0]) {
            entry_free(entry);
            continue;
        }
        store_entry(context, entry);
    }
    xmlFreeDoc(document);
}

/* ---- filename parsing ------------------------------------------------ */

/* Version tags such as v1.2 or v3.00 belong to the revision, not the
   title. */
static int is_version_token(const char *token, size_t length)
{
    if (length < 2 || (token[0] != 'v' && token[0] != 'V') ||
        !isdigit((unsigned char)token[1]))
        return 0;
    for (size_t i = 1; i < length; ++i)
        if (!isdigit((unsigned char)token[i]) && token[i] != '.')
            return 0;
    return 1;
}

static int token_allowed(const char *token, size_t length)
{
    static const char *allowed[] = {
        "usa", "europe", "japan", "world", "korea", "china", "taiwan",
        "brazil", "australia", "canada", "france", "germany", "spain",
        "italy", "netherlands", "sweden", "russia", "asia", "finland",
        "denmark", "norway", "poland", "portugal", "mexico", "argentina",
        "rev", "revision", "disc", "disk", "cd", "side", "tape", "part",
        "beta", "proto", "prototype", "demo", "preview", "sample",
        "unlicensed", "unl", "aftermarket", "homebrew", "hack", "translation",
        "trans", "by", "v", "ver", "version", "en", "fr", "de", "es", "it",
        "nl", "pt", "ru", "ja", "jp", "ko", "zh", "se", "no", "da", "fi",
        "pl", "br", "au", "ca", "us", "eu", "uk", "multi", "pal", "ntsc",
        "n64", "gb", "gbc", "gba", "sgb", "rumble", "bundle", "bonus",
        "a", "b", "c", "d", "e",
    };
    if (!length)
        return 0;
    if (is_version_token(token, length))
        return 1;
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i)
        if (strlen(allowed[i]) == length &&
            strncasecmp(allowed[i], token, length) == 0)
            return 1;
    return 0;
}

static int group_is_metadata(const char *text)
{
    size_t length = strlen(text);
    if (!length)
        return 0;
    int digits = 1;
    for (size_t i = 0; i < length; ++i)
        if (!isdigit((unsigned char)text[i]) && text[i] != ' ' &&
            text[i] != ',' && text[i] != '+' && text[i] != '-' &&
            text[i] != '.')
            digits = 0;
    if (digits)
        return 1;
    size_t at = 0;
    int words = 0;
    while (at < length) {
        while (at < length && !isalnum((unsigned char)text[at]))
            ++at;
        size_t start = at;
        while (at < length && isalnum((unsigned char)text[at]))
            ++at;
        if (at == start)
            break;
        ++words;
        int numeric = 1;
        for (size_t t = start; t < at; ++t)
            if (!isdigit((unsigned char)text[t]))
                numeric = 0;
        if (!numeric && !token_allowed(text + start, at - start))
            return 0;
    }
    return words > 0;
}

static void append_region(char *regions, size_t capacity, const char *name)
{
    if (strlen(regions) + strlen(name) + 3 >= capacity)
        return;
    if (*regions)
        strcat(regions, ", ");
    strcat(regions, name);
}

static int extract_year(const char *text, int *year)
{
    for (const char *p = text; *p; ++p) {
        if ((p[0] == '1' && p[1] == '9' && isdigit((unsigned char)p[2]) &&
             isdigit((unsigned char)p[3])) ||
            (p[0] == '2' && p[1] == '0' && isdigit((unsigned char)p[2]) &&
             isdigit((unsigned char)p[3]))) {
            *year = (p[0] - '0') * 1000 + (p[1] - '0') * 100 +
                    (p[2] - '0') * 10 + (p[3] - '0');
            return 1;
        }
    }
    return 0;
}

char *metadata_sort_title(const char *title)
{
    size_t length = strlen(title);
    char *sort = calloc(length + 1, 1);
    if (!sort)
        return NULL;
    size_t used = 0;
    for (size_t i = 0; i < length; ++i)
        sort[used++] = (char)tolower((unsigned char)title[i]);
    while (used && sort[used - 1] == ' ')
        --used;
    sort[used] = '\0';

    /* "Legend of Zelda, The" sorts like "Legend of Zelda". */
    static const char *trailing_articles[] = {", the", ", an", ", a"};
    for (size_t i = 0; i < sizeof(trailing_articles) / sizeof(trailing_articles[0]); ++i) {
        size_t suffix = strlen(trailing_articles[i]);
        if (used > suffix &&
            strcmp(sort + used - suffix, trailing_articles[i]) == 0) {
            used -= suffix;
            while (used && sort[used - 1] == ' ')
                --used;
            sort[used] = '\0';
            break;
        }
    }

    const char *start = sort;
    if (strncmp(start, "the ", 4) == 0)
        start += 4;
    else if (strncmp(start, "an ", 3) == 0)
        start += 3;
    else if (strncmp(start, "a ", 2) == 0)
        start += 2;
    while (*start == ' ')
        ++start;
    char *result = strdup(start);
    free(sort);
    return result;
}

static void parse_filename(const char *filename, char **title_out,
                           char **region_out, char **revision_out,
                           int *disc_out, int *year_out)
{
    size_t length = strlen(filename);
    const char *dot = strrchr(filename, '.');
    size_t stem_length = dot ? (size_t)(dot - filename) : length;
    char *stem = strndup(filename, stem_length);
    if (!stem)
        return;
    /* PICO-8 cartridges are named game.p8.png. */
    size_t stem_len = strlen(stem);
    if (stem_len > 3 && strcasecmp(stem + stem_len - 3, ".p8") == 0)
        stem[stem_len - 3] = '\0';

    char title[CROM_PATH_MAX];
    size_t title_length = 0;
    char regions[128] = {0};
    char revision[64] = {0};
    int disc = 0;
    int year = 0;

    /* Count dots to distinguish scene separators from abbreviations such as
       "Dr. Mario". */
    int dots = 0;
    for (size_t i = 0; i < strlen(stem); ++i)
        if (stem[i] == '.')
            ++dots;

    for (size_t i = 0; i < strlen(stem); ++i) {
        char c = stem[i];
        if (c == '(' || c == '[') {
            char close = c == '(' ? ')' : ']';
            size_t end = i + 1;
            while (end < strlen(stem) && stem[end] != close)
                ++end;
            if (end < strlen(stem)) {
                size_t group_length = end - i - 1;
                char *group = strndup(stem + i + 1, group_length);
                if (group) {
                    char lower[256];
                    size_t copy = group_length < sizeof(lower) - 1
                        ? group_length : sizeof(lower) - 1;
                    for (size_t g = 0; g < copy; ++g)
                        lower[g] = (char)tolower((unsigned char)group[g]);
                    lower[copy] = '\0';
                    static const struct {
                        const char *needle;
                        const char *label;
                    } region_names[] = {
                        {"usa", "USA"}, {"europe", "Europe"},
                        {"japan", "Japan"}, {"world", "World"},
                        {"korea", "Korea"}, {"china", "China"},
                        {"brazil", "Brazil"}, {"australia", "Australia"},
                        {"canada", "Canada"}, {"france", "France"},
                        {"germany", "Germany"}, {"spain", "Spain"},
                        {"italy", "Italy"}, {"netherlands", "Netherlands"},
                        {"sweden", "Sweden"}, {"russia", "Russia"},
                        {"asia", "Asia"},
                    };
                    for (size_t r = 0; r < sizeof(region_names) / sizeof(region_names[0]); ++r)
                        if (strstr(lower, region_names[r].needle))
                            append_region(regions, sizeof(regions),
                                          region_names[r].label);
                    char *rev = strstr(lower, "rev");
                    if (rev) {
                        snprintf(revision, sizeof(revision), "%s", group);
                    }
                    char *disc_word = strstr(lower, "disc");
                    if (!disc_word)
                        disc_word = strstr(lower, "disk");
                    if (disc_word) {
                        const char *number = disc_word;
                        while (*number && !isdigit((unsigned char)*number))
                            ++number;
                        if (*number)
                            disc = atoi(number);
                    }
                    int group_year = 0;
                    if (extract_year(group, &group_year) && !year)
                        year = group_year;
                    int remove = c == '[' || group_is_metadata(group);
                    free(group);
                    if (remove) {
                        i = end;
                        continue;
                    }
                }
            }
        }
        if (c == '_' || (c == '.' && dots >= 2))
            c = ' ';
        if (title_length + 1 < sizeof(title))
            title[title_length++] = c;
    }
    title[title_length] = '\0';

    /* Collapse whitespace and trim separators. */
    char clean[CROM_PATH_MAX];
    size_t clean_length = 0;
    int space = 0;
    for (size_t i = 0; i < title_length; ++i) {
        if (isspace((unsigned char)title[i])) {
            space = clean_length > 0;
            continue;
        }
        if (space && clean_length + 1 < sizeof(clean))
            clean[clean_length++] = ' ';
        space = 0;
        if (clean_length + 1 < sizeof(clean))
            clean[clean_length++] = title[i];
    }
    clean[clean_length] = '\0';
    while (clean_length &&
           (clean[clean_length - 1] == '-' || clean[clean_length - 1] == ' '))
        clean[--clean_length] = '\0';
    size_t start = 0;
    while (clean[start] == '-' || clean[start] == ' ')
        ++start;
    if (!clean[start]) {
        snprintf(clean, sizeof(clean), "%s", filename);
        start = 0;
    }
    *title_out = strdup(clean + start);
    *region_out = regions[0] ? strdup(regions) : NULL;
    *revision_out = revision[0] ? strdup(revision) : NULL;
    *disc_out = disc;
    *year_out = year;
    free(stem);
}

int metadata_year_from_date(const char *text)
{
    int year = 0;
    if (!text)
        return 0;
    return extract_year(text, &year) ? year : 0;
}

/* ---- directory walk -------------------------------------------------- */

static int skip_directory(const char *name)
{
    static const char *skipped[] = {
        "media", "images", "videos", "manuals", "bios", "saves", "states",
        "system", "tools", "resources", "emulationstation", "node_modules",
        "__macosx", "lost+found", "$recycle.bin", "system volume information",
        ".git", ".svn", ".hg", ".stfolder", ".cache",
    };
    for (size_t i = 0; i < sizeof(skipped) / sizeof(skipped[0]); ++i)
        if (strcasecmp(name, skipped[i]) == 0)
            return 1;
    return 0;
}

int scan_skip_directory(const char *name)
{
    static const char *skipped[] = {
        "bios", "saves", "states", "system", "node_modules", "__macosx",
        "lost+found", "$recycle.bin", "system volume information", ".git",
        ".svn", ".hg", ".stfolder", ".cache", ".trash", ".spotlight-v100",
        ".fseventsd",
    };
    for (size_t i = 0; i < sizeof(skipped) / sizeof(skipped[0]); ++i)
        if (strcasecmp(name, skipped[i]) == 0)
            return 1;
    return 0;
}

static void signature_mix(uint64_t *hash, const void *data, size_t length)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < length; ++i) {
        *hash ^= bytes[i];
        *hash *= 1099511628211ULL;
    }
}

static void signature_directory(const char *absolute, uint64_t *hash,
                                int depth, int *failed)
{
    if (*failed || depth > 32)
        return;
    struct dirent **entries = NULL;
    int count = scandir(absolute, &entries, NULL, alphasort);
    if (count < 0) {
        *failed = 1;
        return;
    }
    for (int i = 0; i < count && !*failed; ++i) {
        const char *name = entries[i]->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
            name[0] == '.') {
            free(entries[i]);
            continue;
        }
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", absolute, name);
        if (written < 0 || (size_t)written >= sizeof(path)) {
            free(entries[i]);
            continue;
        }
        struct stat info;
        if (lstat(path, &info) != 0) {
            free(entries[i]);
            continue;
        }
        if (S_ISDIR(info.st_mode)) {
            if (scan_skip_directory(name)) {
                free(entries[i]);
                continue;
            }
            signature_mix(hash, "D", 1);
            signature_mix(hash, path, strlen(path));
            signature_mix(hash, &info.st_mtime, sizeof(info.st_mtime));
            signature_directory(path, hash, depth + 1, failed);
        } else if (S_ISREG(info.st_mode)) {
            signature_mix(hash, "F", 1);
            signature_mix(hash, path, strlen(path));
            signature_mix(hash, &info.st_mtime, sizeof(info.st_mtime));
            signature_mix(hash, &info.st_size, sizeof(info.st_size));
        }
        free(entries[i]);
    }
    free(entries);
}

int scan_library_signature(const char *root, unsigned long long *signature)
{
    uint64_t hash = 1469598103934665603ULL;
    int failed = 0;
    signature_mix(&hash, root, strlen(root));
    signature_directory(root, &hash, 0, &failed);
    if (failed)
        return -1;
    if (signature)
        *signature = (unsigned long long)hash;
    return 0;
}

static int has_sibling(const char *absolute_dir, const char *stem,
                       const char *extension)
{
    char candidate[CROM_PATH_MAX];
    int written = snprintf(candidate, sizeof(candidate), "%s/%s%s",
                           absolute_dir, stem, extension);
    return written > 0 && (size_t)written < sizeof(candidate) &&
           file_is_regular(candidate);
}

static int buffer_contains(const unsigned char *data, size_t length,
                           const char *needle, size_t needle_length)
{
    if (!data || !length || !needle_length || needle_length > length)
        return 0;
    for (size_t i = 0; i + needle_length <= length; ++i)
        if (memcmp(data + i, needle, needle_length) == 0)
            return 1;
    return 0;
}

/* A bare disc image in the library root carries no platform hint. The
   ISO9660 directory area near the start names the console's boot file,
   which is enough to tell PSP, PS2, PlayStation and Saturn apart. */
static const char *sniff_disc_platform(const char *absolute)
{
    enum { SNIFF_BYTES = 1024 * 1024 };
    FILE *file = fopen(absolute, "rb");
    if (!file)
        return NULL;
    unsigned char *buffer = malloc(SNIFF_BYTES);
    if (!buffer) {
        fclose(file);
        return NULL;
    }
    size_t length = fread(buffer, 1, SNIFF_BYTES, file);
    fclose(file);
    const char *platform = NULL;
    if (buffer_contains(buffer, length, "PSP_GAME", 8))
        platform = "psp";
    else if (buffer_contains(buffer, length, "BOOT2", 5))
        platform = "ps2";
    else if (buffer_contains(buffer, length, "SYSTEM.CNF", 10))
        platform = "psx";
    else if (buffer_contains(buffer, length, "SEGA SEGASATURN", 15))
        platform = "saturn";
    else if (buffer_contains(buffer, length, "SEGA SEGAKATANA", 15))
        platform = "dreamcast";
    free(buffer);
    return platform;
}

static int is_disc_image(const char *extension)
{
    return strcmp(extension, ".iso") == 0 ||
           strcmp(extension, ".bin") == 0 ||
           strcmp(extension, ".img") == 0;
}

/* ---- disc sidecars --------------------------------------------------- */

typedef struct {
    char **names;
    size_t count;
} sidecar_list;

static void sidecar_add(sidecar_list *list, const char *name)
{
    if (!name || !*name)
        return;
    for (size_t i = 0; i < list->count; ++i)
        if (strcmp(list->names[i], name) == 0)
            return;
    char **grown = realloc(list->names, (list->count + 1) * sizeof(char *));
    if (!grown)
        return;
    list->names = grown;
    list->names[list->count] = strdup(name);
    if (list->names[list->count])
        ++list->count;
}

static int sidecar_has(const sidecar_list *list, const char *name)
{
    for (size_t i = 0; i < list->count; ++i)
        if (strcmp(list->names[i], name) == 0)
            return 1;
    return 0;
}

static void sidecar_free(sidecar_list *list)
{
    for (size_t i = 0; i < list->count; ++i)
        free(list->names[i]);
    free(list->names);
    list->names = NULL;
    list->count = 0;
}

static char *read_small_text(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return NULL;
    size_t capacity = 256 * 1024;
    char *data = malloc(capacity + 1);
    if (!data) {
        fclose(file);
        return NULL;
    }
    size_t length = fread(data, 1, capacity, file);
    fclose(file);
    data[length] = '\0';
    return data;
}

static void collect_cue_sidecars(const char *text, sidecar_list *list)
{
    const char *p = text;
    while ((p = strstr(p, "FILE")) != NULL) {
        if (p != text && !isspace((unsigned char)p[-1])) {
            p += 4;
            continue;
        }
        p += 4;
        while (*p == ' ' || *p == '\t')
            ++p;
        char name[512];
        size_t used = 0;
        if (*p == '"') {
            ++p;
            while (*p && *p != '"' && used + 1 < sizeof(name))
                name[used++] = *p++;
        } else {
            while (*p && !isspace((unsigned char)*p) && used + 1 < sizeof(name))
                name[used++] = *p++;
        }
        name[used] = '\0';
        sidecar_add(list, name);
    }
}

static void collect_gdi_sidecars(const char *text, sidecar_list *list)
{
    const char *line = text;
    int first = 1;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        char copy[1024];
        if (length >= sizeof(copy))
            length = sizeof(copy) - 1;
        memcpy(copy, line, length);
        copy[length] = '\0';
        if (!first) {
            char *save = NULL;
            char *fields[8];
            size_t count = 0;
            for (char *token = strtok_r(copy, " \t\r", &save);
                 token && count < sizeof(fields) / sizeof(fields[0]);
                 token = strtok_r(NULL, " \t\r", &save))
                fields[count++] = token;
            if (count >= 5)
                sidecar_add(list, fields[4]);
        }
        first = 0;
        line = end ? end + 1 : NULL;
    }
}

static void collect_m3u_sidecars(const char *text, sidecar_list *list)
{
    const char *line = text;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        char copy[1024];
        if (length >= sizeof(copy))
            length = sizeof(copy) - 1;
        memcpy(copy, line, length);
        copy[length] = '\0';
        char *value = copy;
        while (*value == ' ' || *value == '\t' || *value == '\r')
            ++value;
        if (*value && *value != '#') {
            char *slash = strrchr(value, '/');
            if (!slash)
                slash = strrchr(value, '\\');
            const char *base = slash ? slash + 1 : value;
            sidecar_add(list, base);
        }
        line = end ? end + 1 : NULL;
    }
}

static void build_sidecar_list(const char *absolute_dir, struct dirent **entries,
                               int count, sidecar_list *list)
{
    for (int i = 0; i < count; ++i) {
        const char *name = entries[i]->d_name;
        const char *dot = strrchr(name, '.');
        if (!dot)
            continue;
        if (strcasecmp(dot, ".bin") == 0 || strcasecmp(dot, ".img") == 0) {
            char stem[512];
            size_t length = (size_t)(dot - name);
            if (length >= sizeof(stem))
                continue;
            memcpy(stem, name, length);
            stem[length] = '\0';
            char candidate[CROM_PATH_MAX];
            snprintf(candidate, sizeof(candidate), "%s/%s.cue", absolute_dir,
                     stem);
            if (file_is_regular(candidate))
                sidecar_add(list, name);
            snprintf(candidate, sizeof(candidate), "%s/%s.chd", absolute_dir,
                     stem);
            if (file_is_regular(candidate))
                sidecar_add(list, name);
            continue;
        }
        int cue = strcasecmp(dot, ".cue") == 0;
        int gdi = strcasecmp(dot, ".gdi") == 0;
        int m3u = strcasecmp(dot, ".m3u") == 0;
        if (!cue && !gdi && !m3u)
            continue;
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", absolute_dir, name);
        if (written < 0 || (size_t)written >= sizeof(path))
            continue;
        char *text = read_small_text(path);
        if (!text)
            continue;
        if (cue)
            collect_cue_sidecars(text, list);
        else if (gdi)
            collect_gdi_sidecars(text, list);
        else
            collect_m3u_sidecars(text, list);
        free(text);
    }
}

static long long disc_data_size(const char *absolute_dir, const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot)
        return 0;
    sidecar_list list = {0};
    char path[CROM_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/%s", absolute_dir, name);
    if (written < 0 || (size_t)written >= sizeof(path))
        return 0;
    char *text = read_small_text(path);
    if (!text)
        return 0;
    if (strcasecmp(dot, ".cue") == 0)
        collect_cue_sidecars(text, &list);
    else if (strcasecmp(dot, ".gdi") == 0)
        collect_gdi_sidecars(text, &list);
    else if (strcasecmp(dot, ".m3u") == 0)
        collect_m3u_sidecars(text, &list);
    free(text);
    long long total = 0;
    for (size_t i = 0; i < list.count; ++i) {
        struct stat info;
        written = snprintf(path, sizeof(path), "%s/%s", absolute_dir,
                           list.names[i]);
        if (written > 0 && (size_t)written < sizeof(path) &&
            stat(path, &info) == 0 && S_ISREG(info.st_mode))
            total += (long long)info.st_size;
    }
    sidecar_free(&list);
    return total;
}

static void process_file(scan_context *context, const char *absolute,
                         const char *relative_dir, const char *name,
                         const char *platform, const struct stat *info,
                         int allow_sort)
{
    if (context->failed)
        return;
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name)
        return;
    char extension[32];
    snprintf(extension, sizeof(extension), "%s", dot);
    for (char *p = extension; *p; ++p)
        *p = (char)tolower((unsigned char)*p);
    int has_platform = platform != NULL;
    /* Disc images are generic across consoles, so allow a root-level image
       through to content sniffing instead of dropping it silently. */
    if (!platform_rom_extension(extension, has_platform) &&
        !(!has_platform && is_disc_image(extension)))
        return;
    const char *detected_platform = platform;
    if (!detected_platform)
        detected_platform = platform_slug_for_ext(extension);
    if (!detected_platform && is_disc_image(extension))
        detected_platform = sniff_disc_platform(absolute);
    if (!detected_platform)
        return;

    char stem[CROM_PATH_MAX];
    size_t stem_length = (size_t)(dot - name);
    if (stem_length >= sizeof(stem))
        return;
    memcpy(stem, name, stem_length);
    stem[stem_length] = '\0';

    /* A cue sheet is redundant when a CHD or M3U next to it is indexed. */
    if (strcmp(extension, ".cue") == 0 &&
        (has_sibling(absolute, stem, ".chd") ||
         has_sibling(absolute, stem, ".m3u")))
        return;

    char relative[CROM_PATH_MAX];
    int written = relative_dir && *relative_dir
        ? snprintf(relative, sizeof(relative), "%s/%s", relative_dir, name)
        : snprintf(relative, sizeof(relative), "%s", name);
    if (written < 0 || (size_t)written >= sizeof(relative))
        return;

    /* A file outside any platform folder can be moved into the right one,
       but only when asked to and only for single-file games. Sets referenced
       by a cue/gdi/m3u, or a directory that carries media, are left alone. */
    const char *content_path = absolute;
    char moved_absolute[CROM_PATH_MAX];
    if (context->sort && allow_sort && !platform && detected_platform &&
        !is_multi_file_extension(extension) &&
        sort_file(context, absolute, name, stem, detected_platform, relative,
                  sizeof(relative), moved_absolute,
                  sizeof(moved_absolute)) == 0)
        content_path = moved_absolute;

    game_t game;
    game_init(&game);
    game.library_id = context->library_id;

    /* Identity of the bytes: reuse the stored key when the file itself is
       untouched, otherwise hash it once. */
    char content_key[65] = {0};
    game_index_entry *known = index_find(context, relative);
    if (known && known->content_key && known->content_key[0] &&
        known->mtime == (long long)info->st_mtime &&
        known->size == (long long)info->st_size) {
        snprintf(content_key, sizeof(content_key), "%s", known->content_key);
    } else if (file_content_key(content_path, (long long)info->st_size,
                                content_key) != 0) {
        content_key[0] = '\0';
    }
    if (content_key[0]) {
        game.content_key = strdup(content_key);
        if (!known)
            game.id = adopt_renamed(context, relative, content_key,
                                    (long long)info->st_mtime, 1);
    }
    game.platform = strdup(detected_platform ? detected_platform : "unknown");
    game.path = strdup(relative);
    game.filename = strdup(name);
    game.size = (long long)info->st_size;
    game.mtime = (long long)info->st_mtime;
    if (strcmp(extension, ".cue") == 0 || strcmp(extension, ".gdi") == 0 ||
        strcmp(extension, ".m3u") == 0) {
        char absolute_dir[CROM_PATH_MAX];
        snprintf(absolute_dir, sizeof(absolute_dir), "%s", absolute);
        char *slash = strrchr(absolute_dir, '/');
        if (slash)
            *slash = '\0';
        long long total = disc_data_size(absolute_dir, name);
        if (total > 0)
            game.size = total;
    }

    char *title = NULL;
    char *region = NULL;
    char *revision = NULL;
    int disc = 0;
    int year = 0;
    parse_filename(name, &title, &region, &revision, &disc, &year);
    game.region = region;
    game.revision = revision;
    game.disc = disc;
    game.year = year;

    gamelist_entry *entry = table_lookup(&context->entries, relative);
    if (entry) {
        if (entry->name && *entry->name) {
            free(title);
            title = strdup(entry->name);
        }
        game.description = entry->description ? strdup(entry->description) : NULL;
        game.developer = entry->developer ? strdup(entry->developer) : NULL;
        game.publisher = entry->publisher ? strdup(entry->publisher) : NULL;
        game.genre = entry->genre ? strdup(entry->genre) : NULL;
        game.players = entry->players ? strdup(entry->players) : NULL;
        game.release_date = entry->release_date ? strdup(entry->release_date) : NULL;
        if (entry->region && *entry->region) {
            free(game.region);
            game.region = strdup(entry->region);
        }
        if (entry->has_rating) {
            game.rating = entry->rating;
            game.has_rating = 1;
        }
        int gamelist_year = metadata_year_from_date(entry->release_date);
        if (gamelist_year)
            game.year = gamelist_year;
        game.box_art = entry->image ? strdup(entry->image) : NULL;
        game.screenshot = entry->thumbnail ? strdup(entry->thumbnail) : NULL;
        game.marquee = entry->marquee ? strdup(entry->marquee) : NULL;
        game.fanart = entry->fanart ? strdup(entry->fanart) : NULL;
        game.video = entry->video ? strdup(entry->video) : NULL;
    }
    game.title = title ? title : strdup(name);
    game.sort_title = metadata_sort_title(game.title);

    char art[CROM_PATH_MAX];
    if (!game.box_art &&
        find_art(context, relative_dir, stem, "box", art, sizeof(art)) == 0)
        game.box_art = strdup(art);
    if (!game.screenshot &&
        find_art(context, relative_dir, stem, "screenshot", art, sizeof(art)) == 0)
        game.screenshot = strdup(art);
    if (!game.marquee &&
        find_art(context, relative_dir, stem, "marquee", art, sizeof(art)) == 0)
        game.marquee = strdup(art);
    if (!game.fanart &&
        find_art(context, relative_dir, stem, "fanart", art, sizeof(art)) == 0)
        game.fanart = strdup(art);
    if (!game.video &&
        find_art(context, relative_dir, stem, "video", art, sizeof(art)) == 0)
        game.video = strdup(art);

    if (!game.platform || !game.path || !game.filename || !game.title ||
        !game.sort_title) {
        context->failed = 1;
        snprintf(context->error, sizeof(context->error), "out of memory");
        game_free(&game);
        return;
    }
    /* Keep the scanned game in memory. The database is only touched once the
       whole tree has been walked, so a long scan never holds the write lock
       while the library is in use. */
    if (context->collected_count == context->collected_capacity) {
        size_t capacity = context->collected_capacity
            ? context->collected_capacity * 2
            : 256;
        game_t *grown = realloc(context->collected,
                                capacity * sizeof(*grown));
        if (!grown) {
            context->failed = 1;
            snprintf(context->error, sizeof(context->error), "out of memory");
            game_free(&game);
            return;
        }
        context->collected = grown;
        context->collected_capacity = capacity;
    }
    size_t placed = context->collected_count;
    context->collected[context->collected_count++] = game;
    if (!game.id && game.content_key && !known)
        remember_pending(context, placed, relative, game.content_key,
                         (long long)info->st_mtime);
    if (context->progress && context->progress->progress &&
        context->collected_count % 200 == 0)
        context->progress->progress((long)context->collected_count,
                                    context->progress->user);
}

/* Timestamp of the directory's gamelist.xml, or zeroes when there is none. */
static void gamelist_stamp(const char *absolute_dir, long long *mtime,
                           long long *size)
{
    *mtime = 0;
    *size = 0;
    char path[CROM_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/gamelist.xml", absolute_dir);
    if (written < 0 || (size_t)written >= sizeof(path))
        return;
    struct stat info;
    if (stat(path, &info) != 0 || !S_ISREG(info.st_mode))
        return;
    *mtime = (long long)info.st_mtime;
    *size = (long long)info.st_size;
}

/* The gamelist is parsed lazily: a directory where every file is unchanged
   never pays for the XML read. */
static void ensure_gamelist(scan_context *context, const char *absolute,
                            const char *relative)
{
    if (context->gamelist_loaded)
        return;
    context->gamelist_loaded = 1;
    load_gamelist(context, absolute, relative);
}

/* Hash of the artwork names in a directory plus the media folders' timestamps.
   This is what decides whether already indexed files need their art probed
   again; ROM additions and removals leave it untouched. */
static uint64_t art_files_signature(const char *absolute, struct dirent **entries,
                                    int count)
{
    uint64_t hash = 1469598103934665603ULL;
    for (int i = 0; i < count; ++i) {
        const char *name = entries[i]->d_name;
        const char *dot = strrchr(name, '.');
        if (!dot)
            continue;
        int art = 0;
        for (size_t e = 0; e < sizeof(image_extensions) / sizeof(image_extensions[0]); ++e)
            if (strcasecmp(dot, image_extensions[e]) == 0)
                art = 1;
        if (!art && (strcasecmp(dot, ".mp4") == 0 ||
                     strcasecmp(dot, ".webm") == 0))
            art = 1;
        if (!art)
            continue;
        signature_mix(&hash, name, strlen(name));
    }
    static const char *media_dirs[] = {
        "media", "media/box2d", "media/screenshot", "media/marquee",
        "media/fanart", "media/video",
    };
    for (size_t i = 0; i < sizeof(media_dirs) / sizeof(media_dirs[0]); ++i) {
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", absolute,
                               media_dirs[i]);
        struct stat info;
        long long stamp = 0;
        if (written > 0 && (size_t)written < sizeof(path) &&
            stat(path, &info) == 0)
            stamp = (long long)info.st_mtime;
        signature_mix(&hash, &stamp, sizeof(stamp));
    }
    return hash;
}

static int relative_path(char *out, size_t capacity, const char *dir,
                         const char *name)
{
    int written = dir && *dir
        ? snprintf(out, capacity, "%s/%s", dir, name)
        : snprintf(out, capacity, "%s", name);
    return written > 0 && (size_t)written < capacity ? 0 : -1;
}

static int directory_has_gamelist(const char *absolute_dir)
{
    char path[CROM_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/gamelist.xml", absolute_dir);
    if (written < 0 || (size_t)written >= sizeof(path))
        return 0;
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

/* The platform every ROM directly in this directory belongs to, or NULL when
   the directory mixes platforms or holds something we cannot safely move
   (a multi-file set, an unknown extension, a nested folder that a gamelist
   might reference). */
static const char *single_platform_for_dir(scan_context *context,
                                           const char *absolute,
                                           struct dirent **entries, int count,
                                           sidecar_list *sidecars)
{
    const char *found = NULL;
    for (int i = 0; i < count; ++i) {
        const char *name = entries[i]->d_name;
        if (name[0] == '.' || strcmp(name, ".") == 0 ||
            strcmp(name, "..") == 0)
            continue;
        if (sidecar_has(sidecars, name))
            continue;
        char path[CROM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", absolute, name) >=
            (int)sizeof(path))
            return NULL;
        struct stat info;
        if (lstat(path, &info) != 0)
            continue;
        if (S_ISDIR(info.st_mode)) {
            if (!platform_slug_for_dir(name) && !skip_directory(name))
                return NULL;
            continue;
        }
        if (!S_ISREG(info.st_mode))
            continue;
        const char *dot = strrchr(name, '.');
        if (!dot || dot == name)
            continue;
        char extension[32];
        snprintf(extension, sizeof(extension), "%s", dot);
        for (char *p = extension; *p; ++p)
            *p = (char)tolower((unsigned char)*p);
        if (!platform_rom_extension(extension, 0) && !is_disc_image(extension))
            continue;
        if (is_multi_file_extension(extension))
            return NULL;
        const char *slug = platform_slug_for_ext(extension);
        if (!slug)
            return NULL;
        if (!found)
            found = slug;
        else if (strcmp(found, slug) != 0)
            return NULL;
    }
    (void)context;
    return found;
}

/* A gamelist or media folder can move with the ROMs only when the platform
   folder does not already have one of its own. */
static int metadata_destination_free(scan_context *context, const char *platform,
                                     int has_gamelist, int has_media)
{
    char destination[CROM_PATH_MAX];
    if (make_path(context->root, platform, destination, sizeof(destination)) != 0)
        return 0;
    if (has_gamelist) {
        char path[CROM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/gamelist.xml", destination) >=
            (int)sizeof(path))
            return 0;
        if (access(path, F_OK) == 0)
            return 0;
    }
    if (has_media) {
        char path[CROM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/media", destination) >=
            (int)sizeof(path))
            return 0;
        if (access(path, F_OK) == 0)
            return 0;
    }
    return 1;
}

/* Move the directory's metadata next to the ROMs so titles, descriptions and
   artwork keep resolving after the files are sorted. */
static void move_directory_metadata(scan_context *context, const char *absolute,
                                    const char *platform, int has_gamelist,
                                    int has_media)
{
    char destination[CROM_PATH_MAX];
    if (make_path(context->root, platform, destination, sizeof(destination)) != 0)
        return;
    if (mkdir_p(destination, NULL, 0) != 0)
        return;
    char source[CROM_PATH_MAX];
    char target[CROM_PATH_MAX];
    if (has_gamelist &&
        snprintf(source, sizeof(source), "%s/gamelist.xml", absolute) <
            (int)sizeof(source) &&
        snprintf(target, sizeof(target), "%s/gamelist.xml", destination) <
            (int)sizeof(target))
        move_no_clobber(source, target, 0);
    if (has_media &&
        snprintf(source, sizeof(source), "%s/media", absolute) <
            (int)sizeof(source) &&
        snprintf(target, sizeof(target), "%s/media", destination) <
            (int)sizeof(target))
        move_no_clobber(source, target, 1);
}

static int scan_cancelled(scan_context *context)
{
    if (context->progress && context->progress->cancel &&
        *context->progress->cancel) {
        context->failed = 1;
        snprintf(context->error, sizeof(context->error), "scan cancelled");
        return 1;
    }
    return 0;
}

static void scan_directory(scan_context *context, const char *absolute,
                           const char *relative, const char *platform,
                           int depth)
{
    if (context->failed || depth > 32 || scan_cancelled(context))
        return;

    long long gamelist_mtime = 0;
    long long gamelist_size = 0;
    gamelist_stamp(absolute, &gamelist_mtime, &gamelist_size);
    context->gamelist_loaded = 0;

    struct dirent **entries = NULL;
    int count = scandir(absolute, &entries, NULL, alphasort);
    if (count < 0)
        return;

    /* Only artwork can change the appearance of an already indexed file, so a
       directory stays "unchanged" when ROMs are added, removed or renamed:
       those are picked up individually. The gamelist stamp covers metadata
       edits. */
    unsigned long long art_signature = art_files_signature(absolute, entries,
                                                           count);
    dir_stamp_entry *stamp = stamp_find(context, relative);
    int dir_unchanged =
        stamp && stamp->art_signature == art_signature &&
        stamp->gamelist_mtime == gamelist_mtime &&
        stamp->gamelist_size == gamelist_size;
    /* Loose files are re-examined even when nothing changed, so a sort pass
       can move them. */
    int allow_skip = dir_unchanged && (!context->sort || platform != NULL);
    sidecar_list sidecars = {0};
    build_sidecar_list(absolute, entries, count, &sidecars);

    /* A loose directory that carries a gamelist or a media folder can only be
       sorted as a whole: the metadata has to move with the ROMs, and only
       when the whole directory belongs to one platform and the platform
       folder has no metadata of its own yet. */
    int allow_sort = 1;
    if (context->sort && !platform) {
        int has_gamelist = directory_has_gamelist(absolute);
        int has_media = directory_has_media(absolute);
        if (has_gamelist || has_media) {
            const char *only = single_platform_for_dir(context, absolute,
                                                       entries, count,
                                                       &sidecars);
            if (only && metadata_destination_free(context, only, has_gamelist,
                                                  has_media)) {
                move_directory_metadata(context, absolute, only, has_gamelist,
                                        has_media);
                char destination[CROM_PATH_MAX];
                if (make_path(context->root, only, destination,
                              sizeof(destination)) == 0) {
                    context->gamelist_loaded = 1;
                    load_gamelist(context, destination, only);
                }
            } else {
                allow_sort = 0;
            }
        }
    }

    int i = 0;
    for (; i < count && !context->failed; ++i) {
        if (scan_cancelled(context))
            break;
        const char *name = entries[i]->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
            name[0] == '.') {
            free(entries[i]);
            continue;
        }
        char child_absolute[CROM_PATH_MAX];
        int written = snprintf(child_absolute, sizeof(child_absolute), "%s/%s",
                               absolute, name);
        if (written < 0 || (size_t)written >= sizeof(child_absolute)) {
            free(entries[i]);
            continue;
        }
        struct stat info;
        if (lstat(child_absolute, &info) != 0) {
            free(entries[i]);
            continue;
        }
        if (sidecar_has(&sidecars, name)) {
            free(entries[i]);
            continue;
        }
        if (S_ISLNK(info.st_mode)) {
            struct stat target;
            if (stat(child_absolute, &target) == 0 && S_ISREG(target.st_mode)) {
                char child_relative[CROM_PATH_MAX];
                if (relative_path(child_relative, sizeof(child_relative),
                                  relative, name) != 0) {
                    free(entries[i]);
                    continue;
                }
                if (context->sort && was_moved(context, child_relative)) {
                    free(entries[i]);
                    continue;
                }
                long id = 0;
                if (allow_skip &&
                    file_unchanged(context, child_relative, &target, &id)) {
                    remember_unchanged(context, id);
                } else {
                    ensure_gamelist(context, absolute, relative);
                    process_file(context, child_absolute, relative, name,
                                 platform, &target, 0);
                }
            }
        } else if (S_ISDIR(info.st_mode)) {
            const char *platform_dir = platform_slug_for_dir(name);
            if (!platform_dir && skip_directory(name)) {
                free(entries[i]);
                continue;
            }
            char child_relative[CROM_PATH_MAX];
            written = relative_path(child_relative, sizeof(child_relative),
                                    relative, name);
            if (written == 0)
                scan_directory(context, child_absolute, child_relative,
                               platform_dir ? platform_dir : platform,
                               depth + 1);
        } else if (S_ISREG(info.st_mode)) {
            char child_relative[CROM_PATH_MAX];
            if (relative_path(child_relative, sizeof(child_relative), relative,
                              name) != 0) {
                free(entries[i]);
                continue;
            }
            if (context->sort && was_moved(context, child_relative)) {
                free(entries[i]);
                continue;
            }
            long id = 0;
            if (allow_skip &&
                file_unchanged(context, child_relative, &info, &id)) {
                remember_unchanged(context, id);
            } else {
                ensure_gamelist(context, absolute, relative);
                process_file(context, child_absolute, relative, name, platform,
                             &info, allow_sort);
            }
        }
        free(entries[i]);
    }
    /* A failed scan stops the loop early; release the entries that were
       never visited so a bad library cannot leak memory on every rescan. */
    for (int j = i; j < count; ++j)
        free(entries[j]);
    free(entries);
    sidecar_free(&sidecars);
    if (!context->failed &&
        remember_stamp(context, relative, art_signature, gamelist_mtime,
                       gamelist_size) != 0) {
        context->failed = 1;
        snprintf(context->error, sizeof(context->error), "out of memory");
    }
}

/* ---- library organizer ----------------------------------------------- */

void organize_plan_init(organize_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
}

static void organize_move_free(organize_move_t *move)
{
    for (size_t i = 0; i < move->pair_count; ++i) {
        free(move->pairs[i].from);
        free(move->pairs[i].to);
    }
    free(move->pairs);
    free(move->kind);
    free(move->platform);
    memset(move, 0, sizeof(*move));
}

void organize_plan_free(organize_plan_t *plan)
{
    for (size_t i = 0; i < plan->move_count; ++i)
        organize_move_free(&plan->moves[i]);
    free(plan->moves);
    for (size_t i = 0; i < plan->skip_count; ++i) {
        free(plan->skips[i].path);
        free(plan->skips[i].reason);
    }
    free(plan->skips);
    memset(plan, 0, sizeof(*plan));
}

static organize_move_t *organize_plan_add_move(organize_plan_t *plan,
                                               const char *kind,
                                               const char *platform)
{
    if (plan->failed)
        return NULL;
    if (plan->move_count == plan->move_capacity) {
        size_t capacity = plan->move_capacity ? plan->move_capacity * 2 : 8;
        organize_move_t *grown =
            realloc(plan->moves, capacity * sizeof(*grown));
        if (!grown) {
            plan->failed = 1;
            return NULL;
        }
        plan->moves = grown;
        plan->move_capacity = capacity;
    }
    organize_move_t *move = &plan->moves[plan->move_count++];
    memset(move, 0, sizeof(*move));
    move->kind = strdup(kind ? kind : "file");
    if (!move->kind || (platform && !(move->platform = strdup(platform)))) {
        plan->failed = 1;
        return NULL;
    }
    return move;
}

static int organize_move_add_pair(organize_plan_t *plan, organize_move_t *move,
                                  const char *from, const char *to,
                                  int optional, int directory)
{
    if (plan->failed || !move)
        return -1;
    if (move->pair_count == move->pair_capacity) {
        size_t capacity = move->pair_capacity ? move->pair_capacity * 2 : 4;
        organize_pair_t *grown =
            realloc(move->pairs, capacity * sizeof(*grown));
        if (!grown) {
            plan->failed = 1;
            return -1;
        }
        move->pairs = grown;
        move->pair_capacity = capacity;
    }
    organize_pair_t *pair = &move->pairs[move->pair_count];
    pair->from = strdup(from);
    pair->to = strdup(to);
    pair->optional = optional;
    pair->directory = directory;
    if (!pair->from || !pair->to) {
        free(pair->from);
        free(pair->to);
        pair->from = NULL;
        pair->to = NULL;
        plan->failed = 1;
        return -1;
    }
    ++move->pair_count;
    return 0;
}

static void organize_plan_add_skip(organize_plan_t *plan, const char *path,
                                   const char *reason)
{
    if (plan->failed)
        return;
    if (plan->skip_count == plan->skip_capacity) {
        size_t capacity = plan->skip_capacity ? plan->skip_capacity * 2 : 8;
        organize_skip_t *grown =
            realloc(plan->skips, capacity * sizeof(*grown));
        if (!grown) {
            plan->failed = 1;
            return;
        }
        plan->skips = grown;
        plan->skip_capacity = capacity;
    }
    organize_skip_t *skip = &plan->skips[plan->skip_count];
    skip->path = strdup(path);
    skip->reason = strdup(reason);
    if (!skip->path || !skip->reason) {
        free(skip->path);
        free(skip->reason);
        skip->path = NULL;
        skip->reason = NULL;
        plan->failed = 1;
        return;
    }
    ++plan->skip_count;
}

typedef struct {
    const char *root;
    organize_plan_t *plan;
    int dry_run;
} organize_context;

static int organize_relative(const char *dir, const char *name, char *out,
                             size_t capacity)
{
    return relative_path(out, capacity, dir, name);
}

static int organize_absolute(const organize_context *context,
                             const char *relative, char *out, size_t capacity)
{
    return make_path(context->root, relative, out, capacity);
}

static int organize_path_exists(const organize_context *context,
                                const char *relative)
{
    char absolute[CROM_PATH_MAX];
    if (organize_absolute(context, relative, absolute, sizeof(absolute)) != 0)
        return 1;
    return access(absolute, F_OK) == 0;
}

static int organize_target_planned(const organize_context *context,
                                   const char *relative)
{
    for (size_t i = 0; i < context->plan->move_count; ++i) {
        const organize_move_t *move = &context->plan->moves[i];
        for (size_t j = 0; j < move->pair_count; ++j)
            if (strcmp(move->pairs[j].to, relative) == 0)
                return 1;
    }
    return 0;
}

static int organize_target_taken(const organize_context *context,
                                 const char *relative)
{
    return organize_path_exists(context, relative) ||
           organize_target_planned(context, relative);
}

static void organize_skip(organize_context *context, const char *relative,
                          const char *reason)
{
    organize_plan_add_skip(context->plan,
                           relative && *relative ? relative : ".", reason);
}

static void organize_plan_drop_last(organize_plan_t *plan)
{
    if (!plan->move_count)
        return;
    organize_move_free(&plan->moves[plan->move_count - 1]);
    --plan->move_count;
}

/* Collect the files a cue, gdi or m3u descriptor needs. Members stay in the
   same directory: a set that points into subdirectories is left alone because
   flattening it into a platform folder would break the paths inside it. */
static int organize_collect_set(const char *absolute_dir, const char *name,
                                sidecar_list *list, int depth)
{
    if (depth > 4)
        return 0;
    const char *dot = strrchr(name, '.');
    if (!dot)
        return 0;
    char path[CROM_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/%s", absolute_dir, name);
    if (written < 0 || (size_t)written >= sizeof(path))
        return -1;
    char *text = read_small_text(path);
    if (!text)
        return -1;
    sidecar_list parsed = {0};
    if (strcasecmp(dot, ".cue") == 0)
        collect_cue_sidecars(text, &parsed);
    else if (strcasecmp(dot, ".gdi") == 0)
        collect_gdi_sidecars(text, &parsed);
    else if (strcasecmp(dot, ".m3u") == 0)
        collect_m3u_sidecars(text, &parsed);
    else {
        free(text);
        return 0;
    }
    free(text);

    int result = 0;
    for (size_t i = 0; i < parsed.count; ++i) {
        const char *member = parsed.names[i];
        if (strchr(member, '/') || strchr(member, '\\')) {
            result = -2;
            break;
        }
        char member_path[CROM_PATH_MAX];
        if (snprintf(member_path, sizeof(member_path), "%s/%s", absolute_dir,
                     member) >= (int)sizeof(member_path)) {
            result = -2;
            break;
        }
        struct stat info;
        if (lstat(member_path, &info) != 0 || !S_ISREG(info.st_mode)) {
            result = -3;
            break;
        }
        const char *member_dot = strrchr(member, '.');
        if (member_dot &&
            (strcasecmp(member_dot, ".cue") == 0 ||
             strcasecmp(member_dot, ".gdi") == 0 ||
             strcasecmp(member_dot, ".m3u") == 0)) {
            if (organize_collect_set(absolute_dir, member, list, depth + 1) != 0) {
                result = -3;
                break;
            }
        }
        sidecar_add(list, member);
    }
    sidecar_free(&parsed);
    return result;
}

/* cue/gdi/m3u are generic extensions, so the disc inside has to name the
   console. A gdi is always a Dreamcast image. */
static const char *organize_set_platform(const char *absolute_dir,
                                         const sidecar_list *set)
{
    for (size_t i = 0; i < set->count; ++i) {
        const char *name = set->names[i];
        const char *dot = strrchr(name, '.');
        if (!dot)
            continue;
        if (strcasecmp(dot, ".gdi") == 0)
            return "dreamcast";
        char extension[32];
        snprintf(extension, sizeof(extension), "%s", dot);
        for (char *p = extension; *p; ++p)
            *p = (char)tolower((unsigned char)*p);
        if (!is_disc_image(extension))
            continue;
        char path[CROM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", absolute_dir, name) >=
            (int)sizeof(path))
            continue;
        const char *platform = sniff_disc_platform(path);
        if (platform)
            return platform;
    }
    return NULL;
}

/* The platform shared by the recognisable games directly inside a directory.
   A nested platform folder, a set we cannot identify, or two different
   platforms make the answer NULL: the directory is then walked instead. */
static const char *organize_directory_platform(const char *absolute,
                                               struct dirent **entries,
                                               int count, int require_set,
                                               int allow_platform_dirs,
                                               int *has_set)
{
    const char *found = NULL;
    int sets = 0;
    for (int i = 0; i < count; ++i) {
        const char *name = entries[i]->d_name;
        if (name[0] == '.')
            continue;
        char path[CROM_PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", absolute, name) >=
            (int)sizeof(path))
            continue;
        struct stat info;
        if (lstat(path, &info) != 0)
            continue;
        if (S_ISDIR(info.st_mode)) {
            if (platform_slug_for_dir(name) && !allow_platform_dirs)
                return NULL;
            continue;
        }
        if (!S_ISREG(info.st_mode))
            continue;
        const char *dot = strrchr(name, '.');
        if (!dot)
            continue;
        char extension[32];
        snprintf(extension, sizeof(extension), "%s", dot);
        for (char *p = extension; *p; ++p)
            *p = (char)tolower((unsigned char)*p);

        const char *platform = NULL;
        if (is_multi_file_extension(extension)) {
            sidecar_list set = {0};
            if (organize_collect_set(absolute, name, &set, 0) == 0 &&
                set.count) {
                platform = organize_set_platform(absolute, &set);
                if (!platform) {
                    sidecar_free(&set);
                    return NULL;
                }
                ++sets;
            }
            sidecar_free(&set);
        } else {
            if (!platform_rom_extension(extension, 0) &&
                !is_disc_image(extension))
                continue;
            platform = platform_slug_for_ext(extension);
            if (!platform && is_disc_image(extension))
                platform = sniff_disc_platform(path);
            if (!platform)
                continue;
        }
        if (!platform)
            continue;
        if (!found)
            found = platform;
        else if (strcmp(found, platform) != 0)
            return NULL;
    }
    if (has_set)
        *has_set = sets > 0;
    if (require_set && !sets)
        return NULL;
    return found;
}

static void organize_add_art(organize_context *context,
                             const char *source_dir, const char *target_dir,
                             struct dirent **entries, int count,
                             const char *stem, organize_move_t *move)
{
    for (int i = 0; i < count; ++i) {
        const char *name = entries[i]->d_name;
        if (!is_art_for(name, stem))
            continue;
        char from[CROM_PATH_MAX];
        char to[CROM_PATH_MAX];
        if (organize_relative(source_dir, name, from, sizeof(from)) != 0 ||
            organize_relative(target_dir, name, to, sizeof(to)) != 0)
            continue;
        if (organize_target_taken(context, to))
            continue;
        if (organize_move_add_pair(context->plan, move, from, to, 1, 0) != 0)
            return;
    }
}

/* Every file owned by a cue/gdi/m3u in this directory. Those files must not
   be planned again on their own, or a bin track would move before its cue. */
static void organize_build_managed(const char *absolute,
                                   struct dirent **entries, int count,
                                   sidecar_list *managed)
{
    for (int i = 0; i < count; ++i) {
        const char *name = entries[i]->d_name;
        const char *dot = strrchr(name, '.');
        if (!dot)
            continue;
        if (strcasecmp(dot, ".cue") != 0 && strcasecmp(dot, ".gdi") != 0 &&
            strcasecmp(dot, ".m3u") != 0)
            continue;
        /* Only the members, not the descriptor itself: the descriptor is
           planned below, unless another set (an m3u) already owns it. */
        organize_collect_set(absolute, name, managed, 0);
    }
}

/* A cue is redundant when a CHD or an M3U of the same name exists. */
static int organize_cue_redundant(const char *absolute_dir, const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot || strcasecmp(dot, ".cue") != 0)
        return 0;
    char stem[CROM_PATH_MAX];
    size_t length = (size_t)(dot - name);
    if (length >= sizeof(stem))
        return 0;
    memcpy(stem, name, length);
    stem[length] = '\0';
    return has_sibling(absolute_dir, stem, ".chd") ||
           has_sibling(absolute_dir, stem, ".m3u");
}

static void organize_plan_folder(organize_context *context,
                                 const char *relative_dir, const char *name,
                                 const char *platform)
{
    char from[CROM_PATH_MAX];
    char to[CROM_PATH_MAX];
    if (organize_relative(relative_dir, name, from, sizeof(from)) != 0 ||
        organize_relative(platform, name, to, sizeof(to)) != 0)
        return;
    if (organize_target_taken(context, to)) {
        organize_skip(context, from, "destination already exists");
        return;
    }
    organize_move_t *move =
        organize_plan_add_move(context->plan, "folder", platform);
    if (!move)
        return;
    organize_move_add_pair(context->plan, move, from, to, 0, 1);
}

static void organize_plan_file(organize_context *context,
                               const char *absolute_dir,
                               const char *relative_dir,
                               struct dirent **entries, int count,
                               const sidecar_list *managed, const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name)
        return;
    char extension[32];
    snprintf(extension, sizeof(extension), "%s", dot);
    for (char *p = extension; *p; ++p)
        *p = (char)tolower((unsigned char)*p);

    char relative[CROM_PATH_MAX];
    if (organize_relative(relative_dir, name, relative, sizeof(relative)) != 0)
        return;

    /* Tracks and cue sheets owned by another descriptor move with it. */
    if (sidecar_has(managed, name))
        return;

    char absolute[CROM_PATH_MAX];
    if (snprintf(absolute, sizeof(absolute), "%s/%s", absolute_dir, name) >=
        (int)sizeof(absolute))
        return;

    sidecar_list set = {0};
    int is_set = is_multi_file_extension(extension);
    const char *platform = NULL;
    if (is_set) {
        if (organize_cue_redundant(absolute_dir, name))
            return;
        sidecar_add(&set, name);
        int collected = organize_collect_set(absolute_dir, name, &set, 0);
        if (collected != 0) {
            organize_skip(context, relative,
                          collected == -2 ? "disc set uses subfolders"
                                          : "a disc file is missing");
            sidecar_free(&set);
            return;
        }
        if (set.count < 2) {
            organize_skip(context, relative, "no disc files found");
            sidecar_free(&set);
            return;
        }
        platform = organize_set_platform(absolute_dir, &set);
        if (!platform) {
            organize_skip(context, relative, "unrecognised system");
            sidecar_free(&set);
            return;
        }
    } else {
        if (!platform_rom_extension(extension, 0) &&
            !is_disc_image(extension))
            return;
        platform = platform_slug_for_ext(extension);
        if (!platform && is_disc_image(extension))
            platform = sniff_disc_platform(absolute);
        if (!platform) {
            organize_skip(context, relative, "unrecognised system");
            return;
        }
    }

    organize_move_t *move = organize_plan_add_move(
        context->plan, is_set ? "set" : "file", platform);
    if (!move) {
        sidecar_free(&set);
        return;
    }

    int conflict = 0;
    char target[CROM_PATH_MAX];
    if (is_set) {
        for (size_t i = 0; i < set.count && !conflict; ++i) {
            if (organize_relative(platform, set.names[i], target,
                                  sizeof(target)) != 0 ||
                organize_target_taken(context, target))
                conflict = 1;
        }
    } else if (organize_relative(platform, name, target, sizeof(target)) != 0 ||
               organize_target_taken(context, target)) {
        conflict = 1;
    }
    if (conflict) {
        organize_plan_drop_last(context->plan);
        organize_skip(context, relative, "destination already exists");
        sidecar_free(&set);
        return;
    }

    if (is_set) {
        for (size_t i = 0; i < set.count; ++i) {
            char from[CROM_PATH_MAX];
            char to[CROM_PATH_MAX];
            if (organize_relative(relative_dir, set.names[i], from,
                                  sizeof(from)) != 0 ||
                organize_relative(platform, set.names[i], to,
                                  sizeof(to)) != 0)
                continue;
            organize_move_add_pair(context->plan, move, from, to, 0, 0);
        }
    } else {
        char from[CROM_PATH_MAX];
        char to[CROM_PATH_MAX];
        if (organize_relative(relative_dir, name, from, sizeof(from)) != 0 ||
            organize_relative(platform, name, to, sizeof(to)) != 0) {
            organize_plan_drop_last(context->plan);
            return;
        }
        organize_move_add_pair(context->plan, move, from, to, 0, 0);
    }

    char stem[CROM_PATH_MAX];
    size_t length = (size_t)(dot - name);
    if (length < sizeof(stem)) {
        memcpy(stem, name, length);
        stem[length] = '\0';
        organize_add_art(context, relative_dir, platform, entries, count, stem,
                         move);
    }
    sidecar_free(&set);
}

static int organize_plan_metadata(organize_context *context,
                                  const char *absolute, const char *relative,
                                  const char *platform)
{
    int has_gamelist = directory_has_gamelist(absolute);
    int has_media = directory_has_media(absolute);
    if (!has_gamelist && !has_media)
        return 1;

    char gamelist_to[CROM_PATH_MAX];
    char media_to[CROM_PATH_MAX];
    if (has_gamelist &&
        (organize_relative(platform, "gamelist.xml", gamelist_to,
                           sizeof(gamelist_to)) != 0 ||
         organize_target_taken(context, gamelist_to)))
        return 0;
    if (has_media &&
        (organize_relative(platform, "media", media_to, sizeof(media_to)) != 0 ||
         organize_target_taken(context, media_to)))
        return 0;

    organize_move_t *move =
        organize_plan_add_move(context->plan, "metadata", platform);
    if (!move)
        return 0;
    if (has_gamelist) {
        char from[CROM_PATH_MAX];
        if (organize_relative(relative, "gamelist.xml", from, sizeof(from)) == 0)
            organize_move_add_pair(context->plan, move, from, gamelist_to, 0, 0);
    }
    if (has_media) {
        char from[CROM_PATH_MAX];
        if (organize_relative(relative, "media", from, sizeof(from)) == 0)
            organize_move_add_pair(context->plan, move, from, media_to, 0, 1);
    }
    return 1;
}

/* A directory that holds a disc set we cannot move safely is left alone as
   a whole: moving its tracks on their own would break the set. */
static int organize_directory_blocks(organize_context *context,
                                     const char *absolute,
                                     struct dirent **entries, int count,
                                     const char *relative)
{
    for (int i = 0; i < count; ++i) {
        const char *name = entries[i]->d_name;
        const char *dot = strrchr(name, '.');
        if (!dot || (strcasecmp(dot, ".cue") != 0 &&
                     strcasecmp(dot, ".gdi") != 0 &&
                     strcasecmp(dot, ".m3u") != 0))
            continue;
        if (organize_cue_redundant(absolute, name))
            continue;
        sidecar_list set = {0};
        int result = organize_collect_set(absolute, name, &set, 0);
        sidecar_free(&set);
        if (result == 0)
            continue;
        char path[CROM_PATH_MAX];
        if (organize_relative(relative, name, path, sizeof(path)) != 0)
            snprintf(path, sizeof(path), "%s", name);
        organize_skip(context, path,
                      result == -2 ? "disc set uses subfolders"
                                   : "a disc file is missing");
        return 1;
    }
    return 0;
}

static void organize_directory(organize_context *context, const char *absolute,
                               const char *relative, int depth)
{
    if (depth > 32 || context->plan->failed)
        return;
    struct dirent **entries = NULL;
    int count = scandir(absolute, &entries, NULL, alphasort);
    if (count < 0)
        return;

    if (organize_directory_blocks(context, absolute, entries, count,
                                  relative)) {
        for (int i = 0; i < count; ++i)
            free(entries[i]);
        free(entries);
        return;
    }

    int has_metadata =
        directory_has_gamelist(absolute) || directory_has_media(absolute);
    if (has_metadata) {
        int has_set = 0;
        const char *platform = organize_directory_platform(
            absolute, entries, count, 0, 1, &has_set);
        if (!platform ||
            !organize_plan_metadata(context, absolute, relative, platform)) {
            organize_skip(context, relative,
                          "cannot move its gamelist or media safely");
            for (int i = 0; i < count; ++i)
                free(entries[i]);
            free(entries);
            return;
        }
    }

    sidecar_list managed = {0};
    organize_build_managed(absolute, entries, count, &managed);

    for (int i = 0; i < count && !context->plan->failed; ++i) {
        const char *name = entries[i]->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
            name[0] == '.')
            continue;
        char child_absolute[CROM_PATH_MAX];
        if (snprintf(child_absolute, sizeof(child_absolute), "%s/%s", absolute,
                     name) >= (int)sizeof(child_absolute))
            continue;
        struct stat info;
        if (lstat(child_absolute, &info) != 0)
            continue;
        if (S_ISDIR(info.st_mode)) {
            if (platform_slug_for_dir(name) || skip_directory(name))
                continue;
            char child_relative[CROM_PATH_MAX];
            if (organize_relative(relative, name, child_relative,
                                  sizeof(child_relative)) != 0)
                continue;
            if (!has_metadata) {
                struct dirent **child_entries = NULL;
                int child_count =
                    scandir(child_absolute, &child_entries, NULL, alphasort);
                if (child_count >= 0) {
                    int has_set = 0;
                    const char *platform = organize_directory_platform(
                        child_absolute, child_entries, child_count, 1, 0,
                        &has_set);
                    for (int j = 0; j < child_count; ++j)
                        free(child_entries[j]);
                    free(child_entries);
                    if (platform && has_set) {
                        organize_plan_folder(context, relative, name, platform);
                        continue;
                    }
                }
            }
            organize_directory(context, child_absolute, child_relative,
                               depth + 1);
        } else if (S_ISREG(info.st_mode)) {
            organize_plan_file(context, absolute, relative, entries, count,
                               &managed, name);
        }
    }

    sidecar_free(&managed);
    for (int i = 0; i < count; ++i)
        free(entries[i]);
    free(entries);
}

/* mkdir -p the parent of a target, so the platform folder exists. */
static int organize_prepare_target(const organize_context *context,
                                   const char *relative, char *error,
                                   size_t error_size)
{
    char absolute[CROM_PATH_MAX];
    if (organize_absolute(context, relative, absolute, sizeof(absolute)) != 0)
        return -1;
    char *slash = strrchr(absolute, '/');
    if (!slash)
        return 0;
    *slash = '\0';
    return mkdir_p(absolute, error, error_size);
}

static int organize_execute_move(organize_context *context,
                                 organize_move_t *move, char *error,
                                 size_t error_size)
{
    for (size_t i = 0; i < move->pair_count; ++i) {
        organize_pair_t *pair = &move->pairs[i];
        if (pair->optional)
            continue;
        char from[CROM_PATH_MAX];
        char to[CROM_PATH_MAX];
        if (organize_absolute(context, pair->from, from, sizeof(from)) != 0 ||
            organize_absolute(context, pair->to, to, sizeof(to)) != 0) {
            snprintf(error, error_size, "path is too long");
            goto rollback;
        }
        if (organize_prepare_target(context, pair->to, error, error_size) != 0)
            goto rollback;
        /* Never overwrite a file that appeared after the plan was built. */
        int moved = move_no_clobber(from, to, pair->directory);
        if (moved != 0) {
            if (moved > 0)
                snprintf(error, error_size, "%s already exists", pair->to);
            else
                snprintf(error, error_size, "cannot move %s: %s", pair->from,
                         strerror(errno));
            goto rollback;
        }
        pair->applied = 1;
    }
    /* Artwork is a bonus: a missing cover must never undo a moved game. */
    for (size_t i = 0; i < move->pair_count; ++i) {
        organize_pair_t *pair = &move->pairs[i];
        if (!pair->optional)
            continue;
        char from[CROM_PATH_MAX];
        char to[CROM_PATH_MAX];
        if (organize_absolute(context, pair->from, from, sizeof(from)) != 0 ||
            organize_absolute(context, pair->to, to, sizeof(to)) != 0)
            continue;
        if (organize_prepare_target(context, pair->to, error, error_size) != 0)
            continue;
        if (move_no_clobber(from, to, pair->directory) == 0)
            pair->applied = 1;
    }
    move->applied = 1;
    return 0;

rollback:
    for (size_t i = 0; i < move->pair_count; ++i) {
        organize_pair_t *pair = &move->pairs[i];
        if (!pair->applied)
            continue;
        char from[CROM_PATH_MAX];
        char to[CROM_PATH_MAX];
        if (organize_absolute(context, pair->from, from, sizeof(from)) != 0 ||
            organize_absolute(context, pair->to, to, sizeof(to)) != 0)
            continue;
        rename(to, from);
        pair->applied = 0;
    }
    return -1;
}

int organize_library(const char *root, int dry_run, organize_plan_t *plan,
                     long *moved, long *skipped, char *error,
                     size_t error_size)
{
    organize_plan_init(plan);
    char canonical[CROM_PATH_MAX];
    if (!realpath(root, canonical)) {
        if (error && error_size)
            snprintf(error, error_size, "cannot access %s: %s", root,
                     strerror(errno));
        return -1;
    }
    struct stat info;
    if (stat(canonical, &info) != 0 || !S_ISDIR(info.st_mode)) {
        if (error && error_size)
            snprintf(error, error_size, "not a directory: %s", root);
        return -1;
    }

    /* A library can point straight at a platform folder. Its games are
       already in place, so there is nothing to organize. */
    const char *base = strrchr(canonical, '/');
    base = base ? base + 1 : canonical;
    if (platform_slug_for_dir(base)) {
        if (moved)
            *moved = 0;
        if (skipped)
            *skipped = 0;
        return 0;
    }

    organize_context context;
    memset(&context, 0, sizeof(context));
    context.root = canonical;
    context.plan = plan;
    context.dry_run = dry_run;

    organize_directory(&context, canonical, "", 0);
    if (plan->failed) {
        if (error && error_size)
            snprintf(error, error_size, "out of memory");
        return -1;
    }

    long count = 0;
    for (size_t i = 0; i < plan->move_count; ++i) {
        organize_move_t *move = &plan->moves[i];
        if (!dry_run) {
            char message[512] = {0};
            if (organize_execute_move(&context, move, message,
                                      sizeof(message)) != 0) {
                organize_plan_add_skip(plan,
                                       move->pair_count ? move->pairs[0].from
                                                        : ".",
                                       message[0] ? message : "cannot move");
                continue;
            }
        }
        if (strcmp(move->kind, "metadata") != 0)
            ++count;
    }

    if (moved)
        *moved = count;
    if (skipped)
        *skipped = (long)plan->skip_count;
    return 0;
}

int scan_library(crom_db *database, long library_id, const char *root,
                 int sort, const scan_progress *progress, long *games,
                 long *moved, long *skipped, long *added, long *removed,
                 char *error, size_t error_size)
{
    char canonical[CROM_PATH_MAX];
    if (!realpath(root, canonical)) {
        if (error && error_size)
            snprintf(error, error_size, "cannot access %s: %s", root,
                     strerror(errno));
        return -1;
    }
    struct stat info;
    if (stat(canonical, &info) != 0 || !S_ISDIR(info.st_mode)) {
        if (error && error_size)
            snprintf(error, error_size, "not a directory: %s", root);
        return -1;
    }

    scan_context context;
    memset(&context, 0, sizeof(context));
    context.database = database;
    context.library_id = library_id;
    context.sort = sort;
    context.progress = progress;
    snprintf(context.root, sizeof(context.root), "%s", canonical);

    /* Load what the previous scan knew so unchanged files can be skipped
       without parsing them again. A failure here just means a full scan. */
    if (db_load_game_index(database, library_id, &context.index,
                           &context.index_count, error, error_size) != 0 &&
        error && error_size)
        error[0] = '\0';
    index_build(&context);
    if (db_load_dir_stamps(database, library_id, &context.stamps,
                           &context.stamp_count, error, error_size) != 0 &&
        error && error_size)
        error[0] = '\0';
    stamps_build(&context);

    const char *base = strrchr(canonical, '/');
    base = base ? base + 1 : canonical;
    const char *initial_platform = platform_slug_for_dir(base);
    scan_directory(&context, canonical, "", initial_platform, 0);

    resolve_pending(&context);
    if (context.failed) {
        if (error && error_size)
            snprintf(error, error_size, "%s",
                     context.error[0] ? context.error : "scan failed");
        scanned_games_free(&context);
        table_free(&context.entries);
        dir_cache_flush(&context);
        index_free(&context);
        return -1;
    }

    /* Write the collected games in one short transaction. Holding the write
       lock only for the inserts lets favorites, notes and saves keep working
       during a long walk. */
    if (db_begin_scan(database, library_id, &context.scan_id,
                      &context.statement, error, error_size) != 0) {
        scanned_games_free(&context);
        table_free(&context.entries);
        dir_cache_flush(&context);
        index_free(&context);
        return -1;
    }
    if (db_prepare_game_update(database, &context.update, error,
                               error_size) != 0) {
        db_abort_scan(database, context.statement);
        scanned_games_free(&context);
        table_free(&context.entries);
        dir_cache_flush(&context);
        index_free(&context);
        return -1;
    }
    for (size_t i = 0; i < context.collected_count; ++i) {
        if (scan_cancelled(&context)) {
            db_abort_scan(database, context.statement);
            scanned_games_free(&context);
            table_free(&context.entries);
            dir_cache_flush(&context);
            index_free(&context);
            if (error && error_size)
                snprintf(error, error_size, "%s", context.error);
            return -1;
        }
        const game_t *game = &context.collected[i];
        /* The writer is an upsert, so an empty id only means "not adopted
           from a rename". A path that was absent from the pre-scan index is
           the real signal for a new game. */
        if (!game->id && !index_find(&context, game->path))
            ++context.added;
        int written = game->id
            ? db_update_game_row(context.update, game->id, context.scan_id,
                                 game)
            : db_write_game(context.statement, library_id, context.scan_id,
                            game);
        if (written != 0) {
            if (error && error_size)
                snprintf(error, error_size, "cannot index %s: %s", game->path,
                         sqlite3_errmsg(database->db));
            db_abort_scan(database, context.statement);
            scanned_games_free(&context);
            table_free(&context.entries);
            dir_cache_flush(&context);
            index_free(&context);
            return -1;
        }
        ++context.games;
    }
    sqlite3_finalize(context.update);
    context.update = NULL;
    /* Keep the rows the walk skipped: marking them with the new scan id is
       what stops db_end_scan from deleting them. */
    if (db_touch_games(database, context.scan_id, context.unchanged,
                       context.unchanged_count, error, error_size) != 0 ||
        db_save_dir_stamps(database, library_id, context.scan_id,
                           context.seen_stamps, context.seen_count, error,
                           error_size) != 0) {
        db_abort_scan(database, context.statement);
        scanned_games_free(&context);
        table_free(&context.entries);
        dir_cache_flush(&context);
        index_free(&context);
        return -1;
    }
    scanned_games_free(&context);
    if (db_end_scan(database, context.statement, library_id, context.scan_id,
                    &context.removed, error, error_size) != 0) {
        table_free(&context.entries);
        dir_cache_flush(&context);
        index_free(&context);
        return -1;
    }
    table_free(&context.entries);
    dir_cache_flush(&context);
    /* Report the size of the index, not just what this scan had to rewrite. */
    context.games += (long)context.unchanged_count;
    if (games)
        *games = context.games;
    if (moved)
        *moved = context.moved;
    if (skipped)
        *skipped = context.skipped;
    if (added)
        *added = context.added;
    if (removed)
        *removed = context.removed;
    index_free(&context);
    return 0;
}
