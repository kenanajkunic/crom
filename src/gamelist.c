#include "crom.h"

#include <ctype.h>
#include <errno.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Requests run on separate MHD threads. Serialise read-modify-write cycles
   so two games in the same folder cannot lose each other's gamelist entry. */
static pthread_mutex_t gamelist_mutex = PTHREAD_MUTEX_INITIALIZER;

const char *gamelist_media_dir(const char *kind)
{
    if (!kind || !*kind || strcmp(kind, "box") == 0)
        return "box2d";
    if (strcmp(kind, "screenshot") == 0)
        return "screenshot";
    if (strcmp(kind, "marquee") == 0)
        return "marquee";
    if (strcmp(kind, "fanart") == 0)
        return "fanart";
    return NULL;
}

/* Parsed whitespace text nodes stop libxml2 from reformatting the tree, so
   remove them before writing. Human-readable output matters because crom
   shares these files with EmulationStation and other tools. */
static void strip_blank_text(xmlNode *node)
{
    xmlNode *child = node->children;
    while (child) {
        xmlNode *next = child->next;
        if (child->type == XML_TEXT_NODE ||
            child->type == XML_CDATA_SECTION_NODE) {
            int blank = 1;
            for (const xmlChar *p = child->content; p && *p; ++p) {
                if (!isspace((unsigned char)*p)) {
                    blank = 0;
                    break;
                }
            }
            if (blank) {
                xmlUnlinkNode(child);
                xmlFreeNode(child);
            }
        } else if (child->type == XML_ELEMENT_NODE) {
            strip_blank_text(child);
        }
        child = next;
    }
}

static xmlNode *find_child(xmlNode *parent, const char *name)
{
    for (xmlNode *node = parent->children; node; node = node->next) {
        if (node->type == XML_ELEMENT_NODE &&
            strcmp((const char *)node->name, name) == 0)
            return node;
    }
    return NULL;
}

static void set_child(xmlNode *parent, const char *name, const char *value)
{
    xmlNode *node = find_child(parent, name);
    if (value && *value) {
        if (!node)
            node = xmlNewChild(parent, NULL, BAD_CAST name, NULL);
        if (node) {
            /* xmlNodeSetContent parses entity references, so pass the text
               through xmlEncodeSpecialChars first. Without this, a title
               containing "&" or "<" is written as an empty element. */
            xmlChar *escaped = xmlEncodeSpecialChars(node->doc, BAD_CAST value);
            if (escaped) {
                xmlNodeSetContent(node, escaped);
                xmlFree(escaped);
            }
        }
        return;
    }
    if (node) {
        xmlUnlinkNode(node);
        xmlFreeNode(node);
    }
}

static int path_entry_matches(const char *value, const char *filename)
{
    /* Compare the whole local path, not just the basename: a root gamelist
       may legitimately reference files in subfolders. */
    while (value[0] == '.' && value[1] == '/')
        value += 2;
    while (value[0] == '/')
        value++;
    return strcmp(value, filename) == 0;
}

static xmlNode *find_game_entry(xmlNode *root, const char *relative_path,
                                const char *filename)
{
    for (xmlNode *node = root->children; node; node = node->next) {
        if (node->type != XML_ELEMENT_NODE ||
            strcmp((const char *)node->name, "game") != 0)
            continue;
        xmlNode *path = find_child(node, "path");
        if (!path)
            continue;
        xmlChar *content = xmlNodeGetContent(path);
        if (!content)
            continue;
        /* A per-folder gamelist stores ./file.gb; a library-root gamelist may
           store ./subdir/file.gb. Accept either form. */
        int matches = path_entry_matches((const char *)content, filename) ||
                      path_entry_matches((const char *)content, relative_path);
        xmlFree(content);
        if (matches)
            return node;
    }
    return NULL;
}

/* Paths in game are relative to the library root; a gamelist lives in the
   ROM's own folder, so strip that folder prefix and use ./-relative paths. */
static void local_path(const char *directory, const char *relative, char *out,
                       size_t capacity)
{
    if (!relative || !*relative) {
        out[0] = '\0';
        return;
    }
    if (directory && *directory) {
        size_t length = strlen(directory);
        if (strncmp(relative, directory, length) == 0 &&
            relative[length] == '/') {
            snprintf(out, capacity, "./%s", relative + length + 1);
            return;
        }
        if (strchr(relative, '/'))
            snprintf(out, capacity, "%s", relative);
        else
            snprintf(out, capacity, "./%s", relative);
        return;
    }
    /* The gamelist sits in the library root, so every game-relative path is
       also gamelist-relative. Keep the conventional ./ prefix. */
    if (relative[0] == '/' || strncmp(relative, "./", 2) == 0)
        snprintf(out, capacity, "%s", relative);
    else
        snprintf(out, capacity, "./%s", relative);
}

static void set_art(xmlNode *entry, const char *name, const char *directory,
                    const char *relative)
{
    char path[CROM_PATH_MAX];
    if (relative && *relative) {
        local_path(directory, relative, path, sizeof(path));
        set_child(entry, name, path);
    } else {
        set_child(entry, name, NULL);
    }
}

/* Never silently destroy a gamelist we could not understand. Move it aside
   so the user can recover it, then write a fresh file. */
static int backup_broken_gamelist(const char *gamelist, char *error,
                                  size_t error_size)
{
    char backup[CROM_PATH_MAX];
    int written = snprintf(backup, sizeof(backup), "%s.broken", gamelist);
    if (written < 0 || (size_t)written >= sizeof(backup)) {
        if (error)
            snprintf(error, error_size, "path too long");
        return -1;
    }
    if (access(backup, F_OK) == 0) {
        written = snprintf(backup, sizeof(backup), "%s.broken.%ld", gamelist,
                           (long)time(NULL));
        if (written < 0 || (size_t)written >= sizeof(backup)) {
            if (error)
                snprintf(error, error_size, "path too long");
            return -1;
        }
    }
    if (rename(gamelist, backup) != 0) {
        if (error)
            snprintf(error, error_size, "cannot back up %s", gamelist);
        return -1;
    }
    fprintf(stderr, "crom: moved unreadable gamelist %s to %s\n", gamelist,
            backup);
    return 0;
}

int gamelist_write_game(const char *library_root, const game_t *game,
                        char *error, size_t error_size)
{
    if (!library_root || !game || !game->path || !game->filename) {
        if (error)
            snprintf(error, error_size, "invalid game");
        return -1;
    }

    pthread_mutex_lock(&gamelist_mutex);
    xmlDocPtr document = NULL;
    int result = -1;

    char directory[CROM_PATH_MAX];
    snprintf(directory, sizeof(directory), "%s", game->path);
    char *slash = strrchr(directory, '/');
    if (slash)
        *slash = '\0';
    else
        directory[0] = '\0';

    char absolute_dir[CROM_PATH_MAX];
    int written = directory[0]
        ? snprintf(absolute_dir, sizeof(absolute_dir), "%s/%s", library_root,
                   directory)
        : snprintf(absolute_dir, sizeof(absolute_dir), "%s", library_root);
    if (written < 0 || (size_t)written >= sizeof(absolute_dir)) {
        if (error)
            snprintf(error, error_size, "path too long");
        goto done;
    }

    char gamelist[CROM_PATH_MAX];
    written = snprintf(gamelist, sizeof(gamelist), "%s/gamelist.xml",
                       absolute_dir);
    if (written < 0 || (size_t)written >= sizeof(gamelist)) {
        if (error)
            snprintf(error, error_size, "path too long");
        goto done;
    }

    /* Some users keep one gamelist.xml at the library root. If it already
       lists this game, update that file instead of creating a second entry
       in the platform folder. */
    char gamelist_dir[CROM_PATH_MAX];
    snprintf(gamelist_dir, sizeof(gamelist_dir), "%s", directory);
    if (directory[0]) {
        char root_gamelist[CROM_PATH_MAX];
        written = snprintf(root_gamelist, sizeof(root_gamelist),
                           "%s/gamelist.xml", library_root);
        if (written > 0 && (size_t)written < sizeof(root_gamelist) &&
            access(root_gamelist, R_OK) == 0) {
            xmlDocPtr probe = xmlReadFile(
                root_gamelist, NULL,
                XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
            if (probe) {
                xmlNode *probe_root = xmlDocGetRootElement(probe);
                if (probe_root && probe_root->type == XML_ELEMENT_NODE &&
                    strcmp((const char *)probe_root->name, "gameList") == 0 &&
                    find_game_entry(probe_root, game->path, game->filename)) {
                    snprintf(absolute_dir, sizeof(absolute_dir), "%s",
                             library_root);
                    snprintf(gamelist, sizeof(gamelist), "%s", root_gamelist);
                    gamelist_dir[0] = '\0';
                }
                xmlFreeDoc(probe);
            }
        }
    }

    struct stat info;
    int exists = stat(gamelist, &info) == 0;
    int had_content = exists && info.st_size > 0;
    if (had_content) {
        if (access(gamelist, R_OK) != 0) {
            if (error)
                snprintf(error, error_size, "cannot read %s", gamelist);
            goto done;
        }
        /* Strict parse: recovery mode would happily accept a truncated file
           and let us rewrite it, losing whatever was left. */
        document = xmlReadFile(gamelist, NULL,
                               XML_PARSE_NONET | XML_PARSE_NOERROR |
                                   XML_PARSE_NOWARNING);
        if (!document) {
            if (backup_broken_gamelist(gamelist, error, error_size) != 0)
                goto done;
            had_content = 0;
        }
    }

    xmlNode *root = document ? xmlDocGetRootElement(document) : NULL;
    if (!root || root->type != XML_ELEMENT_NODE ||
        strcmp((const char *)root->name, "gameList") != 0) {
        if (document) {
            xmlFreeDoc(document);
            document = NULL;
        }
        if (had_content &&
            backup_broken_gamelist(gamelist, error, error_size) != 0)
            goto done;
        document = xmlNewDoc(BAD_CAST "1.0");
        root = document ? xmlNewNode(NULL, BAD_CAST "gameList") : NULL;
        if (document && root)
            xmlDocSetRootElement(document, root);
        if (!document || !root) {
            if (error)
                snprintf(error, error_size, "cannot create gamelist");
            goto done;
        }
    }

    strip_blank_text(root);
    xmlNode *entry = find_game_entry(root, game->path, game->filename);
    if (!entry)
        entry = xmlNewChild(root, NULL, BAD_CAST "game", NULL);
    if (!entry) {
        if (error)
            snprintf(error, error_size, "cannot create gamelist entry");
        goto done;
    }

    char local[CROM_PATH_MAX];
    const char *entry_path = game->filename;
    if (!gamelist_dir[0]) {
        entry_path = game->path;
        while (entry_path[0] == '.' && entry_path[1] == '/')
            entry_path += 2;
        while (entry_path[0] == '/')
            entry_path++;
    }
    snprintf(local, sizeof(local), "./%s", entry_path);
    set_child(entry, "path", local);
    set_child(entry, "name", game->title);
    set_child(entry, "desc", game->description);
    set_child(entry, "region", game->region);
    set_child(entry, "developer", game->developer);
    set_child(entry, "publisher", game->publisher);
    set_child(entry, "genre", game->genre);
    set_child(entry, "players", game->players);
    set_child(entry, "releasedate", game->release_date);
    if (game->has_rating) {
        char rating[32];
        snprintf(rating, sizeof(rating), "%.2f", game->rating);
        set_child(entry, "rating", rating);
    } else {
        set_child(entry, "rating", NULL);
    }

    set_art(entry, "image", gamelist_dir, game->box_art);
    set_art(entry, "thumbnail", gamelist_dir, game->screenshot);
    set_art(entry, "marquee", gamelist_dir, game->marquee);
    set_art(entry, "fanart", gamelist_dir, game->fanart);
    set_art(entry, "video", gamelist_dir, game->video);

    char temporary[CROM_PATH_MAX];
    written = snprintf(temporary, sizeof(temporary), "%s/.gamelist-XXXXXX",
                       absolute_dir);
    if (written < 0 || (size_t)written >= sizeof(temporary)) {
        if (error)
            snprintf(error, error_size, "path too long");
        goto done;
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        if (error)
            snprintf(error, error_size, "cannot create temporary gamelist");
        goto done;
    }
    close(fd);

    int saved = xmlSaveFormatFileEnc(temporary, document, "UTF-8", 1);
    if (saved < 0) {
        unlink(temporary);
        if (error)
            snprintf(error, error_size, "cannot write gamelist.xml");
        goto done;
    }
    chmod(temporary, 0644);
    if (rename(temporary, gamelist) != 0) {
        unlink(temporary);
        if (error)
            snprintf(error, error_size, "cannot replace gamelist.xml");
        goto done;
    }
    result = 0;

done:
    if (document)
        xmlFreeDoc(document);
    pthread_mutex_unlock(&gamelist_mutex);
    return result;
}
