#include "crom.h"

#include <microhttpd.h>

#include <arpa/inet.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <zlib.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef CROM_WEB_ROOT
#define CROM_WEB_ROOT "web"
#endif

static crom_db database;
static library_t libraries[CROM_MAX_LIBRARIES];
static size_t library_count;
/* Guards libraries[]/library_count. Request threads add and remove libraries
   while the watcher and scanner read them, so entries are copied out under
   this lock instead of handing out pointers into the array. */
static pthread_mutex_t library_mutex = PTHREAD_MUTEX_INITIALIZER;
static char web_root[CROM_PATH_MAX];
static char web_root_canonical[CROM_PATH_MAX];
static pthread_mutex_t scan_mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t stopping;
static int allow_remote_writes;
/* One log line per request when --access-log is on. The status is recorded by
   the response helpers on the connection's thread. */
static int access_log_enabled;
static __thread int response_status;



static struct {
    int enabled;
    char username[128];
    char password[256];
} authentication;

enum request_kind {
    REQUEST_NORMAL,
    REQUEST_ROM_UPLOAD,
    REQUEST_SAVE_UPLOAD,
    REQUEST_ART_UPLOAD,
    REQUEST_BIOS_UPLOAD,
};

struct request_state {
    enum request_kind kind;
    int done;
    int failed;
    FILE *file;
    char temporary[CROM_PATH_MAX];
    char destination[CROM_PATH_MAX];
    long library_id;
    long game_id;
    char save_kind[16];
    char save_filename[256];
    char save_core[64];
    char art_kind[16];
    char art_relative[CROM_PATH_MAX];
    char bios_platform[32];
    char bios_filename[256];
    long long size;
    int overwrite;
    int too_large;
    char method[16];
    char url[CROM_PATH_MAX];
    struct timespec started;
    int logged;
    char error[512];
};

#define CROM_MAX_ROM_UPLOAD (8LL * 1024 * 1024 * 1024)
#define CROM_MAX_SAVE_UPLOAD (128LL * 1024 * 1024)
#define CROM_MAX_ART_UPLOAD (32LL * 1024 * 1024)
#define CROM_MAX_BIOS_UPLOAD (16LL * 1024 * 1024)

static long long upload_limit(enum request_kind kind)
{
    if (kind == REQUEST_ROM_UPLOAD)
        return CROM_MAX_ROM_UPLOAD;
    if (kind == REQUEST_ART_UPLOAD)
        return CROM_MAX_ART_UPLOAD;
    if (kind == REQUEST_BIOS_UPLOAD)
        return CROM_MAX_BIOS_UPLOAD;
    return CROM_MAX_SAVE_UPLOAD;
}

/* ---- responses ------------------------------------------------------- */

static void add_security_headers(struct MHD_Response *response)
{
    MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");
    MHD_add_response_header(response, "X-Frame-Options", "DENY");
    MHD_add_response_header(response, "Referrer-Policy", "no-referrer");
    MHD_add_response_header(response, "Cross-Origin-Resource-Policy", "same-origin");
    MHD_add_response_header(response, "Cross-Origin-Opener-Policy", "same-origin");
    MHD_add_response_header(response, "Cross-Origin-Embedder-Policy", "require-corp");
    MHD_add_response_header(
        response, "Content-Security-Policy",
        "default-src 'self'; img-src 'self' data: blob:; "
        "media-src 'self' blob: data:; style-src 'self' 'unsafe-inline'; "
        "script-src 'self' 'unsafe-inline' 'unsafe-eval' 'wasm-unsafe-eval' blob:; "
        "worker-src 'self' blob:; connect-src 'self' blob: data: "
        "https://cdn.emulatorjs.org https://api.github.com "
        "https://raw.githubusercontent.com https://query.wikidata.org "
        "https://en.wikipedia.org; "
        "font-src 'self' data:; "
        "object-src 'none'; base-uri 'none'; frame-ancestors 'none'; "
        "form-action 'self'");
    MHD_add_response_header(response, "Permissions-Policy",
                            "camera=(), microphone=(), geolocation=()");
}

static enum MHD_Result send_buffer(struct MHD_Connection *connection,
                                   unsigned int status, const char *content_type,
                                   const char *body, size_t size)
{
    struct MHD_Response *response = MHD_create_response_from_buffer(
        size, (void *)(body ? body : ""), MHD_RESPMEM_MUST_COPY);
    if (!response)
        return MHD_NO;
    if (content_type)
        MHD_add_response_header(response, MHD_HTTP_HEADER_CONTENT_TYPE,
                                content_type);
    MHD_add_response_header(response, MHD_HTTP_HEADER_CACHE_CONTROL, "no-store");
    add_security_headers(response);
    response_status = (int)status;
    enum MHD_Result result = MHD_queue_response(connection, status, response);
    MHD_destroy_response(response);
    return result;
}

static enum MHD_Result send_json(struct MHD_Connection *connection,
                                 unsigned int status, strbuf *body)
{
    if (body->failed)
        return send_buffer(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                           "application/json; charset=utf-8",
                           "{\"error\":\"response encoding failed\"}", 36);
    return send_buffer(connection, status, "application/json; charset=utf-8",
                       sb_cstr(body), body->len);
}

static enum MHD_Result send_error(struct MHD_Connection *connection,
                                  unsigned int status, const char *message)
{
    strbuf body;
    sb_init(&body);
    sb_puts(&body, "{\"error\":");
    sb_json_string(&body, message ? message : "error");
    sb_putc(&body, '}');
    enum MHD_Result result = send_json(connection, status, &body);
    sb_free(&body);
    return result;
}

static enum MHD_Result send_ok(struct MHD_Connection *connection)
{
    return send_buffer(connection, MHD_HTTP_OK,
                       "application/json; charset=utf-8", "{\"ok\":true}", 11);
}

/* ---- request utilities ----------------------------------------------- */

static const char *query_value(struct MHD_Connection *connection,
                               const char *name)
{
    return MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, name);
}

static int query_truthy(struct MHD_Connection *connection, const char *name)
{
    const char *value = query_value(connection, name);
    return value && (strcmp(value, "1") == 0 || strcasecmp(value, "true") == 0 ||
                     strcasecmp(value, "yes") == 0 || strcasecmp(value, "on") == 0);
}

static long query_long(struct MHD_Connection *connection, const char *name,
                       long fallback)
{
    const char *value = query_value(connection, name);
    if (!value || !*value)
        return fallback;
    char *end = NULL;
    long parsed = strtol(value, &end, 10);
    return end != value ? parsed : fallback;
}

static int parse_path_id(const char *url, const char *prefix, long *id,
                         const char **rest)
{
    size_t length = strlen(prefix);
    if (strncmp(url, prefix, length) != 0)
        return 0;
    const char *p = url + length;
    if (*p < '0' || *p > '9')
        return 0;
    char *end = NULL;
    long value = strtol(p, &end, 10);
    if (value <= 0)
        return 0;
    if (*end && *end != '/')
        return 0;
    *id = value;
    *rest = end;
    return 1;
}

/* MHD hands us percent-decoded paths and query values, so do not decode a
   second time here: that would corrupt names containing a literal percent
   sign (for example "100%25.srm"). */

static int valid_kind(const char *kind)
{
    return strcmp(kind, "save") == 0 || strcmp(kind, "state") == 0;
}

static int valid_save_filename(const char *filename)
{
    return filename && filename[0] && !strchr(filename, '/') &&
           !strchr(filename, '\\') && strcmp(filename, ".") != 0 &&
           strcmp(filename, "..") != 0;
}

/* Copy a library entry out of the guarded list. Returns 0 when it is gone. */
static int library_copy(long id, library_t *out)
{
    int found = 0;
    pthread_mutex_lock(&library_mutex);
    for (size_t i = 0; i < library_count; ++i) {
        if (libraries[i].id == id) {
            if (out)
                *out = libraries[i];
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&library_mutex);
    return found;
}

/* Copy the library when exactly one is configured. */
static int library_only(library_t *out)
{
    int found = 0;
    pthread_mutex_lock(&library_mutex);
    if (library_count == 1) {
        if (out)
            *out = libraries[0];
        found = 1;
    }
    pthread_mutex_unlock(&library_mutex);
    return found;
}

static size_t library_total(void)
{
    size_t total;
    pthread_mutex_lock(&library_mutex);
    total = library_count;
    pthread_mutex_unlock(&library_mutex);
    return total;
}

/* Snapshot the whole list so a long scan never reads a mutating array.
   Returns NULL with *count > 0 on allocation failure. */
static library_t *library_snapshot(size_t *count)
{
    pthread_mutex_lock(&library_mutex);
    size_t total = library_count;
    library_t *copy = total ? malloc(total * sizeof(*copy)) : NULL;
    if (copy)
        memcpy(copy, libraries, total * sizeof(*copy));
    pthread_mutex_unlock(&library_mutex);
    *count = total;
    return copy;
}

/* ---- BIOS files ------------------------------------------------------ */

typedef struct {
    const char *slug;
    int required;
    const char *names[8];
} bios_platform_t;

static const bios_platform_t bios_platforms[] = {
    {"psx", 0, {"scph5501.bin", "scph5500.bin", "scph5502.bin",
                "scph1001.bin", "scph7001.bin", NULL}},
    {"segacd", 1, {"bios_CD_U.bin", "bios_CD_E.bin", "bios_CD_J.bin", NULL}},
    {"pcfx", 1, {"pcfx.rom", NULL}},
    {"saturn", 1, {"sega_101.bin", "mpr-17933.bin", NULL}},
    {"3do", 1, {"panafz10.bin", "panafz1.bin", "panafz10e.bin", NULL}},
    {"lynx", 1, {"lynxboot.img", NULL}},
};

static const bios_platform_t *bios_spec(const char *slug)
{
    if (!slug)
        return NULL;
    for (size_t i = 0; i < sizeof(bios_platforms) / sizeof(bios_platforms[0]); ++i)
        if (strcmp(bios_platforms[i].slug, slug) == 0)
            return &bios_platforms[i];
    return NULL;
}

/* Look for a BIOS in the library first, then in the shared state directory.
   Returns 0 when found, 1 when the platform needs no BIOS, 2 when missing. */
static int bios_find_path(library_t *library, const char *slug, char *out,
                          size_t capacity, const char **name_out)
{
    static const char *locations[] = {"%s/bios/%s/%s", "%s/bios/%s"};
    const bios_platform_t *spec = bios_spec(slug);
    if (!spec)
        return 1;
    for (size_t i = 0; spec->names[i]; ++i) {
        const char *name = spec->names[i];
        const char *bases[2] = {library ? library->path : NULL,
                                database.state_dir};
        for (size_t b = 0; b < sizeof(bases) / sizeof(bases[0]); ++b) {
            if (!bases[b] || !*bases[b])
                continue;
            for (size_t l = 0; l < sizeof(locations) / sizeof(locations[0]); ++l) {
                char candidate[CROM_PATH_MAX];
                int written = l == 0
                    ? snprintf(candidate, sizeof(candidate), locations[l],
                               bases[b], slug, name)
                    : snprintf(candidate, sizeof(candidate), locations[l],
                               bases[b], name);
                if (written < 0 || (size_t)written >= sizeof(candidate))
                    continue;
                if (access(candidate, R_OK) == 0) {
                    snprintf(out, capacity, "%s", candidate);
                    if (name_out)
                        *name_out = name;
                    return 0;
                }
            }
        }
    }
    return 2;
}

static int bios_library(struct MHD_Connection *connection, library_t *out)
{
    long library_id = query_long(connection, "library", 0);
    if (library_id)
        return library_copy(library_id, out);
    return library_only(out);
}

static int peer_is_loopback(struct MHD_Connection *connection)
{
    const union MHD_ConnectionInfo *info = MHD_get_connection_info(
        connection, MHD_CONNECTION_INFO_CLIENT_ADDRESS);
    if (!info || !info->client_addr)
        return 0;
    if (info->client_addr->sa_family == AF_INET) {
        const struct sockaddr_in *address =
            (const struct sockaddr_in *)info->client_addr;
        return (ntohl(address->sin_addr.s_addr) >> 24) == 127;
    }
    if (info->client_addr->sa_family == AF_INET6) {
        const struct sockaddr_in6 *address =
            (const struct sockaddr_in6 *)info->client_addr;
        if (IN6_IS_ADDR_LOOPBACK(&address->sin6_addr))
            return 1;
        if (IN6_IS_ADDR_V4MAPPED(&address->sin6_addr)) {
            const unsigned char *bytes = address->sin6_addr.s6_addr;
            return bytes[12] == 127;
        }
    }
    return 0;
}

static int writes_allowed(struct MHD_Connection *connection)
{
    return allow_remote_writes || authentication.enabled ||
           peer_is_loopback(connection);
}

/* Reject browser-initiated cross-origin writes. Non-browser clients such as
   curl send no Origin header and are unaffected. */
static int write_origin_allowed(struct MHD_Connection *connection)
{
    const char *origin = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, "Origin");
    if (!origin || !*origin)
        return 1;
    if (strcmp(origin, "null") == 0)
        return 0;
    const char *host = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, "Host");
    if (!host || !*host)
        return 0;
    const char *authority = strstr(origin, "://");
    authority = authority ? authority + 3 : origin;
    size_t length = strcspn(authority, "/?#");
    return length == strlen(host) &&
           strncasecmp(authority, host, length) == 0;
}

/* ---- authentication -------------------------------------------------- */

static int decode_basic(const char *header, char *output, size_t capacity,
                        size_t *output_length)
{
    if (!header)
        return 0;
    while (*header == ' ')
        ++header;
    if (strncasecmp(header, "basic ", 6) != 0)
        return 0;
    header += 6;
    size_t used = 0;
    unsigned int accumulator = 0;
    int bits = 0;
    for (const char *p = header; *p && *p != ' ' && *p != '\r' && *p != '\n'; ++p) {
        int value;
        if (*p >= 'A' && *p <= 'Z')
            value = *p - 'A';
        else if (*p >= 'a' && *p <= 'z')
            value = *p - 'a' + 26;
        else if (*p >= '0' && *p <= '9')
            value = *p - '0' + 52;
        else if (*p == '+')
            value = 62;
        else if (*p == '/')
            value = 63;
        else if (*p == '=')
            break;
        else
            return 0;
        accumulator = (accumulator << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (used + 1 < capacity)
                output[used++] = (char)((accumulator >> bits) & 0xff);
        }
    }
    output[used] = '\0';
    if (output_length)
        *output_length = used;
    return 1;
}

/* 1 when the request is authenticated, 0 when it carried no usable
   credentials, -1 when it carried the wrong ones. Only the last case feeds
   the brute-force limiter, so a browser's first challenge is not counted. */
static int request_authenticated(struct MHD_Connection *connection)
{
    if (!authentication.enabled)
        return 1;
    const char *header = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_AUTHORIZATION);
    char decoded[1024];
    size_t decoded_length = 0;
    if (!decode_basic(header, decoded, sizeof(decoded), &decoded_length))
        return 0;
    char expected[512];
    snprintf(expected, sizeof(expected), "%s:%s", authentication.username,
             authentication.password);
    size_t expected_length = strlen(expected);
    if (decoded_length != expected_length)
        return -1;
    unsigned char difference = 0;
    for (size_t i = 0; i < expected_length; ++i)
        difference |= (unsigned char)(decoded[i] ^ expected[i]);
    return difference == 0 ? 1 : -1;
}

/* ---- brute-force protection ------------------------------------------ */

#define AUTH_FAILURE_SLOTS 256
#define AUTH_FAILURE_LIMIT 10
#define AUTH_FAILURE_WINDOW 60

typedef struct {
    char ip[64];
    time_t window;
    unsigned count;
    int valid;
} auth_failure;

static auth_failure auth_failures[AUTH_FAILURE_SLOTS];
static pthread_mutex_t auth_failure_mutex = PTHREAD_MUTEX_INITIALIZER;

static void connection_ip(struct MHD_Connection *connection, char *out,
                          size_t capacity)
{
    out[0] = '\0';
    const union MHD_ConnectionInfo *info = MHD_get_connection_info(
        connection, MHD_CONNECTION_INFO_CLIENT_ADDRESS);
    if (!info || !info->client_addr)
        return;
    if (info->client_addr->sa_family == AF_INET) {
        const struct sockaddr_in *address =
            (const struct sockaddr_in *)info->client_addr;
        inet_ntop(AF_INET, &address->sin_addr, out, (socklen_t)capacity);
    } else if (info->client_addr->sa_family == AF_INET6) {
        const struct sockaddr_in6 *address =
            (const struct sockaddr_in6 *)info->client_addr;
        inet_ntop(AF_INET6, &address->sin6_addr, out, (socklen_t)capacity);
    }
}

/* Caller holds the mutex. */
static auth_failure *auth_failure_slot(const char *ip, int create)
{
    auth_failure *free_slot = NULL;
    for (size_t i = 0; i < AUTH_FAILURE_SLOTS; ++i) {
        if (auth_failures[i].valid &&
            strcmp(auth_failures[i].ip, ip) == 0)
            return &auth_failures[i];
        if (!auth_failures[i].valid && !free_slot)
            free_slot = &auth_failures[i];
    }
    if (!create || !free_slot)
        return NULL;
    memset(free_slot, 0, sizeof(*free_slot));
    snprintf(free_slot->ip, sizeof(free_slot->ip), "%s", ip);
    free_slot->valid = 1;
    return free_slot;
}

static int auth_rate_limited(const char *ip)
{
    int limited = 0;
    pthread_mutex_lock(&auth_failure_mutex);
    auth_failure *entry = auth_failure_slot(ip, 0);
    if (entry) {
        time_t now = time(NULL);
        if (now - entry->window >= AUTH_FAILURE_WINDOW) {
            entry->valid = 0;
        } else {
            limited = entry->count >= AUTH_FAILURE_LIMIT;
        }
    }
    pthread_mutex_unlock(&auth_failure_mutex);
    return limited;
}

static void auth_record_failure(const char *ip)
{
    pthread_mutex_lock(&auth_failure_mutex);
    auth_failure *entry = auth_failure_slot(ip, 1);
    if (entry) {
        time_t now = time(NULL);
        if (now - entry->window >= AUTH_FAILURE_WINDOW) {
            entry->window = now;
            entry->count = 0;
        }
        if (!entry->window)
            entry->window = now;
        ++entry->count;
    }
    pthread_mutex_unlock(&auth_failure_mutex);
}

static void auth_clear_failures(const char *ip)
{
    pthread_mutex_lock(&auth_failure_mutex);
    auth_failure *entry = auth_failure_slot(ip, 0);
    if (entry)
        entry->valid = 0;
    pthread_mutex_unlock(&auth_failure_mutex);
}

static enum MHD_Result too_many_requests(struct MHD_Connection *connection)
{
    struct MHD_Response *response = MHD_create_response_from_buffer(
        0, "", MHD_RESPMEM_PERSISTENT);
    if (!response)
        return MHD_NO;
    MHD_add_response_header(response, "Retry-After", "60");
    MHD_add_response_header(response, MHD_HTTP_HEADER_CACHE_CONTROL, "no-store");
    add_security_headers(response);
    response_status = MHD_HTTP_TOO_MANY_REQUESTS;
    enum MHD_Result result = MHD_queue_response(
        connection, MHD_HTTP_TOO_MANY_REQUESTS, response);
    MHD_destroy_response(response);
    return result;
}

static enum MHD_Result authentication_required(struct MHD_Connection *connection)
{
    struct MHD_Response *response = MHD_create_response_from_buffer(
        0, "", MHD_RESPMEM_PERSISTENT);
    if (!response)
        return MHD_NO;
    MHD_add_response_header(response, "WWW-Authenticate",
                            "Basic realm=\"crom\", charset=\"UTF-8\"");
    MHD_add_response_header(response, MHD_HTTP_HEADER_CACHE_CONTROL, "no-store");
    add_security_headers(response);
    response_status = MHD_HTTP_UNAUTHORIZED;
    enum MHD_Result result = MHD_queue_response(
        connection, MHD_HTTP_UNAUTHORIZED, response);
    MHD_destroy_response(response);
    return result;
}

/* ---- file serving ---------------------------------------------------- */

static int parse_range(const char *header, uint64_t size, uint64_t *start,
                       uint64_t *end)
{
    if (!header || strncmp(header, "bytes=", 6) != 0 || !size)
        return 0;
    header += 6;
    if (strchr(header, ','))
        return -1;
    char *copy = strdup(header);
    if (!copy)
        return -1;
    char *dash = strchr(copy, '-');
    if (!dash) {
        free(copy);
        return -1;
    }
    *dash = '\0';
    const char *left = copy;
    const char *right = dash + 1;
    int result = 0;
    if (*left == '\0') {
        uint64_t suffix = strtoull(right, NULL, 10);
        if (!suffix) {
            result = -1;
        } else {
            if (suffix > size)
                suffix = size;
            *start = size - suffix;
            *end = size - 1;
            result = 1;
        }
    } else {
        uint64_t first = strtoull(left, NULL, 10);
        if (first >= size) {
            result = -1;
        } else {
            uint64_t last = size - 1;
            if (*right) {
                uint64_t requested = strtoull(right, NULL, 10);
                if (requested < first) {
                    result = -1;
                } else {
                    last = requested < size ? requested : size - 1;
                }
            }
            if (result == 0) {
                *start = first;
                *end = last;
                result = 1;
            }
        }
    }
    free(copy);
    return result;
}

static void append_percent_encoded(strbuf *out, const char *text)
{
    static const char *hex = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.' ||
            *p == '~') {
            sb_putc(out, (char)*p);
        } else {
            sb_putc(out, '%');
            sb_putc(out, hex[*p >> 4]);
            sb_putc(out, hex[*p & 15]);
        }
    }
}

static char *content_disposition(const char *filename, int attachment)
{
    strbuf value;
    sb_init(&value);
    sb_puts(&value, attachment ? "attachment; filename=\"" : "inline; filename=\"");
    char ascii[256];
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)filename;
         *p && used + 1 < sizeof(ascii); ++p) {
        if (*p == '"' || *p == '\\')
            ascii[used++] = '_';
        else if (*p < 0x20 || *p >= 0x7f)
            ascii[used++] = '_';
        else
            ascii[used++] = (char)*p;
    }
    ascii[used] = '\0';
    sb_puts(&value, ascii);
    sb_puts(&value, "\"; filename*=UTF-8''");
    append_percent_encoded(&value, filename);
    char *result = strdup(sb_cstr(&value));
    sb_free(&value);
    return result;
}

static enum MHD_Result range_not_satisfiable(struct MHD_Connection *connection,
                                             uint64_t size)
{
    char content_range[64];
    snprintf(content_range, sizeof(content_range), "bytes */%llu",
             (unsigned long long)size);
    struct MHD_Response *response = MHD_create_response_from_buffer(
        0, "", MHD_RESPMEM_PERSISTENT);
    if (!response)
        return MHD_NO;
    MHD_add_response_header(response, MHD_HTTP_HEADER_CONTENT_RANGE, content_range);
    MHD_add_response_header(response, MHD_HTTP_HEADER_ACCEPT_RANGES, "bytes");
    MHD_add_response_header(response, MHD_HTTP_HEADER_CACHE_CONTROL, "no-store");
    add_security_headers(response);
    enum MHD_Result result = MHD_queue_response(
        connection, MHD_HTTP_RANGE_NOT_SATISFIABLE, response);
    MHD_destroy_response(response);
    return result;
}

static void http_date_time(time_t when, char *out, size_t capacity)
{
    struct tm tm;
    if (!gmtime_r(&when, &tm) ||
        strftime(out, capacity, "%a, %d %b %Y %H:%M:%S GMT", &tm) == 0)
        snprintf(out, capacity, "Thu, 01 Jan 1970 00:00:00 GMT");
}

/* Days since 1970-01-01 for a civil date, without relying on timegm(). */
static long days_from_civil(int year, unsigned month, unsigned day)
{
    year -= month <= 2;
    int era = (year >= 0 ? year : year - 399) / 400;
    unsigned yoe = (unsigned)(year - era * 400);
    unsigned doy =
        (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (long)era * 146097 + (long)doe - 719468;
}

static int parse_http_date(const char *value, time_t *result)
{
    if (!value || !*value)
        return 0;
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    const char *end = strptime(value, "%a, %d %b %Y %H:%M:%S GMT", &tm);
    if (!end)
        return 0;
    while (*end == ' ')
        ++end;
    if (*end)
        return 0;
    int year = tm.tm_year + 1900;
    if (year < 1970 || tm.tm_mon < 0 || tm.tm_mon > 11 ||
        tm.tm_mday < 1 || tm.tm_mday > 31 || tm.tm_hour < 0 ||
        tm.tm_hour > 23 || tm.tm_min < 0 || tm.tm_min > 59 ||
        tm.tm_sec < 0 || tm.tm_sec > 60)
        return 0;
    long days = days_from_civil(year, (unsigned)tm.tm_mon + 1,
                                (unsigned)tm.tm_mday);
    *result = (time_t)(days * 86400 + tm.tm_hour * 3600 + tm.tm_min * 60 +
                       tm.tm_sec);
    return 1;
}

static void file_etag(const struct stat *info, char *out, size_t capacity)
{
    snprintf(out, capacity, "\"%llx-%llx-%llx\"",
             (unsigned long long)info->st_mtime,
             (unsigned long long)info->st_size,
             (unsigned long long)info->st_ino);
}

static int etag_equal(const char *left, const char *right)
{
    if (left[0] == 'W' && left[1] == '/')
        left += 2;
    if (right[0] == 'W' && right[1] == '/')
        right += 2;
    return strcmp(left, right) == 0;
}

static int etag_list_matches(const char *header, const char *etag)
{
    if (!header || !*header)
        return 0;
    if (strcmp(header, "*") == 0)
        return 1;
    const char *p = header;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',')
            ++p;
        if (!*p)
            break;
        const char *start = p;
        int quoted = 0;
        while (*p) {
            if (*p == '"')
                quoted = !quoted;
            else if (*p == ',' && !quoted)
                break;
            ++p;
        }
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
            --end;
        char token[128];
        size_t length = (size_t)(end - start);
        if (length >= sizeof(token))
            length = sizeof(token) - 1;
        memcpy(token, start, length);
        token[length] = '\0';
        if (etag_equal(token, etag))
            return 1;
        if (*p == ',')
            ++p;
    }
    return 0;
}

/* If-Range uses a strong validator: a weak ETag must not authorize a
   partial response. */
static int if_range_matches(const char *value, const char *etag, time_t mtime)
{
    if (!value || !*value)
        return 1;
    if (value[0] == 'W' && value[1] == '/')
        return 0;
    if (value[0] == '"')
        return etag_equal(value, etag);
    time_t date = 0;
    return parse_http_date(value, &date) && mtime <= date;
}

static enum MHD_Result send_not_modified(struct MHD_Connection *connection,
                                         const char *etag,
                                         const char *last_modified,
                                         const char *cache_control)
{
    struct MHD_Response *response = MHD_create_response_from_buffer(
        0, (void *)"", MHD_RESPMEM_PERSISTENT);
    if (!response)
        return MHD_NO;
    MHD_add_response_header(response, "ETag", etag);
    MHD_add_response_header(response, "Last-Modified", last_modified);
    MHD_add_response_header(response, MHD_HTTP_HEADER_CACHE_CONTROL,
                            cache_control);
    add_security_headers(response);
    response_status = MHD_HTTP_NOT_MODIFIED;
    enum MHD_Result result =
        MHD_queue_response(connection, MHD_HTTP_NOT_MODIFIED, response);
    MHD_destroy_response(response);
    return result;
}

static enum MHD_Result serve_file(struct MHD_Connection *connection,
                                  const char *path, const char *content_type,
                                  const char *disposition,
                                  const char *cache_control)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0) {
        close(fd);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    }

    const char *cache = cache_control ? cache_control : "private, no-store";
    char etag[96];
    char last_modified[64];
    file_etag(&info, etag, sizeof(etag));
    http_date_time(info.st_mtime, last_modified, sizeof(last_modified));

    const char *if_none_match = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, "If-None-Match");
    const char *if_modified_since = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, "If-Modified-Since");
    int unchanged = 0;
    if (if_none_match && *if_none_match) {
        unchanged = etag_list_matches(if_none_match, etag);
    } else if (if_modified_since && *if_modified_since) {
        time_t since = 0;
        unchanged = parse_http_date(if_modified_since, &since) &&
                    (time_t)info.st_mtime <= since;
    }
    if (unchanged) {
        close(fd);
        return send_not_modified(connection, etag, last_modified, cache);
    }

    uint64_t size = (uint64_t)info.st_size;
    uint64_t start = 0;
    uint64_t end = size ? size - 1 : 0;
    const char *range = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_RANGE);
    const char *if_range = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, "If-Range");
    if (range && if_range && !if_range_matches(if_range, etag, info.st_mtime))
        range = NULL;
    int partial = parse_range(range, size, &start, &end);
    if (partial < 0) {
        close(fd);
        return range_not_satisfiable(connection, size);
    }
    uint64_t length = size ? end - start + 1 : 0;
    struct MHD_Response *response = MHD_create_response_from_fd_at_offset64(
        length, fd, start);
    if (!response) {
        close(fd);
        return MHD_NO;
    }
    MHD_add_response_header(response, MHD_HTTP_HEADER_CONTENT_TYPE,
                            content_type ? content_type : mime_type(path));
    MHD_add_response_header(response, MHD_HTTP_HEADER_ACCEPT_RANGES, "bytes");
    MHD_add_response_header(response, MHD_HTTP_HEADER_CACHE_CONTROL, cache);
    MHD_add_response_header(response, "ETag", etag);
    MHD_add_response_header(response, "Last-Modified", last_modified);
    if (disposition)
        MHD_add_response_header(response, MHD_HTTP_HEADER_CONTENT_DISPOSITION,
                                disposition);
    if (partial > 0) {
        char content_range[96];
        snprintf(content_range, sizeof(content_range), "bytes %llu-%llu/%llu",
                 (unsigned long long)start, (unsigned long long)end,
                 (unsigned long long)size);
        MHD_add_response_header(response, MHD_HTTP_HEADER_CONTENT_RANGE,
                                content_range);
    }
    add_security_headers(response);
    response_status = partial > 0 ? MHD_HTTP_PARTIAL_CONTENT : MHD_HTTP_OK;
    enum MHD_Result result = MHD_queue_response(
        connection, partial > 0 ? MHD_HTTP_PARTIAL_CONTENT : MHD_HTTP_OK,
        response);
    MHD_destroy_response(response);
    return result;
}

/* ---- library scanning ------------------------------------------------ */

static int scan_one_library(library_t *library, int sort,
                            const scan_progress *progress, long *games,
                            long *moved, long *skipped, long *added,
                            long *removed, char *error, size_t error_size)
{
    pthread_mutex_lock(&scan_mutex);
    long organized = 0;
    long organize_skipped = 0;
    if (sort) {
        /* Organizing first keeps the preview and the real run on one code
           path. The scan itself no longer moves anything. */
        organize_plan_t plan;
        if (organize_library(library->path, 0, &plan, &organized,
                             &organize_skipped, error, error_size) != 0) {
            organize_plan_free(&plan);
            pthread_mutex_unlock(&scan_mutex);
            return -1;
        }
        organize_plan_free(&plan);
    }
    /* Scan on the dedicated connection so a failed scan cannot roll back a
       write happening on the request connection. */
    crom_db view = database;
    view.db = database.scan_db;
    long scan_moved = 0;
    long scan_skipped = 0;
    int result = scan_library(&view, library->id, library->path, 0, progress,
                              games, &scan_moved, &scan_skipped, added,
                              removed, error, error_size);
    pthread_mutex_unlock(&scan_mutex);
    if (result == 0) {
        if (moved)
            *moved = organized;
        if (skipped)
            *skipped = organize_skipped;
    }
    return result;
}

static int scan_libraries(long only_id, int sort,
                          const scan_progress *progress, long *total,
                          long *moved, long *skipped, long *added,
                          long *removed, char *error, size_t error_size,
                          int verbose)
{
    long sum = 0;
    long moved_sum = 0;
    long skipped_sum = 0;
    long added_sum = 0;
    long removed_sum = 0;
    int failed = 0;
    char last_error[512] = {0};
    size_t count = 0;
    library_t *snapshot = library_snapshot(&count);
    if (count && !snapshot) {
        if (error && error_size)
            snprintf(error, error_size, "out of memory");
        return -1;
    }
    for (size_t i = 0; i < count; ++i) {
        if (only_id > 0 && snapshot[i].id != only_id)
            continue;
        long games = 0;
        long library_moved = 0;
        long library_skipped = 0;
        long library_added = 0;
        long library_removed = 0;
        char message[512] = {0};
        if (scan_one_library(&snapshot[i], sort, progress, &games,
                             &library_moved, &library_skipped, &library_added,
                             &library_removed, message,
                             sizeof(message)) != 0) {
            failed = 1;
            snprintf(last_error, sizeof(last_error), "%s", message);
            fprintf(stderr, "crom: scan failed for %s: %s\n", snapshot[i].name,
                    message);
            continue;
        }
        sum += games;
        moved_sum += library_moved;
        skipped_sum += library_skipped;
        added_sum += library_added;
        removed_sum += library_removed;
        if (verbose)
            fprintf(stderr, "crom: %s: %ld games\n", snapshot[i].name, games);
    }
    free(snapshot);
    if (total)
        *total = sum;
    if (moved)
        *moved = moved_sum;
    if (skipped)
        *skipped = skipped_sum;
    if (added)
        *added = added_sum;
    if (removed)
        *removed = removed_sum;
    if (failed) {
        if (error && error_size)
            snprintf(error, error_size, "%s",
                     last_error[0] ? last_error : "scan failed");
        return -1;
    }
    return 0;
}

/* ---- library watcher ------------------------------------------------- */

/* Defined with the rest of the state-file cleanup; used after scans. */
static void prune_orphans(void);
/* Defined with the background scan; the watcher yields to it. */
static int scan_job_is_running(void);

typedef struct {
    long id;
    /* Cached directory tree. A library change is normally visible in a
       directory mtime, so a tick only needs one lstat() per directory instead
       of one per file. */
    struct watched_dir *root;
    unsigned long long signature;
    unsigned long deep_tick;
    int valid;
} watch_entry;

/* Re-walk every file this often even when no directory changed, to catch
   in-place edits such as a patched ROM. */
#define WATCH_DEEP_TICKS 20

static watch_entry watch_entries[CROM_MAX_LIBRARIES];
static unsigned watch_interval = 15;
static unsigned long watch_tick;
static pthread_t watch_thread;
static int watch_thread_started;

typedef struct watched_dir {
    char *path;
    time_t mtime;
    long mtime_nsec;
    struct watched_dir **children;
    size_t child_count;
} watched_dir;

/* Directory timestamps need sub-second precision: a file dropped into a folder
   in the same second it was created must still be seen. macOS under POSIX
   mode exposes the nanoseconds as st_mtimensec, Linux as st_mtim.tv_nsec. */
#if defined(__APPLE__)
#define STAT_MTIME_NSEC(info) ((info).st_mtimensec)
#else
#define STAT_MTIME_NSEC(info) ((info).st_mtim.tv_nsec)
#endif

static void watched_dir_free(watched_dir *node)
{
    if (!node)
        return;
    for (size_t i = 0; i < node->child_count; ++i)
        watched_dir_free(node->children[i]);
    free(node->children);
    free(node->path);
    free(node);
}

/* POSIX hides the dirent type macros; the values are fixed across Linux,
   macOS and the BSDs, and DT_UNKNOWN always means "ask lstat". */
#ifndef DT_UNKNOWN
#define DT_UNKNOWN 0
#endif
#ifndef DT_DIR
#define DT_DIR 4
#endif

static void watched_dir_children(watched_dir *node)
{
    DIR *directory = opendir(node->path);
    if (!directory)
        return;
    size_t allocated = 0;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (entry->d_name[0] == '.' || scan_skip_directory(entry->d_name))
            continue;
        if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN)
            continue;
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", node->path,
                               entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(path))
            continue;
        struct stat info;
        if (lstat(path, &info) != 0 || !S_ISDIR(info.st_mode))
            continue;
        if (node->child_count == allocated) {
            size_t grown = allocated ? allocated * 2 : 8;
            watched_dir **bigger =
                realloc(node->children, grown * sizeof(*bigger));
            if (!bigger)
                break;
            node->children = bigger;
            allocated = grown;
        }
        watched_dir *child = calloc(1, sizeof(*child));
        if (!child)
            break;
        child->path = strdup(path);
        if (!child->path) {
            free(child);
            break;
        }
        child->mtime = info.st_mtime;
        child->mtime_nsec = STAT_MTIME_NSEC(info);
        watched_dir_children(child);
        node->children[node->child_count++] = child;
    }
    closedir(directory);
}

static watched_dir *watched_dir_load(const char *path)
{
    watched_dir *node = calloc(1, sizeof(*node));
    if (!node)
        return NULL;
    node->path = strdup(path);
    if (!node->path) {
        free(node);
        return NULL;
    }
    struct stat info;
    if (lstat(path, &info) != 0 || !S_ISDIR(info.st_mode)) {
        free(node->path);
        free(node);
        return NULL;
    }
    node->mtime = info.st_mtime;
    node->mtime_nsec = STAT_MTIME_NSEC(info);
    watched_dir_children(node);
    return node;
}

/* Returns nonzero when a directory was added, removed or touched. */
static int watched_dir_refresh(watched_dir *node)
{
    struct stat info;
    if (lstat(node->path, &info) != 0 || !S_ISDIR(info.st_mode))
        return 0;
    int changed = 0;
    if (info.st_mtime != node->mtime ||
        STAT_MTIME_NSEC(info) != node->mtime_nsec) {
        node->mtime = info.st_mtime;
        node->mtime_nsec = STAT_MTIME_NSEC(info);
        changed = 1;
        for (size_t i = 0; i < node->child_count; ++i)
            watched_dir_free(node->children[i]);
        free(node->children);
        node->children = NULL;
        node->child_count = 0;
        watched_dir_children(node);
    }
    for (size_t i = 0; i < node->child_count; ++i)
        if (watched_dir_refresh(node->children[i]))
            changed = 1;
    return changed;
}

static unsigned long long deep_signature(const char *path)
{
    unsigned long long signature = 0;
    if (scan_library_signature(path, &signature) != 0)
        return 0;
    return signature ? signature : 1;
}

static watch_entry *watch_entry_for(long id)
{
    for (size_t i = 0; i < CROM_MAX_LIBRARIES; ++i)
        if (watch_entries[i].valid && watch_entries[i].id == id)
            return &watch_entries[i];
    for (size_t i = 0; i < CROM_MAX_LIBRARIES; ++i)
        if (!watch_entries[i].valid)
            return &watch_entries[i];
    return NULL;
}

static int watch_sleep(unsigned seconds)
{
    struct timespec delay;
    delay.tv_sec = 0;
    delay.tv_nsec = 250000000L;
    for (unsigned i = 0; i < seconds * 4; ++i) {
        if (stopping)
            return -1;
        nanosleep(&delay, NULL);
    }
    return 0;
}

static int library_id_exists(long id)
{
    return library_copy(id, NULL);
}

static void watch_snapshot(void)
{
    size_t count = 0;
    library_t *snapshot = library_snapshot(&count);
    if (!snapshot && count)
        return;
    for (size_t i = 0; i < count; ++i) {
        watch_entry *entry = watch_entry_for(snapshot[i].id);
        if (!entry)
            continue;
        watched_dir_free(entry->root);
        entry->root = watched_dir_load(snapshot[i].path);
        entry->id = snapshot[i].id;
        entry->signature = deep_signature(snapshot[i].path);
        entry->deep_tick = watch_tick;
        entry->valid = 1;
    }
    free(snapshot);
    for (size_t i = 0; i < CROM_MAX_LIBRARIES; ++i) {
        if (watch_entries[i].valid &&
            !library_id_exists(watch_entries[i].id)) {
            watched_dir_free(watch_entries[i].root);
            memset(&watch_entries[i], 0, sizeof(watch_entries[i]));
        }
    }
}

static void *watch_libraries(void *unused)
{
    (void)unused;
    while (!stopping) {
        if (watch_sleep(watch_interval) != 0)
            break;
        ++watch_tick;
        long changed[CROM_MAX_LIBRARIES];
        size_t changed_count = 0;
        size_t count = 0;
        library_t *snapshot = library_snapshot(&count);
        if (!snapshot && count)
            continue;
        for (size_t i = 0; i < count; ++i) {
            watch_entry *entry = watch_entry_for(snapshot[i].id);
            if (!entry)
                break;
            if (!entry->valid || !entry->root) {
                watched_dir_free(entry->root);
                entry->root = watched_dir_load(snapshot[i].path);
                entry->id = snapshot[i].id;
                entry->signature = deep_signature(snapshot[i].path);
                entry->deep_tick = watch_tick;
                entry->valid = 1;
                continue;
            }
            int library_changed = 0;
            if (watched_dir_refresh(entry->root)) {
                library_changed = 1;
            } else if (watch_tick - entry->deep_tick >= WATCH_DEEP_TICKS) {
                /* Nothing was added or removed; still verify content changes
                   occasionally so an in-place edit is not missed forever. */
                entry->deep_tick = watch_tick;
                unsigned long long signature = deep_signature(snapshot[i].path);
                if (signature && signature != entry->signature) {
                    entry->signature = signature;
                    library_changed = 1;
                }
            }
            if (library_changed && changed_count < CROM_MAX_LIBRARIES)
                changed[changed_count++] = snapshot[i].id;
        }
        free(snapshot);
        if (!changed_count)
            continue;
        /* A manual scan covers everything already. */
        if (scan_job_is_running())
            continue;
        /* Rescan only the libraries that changed, not the whole collection. */
        for (size_t i = 0; i < changed_count; ++i) {
            long total = 0;
            char error[512] = {0};
            if (scan_libraries(changed[i], 0, NULL, &total, NULL, NULL, NULL, NULL,
                               error, sizeof(error), 0) != 0) {
                fprintf(stderr, "crom: watcher scan failed: %s\n",
                        error[0] ? error : "unknown error");
            } else {
                fprintf(stderr,
                        "crom: library change detected, indexed %ld games\n",
                        total);
            }
        }
        prune_orphans();
        watch_snapshot();
    }
    return NULL;
}

/* ---- static files ---------------------------------------------------- */

static int safe_static_path(const char *url, char *relative, size_t capacity,
                            int *no_cache);

/* Compressing a file once per full response is cheap because scripts and
   styles revalidate: after the first load the browser gets a 304 with no
   body, so gzip runs only when the file actually changed. */
#define CROM_GZIP_MAX (8u * 1024u * 1024u)

static int static_compressible(const char *path)
{
    static const char *extensions[] = {
        ".js", ".css", ".html", ".htm", ".svg", ".json", ".txt", ".xml",
        ".map", ".webmanifest",
    };
    const char *dot = strrchr(path, '.');
    if (!dot)
        return 0;
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); ++i)
        if (strcasecmp(dot, extensions[i]) == 0)
            return 1;
    return 0;
}

static int accepts_gzip(struct MHD_Connection *connection)
{
    const char *header = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_ACCEPT_ENCODING);
    if (!header)
        return 0;
    const char *at = header;
    while (*at) {
        while (*at == ',' || *at == ' ' || *at == '\t')
            ++at;
        const char *start = at;
        while (*at && *at != ',')
            ++at;
        const char *end = at;
        if (end - start >= 4 && strncasecmp(start, "gzip", 4) == 0 &&
            (end - start == 4 || start[4] == ';')) {
            int refused = 0;
            for (const char *p = start + 4; p + 1 < end; ++p)
                if ((p[0] == 'q' || p[0] == 'Q') && p[1] == '=' &&
                    strtod(p + 2, NULL) <= 0.0)
                    refused = 1;
            if (!refused)
                return 1;
        }
    }
    return 0;
}

static enum MHD_Result serve_static_gzip(struct MHD_Connection *connection,
                                         const char *path,
                                         const char *content_type,
                                         const char *cache_control)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return serve_file(connection, path, content_type, NULL, cache_control);
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0 ||
        (uint64_t)info.st_size > CROM_GZIP_MAX) {
        close(fd);
        return serve_file(connection, path, content_type, NULL, cache_control);
    }
    const char *cache = cache_control ? cache_control : "public, max-age=3600";
    char etag[96];
    char last_modified[64];
    file_etag(&info, etag, sizeof(etag));
    http_date_time(info.st_mtime, last_modified, sizeof(last_modified));
    const char *if_none_match = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, "If-None-Match");
    const char *if_modified_since = MHD_lookup_connection_value(
        connection, MHD_HEADER_KIND, "If-Modified-Since");
    int unchanged = 0;
    if (if_none_match && *if_none_match)
        unchanged = etag_list_matches(if_none_match, etag);
    else if (if_modified_since && *if_modified_since) {
        time_t since = 0;
        unchanged = parse_http_date(if_modified_since, &since) &&
                    (time_t)info.st_mtime <= since;
    }
    if (unchanged) {
        close(fd);
        return send_not_modified(connection, etag, last_modified, cache);
    }
    size_t size = (size_t)info.st_size;
    unsigned char *input = malloc(size ? size : 1);
    if (!input) {
        close(fd);
        return serve_file(connection, path, content_type, NULL, cache_control);
    }
    size_t used = 0;
    while (used < size) {
        ssize_t got = read(fd, input + used, size - used);
        if (got <= 0)
            break;
        used += (size_t)got;
    }
    close(fd);
    if (used != size) {
        free(input);
        return serve_file(connection, path, content_type, NULL, cache_control);
    }

    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK) {
        free(input);
        return serve_file(connection, path, content_type, NULL, cache_control);
    }
    uLong bound = deflateBound(&stream, (uLong)size);
    unsigned char *output = malloc(bound ? bound : 1);
    if (!output) {
        deflateEnd(&stream);
        free(input);
        return serve_file(connection, path, content_type, NULL, cache_control);
    }
    stream.next_in = input;
    stream.avail_in = (uInt)size;
    stream.next_out = output;
    stream.avail_out = (uInt)bound;
    int status = deflate(&stream, Z_FINISH);
    size_t compressed = (size_t)stream.total_out;
    deflateEnd(&stream);
    free(input);
    if (status != Z_STREAM_END || !compressed || compressed >= used) {
        free(output);
        return serve_file(connection, path, content_type, NULL, cache_control);
    }

    struct MHD_Response *response = MHD_create_response_from_buffer(
        compressed, output, MHD_RESPMEM_MUST_FREE);
    if (!response) {
        free(output);
        return MHD_NO;
    }
    MHD_add_response_header(response, MHD_HTTP_HEADER_CONTENT_TYPE,
                            content_type ? content_type : mime_type(path));
    MHD_add_response_header(response, MHD_HTTP_HEADER_CONTENT_ENCODING, "gzip");
    MHD_add_response_header(response, "Vary", "Accept-Encoding");
    MHD_add_response_header(response, MHD_HTTP_HEADER_CACHE_CONTROL, cache);
    MHD_add_response_header(response, "ETag", etag);
    MHD_add_response_header(response, "Last-Modified", last_modified);
    add_security_headers(response);
    response_status = MHD_HTTP_OK;
    enum MHD_Result result = MHD_queue_response(connection, MHD_HTTP_OK,
                                                response);
    MHD_destroy_response(response);
    return result;
}

static enum MHD_Result serve_static(struct MHD_Connection *connection,
                                    const char *url)
{
    char relative[CROM_PATH_MAX];
    int no_cache = 0;
    if (safe_static_path(url, relative, sizeof(relative), &no_cache) != 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    char candidate[CROM_PATH_MAX];
    int written = snprintf(candidate, sizeof(candidate), "%s/%s",
                           web_root_canonical, relative);
    if (written < 0 || (size_t)written >= sizeof(candidate))
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    char resolved[CROM_PATH_MAX];
    if (!realpath(candidate, resolved) ||
        !path_within(web_root_canonical, resolved))
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    const char *cache = no_cache ? "no-cache" : "public, max-age=3600";
    if (static_compressible(resolved) && accepts_gzip(connection) &&
        !MHD_lookup_connection_value(connection, MHD_HEADER_KIND, "Range"))
        return serve_static_gzip(connection, resolved, mime_type(resolved),
                                 cache);
    return serve_file(connection, resolved, mime_type(resolved), NULL, cache);
}

static int safe_static_path(const char *url, char *relative, size_t capacity,
                            int *no_cache)
{
    *no_cache = 0;
    if (strcmp(url, "/") == 0) {
        snprintf(relative, capacity, "index.html");
        *no_cache = 1;
        return 0;
    }
    if (strncmp(url, "/play/", 6) == 0 ||
        strncmp(url, "/game/", 6) == 0) {
        snprintf(relative, capacity, "play.html");
        *no_cache = 1;
        return 0;
    }
    const char *start = url;
    while (*start == '/')
        ++start;
    if (!*start || strstr(start, ".."))
        return -1;
    int written = snprintf(relative, capacity, "%s", start);
    if (written < 0 || (size_t)written >= capacity)
        return -1;
    /* Revalidate scripts and styles so an upgraded binary never serves a
       stale UI from the browser cache. Large emulator assets keep caching. */
    const char *extension = strrchr(relative, '.');
    if (extension &&
        (strcasecmp(extension, ".js") == 0 ||
         strcasecmp(extension, ".css") == 0 ||
         strcasecmp(extension, ".html") == 0 ||
         strcasecmp(extension, ".webmanifest") == 0 ||
         strcasecmp(extension, ".svg") == 0))
        *no_cache = 1;
    return 0;
}

/* ---- games API ------------------------------------------------------- */

static enum MHD_Result api_games(struct MHD_Connection *connection)
{
    const char *platform = query_value(connection, "platform");
    const char *query = query_value(connection, "q");
    const char *status = query_value(connection, "status");
    const char *sort = query_value(connection, "sort");
    int favorite = query_truthy(connection, "favorite");
    long library_id = query_long(connection, "library", 0);
    int limit = (int)query_long(connection, "limit", 120);
    int offset = (int)query_long(connection, "offset", 0);
    if (limit <= 0)
        limit = 120;
    if (limit > 10000)
        limit = 10000;
    if (offset < 0)
        offset = 0;
    strbuf body;
    sb_init(&body);
    char error[512] = {0};
    if (db_games_json(&database, platform, query, favorite, status, library_id,
                      sort, limit, offset, &body, error, sizeof(error)) != 0) {
        sb_free(&body);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot list games");
    }
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

static enum MHD_Result api_game_detail(struct MHD_Connection *connection,
                                       long id)
{
    strbuf body;
    sb_init(&body);
    char error[512] = {0};
    int result = db_game_json(&database, id, &body, error, sizeof(error));
    if (result == 1) {
        sb_free(&body);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    }
    if (result != 0) {
        sb_free(&body);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    }
    enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return queued;
}

/* ---- disc sets ------------------------------------------------------- */

typedef struct {
    char *path;
    char *name;
} disc_entry;

typedef struct {
    disc_entry *entries;
    size_t count;
    int zip_needed;
    char direct[CROM_PATH_MAX];
    char direct_name[512];
} disc_set;

static int has_extension(const char *path, const char *extension)
{
    const char *dot = strrchr(path, '.');
    return dot && strcasecmp(dot, extension) == 0;
}

static int is_disc_container(const char *path)
{
    return has_extension(path, ".cue") || has_extension(path, ".gdi") ||
           has_extension(path, ".m3u");
}

static void disc_set_free(disc_set *set)
{
    for (size_t i = 0; i < set->count; ++i) {
        free(set->entries[i].path);
        free(set->entries[i].name);
    }
    free(set->entries);
    set->entries = NULL;
    set->count = 0;
}

static int disc_set_add(disc_set *set, const char *path, const char *name)
{
    for (size_t i = 0; i < set->count; ++i)
        if (strcmp(set->entries[i].path, path) == 0)
            return 0;
    disc_entry *grown =
        realloc(set->entries, (set->count + 1) * sizeof(*set->entries));
    if (!grown)
        return -1;
    set->entries = grown;
    char *copy_path = strdup(path);
    char *copy_name = strdup(name);
    if (!copy_path || !copy_name) {
        free(copy_path);
        free(copy_name);
        return -1;
    }
    set->entries[set->count].path = copy_path;
    set->entries[set->count].name = copy_name;
    ++set->count;
    return 0;
}

static int safe_relative(const char *input, char *out, size_t capacity)
{
    char copy[CROM_PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", input ? input : "");
    size_t used = 0;
    const char *p = copy;
    while (*p == ' ' || *p == '\t')
        ++p;
    size_t length = strlen(p);
    while (length && (p[length - 1] == ' ' || p[length - 1] == '\t' ||
                      p[length - 1] == '\r'))
        --length;
    if (!length)
        return -1;
    char token[CROM_PATH_MAX];
    memcpy(token, p, length);
    token[length] = '\0';
    char *part = token;
    while (*part) {
        char *slash = strchr(part, '/');
        if (slash)
            *slash = '\0';
        if (*part && strcmp(part, ".") != 0) {
            if (strcmp(part, "..") == 0)
                return -1;
            if (used && used + 1 < capacity)
                out[used++] = '/';
            size_t part_length = strlen(part);
            if (used + part_length + 1 >= capacity)
                return -1;
            memcpy(out + used, part, part_length);
            used += part_length;
        }
        if (!slash)
            break;
        part = slash + 1;
    }
    out[used] = '\0';
    return used ? 0 : -1;
}

static int disc_resolve(library_t *library, const char *base_dir,
                        const char *prefix, const char *reference,
                        disc_set *set, char *error, size_t error_size)
{
    char clean[CROM_PATH_MAX];
    if (safe_relative(reference, clean, sizeof(clean)) != 0) {
        if (error)
            snprintf(error, error_size, "unsafe disc reference: %s",
                     reference ? reference : "");
        return -1;
    }
    char candidate[CROM_PATH_MAX];
    int written = snprintf(candidate, sizeof(candidate), "%s/%s", base_dir,
                           clean);
    if (written < 0 || (size_t)written >= sizeof(candidate)) {
        if (error)
            snprintf(error, error_size, "disc reference path too long");
        return -1;
    }
    char resolved[CROM_PATH_MAX];
    if (!realpath(candidate, resolved) ||
        !path_within(library->path, resolved)) {
        if (error)
            snprintf(error, error_size, "missing disc file: %s", clean);
        return -1;
    }
    char archive_name[CROM_PATH_MAX];
    written = snprintf(archive_name, sizeof(archive_name), "%s%s", prefix,
                       clean);
    if (written < 0 || (size_t)written >= sizeof(archive_name)) {
        if (error)
            snprintf(error, error_size, "disc archive path too long");
        return -1;
    }
    if (disc_set_add(set, resolved, archive_name) != 0) {
        if (error)
            snprintf(error, error_size, "out of memory");
        return -1;
    }
    return 0;
}

static int parse_cue_set(library_t *library, const char *cue_path,
                         const char *base_dir, const char *prefix, int depth,
                         disc_set *set, int *files, int *tracks, char *error,
                         size_t error_size)
{
    size_t length = 0;
    char *text = read_file(cue_path, &length);
    if (!text) {
        if (error)
            snprintf(error, error_size, "cannot read %s", cue_path);
        return -1;
    }
    (void)length;
    const char *line = text;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        size_t line_length = end ? (size_t)(end - line) : strlen(line);
        char copy[2048];
        if (line_length >= sizeof(copy))
            line_length = sizeof(copy) - 1;
        memcpy(copy, line, line_length);
        copy[line_length] = '\0';
        char *value = copy;
        while (*value == ' ' || *value == '\t')
            ++value;
        if (strncasecmp(value, "FILE", 4) == 0 &&
            (value[4] == ' ' || value[4] == '\t')) {
            char *p = value + 4;
            while (*p == ' ' || *p == '\t')
                ++p;
            char reference[1024];
            size_t used = 0;
            if (*p == '"') {
                ++p;
                while (*p && *p != '"' && used + 1 < sizeof(reference))
                    reference[used++] = *p++;
            } else {
                while (*p && *p != ' ' && *p != '\t' &&
                       used + 1 < sizeof(reference))
                    reference[used++] = *p++;
            }
            reference[used] = '\0';
            if (reference[0]) {
                if (disc_resolve(library, base_dir, prefix, reference, set,
                                 error, error_size) != 0) {
                    free(text);
                    return -1;
                }
                ++*files;
            }
        } else if (strncasecmp(value, "TRACK", 5) == 0 &&
                   (value[5] == ' ' || value[5] == '\t')) {
            ++*tracks;
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    (void)depth;
    return 0;
}

static int parse_gdi_set(library_t *library, const char *gdi_path,
                         const char *base_dir, const char *prefix, disc_set *set,
                         int *files, int *tracks, char *error,
                         size_t error_size)
{
    char *text = read_file(gdi_path, NULL);
    if (!text) {
        if (error)
            snprintf(error, error_size, "cannot read %s", gdi_path);
        return -1;
    }
    const char *line = text;
    int first = 1;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        size_t line_length = end ? (size_t)(end - line) : strlen(line);
        if (!first && line_length) {
            char copy[2048];
            if (line_length >= sizeof(copy))
                line_length = sizeof(copy) - 1;
            memcpy(copy, line, line_length);
            copy[line_length] = '\0';
            char *save = NULL;
            char *fields[8];
            size_t count = 0;
            for (char *token = strtok_r(copy, " \t\r", &save);
                 token && count < sizeof(fields) / sizeof(fields[0]);
                 token = strtok_r(NULL, " \t\r", &save))
                fields[count++] = token;
            if (count >= 5) {
                if (disc_resolve(library, base_dir, prefix, fields[4], set,
                                 error, error_size) != 0) {
                    free(text);
                    return -1;
                }
                ++*files;
                ++*tracks;
            }
        }
        first = 0;
        line = end ? end + 1 : NULL;
    }
    free(text);
    return 0;
}

static int parse_m3u_set(library_t *library, const char *m3u_path,
                         const char *base_dir, const char *prefix, int depth,
                         disc_set *set, int *files, char *error,
                         size_t error_size)
{
    if (depth > 2)
        return 0;
    char *text = read_file(m3u_path, NULL);
    if (!text) {
        if (error)
            snprintf(error, error_size, "cannot read %s", m3u_path);
        return -1;
    }
    const char *line = text;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        size_t line_length = end ? (size_t)(end - line) : strlen(line);
        char copy[2048];
        if (line_length >= sizeof(copy))
            line_length = sizeof(copy) - 1;
        memcpy(copy, line, line_length);
        copy[line_length] = '\0';
        char *value = copy;
        while (*value == ' ' || *value == '\t' || *value == '\r')
            ++value;
        if (*value && *value != '#') {
            if (disc_resolve(library, base_dir, prefix, value, set, error,
                             error_size) != 0) {
                free(text);
                return -1;
            }
            ++*files;
            if (has_extension(value, ".cue") || has_extension(value, ".gdi")) {
                char clean[CROM_PATH_MAX];
                if (safe_relative(value, clean, sizeof(clean)) == 0) {
                    char dir_part[CROM_PATH_MAX];
                    snprintf(dir_part, sizeof(dir_part), "%s", clean);
                    char *slash = strrchr(dir_part, '/');
                    char nested_base[CROM_PATH_MAX];
                    char nested_prefix[CROM_PATH_MAX];
                    if (slash) {
                        *slash = '\0';
                        snprintf(nested_base, sizeof(nested_base), "%s/%s",
                                 base_dir, dir_part);
                        snprintf(nested_prefix, sizeof(nested_prefix), "%s%s/",
                                 prefix, dir_part);
                    } else {
                        snprintf(nested_base, sizeof(nested_base), "%s",
                                 base_dir);
                        snprintf(nested_prefix, sizeof(nested_prefix), "%s",
                                 prefix);
                    }
                    char nested_full[CROM_PATH_MAX];
                    char nested_resolved[CROM_PATH_MAX];
                    snprintf(nested_full, sizeof(nested_full), "%s/%s",
                             base_dir, clean);
                    if (realpath(nested_full, nested_resolved)) {
                        int nested_files = 0;
                        int nested_tracks = 0;
                        int nested_result;
                        if (has_extension(clean, ".cue"))
                            nested_result = parse_cue_set(
                                library, nested_resolved, nested_base,
                                nested_prefix, depth + 1, set, &nested_files,
                                &nested_tracks, error, error_size);
                        else
                            nested_result = parse_gdi_set(
                                library, nested_resolved, nested_base,
                                nested_prefix, set, &nested_files,
                                &nested_tracks, error, error_size);
                        if (nested_result != 0) {
                            free(text);
                            return -1;
                        }
                    }
                }
            }
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    return 0;
}

static int build_disc_set(library_t *library, const game_t *game,
                          const char *prefix, int force_zip, disc_set *set,
                          char *error, size_t error_size)
{
    char primary[CROM_PATH_MAX];
    int written = snprintf(primary, sizeof(primary), "%s/%s", library->path,
                           game->path);
    if (written < 0 || (size_t)written >= sizeof(primary)) {
        if (error)
            snprintf(error, error_size, "path too long");
        return -1;
    }
    char directory[CROM_PATH_MAX];
    snprintf(directory, sizeof(directory), "%s", primary);
    char *slash = strrchr(directory, '/');
    const char *base_name = slash ? slash + 1 : directory;
    if (slash)
        *slash = '\0';

    int files = 0;
    int tracks = 0;
    if (has_extension(game->path, ".cue")) {
        if (parse_cue_set(library, primary, directory, prefix, 0, set, &files,
                          &tracks, error, error_size) != 0)
            return -1;
        if (files == 1 && tracks <= 1 && !force_zip) {
            snprintf(set->direct, sizeof(set->direct), "%s",
                     set->entries[0].path);
            snprintf(set->direct_name, sizeof(set->direct_name), "%s",
                     set->entries[0].name);
            disc_set_free(set);
            return 0;
        }
        if (files == 0 && !force_zip) {
            snprintf(set->direct, sizeof(set->direct), "%s", primary);
            snprintf(set->direct_name, sizeof(set->direct_name), "%s",
                     base_name);
            disc_set_free(set);
            return 0;
        }
        set->zip_needed = 1;
    } else if (has_extension(game->path, ".gdi")) {
        if (parse_gdi_set(library, primary, directory, prefix, set, &files,
                          &tracks, error, error_size) != 0)
            return -1;
        if (files == 0 && !force_zip) {
            snprintf(set->direct, sizeof(set->direct), "%s", primary);
            snprintf(set->direct_name, sizeof(set->direct_name), "%s",
                     base_name);
            disc_set_free(set);
            return 0;
        }
        set->zip_needed = 1;
    } else if (has_extension(game->path, ".m3u")) {
        if (parse_m3u_set(library, primary, directory, prefix, 0, set, &files,
                          error, error_size) != 0)
            return -1;
        if (files == 0 && !force_zip) {
            snprintf(set->direct, sizeof(set->direct), "%s", primary);
            snprintf(set->direct_name, sizeof(set->direct_name), "%s",
                     base_name);
            disc_set_free(set);
            return 0;
        }
        set->zip_needed = 1;
    } else {
        if (!force_zip) {
            snprintf(set->direct, sizeof(set->direct), "%s", primary);
            snprintf(set->direct_name, sizeof(set->direct_name), "%s",
                     base_name);
            return 0;
        }
        set->zip_needed = 1;
    }

    char entry_name[512];
    int name_written = snprintf(entry_name, sizeof(entry_name), "%s%s",
                                prefix ? prefix : "", base_name);
    if (name_written < 0 || (size_t)name_written >= sizeof(entry_name)) {
        if (error)
            snprintf(error, error_size, "disc name too long");
        return -1;
    }
    if (disc_set_add(set, primary, entry_name) != 0) {
        if (error)
            snprintf(error, error_size, "out of memory");
        return -1;
    }
    return 0;
}

static uint64_t path_hash(const char *text)
{
    uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        hash ^= *p;
        hash *= 1099511628211ULL;
    }
    return hash;
}

static pthread_mutex_t romset_mutex = PTHREAD_MUTEX_INITIALIZER;

static int romset_cache_path(const game_t *game, char *out, size_t capacity,
                             char *error, size_t error_size)
{
    char directory[CROM_PATH_MAX];
    if (make_path(database.state_dir, "cache/romsets", directory,
                  sizeof(directory)) != 0) {
        if (error)
            snprintf(error, error_size, "cache path too long");
        return -1;
    }
    if (mkdir_p(directory, error, error_size) != 0)
        return -1;
    uint64_t hash = path_hash(game->path ? game->path : "");
    int written = snprintf(out, capacity, "%s/%ld-%016llx.zip", directory,
                           game->id, (unsigned long long)hash);
    if (written < 0 || (size_t)written >= capacity) {
        if (error)
            snprintf(error, error_size, "cache path too long");
        return -1;
    }
    return 0;
}

static int disc_set_fresh(const char *zip_path, const disc_set *set)
{
    struct stat info;
    if (stat(zip_path, &info) != 0 || info.st_size == 0)
        return 0;
    time_t newest = 0;
    for (size_t i = 0; i < set->count; ++i) {
        if (strcmp(set->entries[i].name, "Playlist.m3u") == 0)
            continue;
        struct stat source;
        if (stat(set->entries[i].path, &source) != 0)
            return 0;
        if (source.st_mtime > newest)
            newest = source.st_mtime;
    }
    return info.st_mtime >= newest;
}

static int ensure_archive(const char *zip_path, disc_set *set, char *out,
                          size_t capacity, char *error, size_t error_size)
{
    if (!set->zip_needed) {
        int written = snprintf(out, capacity, "%s", set->direct);
        return written >= 0 && (size_t)written < capacity ? 0 : -1;
    }
    if (disc_set_fresh(zip_path, set)) {
        snprintf(out, capacity, "%s", zip_path);
        return 0;
    }
    pthread_mutex_lock(&romset_mutex);
    if (disc_set_fresh(zip_path, set)) {
        pthread_mutex_unlock(&romset_mutex);
        snprintf(out, capacity, "%s", zip_path);
        return 0;
    }
    zip_entry_t *entries = calloc(set->count, sizeof(*entries));
    if (!entries) {
        pthread_mutex_unlock(&romset_mutex);
        if (error)
            snprintf(error, error_size, "out of memory");
        return -1;
    }
    for (size_t i = 0; i < set->count; ++i) {
        entries[i].path = set->entries[i].path;
        entries[i].name = set->entries[i].name;
    }
    char temporary[CROM_PATH_MAX];
    int written = snprintf(temporary, sizeof(temporary), "%s.tmp.XXXXXX",
                           zip_path);
    if (written < 0 || (size_t)written >= sizeof(temporary)) {
        free(entries);
        pthread_mutex_unlock(&romset_mutex);
        if (error)
            snprintf(error, error_size, "cache path too long");
        return -1;
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        free(entries);
        pthread_mutex_unlock(&romset_mutex);
        if (error)
            snprintf(error, error_size, "cannot create cache file");
        return -1;
    }
    close(fd);
    int result = zip_create(temporary, entries, set->count, error, error_size);
    free(entries);
    if (result != 0) {
        unlink(temporary);
        pthread_mutex_unlock(&romset_mutex);
        return -1;
    }
    chmod(temporary, 0644);
    if (rename(temporary, zip_path) != 0) {
        unlink(temporary);
        pthread_mutex_unlock(&romset_mutex);
        if (error)
            snprintf(error, error_size, "cannot store disc archive");
        return -1;
    }
    pthread_mutex_unlock(&romset_mutex);
    snprintf(out, capacity, "%s", zip_path);
    return 0;
}

static int ensure_romset(const game_t *game, disc_set *set, char *out,
                         size_t capacity, char *error, size_t error_size)
{
    char zip_path[CROM_PATH_MAX];
    if (romset_cache_path(game, zip_path, sizeof(zip_path), error,
                          error_size) != 0)
        return -1;
    return ensure_archive(zip_path, set, out, capacity, error, error_size);
}

static int bundle_cache_path(const game_t *game, const long *ids,
                             size_t count, char *out, size_t capacity,
                             char *error, size_t error_size)
{
    char directory[CROM_PATH_MAX];
    if (make_path(database.state_dir, "cache/romsets", directory,
                  sizeof(directory)) != 0) {
        if (error)
            snprintf(error, error_size, "cache path too long");
        return -1;
    }
    if (mkdir_p(directory, error, error_size) != 0)
        return -1;
    char key[512];
    int used = snprintf(key, sizeof(key), "%s", game->path ? game->path : "");
    for (size_t i = 0; i < count && used > 0 && (size_t)used < sizeof(key); ++i)
        used += snprintf(key + used, sizeof(key) - (size_t)used, "|%ld", ids[i]);
    uint64_t hash = path_hash(key);
    int written = snprintf(out, capacity, "%s/%ld-%016llx.zip", directory,
                           game->id, (unsigned long long)hash);
    if (written < 0 || (size_t)written >= capacity) {
        if (error)
            snprintf(error, error_size, "cache path too long");
        return -1;
    }
    return 0;
}

static int ensure_multi_disc(const game_t *primary, const long *ids,
                             size_t count, char *out, size_t capacity,
                             char *error, size_t error_size)
{
    library_t library_entry;
    library_t *library =
        library_copy(primary->library_id, &library_entry) ? &library_entry
                                                          : NULL;
    if (!library) {
        if (error)
            snprintf(error, error_size, "library not found");
        return -1;
    }
    char zip_path[CROM_PATH_MAX];
    if (bundle_cache_path(primary, ids, count, zip_path, sizeof(zip_path),
                          error, error_size) != 0)
        return -1;
    disc_set set = {0};
    strbuf playlist;
    sb_init(&playlist);
    sb_puts(&playlist, "#EXTM3U\n");
    for (size_t i = 0; i < count; ++i) {
        game_t game;
        char message[512] = {0};
        int result = db_get_game(&database, ids[i], &game, message,
                                 sizeof(message));
        if (result != 0) {
            if (error)
                snprintf(error, error_size, "%s",
                         message[0] ? message : "cannot read disc");
            sb_free(&playlist);
            disc_set_free(&set);
            return -1;
        }
        char prefix[32];
        snprintf(prefix, sizeof(prefix), "Disc %zu/", i + 1);
        disc_set one = {0};
        if (build_disc_set(library, &game, prefix, 1, &one, message,
                           sizeof(message)) != 0) {
            if (error)
                snprintf(error, error_size, "%s",
                         message[0] ? message : "cannot read disc");
            game_free(&game);
            sb_free(&playlist);
            disc_set_free(&set);
            return -1;
        }
        for (size_t j = 0; j < one.count; ++j) {
            if (disc_set_add(&set, one.entries[j].path,
                             one.entries[j].name) != 0) {
                if (error)
                    snprintf(error, error_size, "out of memory");
                disc_set_free(&one);
                game_free(&game);
                sb_free(&playlist);
                disc_set_free(&set);
                return -1;
            }
        }
        sb_printf(&playlist, "%s%s\n", prefix, game.filename);
        disc_set_free(&one);
        game_free(&game);
    }

    char directory[CROM_PATH_MAX];
    if (make_path(database.state_dir, "cache/romsets", directory,
                  sizeof(directory)) != 0) {
        if (error)
            snprintf(error, error_size, "cache path too long");
        sb_free(&playlist);
        disc_set_free(&set);
        return -1;
    }
    if (mkdir_p(directory, error, error_size) != 0) {
        sb_free(&playlist);
        disc_set_free(&set);
        return -1;
    }
    char playlist_path[CROM_PATH_MAX];
    int written = snprintf(playlist_path, sizeof(playlist_path),
                           "%s/playlist-XXXXXX", directory);
    if (written < 0 || (size_t)written >= sizeof(playlist_path)) {
        if (error)
            snprintf(error, error_size, "cache path too long");
        sb_free(&playlist);
        disc_set_free(&set);
        return -1;
    }
    int fd = mkstemp(playlist_path);
    if (fd < 0) {
        if (error)
            snprintf(error, error_size, "cannot create playlist");
        sb_free(&playlist);
        disc_set_free(&set);
        return -1;
    }
    FILE *playlist_file = fdopen(fd, "wb");
    if (!playlist_file) {
        close(fd);
        unlink(playlist_path);
        if (error)
            snprintf(error, error_size, "cannot create playlist");
        sb_free(&playlist);
        disc_set_free(&set);
        return -1;
    }
    const char *text = sb_cstr(&playlist);
    size_t text_length = strlen(text);
    if (fwrite(text, 1, text_length, playlist_file) != text_length ||
        fclose(playlist_file) != 0) {
        unlink(playlist_path);
        if (error)
            snprintf(error, error_size, "cannot write playlist");
        sb_free(&playlist);
        disc_set_free(&set);
        return -1;
    }
    if (disc_set_add(&set, playlist_path, "Playlist.m3u") != 0) {
        unlink(playlist_path);
        if (error)
            snprintf(error, error_size, "out of memory");
        sb_free(&playlist);
        disc_set_free(&set);
        return -1;
    }
    set.zip_needed = 1;
    int result = ensure_archive(zip_path, &set, out, capacity, error,
                                error_size);
    unlink(playlist_path);
    sb_free(&playlist);
    disc_set_free(&set);
    return result;
}

static enum MHD_Result api_game_file(struct MHD_Connection *connection, long id,
                                     const char *kind);

static enum MHD_Result api_game_discset(struct MHD_Connection *connection,
                                        long id)
{
    game_t game;
    char error[512] = {0};
    int result = db_get_game(&database, id, &game, error, sizeof(error));
    if (result == 1)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    if (result != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    }
    long *ids = NULL;
    size_t count = 0;
    if (db_game_disc_ids(&database, id, &ids, &count, error,
                         sizeof(error)) != 0) {
        free(ids);
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read discs");
    }
    if (count <= 1) {
        free(ids);
        game_free(&game);
        return api_game_file(connection, id, "rom");
    }
    char archive[CROM_PATH_MAX];
    if (ensure_multi_disc(&game, ids, count, archive, sizeof(archive), error,
                          sizeof(error)) != 0) {
        free(ids);
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot build disc set");
    }
    char name[512];
    snprintf(name, sizeof(name), "%s.zip",
             game.title ? game.title : "game");
    char *disposition = content_disposition(name, 1);
    enum MHD_Result queued = serve_file(connection, archive, "application/zip",
                                        disposition, "private, no-store");
    free(disposition);
    free(ids);
    game_free(&game);
    return queued;
}

static enum MHD_Result api_game_file(struct MHD_Connection *connection, long id,
                                     const char *kind)
{
    game_t game;
    char error[512] = {0};
    int result = db_get_game(&database, id, &game, error, sizeof(error));
    if (result == 1)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    if (result != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot read game");
    }
    const char *relative = NULL;
    const char *content_type = NULL;
    if (strcmp(kind, "rom") == 0) {
        relative = game.path;
        content_type = content_type_for_rom(game.filename);
    } else if (strcmp(kind, "video") == 0) {
        relative = game.video;
        content_type = NULL;
    } else {
        const char *requested = query_value(connection, "kind");
        if (!requested)
            requested = "box";
        if (strcmp(requested, "box") == 0)
            relative = game.box_art;
        else if (strcmp(requested, "screenshot") == 0)
            relative = game.screenshot;
        else if (strcmp(requested, "marquee") == 0)
            relative = game.marquee;
        else if (strcmp(requested, "fanart") == 0)
            relative = game.fanart;
        else if (strcmp(requested, "video") == 0)
            relative = game.video;
    }
    if (!relative || !*relative) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "file not available");
    }
    library_t library_entry;
    library_t *library =
        library_copy(game.library_id, &library_entry) ? &library_entry : NULL;
    if (!library) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "library not found");
    }
    if (strcmp(kind, "rom") == 0 && is_disc_container(game.path)) {
        disc_set set = {0};
        char disc_error[512] = {0};
        if (build_disc_set(library, &game, "", 0, &set, disc_error,
                           sizeof(disc_error)) != 0) {
            disc_set_free(&set);
            game_free(&game);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              disc_error[0] ? disc_error
                                            : "cannot read disc set");
        }
        char served[CROM_PATH_MAX];
        if (ensure_romset(&game, &set, served, sizeof(served), disc_error,
                          sizeof(disc_error)) != 0) {
            disc_set_free(&set);
            game_free(&game);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              disc_error[0] ? disc_error
                                            : "cannot build disc archive");
        }
        char disposition_name[512];
        if (set.zip_needed)
            snprintf(disposition_name, sizeof(disposition_name), "%s.zip",
                     game.title ? game.title : "game");
        else
            snprintf(disposition_name, sizeof(disposition_name), "%s",
                     set.direct_name);
        char *disc_disposition = content_disposition(disposition_name, 1);
        const char *disc_type = set.zip_needed
            ? "application/zip" : content_type_for_rom(served);
        enum MHD_Result disc_queued = serve_file(
            connection, served, disc_type, disc_disposition, "private, no-store");
        free(disc_disposition);
        disc_set_free(&set);
        game_free(&game);
        return disc_queued;
    }
    char candidate[CROM_PATH_MAX];
    int written = snprintf(candidate, sizeof(candidate), "%s/%s",
                           library->path, relative);
    char resolved[CROM_PATH_MAX];
    if (written < 0 || (size_t)written >= sizeof(candidate) ||
        !realpath(candidate, resolved) || !path_within(library->path, resolved)) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "file not found");
    }
    char *disposition = NULL;
    if (strcmp(kind, "rom") == 0 || strcmp(kind, "video") == 0) {
        const char *name = strcmp(kind, "rom") == 0 ? game.filename : relative;
        disposition = content_disposition(name, 1);
    }
    enum MHD_Result queued = serve_file(
        connection, resolved, content_type ? content_type : mime_type(resolved),
        disposition,
        strcmp(kind, "rom") == 0 || strcmp(kind, "video") == 0
            ? "private, no-store"
            /* Artwork can be replaced in place, so revalidate rather than
               letting a stale image stick in the browser cache. */
            : "no-cache");
    free(disposition);
    game_free(&game);
    return queued;
}

static enum MHD_Result api_bios_list(struct MHD_Connection *connection)
{
    if (!library_total())
        return send_error(connection, MHD_HTTP_NOT_FOUND, "no libraries");
    library_t library_entry;
    library_t *library = bios_library(connection, &library_entry)
                             ? &library_entry
                             : NULL;
    if (!library) {
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "library is ambiguous; choose one");
    }
    strbuf body;
    sb_init(&body);
    sb_puts(&body, "{\"platforms\":[");
    for (size_t i = 0; i < sizeof(bios_platforms) / sizeof(bios_platforms[0]);
         ++i) {
        const bios_platform_t *spec = &bios_platforms[i];
        char path[CROM_PATH_MAX];
        const char *name = NULL;
        int present =
            bios_find_path(library, spec->slug, path, sizeof(path), &name) == 0;
        if (i)
            sb_putc(&body, ',');
        sb_puts(&body, "{\"platform\":");
        sb_json_string(&body, spec->slug);
        sb_puts(&body, ",\"name\":");
        sb_json_string(&body, platform_name(spec->slug));
        sb_printf(&body, ",\"required\":%s,\"present\":%s",
                  spec->required ? "true" : "false",
                  present ? "true" : "false");
        sb_puts(&body, ",\"filename\":");
        if (present && name)
            sb_json_string(&body, name);
        else
            sb_puts(&body, "null");
        sb_puts(&body, ",\"accepted\":[");
        for (size_t n = 0; spec->names[n]; ++n) {
            if (n)
                sb_putc(&body, ',');
            sb_json_string(&body, spec->names[n]);
        }
        sb_puts(&body, "]}");
    }
    sb_puts(&body, "]}");
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

static enum MHD_Result api_game_bios(struct MHD_Connection *connection,
                                     long id, const char *requested)
{
    game_t game;
    char error[512] = {0};
    int result = db_get_game(&database, id, &game, error, sizeof(error));
    if (result == 1)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    if (result != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    }
    library_t library_entry;
    library_t *library =
        library_copy(game.library_id, &library_entry) ? &library_entry : NULL;
    char path[CROM_PATH_MAX];
    const char *name = NULL;
    int found = library
        ? bios_find_path(library, game.platform, path, sizeof(path), &name)
        : 2;
    if (found != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND,
                          "no BIOS for this platform");
    }
    if (requested && *requested && strcasecmp(requested, name) != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "BIOS not available");
    }
    char *disposition = content_disposition(name, 1);
    enum MHD_Result queued = serve_file(connection, path,
                                        "application/octet-stream", disposition,
                                        "private, no-store");
    free(disposition);
    game_free(&game);
    return queued;
}

static enum MHD_Result api_bios_delete(struct MHD_Connection *connection)
{
    const char *platform = query_value(connection, "platform");
    const bios_platform_t *spec = bios_spec(platform);
    if (!spec)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "this platform does not use a BIOS file");
    library_t library_entry;
    int have_library = bios_library(connection, &library_entry);
    library_t *library = have_library ? &library_entry : NULL;
    if (!library && library_total() > 1)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "library is ambiguous; choose one");
    char path[CROM_PATH_MAX];
    const char *name = NULL;
    if (bios_find_path(library, spec->slug, path, sizeof(path), &name) != 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "BIOS not found");
    if (unlink(path) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot delete BIOS file");
    return send_ok(connection);
}

static enum MHD_Result send_game_core(struct MHD_Connection *connection,
                                      long id, const game_t *game)
{
    char saved[64] = {0};
    int selected = db_get_game_core(&database, id, saved, sizeof(saved));
    if (selected < 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot read core setting");
    if (selected && !platform_extra_core_valid(game->platform, saved)) {
        db_set_game_core(&database, id, NULL);
        saved[0] = '\0';
        selected = 0;
    }
    strbuf body;
    sb_init(&body);
    sb_puts(&body, "{\"core\":");
    sb_json_string(&body, selected ? saved : "");
    sb_puts(&body, ",\"system\":");
    const char *system = platform_core(game->platform);
    if (system)
        sb_json_string(&body, system);
    else
        sb_puts(&body, "null");
    sb_puts(&body, ",\"options\":[");
    size_t count = platform_extra_core_count(game->platform);
    for (size_t i = 0; i < count; ++i) {
        if (i)
            sb_putc(&body, ',');
        sb_json_string(&body, platform_extra_core_at(game->platform, i));
    }
    sb_puts(&body, "]}");
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

static enum MHD_Result api_game_discs(struct MHD_Connection *connection,
                                      long id)
{
    strbuf body;
    sb_init(&body);
    char error[512] = {0};
    int result = db_game_discs_json(&database, id, &body, error,
                                    sizeof(error));
    if (result == 1) {
        sb_free(&body);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    }
    if (result != 0) {
        sb_free(&body);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read discs");
    }
    enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return queued;
}

static enum MHD_Result api_get_game_core(struct MHD_Connection *connection,
                                         long id)
{
    game_t game;
    char error[512] = {0};
    int result = db_get_game(&database, id, &game, error, sizeof(error));
    if (result == 1)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    if (result != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    enum MHD_Result queued = send_game_core(connection, id, &game);
    game_free(&game);
    return queued;
}

static enum MHD_Result api_set_game_core(struct MHD_Connection *connection,
                                         long id)
{
    game_t game;
    char error[512] = {0};
    int result = db_get_game(&database, id, &game, error, sizeof(error));
    if (result == 1)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    if (result != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    const char *core = query_value(connection, "core");
    if (core && *core && !platform_extra_core_valid(game.platform, core)) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "unsupported core for this platform");
    }
    if (db_set_game_core(&database, id, core && *core ? core : NULL) != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot save core setting");
    }
    enum MHD_Result queued = send_game_core(connection, id, &game);
    game_free(&game);
    return queued;
}

static enum MHD_Result api_update_user(struct MHD_Connection *connection,
                                       long id)
{
    const char *favorite = query_value(connection, "favorite");
    const char *status = query_value(connection, "status");
    const char *rating = query_value(connection, "rating");
    const char *notes = query_value(connection, "notes");
    int play = query_truthy(connection, "play");
    long seconds = query_long(connection, "seconds", 0);
    if (seconds < 0)
        seconds = 0;
    /* A single report should never cover more than a day; the player sends
       smaller batches and this keeps a malformed request from inflating the
       total. */
    if (seconds > 86400)
        seconds = 86400;
    if (play && !status)
        status = "playing";
    char error[512] = {0};
    int result = db_update_user(&database, id, favorite, status, rating, notes,
                                play, seconds, error, sizeof(error));
    if (result == 1)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    if (result == 2)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          error[0] ? error : "invalid status");
    if (result != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot update game");
    return send_ok(connection);
}

/* Bulk version of /api/games/<id>/user for the selection bar. Ids arrive as
   a comma-separated list so a 500-game selection is one request instead of
   500. The client chunks larger selections. */
static enum MHD_Result api_bulk_user(struct MHD_Connection *connection)
{
    const char *ids_text = query_value(connection, "ids");
    if (!ids_text || !*ids_text)
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "ids required");
    const char *favorite = query_value(connection, "favorite");
    const char *status = query_value(connection, "status");
    const char *rating = query_value(connection, "rating");
    const char *notes = query_value(connection, "notes");
    char error[512] = {0};
    long updated = 0;
    long skipped = 0;
    long count = 0;
    const char *cursor = ids_text;
    while (*cursor) {
        char *end = NULL;
        errno = 0;
        long id = strtol(cursor, &end, 10);
        if (end == cursor || errno != 0 || id <= 0)
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "invalid ids");
        if (++count > 2000)
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "too many ids");
        int result = db_update_user(&database, id, favorite, status, rating,
                                    notes, 0, 0, error, sizeof(error));
        if (result == 1) {
            ++skipped;
        } else if (result == 2) {
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              error[0] ? error : "invalid status");
        } else if (result != 0) {
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              error[0] ? error : "cannot update game");
        } else {
            ++updated;
        }
        cursor = end;
        if (*cursor == ',') {
            ++cursor;
            if (!*cursor)
                return send_error(connection, MHD_HTTP_BAD_REQUEST,
                                  "invalid ids");
        } else if (*cursor) {
            return send_error(connection, MHD_HTTP_BAD_REQUEST, "invalid ids");
        }
    }
    strbuf body;
    sb_init(&body);
    sb_printf(&body, "{\"ok\":true,\"updated\":%ld,\"skipped\":%ld}", updated,
              skipped);
    enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return queued;
}

static void replace_text(char **field, const char *value)
{
    if (!value)
        return;
    free(*field);
    *field = *value ? strdup(value) : NULL;
}

static enum MHD_Result api_update_metadata(struct MHD_Connection *connection,
                                           long id)
{
    game_t game;
    char error[512] = {0};
    int result = db_get_game(&database, id, &game, error, sizeof(error));
    if (result == 1) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    }
    if (result != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    }

    const char *value = query_value(connection, "title");
    if (value && *value) {
        free(game.title);
        game.title = strdup(value);
    }
    if (!game.title || !*game.title) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "a title is required");
    }
    value = query_value(connection, "platform");
    if (value && *value) {
        if (!platform_valid(value)) {
            game_free(&game);
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "invalid platform");
        }
        free(game.platform);
        game.platform = strdup(value);
    }
    replace_text(&game.description, query_value(connection, "description"));
    replace_text(&game.developer, query_value(connection, "developer"));
    replace_text(&game.publisher, query_value(connection, "publisher"));
    replace_text(&game.genre, query_value(connection, "genre"));
    replace_text(&game.players, query_value(connection, "players"));
    replace_text(&game.region, query_value(connection, "region"));
    value = query_value(connection, "release_date");
    if (value) {
        replace_text(&game.release_date, value);
        int year = metadata_year_from_date(value);
        game.year = year;
    }
    value = query_value(connection, "rating");
    if (value) {
        if (!*value) {
            game.has_rating = 0;
            game.rating = 0;
        } else {
            char *end = NULL;
            double rating = strtod(value, &end);
            while (end && isspace((unsigned char)*end))
                end++;
            if (end == value || (end && *end) || rating != rating ||
                rating < 0.0 || rating > 10.0) {
                game_free(&game);
                return send_error(connection, MHD_HTTP_BAD_REQUEST,
                                  "rating must be between 0 and 10");
            }
            game.rating = rating;
            game.has_rating = 1;
        }
    }
    char *sort = metadata_sort_title(game.title);
    if (!sort) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "out of memory");
    }
    free(game.sort_title);
    game.sort_title = sort;

    library_t library_entry;
    library_t *library =
        library_copy(game.library_id, &library_entry) ? &library_entry : NULL;
    /* Keep a concurrent scan from reading the old gamelist and overwriting
       the database with stale metadata. */
    pthread_mutex_lock(&scan_mutex);
    result = db_update_metadata(&database, id, &game, error, sizeof(error));
    if (result == 0 && library &&
        gamelist_write_game(library->path, &game, error, sizeof(error)) != 0)
        fprintf(stderr, "crom: cannot write gamelist for %s: %s\n",
                game.filename, error[0] ? error : "unknown error");
    pthread_mutex_unlock(&scan_mutex);
    if (result != 0) {
        int status = result == 1 ? MHD_HTTP_NOT_FOUND : MHD_HTTP_BAD_REQUEST;
        game_free(&game);
        return send_error(connection, status,
                          error[0] ? error : "cannot update metadata");
    }
    game_free(&game);

    strbuf body;
    sb_init(&body);
    if (db_game_json(&database, id, &body, error, sizeof(error)) != 0) {
        sb_free(&body);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    }
    enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return queued;
}

static enum MHD_Result api_list_saves(struct MHD_Connection *connection,
                                      long id)
{
    if (!db_game_exists(&database, id))
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    strbuf body;
    sb_init(&body);
    char error[512] = {0};
    if (db_list_saves(&database, id, &body, error, sizeof(error)) != 0) {
        sb_free(&body);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot list saves");
    }
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

static int save_path(long game_id, const char *kind, const char *filename,
                     char *out, size_t capacity)
{
    char relative[CROM_PATH_MAX];
    int written = snprintf(relative, sizeof(relative), "saves/%ld/%s/%s",
                           game_id, kind, filename);
    if (written < 0 || (size_t)written >= sizeof(relative))
        return -1;
    return make_path(database.state_dir, relative, out, capacity);
}

/* ---- orphan cleanup -------------------------------------------------- */

/* Saves are never deleted with a scan. A game whose file disappeared has its
   saves moved to an orphaned folder, so an accidental delete or a bad mount
   does not destroy progress. */
static void trash_saves_dir(long id, const char *path)
{
    char trash[CROM_PATH_MAX];
    if (make_path(database.state_dir, "saves/.orphaned", trash,
                  sizeof(trash)) != 0 ||
        mkdir_p(trash, NULL, 0) != 0)
        return;
    char target[CROM_PATH_MAX];
    int written = snprintf(target, sizeof(target), "%s/%ld", trash, id);
    if (written < 0 || (size_t)written >= sizeof(target))
        return;
    if (access(target, F_OK) == 0) {
        written = snprintf(target, sizeof(target), "%s/%ld-%ld", trash, id,
                           (long)time(NULL));
        if (written < 0 || (size_t)written >= sizeof(target))
            return;
    }
    if (rename(path, target) != 0)
        fprintf(stderr, "crom: cannot move saves for game %ld aside\n", id);
}

/* Remove the saves directory and cached disc archives for these games. */
static void prune_game_files(const long *ids, size_t count)
{
    char directory[CROM_PATH_MAX];
    if (make_path(database.state_dir, "saves", directory,
                  sizeof(directory)) == 0) {
        for (size_t i = 0; i < count; ++i) {
            char path[CROM_PATH_MAX];
            int written = snprintf(path, sizeof(path), "%s/%ld", directory,
                                   ids[i]);
            if (written > 0 && (size_t)written < sizeof(path))
                trash_saves_dir(ids[i], path);
        }
    }
    if (make_path(database.state_dir, "cache/romsets", directory,
                  sizeof(directory)) != 0)
        return;
    DIR *romsets = opendir(directory);
    if (!romsets)
        return;
    struct dirent *entry;
    while ((entry = readdir(romsets)) != NULL) {
        char *end = NULL;
        long id = strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '-')
            continue;
        int match = 0;
        for (size_t i = 0; i < count && !match; ++i)
            match = ids[i] == id;
        if (!match)
            continue;
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", directory,
                               entry->d_name);
        if (written > 0 && (size_t)written < sizeof(path))
            unlink(path);
    }
    closedir(romsets);
}

/* Sweep state files whose game no longer exists. Runs after a scan and after a
   library is removed. When the database holds no games at all the mapping is
   not trusted, so nothing is deleted. */
static void prune_orphans(void)
{
    long total = 0;
    if (db_game_count(&database, &total) != 0 || total == 0)
        return;
    char directory[CROM_PATH_MAX];
    if (make_path(database.state_dir, "saves", directory,
                  sizeof(directory)) != 0)
        return;
    DIR *saves = opendir(directory);
    if (saves) {
        struct dirent *entry;
        while ((entry = readdir(saves)) != NULL) {
            char *end = NULL;
            long id = strtol(entry->d_name, &end, 10);
            if (end == entry->d_name || *end || id <= 0)
                continue;
            if (db_game_exists(&database, id))
                continue;
            char path[CROM_PATH_MAX];
            int written = snprintf(path, sizeof(path), "%s/%s", directory,
                                   entry->d_name);
            if (written > 0 && (size_t)written < sizeof(path)) {
                trash_saves_dir(id, path);
                fprintf(stderr,
                        "crom: moved saves for missing game %ld aside\n", id);
            }
        }
        closedir(saves);
    }
    if (make_path(database.state_dir, "cache/romsets", directory,
                  sizeof(directory)) != 0)
        return;
    DIR *romsets = opendir(directory);
    if (!romsets)
        return;
    struct dirent *entry;
    while ((entry = readdir(romsets)) != NULL) {
        char *end = NULL;
        long id = strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '-' || id <= 0)
            continue;
        if (db_game_exists(&database, id))
            continue;
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", directory,
                               entry->d_name);
        if (written > 0 && (size_t)written < sizeof(path))
            unlink(path);
    }
    closedir(romsets);
}

/* ---- save history ---------------------------------------------------- */

#define CROM_SAVE_HISTORY_LIMIT 10

static int save_history_dir(const char *save_file, char *out, size_t capacity)
{
    const char *slash = strrchr(save_file, '/');
    if (!slash)
        return -1;
    int written = snprintf(out, capacity, "%.*s/.history",
                           (int)(slash - save_file), save_file);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

static int files_equal(const char *left, const char *right)
{
    int first = open(left, O_RDONLY);
    int second = open(right, O_RDONLY);
    if (first < 0 || second < 0) {
        if (first >= 0)
            close(first);
        if (second >= 0)
            close(second);
        return 0;
    }
    unsigned char left_buffer[65536];
    unsigned char right_buffer[65536];
    int equal = 1;
    for (;;) {
        ssize_t left_read = read(first, left_buffer, sizeof(left_buffer));
        ssize_t right_read = read(second, right_buffer, sizeof(right_buffer));
        if (left_read != right_read || left_read < 0) {
            equal = 0;
            break;
        }
        if (left_read == 0)
            break;
        if (memcmp(left_buffer, right_buffer, (size_t)left_read) != 0) {
            equal = 0;
            break;
        }
    }
    close(first);
    close(second);
    return equal;
}

/* Compare an already-open file with a path. Reading through the descriptor
   keeps the comparison and the copy that follows on the same file even if the
   path is replaced in between. */
static int fd_matches_file(int input, const char *path)
{
    int other = open(path, O_RDONLY);
    if (other < 0)
        return 0;
    unsigned char left[65536];
    unsigned char right[65536];
    int equal = 1;
    for (;;) {
        ssize_t left_read = read(input, left, sizeof(left));
        ssize_t right_read = read(other, right, sizeof(right));
        if (left_read != right_read || left_read < 0) {
            equal = 0;
            break;
        }
        if (left_read == 0)
            break;
        if (memcmp(left, right, (size_t)left_read) != 0) {
            equal = 0;
            break;
        }
    }
    close(other);
    return equal;
}

static int copy_file(const char *source, const char *destination)
{
    int input = open(source, O_RDONLY);
    if (input < 0)
        return -1;
    int output = open(destination, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (output < 0) {
        close(input);
        return -1;
    }
    unsigned char buffer[65536];
    ssize_t amount;
    int failed = 0;
    while ((amount = read(input, buffer, sizeof(buffer))) > 0) {
        ssize_t written = 0;
        while (written < amount) {
            ssize_t step = write(output, buffer + written,
                                 (size_t)(amount - written));
            if (step <= 0) {
                failed = 1;
                break;
            }
            written += step;
        }
        if (failed)
            break;
    }
    if (amount < 0)
        failed = 1;
    close(input);
    if (close(output) != 0)
        failed = 1;
    if (failed)
        unlink(destination);
    return failed ? -1 : 0;
}

static int parse_version(const char *text, long long *version)
{
    if (!text || !*text)
        return 0;
    long long value = 0;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9')
            return 0;
        value = value * 10 + (*p - '0');
        if (value > 999999999999LL)
            return 0;
    }
    if (value <= 0)
        return 0;
    if (version)
        *version = value;
    return 1;
}

static int version_suffix(const char *name, long long *version)
{
    const char *dot = strrchr(name, '.');
    return dot && dot[1] ? parse_version(dot + 1, version) : 0;
}

static int compare_versions_desc(const void *left, const void *right)
{
    long long a = *(const long long *)left;
    long long b = *(const long long *)right;
    return a < b ? 1 : a > b ? -1 : 0;
}

static void prune_save_history(const char *save_file, const char *filename)
{
    char directory[CROM_PATH_MAX];
    if (save_history_dir(save_file, directory, sizeof(directory)) != 0)
        return;
    DIR *dir = opendir(directory);
    if (!dir)
        return;
    size_t prefix = strlen(filename);
    long long versions[256];
    size_t count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && count < 256) {
        long long version = 0;
        if (strlen(entry->d_name) <= prefix ||
            strncmp(entry->d_name, filename, prefix) != 0 ||
            entry->d_name[prefix] != '.' ||
            !version_suffix(entry->d_name, &version))
            continue;
        versions[count++] = version;
    }
    closedir(dir);
    if (count <= CROM_SAVE_HISTORY_LIMIT)
        return;
    qsort(versions, count, sizeof(versions[0]), compare_versions_desc);
    for (size_t i = CROM_SAVE_HISTORY_LIMIT; i < count; ++i) {
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s.%lld", directory,
                               filename, versions[i]);
        if (written > 0 && (size_t)written < sizeof(path))
            unlink(path);
    }
}

/* Keep a copy of the current save before it is overwritten. Identical uploads
   (the player autosaves on a timer) do not create a new version. */
static void archive_save_version(const char *save_file, const char *filename,
                                 char *error, size_t error_size)
{
    if (access(save_file, F_OK) != 0)
        return;
    char directory[CROM_PATH_MAX];
    if (save_history_dir(save_file, directory, sizeof(directory)) != 0) {
        snprintf(error, error_size, "save path is too long");
        return;
    }
    if (mkdir(directory, 0755) != 0 && errno != EEXIST) {
        snprintf(error, error_size, "cannot create save history: %s",
                 strerror(errno));
        return;
    }
    long long stamp = (long long)time(NULL);
    char destination[CROM_PATH_MAX];
    for (int attempt = 0; attempt < 1000; ++attempt) {
        int written = snprintf(destination, sizeof(destination), "%s/%s.%lld",
                               directory, filename, stamp);
        if (written < 0 || (size_t)written >= sizeof(destination)) {
            snprintf(error, error_size, "save path is too long");
            return;
        }
        if (access(destination, F_OK) != 0)
            break;
        ++stamp;
    }
    if (copy_file(save_file, destination) != 0) {
        snprintf(error, error_size, "cannot back up save: %s",
                 strerror(errno));
        return;
    }
    prune_save_history(save_file, filename);
}

static void clear_save_history(const char *save_file, const char *filename)
{
    char directory[CROM_PATH_MAX];
    if (save_history_dir(save_file, directory, sizeof(directory)) != 0)
        return;
    DIR *dir = opendir(directory);
    if (!dir)
        return;
    size_t prefix = strlen(filename);
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strlen(entry->d_name) <= prefix ||
            strncmp(entry->d_name, filename, prefix) != 0 ||
            entry->d_name[prefix] != '.')
            continue;
        char path[CROM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s/%s", directory,
                               entry->d_name);
        if (written > 0 && (size_t)written < sizeof(path))
            unlink(path);
    }
    closedir(dir);
    rmdir(directory);
}

static enum MHD_Result api_save_versions(struct MHD_Connection *connection,
                                         long id, const char *kind,
                                         const char *filename)
{
    if (db_get_save(&database, id, kind, filename, NULL, NULL) != 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "save not found");
    char save_file[CROM_PATH_MAX];
    if (save_path(id, kind, filename, save_file, sizeof(save_file)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot resolve save");
    char directory[CROM_PATH_MAX];
    if (save_history_dir(save_file, directory, sizeof(directory)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot resolve save history");
    strbuf body;
    sb_init(&body);
    sb_puts(&body, "{\"versions\":[");
    DIR *dir = opendir(directory);
    int first = 1;
    if (dir) {
        struct dirent *entry;
        size_t prefix = strlen(filename);
        while ((entry = readdir(dir)) != NULL) {
            long long version = 0;
            if (strlen(entry->d_name) <= prefix ||
                strncmp(entry->d_name, filename, prefix) != 0 ||
                entry->d_name[prefix] != '.' ||
                !version_suffix(entry->d_name, &version))
                continue;
            char path[CROM_PATH_MAX];
            int written = snprintf(path, sizeof(path), "%s/%s", directory,
                                   entry->d_name);
            if (written < 0 || (size_t)written >= sizeof(path))
                continue;
            struct stat info;
            if (stat(path, &info) != 0 || !S_ISREG(info.st_mode))
                continue;
            if (!first)
                sb_putc(&body, ',');
            first = 0;
            sb_printf(&body, "{\"version\":%lld,\"size\":%lld}",
                      version, (long long)info.st_size);
        }
        closedir(dir);
    }
    sb_puts(&body, "]}");
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

static enum MHD_Result api_restore_save(struct MHD_Connection *connection,
                                        long id, const char *kind,
                                        const char *filename,
                                        const char *version_text)
{
    long long version = 0;
    char save_file[CROM_PATH_MAX];
    char directory[CROM_PATH_MAX];
    if (!parse_version(version_text, &version) ||
        save_path(id, kind, filename, save_file, sizeof(save_file)) != 0 ||
        save_history_dir(save_file, directory, sizeof(directory)) != 0)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "invalid save version");
    char source[CROM_PATH_MAX];
    int written = snprintf(source, sizeof(source), "%s/%s.%lld", directory,
                           filename, version);
    if (written < 0 || (size_t)written >= sizeof(source))
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "invalid save version");
    int input = open(source, O_RDONLY);
    if (input < 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND,
                          "save version not found");
    struct stat info;
    if (fstat(input, &info) != 0 || !S_ISREG(info.st_mode)) {
        close(input);
        return send_error(connection, MHD_HTTP_NOT_FOUND,
                          "save version not found");
    }
    if (fd_matches_file(input, save_file)) {
        close(input);
        return send_ok(connection);
    }
    char backup_error[256] = {0};
    archive_save_version(save_file, filename, backup_error,
                         sizeof(backup_error));
    if (backup_error[0])
        fprintf(stderr, "crom: %s\n", backup_error);

    char temporary[CROM_PATH_MAX];
    written = snprintf(temporary, sizeof(temporary), "%s.tmp.XXXXXX",
                       save_file);
    if (written < 0 || (size_t)written >= sizeof(temporary))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    int fd = mkstemp(temporary);
    if (fd < 0) {
        close(input);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot create save file");
    }
    fchmod(fd, 0644);
    int failed = lseek(input, 0, SEEK_SET) < 0;
    if (!failed) {
        unsigned char buffer[65536];
        ssize_t amount;
        while ((amount = read(input, buffer, sizeof(buffer))) > 0) {
            ssize_t written = 0;
            while (written < amount) {
                ssize_t step = write(fd, buffer + written,
                                     (size_t)(amount - written));
                if (step <= 0) {
                    failed = 1;
                    break;
                }
                written += step;
            }
            if (failed)
                break;
        }
        if (amount < 0)
            failed = 1;
    }
    if (close(input) != 0)
        failed = 1;
    if (close(fd) != 0)
        failed = 1;
    if (failed || rename(temporary, save_file) != 0) {
        unlink(temporary);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot restore save version");
    }
    struct stat restored;
    long long size = 0;
    if (stat(save_file, &restored) == 0)
        size = (long long)restored.st_size;
    char error[512] = {0};
    if (db_add_save(&database, id, kind, filename, size, error,
                    sizeof(error)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot record save");
    prune_save_history(save_file, filename);
    return send_ok(connection);
}

static enum MHD_Result api_download_save(struct MHD_Connection *connection,
                                         long id, const char *kind_raw,
                                         const char *filename_raw)
{
    char kind[32];
    char filename[256];
    snprintf(kind, sizeof(kind), "%s", kind_raw);
    snprintf(filename, sizeof(filename), "%s", filename_raw);
    if (!valid_kind(kind) || !valid_save_filename(filename))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "invalid save");
    if (db_get_save(&database, id, kind, filename, NULL, NULL) != 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "save not found");
    if (query_truthy(connection, "versions"))
        return api_save_versions(connection, id, kind, filename);
    char path[CROM_PATH_MAX];
    if (save_path(id, kind, filename, path, sizeof(path)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot resolve save");
    const char *version_text = query_value(connection, "version");
    if (version_text && *version_text) {
        long long version = 0;
        char directory[CROM_PATH_MAX];
        if (!parse_version(version_text, &version) ||
            save_history_dir(path, directory, sizeof(directory)) != 0)
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "invalid save version");
        int written = snprintf(path, sizeof(path), "%s/%s.%lld", directory,
                               filename, version);
        if (written < 0 || (size_t)written >= sizeof(path))
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "invalid save version");
        struct stat info;
        if (stat(path, &info) != 0 || !S_ISREG(info.st_mode))
            return send_error(connection, MHD_HTTP_NOT_FOUND,
                              "save version not found");
    }
    char *disposition = content_disposition(filename, 1);
    enum MHD_Result result = serve_file(connection, path, "application/octet-stream",
                                        disposition, "private, no-store");
    free(disposition);
    return result;
}

/* Package a game's battery saves and save states so a backup is one
   download instead of one per file. History versions are intentionally left
   out; the current files are what a player wants to move. */
static enum MHD_Result api_saves_zip(struct MHD_Connection *connection, long id)
{
    if (!db_game_exists(&database, id))
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    char relative[CROM_PATH_MAX];
    char directory[CROM_PATH_MAX];
    snprintf(relative, sizeof(relative), "saves/%ld", id);
    if (make_path(database.state_dir, relative, directory, sizeof(directory)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot resolve saves");
    zip_entry_t *entries = NULL;
    char **paths = NULL;
    char **names = NULL;
    size_t count = 0;
    size_t capacity = 0;
    static const char *kinds[] = {"save", "state"};
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
        char kind_dir[CROM_PATH_MAX];
        int written = snprintf(kind_dir, sizeof(kind_dir), "%s/%s", directory,
                               kinds[k]);
        if (written < 0 || (size_t)written >= sizeof(kind_dir))
            continue;
        DIR *dir = opendir(kind_dir);
        if (!dir)
            continue;
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_name[0] == '.')
                continue;
            char path[CROM_PATH_MAX];
            written = snprintf(path, sizeof(path), "%s/%s", kind_dir,
                               entry->d_name);
            if (written < 0 || (size_t)written >= sizeof(path))
                continue;
            struct stat info;
            if (stat(path, &info) != 0 || !S_ISREG(info.st_mode))
                continue;
            if (count == capacity) {
                size_t next = capacity ? capacity * 2 : 8;
                zip_entry_t *grown = realloc(entries, next * sizeof(*entries));
                if (!grown)
                    break;
                entries = grown;
                char **grown_paths = realloc(paths, next * sizeof(*paths));
                if (!grown_paths)
                    break;
                paths = grown_paths;
                char **grown_names = realloc(names, next * sizeof(*names));
                if (!grown_names)
                    break;
                names = grown_names;
                capacity = next;
            }
            char zip_name[512];
            written = snprintf(zip_name, sizeof(zip_name), "%s/%s", kinds[k],
                               entry->d_name);
            if (written < 0 || (size_t)written >= sizeof(zip_name))
                continue;
            paths[count] = strdup(path);
            names[count] = strdup(zip_name);
            if (!paths[count] || !names[count]) {
                free(paths[count]);
                free(names[count]);
                break;
            }
            entries[count].path = paths[count];
            entries[count].name = names[count];
            ++count;
        }
        closedir(dir);
    }
    if (!count) {
        free(entries);
        free(paths);
        free(names);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "no saves");
    }
    char cache[CROM_PATH_MAX];
    char cache_relative[] = "cache";
    if (make_path(database.state_dir, cache_relative, cache, sizeof(cache)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot resolve the cache");
    mkdir_p(cache, NULL, 0);
    char output[CROM_PATH_MAX];
    int written = snprintf(output, sizeof(output), "%s/saves-%ld-%ld-%ld.zip",
                           cache, id, (long)time(NULL), (long)getpid());
    char error[512] = {0};
    int zipped = written > 0 && (size_t)written < sizeof(output)
        ? zip_create(output, entries, count, error, sizeof(error))
        : -1;
    for (size_t i = 0; i < count; ++i) {
        free(paths[i]);
        free(names[i]);
    }
    free(entries);
    free(paths);
    free(names);
    if (zipped != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot build the archive");
    char filename[128];
    snprintf(filename, sizeof(filename), "crom-saves-%ld.zip", id);
    char *disposition = content_disposition(filename, 1);
    enum MHD_Result queued = serve_file(connection, output, "application/zip",
                                        disposition, "private, no-store");
    free(disposition);
    unlink(output);
    return queued;
}

static enum MHD_Result api_delete_save(struct MHD_Connection *connection,
                                       long id, const char *kind_raw,
                                       const char *filename_raw)
{
    char kind[32];
    char filename[256];
    snprintf(kind, sizeof(kind), "%s", kind_raw);
    snprintf(filename, sizeof(filename), "%s", filename_raw);
    if (!valid_kind(kind) || !valid_save_filename(filename))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "invalid save");
    char error[512] = {0};
    if (db_remove_save(&database, id, kind, filename, error,
                       sizeof(error)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot remove save");
    char path[CROM_PATH_MAX];
    if (save_path(id, kind, filename, path, sizeof(path)) == 0) {
        unlink(path);
        clear_save_history(path, filename);
    }
    return send_ok(connection);
}

/* ---- libraries API --------------------------------------------------- */

static int config_path(char *out, size_t capacity)
{
    int written = snprintf(out, capacity, "%s/libraries.conf",
                           database.config_dir);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

static int save_libraries_config(char *error, size_t error_size)
{
    strbuf contents;
    sb_init(&contents);
    sb_puts(&contents, "# crom libraries: name<TAB>path\n");
    pthread_mutex_lock(&library_mutex);
    for (size_t i = 0; i < library_count; ++i)
        sb_printf(&contents, "%s\t%s\n", libraries[i].name, libraries[i].path);
    pthread_mutex_unlock(&library_mutex);
    char path[CROM_PATH_MAX];
    if (config_path(path, sizeof(path)) != 0 ||
        write_file_atomic(path, sb_cstr(&contents), contents.len) != 0) {
        sb_free(&contents);
        if (error && error_size)
            snprintf(error, error_size, "cannot write %s", path);
        return -1;
    }
    sb_free(&contents);
    return 0;
}

static int add_library_memory(long id, const char *name, const char *path,
                              char *error, size_t error_size)
{
    int result = 0;
    pthread_mutex_lock(&library_mutex);
    size_t index = 0;
    while (index < library_count && libraries[index].id != id)
        ++index;
    if (index < library_count) {
        /* Same id: make sure the cached name and path follow the database. */
        snprintf(libraries[index].name, sizeof(libraries[index].name), "%s",
                 name);
        snprintf(libraries[index].path, sizeof(libraries[index].path), "%s",
                 path);
    } else {
        for (size_t i = 0; i < library_count; ++i) {
            if (strcmp(libraries[i].name, name) == 0) {
                if (error && error_size)
                    snprintf(error, error_size, "library name already exists");
                result = -1;
                break;
            }
        }
        if (result == 0 && library_count >= CROM_MAX_LIBRARIES) {
            if (error && error_size)
                snprintf(error, error_size, "too many libraries");
            result = -1;
        }
        if (result == 0) {
            library_t *library = &libraries[library_count++];
            library->id = id;
            snprintf(library->name, sizeof(library->name), "%s", name);
            snprintf(library->path, sizeof(library->path), "%s", path);
        }
    }
    pthread_mutex_unlock(&library_mutex);
    return result;
}

/* Check the in-memory list before the database is touched, so a duplicate
   name or a full list cannot leave an orphan library row behind. A library
   already known by its path may be renamed, so it is always allowed. */
static int library_can_add(const char *name, const char *path, char *error,
                           size_t error_size)
{
    int result = 1;
    int known = 0;
    pthread_mutex_lock(&library_mutex);
    for (size_t i = 0; i < library_count; ++i)
        if (strcmp(libraries[i].path, path) == 0)
            known = 1;
    if (!known) {
        for (size_t i = 0; i < library_count; ++i) {
            if (strcmp(libraries[i].name, name) == 0) {
                if (error && error_size)
                    snprintf(error, error_size, "library name already exists");
                result = 0;
                break;
            }
        }
        if (result && library_count >= CROM_MAX_LIBRARIES) {
            if (error && error_size)
                snprintf(error, error_size, "too many libraries");
            result = 0;
        }
    }
    pthread_mutex_unlock(&library_mutex);
    return result;
}

static int add_library(const char *name, const char *path, int persist,
                       int scan_now, char *error, size_t error_size)
{
    if (!name || !*name || strlen(name) >= sizeof(libraries[0].name)) {
        if (error && error_size)
            snprintf(error, error_size, "invalid library name");
        return -1;
    }
    if (strchr(name, '\t') || strchr(name, '\n') || strchr(name, '\r')) {
        if (error && error_size)
            snprintf(error, error_size, "invalid library name");
        return -1;
    }
    char canonical[CROM_PATH_MAX];
    if (!realpath(path, canonical)) {
        if (error && error_size)
            snprintf(error, error_size, "cannot access %s: %s", path,
                     strerror(errno));
        return -1;
    }
    long id = 0;
    int created = 0;
    if (!library_can_add(name, canonical, error, error_size))
        return -1;
    if (db_sync_library(&database, name, canonical, &id, &created, error,
                        error_size) != 0)
        return -1;
    if (add_library_memory(id, name, canonical, error, error_size) != 0)
        return -1;
    if (persist && save_libraries_config(error, error_size) != 0)
        fprintf(stderr, "crom: %s\n", error ? error : "cannot save libraries");
    if (scan_now) {
        library_t library_entry;
        int have_library = library_copy(id, &library_entry);
        long games = 0;
        char message[512] = {0};
        if (have_library &&
            scan_one_library(&library_entry, 0, NULL, &games, NULL, NULL,
                             NULL, NULL, message, sizeof(message)) != 0)
            fprintf(stderr, "crom: initial scan failed: %s\n", message);
    }
    return 0;
}

static int load_libraries_config(void)
{
    char path[CROM_PATH_MAX];
    if (config_path(path, sizeof(path)) != 0)
        return -1;
    size_t size = 0;
    char *contents = read_file(path, &size);
    if (!contents)
        return 0;
    (void)size;
    char *save = NULL;
    for (char *line = strtok_r(contents, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        while (*line == ' ' || *line == '\t')
            ++line;
        size_t length = strlen(line);
        while (length && (line[length - 1] == '\r' || line[length - 1] == ' ' ||
                          line[length - 1] == '\t'))
            line[--length] = '\0';
        if (!*line || *line == '#')
            continue;
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = '\0';
        char error[512] = {0};
        if (add_library(line, tab + 1, 0, 0, error, sizeof(error)) != 0)
            fprintf(stderr, "crom: skipping library %s: %s\n", line, error);
    }
    free(contents);
    return 0;
}

static enum MHD_Result api_add_library(struct MHD_Connection *connection)
{
    const char *name = query_value(connection, "name");
    const char *path = query_value(connection, "path");
    if (!name || !path)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "name and path are required");
    char error[512] = {0};
    if (add_library(name, path, 1, 1, error, sizeof(error)) != 0)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          error[0] ? error : "cannot add library");
    return send_ok(connection);
}

static enum MHD_Result api_remove_library(struct MHD_Connection *connection,
                                          long id)
{
    /* Collect the games first: removing the library cascades them away and
       their saves and disc archives would otherwise be left behind. */
    long *game_ids = NULL;
    size_t game_count = 0;
    char error[512] = {0};
    if (db_library_game_ids(&database, id, &game_ids, &game_count, error,
                            sizeof(error)) != 0) {
        fprintf(stderr, "crom: %s\n", error[0] ? error : "cannot read games");
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot remove library");
    }
    size_t index = 0;
    int found = 0;
    pthread_mutex_lock(&library_mutex);
    for (size_t i = 0; i < library_count; ++i) {
        if (libraries[i].id == id) {
            index = i;
            found = 1;
            break;
        }
    }
    if (!found) {
        pthread_mutex_unlock(&library_mutex);
        free(game_ids);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "library not found");
    }
    for (size_t i = index + 1; i < library_count; ++i)
        libraries[i - 1] = libraries[i];
    --library_count;
    pthread_mutex_unlock(&library_mutex);
    if (db_remove_library(&database, id) != 0) {
        free(game_ids);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot remove library");
    }
    prune_game_files(game_ids, game_count);
    free(game_ids);
    if (save_libraries_config(error, sizeof(error)) != 0)
        fprintf(stderr, "crom: %s\n", error);
    return send_ok(connection);
}

static enum MHD_Result api_scan_start(struct MHD_Connection *connection,
                                      long only, int sort);

/* Maintenance: rebuild the index, drop cached disc archives, or start over. */
static enum MHD_Result api_reset(struct MHD_Connection *connection)
{
    const char *target = query_value(connection, "target");
    if (!target || !*target)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "target is required");
    char directory[CROM_PATH_MAX];
    char error[512] = {0};
    if (strcmp(target, "cache") == 0) {
        if (make_path(database.state_dir, "cache", directory,
                      sizeof(directory)) != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot locate the cache");
        rm_rf(directory);
        return send_ok(connection);
    }
    if (strcmp(target, "orphans") == 0) {
        if (make_path(database.state_dir, "saves/.orphaned", directory,
                      sizeof(directory)) != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot locate the orphaned saves");
        rm_rf(directory);
        return send_ok(connection);
    }
    if (strcmp(target, "index") == 0) {
        /* Forget the per-directory stamps so the next scan re-reads every
           file. Game rows, ids and user data are untouched. */
        pthread_mutex_lock(&scan_mutex);
        int cleared = db_clear_dir_stamps(&database);
        pthread_mutex_unlock(&scan_mutex);
        if (cleared != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot reset the index");
        if (query_truthy(connection, "background"))
            return api_scan_start(connection, 0, 0);
        long total = 0;
        if (scan_libraries(0, 0, NULL, &total, NULL, NULL, NULL, NULL, error,
                           sizeof(error), 1) != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              error[0] ? error : "scan failed");
        prune_orphans();
        strbuf body;
        sb_init(&body);
        sb_printf(&body, "{\"ok\":true,\"games\":%ld}", total);
        enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return queued;
    }
    if (strcmp(target, "db") == 0) {
        pthread_mutex_lock(&scan_mutex);
        int reset = db_reset(&database, error, sizeof(error));
        pthread_mutex_unlock(&scan_mutex);
        if (reset != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              error[0] ? error : "cannot reset database");
        /* Ids restart at 1, so old save folders must go with the rows. */
        if (make_path(database.state_dir, "saves", directory,
                      sizeof(directory)) == 0)
            rm_rf(directory);
        if (make_path(database.state_dir, "cache", directory,
                      sizeof(directory)) == 0)
            rm_rf(directory);
        if (query_truthy(connection, "background"))
            return api_scan_start(connection, 0, 0);
        long total = 0;
        if (scan_libraries(0, 0, NULL, &total, NULL, NULL, NULL, NULL, error,
                           sizeof(error), 1) != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              error[0] ? error : "scan failed");
        strbuf body;
        sb_init(&body);
        sb_printf(&body, "{\"ok\":true,\"games\":%ld}", total);
        enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return queued;
    }
    return send_error(connection, MHD_HTTP_BAD_REQUEST, "unknown target");
}

/* ---- background scans ------------------------------------------------ */

typedef struct {
    int running;
    int failed;
    long only_id;
    int sort;
    long games;
    long moved;
    long skipped;
    long added;
    long removed;
    time_t started;
    time_t finished;
    char error[512];
} scan_job_state;

static scan_job_state scan_job;
static pthread_mutex_t scan_job_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t scan_job_cond = PTHREAD_COND_INITIALIZER;
static pthread_t scan_job_thread;
static int scan_job_thread_started;
static volatile sig_atomic_t scan_job_cancel;

static void scan_job_progress(long games, void *user)
{
    (void)user;
    pthread_mutex_lock(&scan_job_mutex);
    scan_job.games = games;
    pthread_mutex_unlock(&scan_job_mutex);
}

static int scan_job_is_running(void)
{
    pthread_mutex_lock(&scan_job_mutex);
    int running = scan_job.running;
    pthread_mutex_unlock(&scan_job_mutex);
    return running;
}

static void *scan_job_main(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&scan_job_mutex);
    long only = scan_job.only_id;
    int sort = scan_job.sort;
    pthread_mutex_unlock(&scan_job_mutex);

    scan_progress progress = { &scan_job_cancel, scan_job_progress, NULL };
    long total = 0;
    long moved = 0;
    long skipped = 0;
    long added = 0;
    long removed = 0;
    char error[512] = {0};
    int result = scan_libraries(only, sort, &progress, &total, &moved,
                                &skipped, &added, &removed, error,
                                sizeof(error), 1);
    if (result == 0)
        prune_orphans();

    pthread_mutex_lock(&scan_job_mutex);
    scan_job.running = 0;
    scan_job.failed = result != 0;
    scan_job.games = total;
    scan_job.added = added;
    scan_job.removed = removed;
    scan_job.moved = moved;
    scan_job.skipped = skipped;
    scan_job.finished = time(NULL);
    if (result != 0)
        snprintf(scan_job.error, sizeof(scan_job.error), "%s",
                 error[0] ? error : "scan failed");
    pthread_cond_broadcast(&scan_job_cond);
    pthread_mutex_unlock(&scan_job_mutex);
    return NULL;
}

static enum MHD_Result api_scan_start(struct MHD_Connection *connection,
                                      long only, int sort)
{
    pthread_mutex_lock(&scan_job_mutex);
    if (scan_job.running) {
        pthread_mutex_unlock(&scan_job_mutex);
        return send_error(connection, MHD_HTTP_CONFLICT,
                          "a scan is already running");
    }
    scan_job.running = 1;
    scan_job.failed = 0;
    scan_job.error[0] = '\0';
    scan_job.only_id = only;
    scan_job.sort = sort;
    scan_job.games = 0;
    scan_job.moved = 0;
    scan_job.skipped = 0;
    scan_job.added = 0;
    scan_job.removed = 0;
    scan_job.started = time(NULL);
    scan_job.finished = 0;
    scan_job_cancel = 0;
    pthread_mutex_unlock(&scan_job_mutex);

    if (scan_job_thread_started) {
        pthread_join(scan_job_thread, NULL);
        scan_job_thread_started = 0;
    }
    if (pthread_create(&scan_job_thread, NULL, scan_job_main, NULL) != 0) {
        pthread_mutex_lock(&scan_job_mutex);
        scan_job.running = 0;
        pthread_mutex_unlock(&scan_job_mutex);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot start the scan");
    }
    scan_job_thread_started = 1;
    static const char started[] = "{\"ok\":true,\"started\":true}";
    return send_buffer(connection, MHD_HTTP_ACCEPTED,
                       "application/json; charset=utf-8", started,
                       sizeof(started) - 1);
}

static enum MHD_Result api_scan_status(struct MHD_Connection *connection)
{
    strbuf body;
    sb_init(&body);
    pthread_mutex_lock(&scan_job_mutex);
    sb_printf(&body,
              "{\"running\":%s,\"games\":%ld,\"moved\":%ld,"
              "\"skipped\":%ld,\"added\":%ld,\"removed\":%ld,"
              "\"started\":%lld,\"finished\":%lld",
              scan_job.running ? "true" : "false", scan_job.games,
              scan_job.moved, scan_job.skipped, scan_job.added,
              scan_job.removed, (long long)scan_job.started,
              (long long)scan_job.finished);
    if (scan_job.failed) {
        sb_puts(&body, ",\"error\":");
        sb_json_string(&body, scan_job.error);
    }
    pthread_mutex_unlock(&scan_job_mutex);
    sb_putc(&body, '}');
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

static enum MHD_Result api_scan_cancel(struct MHD_Connection *connection)
{
    pthread_mutex_lock(&scan_job_mutex);
    int running = scan_job.running;
    if (running)
        scan_job_cancel = 1;
    pthread_mutex_unlock(&scan_job_mutex);
    if (!running)
        return send_error(connection, MHD_HTTP_CONFLICT,
                          "no scan is running");
    return send_ok(connection);
}

/* Cancel a running scan and wait for it, so the database can be closed. */
static void stop_scan_job(void)
{
    pthread_mutex_lock(&scan_job_mutex);
    if (scan_job.running) {
        scan_job_cancel = 1;
        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += 10;
        while (scan_job.running) {
            if (pthread_cond_timedwait(&scan_job_cond, &scan_job_mutex,
                                       &deadline) != 0)
                break;
        }
    }
    pthread_mutex_unlock(&scan_job_mutex);
    if (scan_job_thread_started) {
        pthread_join(scan_job_thread, NULL);
        scan_job_thread_started = 0;
    }
}

/* The preview and the move result share one JSON shape so the web UI can
   render a plan without a second endpoint. */
static void append_organize_plan(strbuf *body, const organize_plan_t *plan)
{
    sb_puts(body, ",\"moves\":[");
    for (size_t i = 0; i < plan->move_count; ++i) {
        const organize_move_t *move = &plan->moves[i];
        const char *from = "";
        const char *to = "";
        size_t files = 0;
        for (size_t j = 0; j < move->pair_count; ++j) {
            if (move->pairs[j].optional)
                continue;
            if (!*from) {
                from = move->pairs[j].from;
                to = move->pairs[j].to;
            }
            ++files;
        }
        if (i)
            sb_putc(body, ',');
        sb_puts(body, "{\"kind\":");
        sb_json_string(body, move->kind ? move->kind : "file");
        sb_puts(body, ",\"platform\":");
        if (move->platform)
            sb_json_string(body, move->platform);
        else
            sb_puts(body, "null");
        sb_puts(body, ",\"from\":");
        sb_json_string(body, from);
        sb_puts(body, ",\"to\":");
        sb_json_string(body, to);
        sb_printf(body, ",\"files\":%zu}", files);
    }
    sb_puts(body, "],\"skips\":[");
    for (size_t i = 0; i < plan->skip_count; ++i) {
        if (i)
            sb_putc(body, ',');
        sb_puts(body, "{\"path\":");
        sb_json_string(body, plan->skips[i].path);
        sb_puts(body, ",\"reason\":");
        sb_json_string(body, plan->skips[i].reason);
        sb_putc(body, '}');
    }
    sb_putc(body, ']');
}

static enum MHD_Result api_scan(struct MHD_Connection *connection)
{
    long only = query_long(connection, "library", 0);
    int sort = query_truthy(connection, "sort");
    int dry_run = query_truthy(connection, "dry_run");
    if (dry_run) {
        if (only <= 0)
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "choose a library to organize");
        size_t count = 0;
        library_t *snapshot = library_snapshot(&count);
        if (count && !snapshot)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "out of memory");
        library_t library;
        int found = 0;
        for (size_t i = 0; i < count; ++i) {
            if (snapshot[i].id == only) {
                library = snapshot[i];
                found = 1;
                break;
            }
        }
        free(snapshot);
        if (!found)
            return send_error(connection, MHD_HTTP_NOT_FOUND,
                              "library not found");
        organize_plan_t plan;
        organize_plan_init(&plan);
        long moved = 0;
        long skipped = 0;
        char error[512] = {0};
        pthread_mutex_lock(&scan_mutex);
        int result = organize_library(library.path, 1, &plan, &moved, &skipped,
                                      error, sizeof(error));
        pthread_mutex_unlock(&scan_mutex);
        if (result != 0) {
            organize_plan_free(&plan);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              error[0] ? error : "cannot organize the library");
        }
        strbuf body;
        sb_init(&body);
        sb_printf(&body,
                  "{\"ok\":true,\"dryRun\":true,\"moved\":%ld,\"skipped\":%ld",
                  moved, skipped);
        append_organize_plan(&body, &plan);
        sb_putc(&body, '}');
        organize_plan_free(&plan);
        enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return queued;
    }
    if (query_truthy(connection, "background"))
        return api_scan_start(connection, only, sort);
    long total = 0;
    long moved = 0;
    long skipped = 0;
    char error[512] = {0};
    int result = scan_libraries(only, sort, NULL, &total, &moved, &skipped,
                                NULL, NULL, error, sizeof(error), 1);
    if (result == 0)
        prune_orphans();
    strbuf body;
    sb_init(&body);
    sb_printf(&body, "{\"ok\":%s,\"games\":%ld", result == 0 ? "true" : "false",
              total);
    if (sort)
        sb_printf(&body, ",\"moved\":%ld,\"skipped\":%ld", moved, skipped);
    if (result != 0) {
        sb_puts(&body, ",\"error\":");
        sb_json_string(&body, error);
    }
    sb_putc(&body, '}');
    enum MHD_Result queued = send_json(
        connection, result == 0 ? MHD_HTTP_OK : MHD_HTTP_INTERNAL_SERVER_ERROR,
        &body);
    sb_free(&body);
    return queued;
}

/* ---- config API ------------------------------------------------------ */

static int emulator_available(void)
{
    char path[CROM_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/emulatorjs/loader.js",
                           web_root_canonical);
    return written > 0 && (size_t)written < sizeof(path) && access(path, R_OK) == 0;
}

static enum MHD_Result api_config(struct MHD_Connection *connection)
{
    strbuf body;
    sb_init(&body);
    sb_printf(&body,
              "{\"version\":\"%s\",\"schema\":%d,\"emulatorjs\":%s,"
              "\"auth\":%s,\"writes\":%s}",
              CROM_VERSION, db_schema_version(&database),
              emulator_available() ? "true" : "false",
              authentication.enabled ? "true" : "false",
              writes_allowed(connection) ? "true" : "false");
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

/* ---- uploads --------------------------------------------------------- */

static int platform_directory(library_t *library, const char *slug, char *out,
                              size_t capacity, char *error, size_t error_size)
{
    const char *base = strrchr(library->path, '/');
    base = base ? base + 1 : library->path;
    const char *root_platform = platform_slug_for_dir(base);
    if (root_platform && strcmp(root_platform, slug) == 0) {
        int written = snprintf(out, capacity, "%s", library->path);
        return written >= 0 && (size_t)written < capacity ? 0 : -1;
    }
    DIR *directory = opendir(library->path);
    if (directory) {
        struct dirent *entry;
        while ((entry = readdir(directory)) != NULL) {
            if (entry->d_name[0] == '.')
                continue;
            const char *candidate_slug = platform_slug_for_dir(entry->d_name);
            if (!candidate_slug || strcmp(candidate_slug, slug) != 0)
                continue;
            char candidate[CROM_PATH_MAX];
            int written = snprintf(candidate, sizeof(candidate), "%s/%s",
                                   library->path, entry->d_name);
            struct stat info;
            if (written > 0 && (size_t)written < sizeof(candidate) &&
                stat(candidate, &info) == 0 && S_ISDIR(info.st_mode)) {
                closedir(directory);
                written = snprintf(out, capacity, "%s", candidate);
                return written >= 0 && (size_t)written < capacity ? 0 : -1;
            }
        }
        closedir(directory);
    }
    int written = snprintf(out, capacity, "%s/%s", library->path, slug);
    if (written < 0 || (size_t)written >= capacity)
        return -1;
    if (mkdir_p(out, error, error_size) != 0)
        return -1;
    return 0;
}

static enum MHD_Result finish_upload(struct MHD_Connection *connection,
                                     struct request_state *state);

static enum MHD_Result begin_bios_upload(struct MHD_Connection *connection,
                                         struct request_state *state)
{
    const char *platform = query_value(connection, "platform");
    const bios_platform_t *spec = bios_spec(platform);
    if (!spec)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "this platform does not use a BIOS file");
    const char *raw_filename = query_value(connection, "filename");
    if (!raw_filename || !*raw_filename)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "a filename is required");
    char filename[256];
    sanitize_filename(raw_filename, filename, sizeof(filename));
    const char *canonical = NULL;
    for (size_t i = 0; spec->names[i]; ++i) {
        if (strcasecmp(spec->names[i], filename) == 0) {
            canonical = spec->names[i];
            break;
        }
    }
    if (!canonical) {
        char accepted[256] = {0};
        for (size_t i = 0; spec->names[i]; ++i) {
            size_t used = strlen(accepted);
            if (used && used + 2 < sizeof(accepted))
                strncat(accepted, ", ", sizeof(accepted) - used - 1);
            used = strlen(accepted);
            strncat(accepted, spec->names[i], sizeof(accepted) - used - 1);
        }
        char message[512];
        snprintf(message, sizeof(message), "filename must be one of: %s",
                 accepted);
        return send_error(connection, MHD_HTTP_BAD_REQUEST, message);
    }
    long library_id = query_long(connection, "library", 0);
    library_t library_entry;
    library_t *library = NULL;
    if (library_id ? library_copy(library_id, &library_entry)
                   : library_only(&library_entry))
        library = &library_entry;
    if (!library)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "library is ambiguous; choose one");

    char relative[CROM_PATH_MAX];
    int written = snprintf(relative, sizeof(relative), "bios/%s", spec->slug);
    if (written < 0 || (size_t)written >= sizeof(relative))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    char directory[CROM_PATH_MAX];
    if (make_path(library->path, relative, directory, sizeof(directory)) != 0)
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    char error[512] = {0};
    if (mkdir_p(directory, error, sizeof(error)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot create BIOS directory");
    char destination[CROM_PATH_MAX];
    written = snprintf(destination, sizeof(destination), "%s/%s", directory,
                       canonical);
    if (written < 0 || (size_t)written >= sizeof(destination))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    char temporary[CROM_PATH_MAX];
    written = snprintf(temporary, sizeof(temporary), "%s/.crom-upload-XXXXXX",
                       directory);
    if (written < 0 || (size_t)written >= sizeof(temporary))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    int fd = mkstemp(temporary);
    if (fd < 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot create BIOS upload file");
    fchmod(fd, 0644);
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        unlink(temporary);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot open BIOS upload file");
    }
    state->kind = REQUEST_BIOS_UPLOAD;
    state->file = file;
    state->library_id = library->id;
    state->overwrite = 1;
    snprintf(state->bios_platform, sizeof(state->bios_platform), "%s",
             spec->slug);
    snprintf(state->bios_filename, sizeof(state->bios_filename), "%s",
             canonical);
    snprintf(state->temporary, sizeof(state->temporary), "%s", temporary);
    snprintf(state->destination, sizeof(state->destination), "%s", destination);
    return MHD_YES;
}

static enum MHD_Result begin_rom_upload(struct MHD_Connection *connection,
                                        struct request_state *state)
{
    const char *platform = query_value(connection, "platform");
    const char *raw_filename = query_value(connection, "filename");
    if (!platform || !platform_valid(platform))
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "a valid platform is required");
    if (!raw_filename || !*raw_filename)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "a filename is required");
    long library_id = query_long(connection, "library", 0);
    library_t library_entry;
    library_t *library = NULL;
    if (library_id ? library_copy(library_id, &library_entry)
                   : library_only(&library_entry))
        library = &library_entry;
    if (!library)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "library is ambiguous; choose one");
    char filename[256];
    sanitize_filename(raw_filename, filename, sizeof(filename));
    if (!filename[0])
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "invalid filename");
    char directory[CROM_PATH_MAX];
    char error[512] = {0};
    if (platform_directory(library, platform, directory, sizeof(directory),
                           error, sizeof(error)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot create platform directory");
    char destination[CROM_PATH_MAX];
    int written = snprintf(destination, sizeof(destination), "%s/%s", directory,
                           filename);
    if (written < 0 || (size_t)written >= sizeof(destination))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    int overwrite = query_truthy(connection, "overwrite");
    if (!overwrite && access(destination, F_OK) == 0)
        return send_error(connection, MHD_HTTP_CONFLICT, "file already exists");
    char temporary[CROM_PATH_MAX];
    written = snprintf(temporary, sizeof(temporary), "%s/.crom-upload-XXXXXX",
                       directory);
    if (written < 0 || (size_t)written >= sizeof(temporary))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    int fd = mkstemp(temporary);
    if (fd < 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot create upload file");
    fchmod(fd, 0644);
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        unlink(temporary);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot open upload file");
    }
    state->kind = REQUEST_ROM_UPLOAD;
    state->file = file;
    state->library_id = library->id;
    state->overwrite = overwrite;
    snprintf(state->temporary, sizeof(state->temporary), "%s", temporary);
    snprintf(state->destination, sizeof(state->destination), "%s", destination);
    return MHD_YES;
}

static enum MHD_Result begin_save_upload(struct MHD_Connection *connection,
                                         struct request_state *state, long id)
{
    if (!db_game_exists(&database, id))
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    const char *raw_kind = query_value(connection, "kind");
    const char *raw_filename = query_value(connection, "filename");
    char kind[16] = "save";
    if (raw_kind && *raw_kind) {
        snprintf(kind, sizeof(kind), "%s", raw_kind);
        if (!valid_kind(kind))
            return send_error(connection, MHD_HTTP_BAD_REQUEST, "invalid kind");
    }
    if (!raw_filename || !*raw_filename)
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "a filename is required");
    char filename[256];
    sanitize_filename(raw_filename, filename, sizeof(filename));
    if (!filename[0])
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "invalid filename");
    char relative[CROM_PATH_MAX];
    int written = snprintf(relative, sizeof(relative), "saves/%ld/%s", id, kind);
    if (written < 0 || (size_t)written >= sizeof(relative))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    char directory[CROM_PATH_MAX];
    if (make_path(database.state_dir, relative, directory,
                  sizeof(directory)) != 0)
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    char error[512] = {0};
    if (mkdir_p(directory, error, sizeof(error)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot create save directory");
    char destination[CROM_PATH_MAX];
    written = snprintf(destination, sizeof(destination), "%s/%s", directory,
                       filename);
    if (written < 0 || (size_t)written >= sizeof(destination))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    char temporary[CROM_PATH_MAX];
    written = snprintf(temporary, sizeof(temporary), "%s/.crom-upload-XXXXXX",
                       directory);
    if (written < 0 || (size_t)written >= sizeof(temporary))
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    int fd = mkstemp(temporary);
    if (fd < 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot create save file");
    fchmod(fd, 0644);
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        unlink(temporary);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot open save file");
    }
    state->kind = REQUEST_SAVE_UPLOAD;
    state->file = file;
    state->game_id = id;
    state->overwrite = 1;
    snprintf(state->save_kind, sizeof(state->save_kind), "%s", kind);
    snprintf(state->save_filename, sizeof(state->save_filename), "%s", filename);
    const char *core = query_value(connection, "core");
    snprintf(state->save_core, sizeof(state->save_core), "%s",
             core && *core ? core : "");
    snprintf(state->temporary, sizeof(state->temporary), "%s", temporary);
    snprintf(state->destination, sizeof(state->destination), "%s", destination);
    return MHD_YES;
}

static int art_extension(const char *raw, char *out, size_t capacity)
{
    const char *value = raw ? raw : "";
    const char *dot = strrchr(value, '.');
    if (dot)
        value = dot + 1;
    char extension[16];
    if (!*value || strlen(value) >= sizeof(extension))
        return -1;
    snprintf(extension, sizeof(extension), "%s", value);
    for (char *p = extension; *p; ++p)
        *p = (char)tolower((unsigned char)*p);
    if (strcmp(extension, "png") != 0 && strcmp(extension, "jpg") != 0 &&
        strcmp(extension, "jpeg") != 0 && strcmp(extension, "webp") != 0 &&
        strcmp(extension, "gif") != 0)
        return -1;
    snprintf(out, capacity, "%s", extension);
    return 0;
}

/* Return the extension implied by the file signature, or NULL when the file
   is not one of the image types crom accepts. */
static const char *image_signature_extension(const char *path)
{
    unsigned char header[12];
    FILE *file = fopen(path, "rb");
    if (!file)
        return NULL;
    size_t read = fread(header, 1, sizeof(header), file);
    fclose(file);
    if (read >= 8 && memcmp(header, "\x89PNG\r\n\x1a\n", 8) == 0)
        return "png";
    if (read >= 3 && header[0] == 0xFF && header[1] == 0xD8 &&
        header[2] == 0xFF)
        return "jpg";
    if (read >= 6 && (memcmp(header, "GIF87a", 6) == 0 ||
                      memcmp(header, "GIF89a", 6) == 0))
        return "gif";
    if (read >= 12 && memcmp(header, "RIFF", 4) == 0 &&
        memcmp(header + 8, "WEBP", 4) == 0)
        return "webp";
    return NULL;
}

static enum MHD_Result begin_art_upload(struct MHD_Connection *connection,
                                        struct request_state *state, long id)
{
    game_t game;
    char error[512] = {0};
    int result = db_get_game(&database, id, &game, error, sizeof(error));
    if (result == 1) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "game not found");
    }
    if (result != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot read game");
    }
    library_t library_entry;
    library_t *library =
        library_copy(game.library_id, &library_entry) ? &library_entry : NULL;
    if (!library) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_NOT_FOUND, "library not found");
    }
    const char *kind = query_value(connection, "kind");
    if (!kind || !*kind)
        kind = "box";
    const char *media = gamelist_media_dir(kind);
    if (!media) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_BAD_REQUEST,
                          "invalid artwork kind");
    }
    char extension[16] = "png";
    const char *raw_ext = query_value(connection, "ext");
    if (raw_ext && *raw_ext) {
        if (art_extension(raw_ext, extension, sizeof(extension)) != 0) {
            game_free(&game);
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "unsupported image type");
        }
    } else {
        const char *raw_name = query_value(connection, "filename");
        if (raw_name && *raw_name &&
            art_extension(raw_name, extension, sizeof(extension)) != 0) {
            game_free(&game);
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "unsupported image type");
        }
    }

    char relative_dir[CROM_PATH_MAX];
    snprintf(relative_dir, sizeof(relative_dir), "%s", game.path);
    char *slash = strrchr(relative_dir, '/');
    if (slash)
        *slash = '\0';
    else
        relative_dir[0] = '\0';

    char stem[256];
    snprintf(stem, sizeof(stem), "%s", game.filename);
    char *dot = strrchr(stem, '.');
    if (dot)
        *dot = '\0';
    char safe_stem[256];
    sanitize_filename(stem, safe_stem, sizeof(safe_stem));

    char media_relative[CROM_PATH_MAX];
    if (relative_dir[0])
        snprintf(media_relative, sizeof(media_relative),
                 "%s/media/%s", relative_dir, media);
    else
        snprintf(media_relative, sizeof(media_relative), "media/%s", media);
    char directory[CROM_PATH_MAX];
    if (make_path(library->path, media_relative, directory,
                  sizeof(directory)) != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    }
    if (mkdir_p(directory, error, sizeof(error)) != 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot create art directory");
    }

    char relative[CROM_PATH_MAX];
    int written = snprintf(relative, sizeof(relative), "%s/%s.%s",
                           media_relative, safe_stem, extension);
    if (written < 0 || (size_t)written >= sizeof(relative)) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    }
    char destination[CROM_PATH_MAX];
    written = snprintf(destination, sizeof(destination), "%s/%s", directory,
                       safe_stem);
    if (written < 0 ||
        (size_t)written + strlen(extension) + 2 >= sizeof(destination)) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    }
    snprintf(destination + written, sizeof(destination) - (size_t)written,
             ".%s", extension);

    char temporary[CROM_PATH_MAX];
    written = snprintf(temporary, sizeof(temporary), "%s/.crom-upload-XXXXXX",
                       directory);
    if (written < 0 || (size_t)written >= sizeof(temporary)) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "path too long");
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot create artwork file");
    }
    fchmod(fd, 0644);
    FILE *file = fdopen(fd, "wb");
    if (!file) {
        close(fd);
        unlink(temporary);
        game_free(&game);
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot open artwork file");
    }
    state->kind = REQUEST_ART_UPLOAD;
    state->file = file;
    state->game_id = id;
    state->overwrite = 1;
    snprintf(state->art_kind, sizeof(state->art_kind), "%s", kind);
    snprintf(state->art_relative, sizeof(state->art_relative), "%s",
             relative);
    snprintf(state->temporary, sizeof(state->temporary), "%s", temporary);
    snprintf(state->destination, sizeof(state->destination), "%s",
             destination);
    game_free(&game);
    return MHD_YES;
}

static enum MHD_Result finish_upload(struct MHD_Connection *connection,
                                     struct request_state *state)
{
    if (state->file) {
        fflush(state->file);
        fsync(fileno(state->file));
        fclose(state->file);
        state->file = NULL;
    }
    if (state->failed) {
        unlink(state->temporary);
        return send_error(connection,
                          state->too_large ? MHD_HTTP_CONTENT_TOO_LARGE
                                           : MHD_HTTP_INTERNAL_SERVER_ERROR,
                          state->error[0] ? state->error : "upload failed");
    }
    if (state->size == 0) {
        unlink(state->temporary);
        return send_error(connection, MHD_HTTP_BAD_REQUEST, "empty upload");
    }
    if (state->kind == REQUEST_ROM_UPLOAD) {
        if (!state->overwrite && access(state->destination, F_OK) == 0) {
            unlink(state->temporary);
            return send_error(connection, MHD_HTTP_CONFLICT,
                              "file already exists");
        }
        if (rename(state->temporary, state->destination) != 0) {
            unlink(state->temporary);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot finish upload");
        }
        library_t library_entry;
        int have_library = library_copy(state->library_id, &library_entry);
        long games = 0;
        char error[512] = {0};
        int scanned = 0;
        if (have_library &&
            scan_one_library(&library_entry, 0, NULL, &games, NULL, NULL,
                             NULL, NULL, error, sizeof(error)) == 0)
            scanned = 1;
        strbuf body;
        sb_init(&body);
        sb_printf(&body, "{\"ok\":true,\"scanned\":%s,\"games\":%ld",
                  scanned ? "true" : "false", games);
        if (!scanned && error[0]) {
            sb_puts(&body, ",\"error\":");
            sb_json_string(&body, error);
        }
        sb_putc(&body, '}');
        enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return queued;
    }
    if (state->kind == REQUEST_ART_UPLOAD) {
        const char *detected = image_signature_extension(state->temporary);
        if (!detected) {
            unlink(state->temporary);
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "file is not a PNG, JPEG, GIF or WebP image");
        }
        const char *extension = strrchr(state->destination, '.');
        extension = extension ? extension + 1 : "";
        int matches = strcasecmp(detected, extension) == 0 ||
                      (strcmp(detected, "jpg") == 0 &&
                       strcasecmp(extension, "jpeg") == 0);
        if (!matches) {
            unlink(state->temporary);
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "image content does not match its extension");
        }
        struct stat previous;
        int existed = stat(state->destination, &previous) == 0;
        if (rename(state->temporary, state->destination) != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot finish artwork upload");
        game_t game;
        char error[512] = {0};
        int result = db_get_game(&database, state->game_id, &game, error,
                                 sizeof(error));
        if (result != 0) {
            game_free(&game);
            /* The row could not be updated, so a freshly created image would
               never be referenced; remove it instead of leaving it behind. */
            if (!existed)
                unlink(state->destination);
            return send_error(connection, MHD_HTTP_NOT_FOUND,
                              "game not found");
        }
        char **target = &game.box_art;
        if (strcmp(state->art_kind, "screenshot") == 0)
            target = &game.screenshot;
        else if (strcmp(state->art_kind, "marquee") == 0)
            target = &game.marquee;
        else if (strcmp(state->art_kind, "fanart") == 0)
            target = &game.fanart;
        free(*target);
        *target = strdup(state->art_relative);
        if (!*target) {
            game_free(&game);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "out of memory");
        }
        library_t library_entry;
        library_t *library =
            library_copy(game.library_id, &library_entry) ? &library_entry
                                                          : NULL;
        pthread_mutex_lock(&scan_mutex);
        result = db_update_metadata(&database, state->game_id, &game, error,
                                    sizeof(error));
        if (result == 0 && library &&
            gamelist_write_game(library->path, &game, error,
                                sizeof(error)) != 0)
            fprintf(stderr, "crom: cannot write gamelist for %s: %s\n",
                    game.filename, error[0] ? error : "unknown error");
        pthread_mutex_unlock(&scan_mutex);
        if (result != 0) {
            game_free(&game);
            if (!existed)
                unlink(state->destination);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              error[0] ? error : "cannot update artwork");
        }
        strbuf body;
        sb_init(&body);
        sb_puts(&body, "{\"ok\":true,\"art\":{\"kind\":");
        sb_json_string(&body, state->art_kind);
        sb_puts(&body, ",\"path\":");
        sb_json_string(&body, state->art_relative);
        sb_puts(&body, "}}");
        game_free(&game);
        enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return queued;
    }
    if (state->kind == REQUEST_BIOS_UPLOAD) {
        if (rename(state->temporary, state->destination) != 0)
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot finish BIOS upload");
        strbuf body;
        sb_init(&body);
        sb_puts(&body, "{\"ok\":true,\"bios\":{\"platform\":");
        sb_json_string(&body, state->bios_platform);
        sb_puts(&body, ",\"filename\":");
        sb_json_string(&body, state->bios_filename);
        sb_puts(&body, "}}");
        enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return queued;
    }
    if (access(state->destination, F_OK) == 0 &&
        !files_equal(state->temporary, state->destination)) {
        char backup_error[256] = {0};
        archive_save_version(state->destination, state->save_filename,
                             backup_error, sizeof(backup_error));
        if (backup_error[0])
            fprintf(stderr, "crom: %s\n", backup_error);
    }
    if (rename(state->temporary, state->destination) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          "cannot finish save upload");
    struct stat info;
    long long size = 0;
    if (stat(state->destination, &info) == 0)
        size = (long long)info.st_size;
    char error[512] = {0};
    if (db_add_save(&database, state->game_id, state->save_kind,
                    state->save_filename, size, error, sizeof(error)) != 0)
        return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                          error[0] ? error : "cannot record save");
    if (strcmp(state->save_kind, "state") == 0 &&
        db_set_save_core(&database, state->game_id, state->save_kind,
                         state->save_filename, state->save_core) != 0)
        fprintf(stderr, "crom: cannot record state core for %s\n",
                state->save_filename);
    strbuf body;
    sb_init(&body);
    sb_puts(&body, "{\"ok\":true,\"save\":{\"kind\":");
    sb_json_string(&body, state->save_kind);
    sb_puts(&body, ",\"filename\":");
    sb_json_string(&body, state->save_filename);
    sb_printf(&body, ",\"size\":%lld}}", size);
    enum MHD_Result queued = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return queued;
}

/* ---- routing --------------------------------------------------------- */

static enum request_kind upload_route_kind(const char *method, const char *url,
                                           long *game_id)
{
    *game_id = 0;
    if (strcmp(method, "POST") != 0)
        return REQUEST_NORMAL;
    if (strcmp(url, "/api/upload") == 0)
        return REQUEST_ROM_UPLOAD;
    if (strcmp(url, "/api/bios") == 0)
        return REQUEST_BIOS_UPLOAD;
    const char *rest = NULL;
    if (parse_path_id(url, "/api/games/", game_id, &rest)) {
        if (strcmp(rest, "/saves") == 0)
            return REQUEST_SAVE_UPLOAD;
        if (strcmp(rest, "/art") == 0)
            return REQUEST_ART_UPLOAD;
    }
    return REQUEST_NORMAL;
}

static enum MHD_Result api_health(struct MHD_Connection *connection)
{
    strbuf body;
    sb_init(&body);
    sb_printf(&body,
              "{\"ok\":true,\"name\":\"crom\",\"version\":\"%s\","
              "\"schema\":%d",
              CROM_VERSION, db_schema_version(&database));
    /* Counts and sizes are only exposed to loopback clients or an
       authenticated request, never to an anonymous remote one. */
    if (writes_allowed(connection)) {
        long games = 0;
        long long last_scan = 0;
        struct stat info;
        long long bytes = 0;
        db_game_count(&database, &games);
        db_last_scan(&database, &last_scan);
        if (stat(database.db_path, &info) == 0)
            bytes = (long long)info.st_size;
        sb_printf(&body, ",\"games\":%ld,\"libraries\":%zu,"
                  "\"lastScan\":%lld,\"dbBytes\":%lld",
                  games, library_total(), last_scan, bytes);
    }
    sb_putc(&body, '}');
    enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
    sb_free(&body);
    return result;
}

static enum MHD_Result route_get(struct MHD_Connection *connection,
                                 const char *url)
{
    if (strcmp(url, "/api/health") == 0)
        return api_health(connection);
    if (strcmp(url, "/api/scan") == 0)
        return api_scan_status(connection);
    if (strcmp(url, "/api/config") == 0)
        return api_config(connection);
    if (strcmp(url, "/api/bios") == 0)
        return api_bios_list(connection);
    if (strcmp(url, "/api/libraries") == 0) {
        strbuf body;
        sb_init(&body);
        char error[512] = {0};
        if (db_libraries_json(&database, &body, error, sizeof(error)) != 0) {
            sb_free(&body);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot read libraries");
        }
        enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return result;
    }
    if (strcmp(url, "/api/platforms") == 0) {
        strbuf body;
        sb_init(&body);
        char error[512] = {0};
        if (db_platforms_json(&database, &body, error, sizeof(error)) != 0) {
            sb_free(&body);
            return send_error(connection, MHD_HTTP_INTERNAL_SERVER_ERROR,
                              "cannot read platforms");
        }
        enum MHD_Result result = send_json(connection, MHD_HTTP_OK, &body);
        sb_free(&body);
        return result;
    }
    if (strcmp(url, "/api/games") == 0)
        return api_games(connection);
    long id = 0;
    const char *rest = NULL;
    if (parse_path_id(url, "/api/games/", &id, &rest)) {
        if (!*rest)
            return api_game_detail(connection, id);
        if (strcmp(rest, "/rom") == 0)
            return api_game_file(connection, id, "rom");
        if (strncmp(rest, "/bios", 5) == 0 &&
            (rest[5] == '\0' || rest[5] == '/')) {
            const char *bios_name = rest[5] == '/' ? rest + 6 : NULL;
            return api_game_bios(connection, id, bios_name);
        }
        if (strcmp(rest, "/art") == 0)
            return api_game_file(connection, id, "art");
        if (strcmp(rest, "/video") == 0)
            return api_game_file(connection, id, "video");
        if (strcmp(rest, "/core") == 0)
            return api_get_game_core(connection, id);
        if (strcmp(rest, "/discs") == 0)
            return api_game_discs(connection, id);
        if (strcmp(rest, "/discset") == 0)
            return api_game_discset(connection, id);
        if (strcmp(rest, "/saves") == 0)
            return api_list_saves(connection, id);
        if (strcmp(rest, "/saves.zip") == 0)
            return api_saves_zip(connection, id);
        if (strncmp(rest, "/saves/", 7) == 0) {
            const char *kind = rest + 7;
            const char *slash = strchr(kind, '/');
            if (!slash)
                return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
            char filename[512];
            snprintf(filename, sizeof(filename), "%s", slash + 1);
            char kind_copy[32];
            size_t length = (size_t)(slash - kind);
            if (length >= sizeof(kind_copy))
                return send_error(connection, MHD_HTTP_BAD_REQUEST,
                                  "invalid save");
            memcpy(kind_copy, kind, length);
            kind_copy[length] = '\0';
            return api_download_save(connection, id, kind_copy, filename);
        }
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    }
    if (strncmp(url, "/api/", 5) == 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    return serve_static(connection, url);
}

static enum MHD_Result route_post(struct MHD_Connection *connection,
                                  const char *url)
{
    if (!writes_allowed(connection))
        return send_error(connection, MHD_HTTP_FORBIDDEN,
                          "writes are restricted to the server machine");
    if (!write_origin_allowed(connection))
        return send_error(connection, MHD_HTTP_FORBIDDEN,
                          "cross-origin writes are not allowed");
    if (strcmp(url, "/api/scan") == 0)
        return api_scan(connection);
    if (strcmp(url, "/api/scan/cancel") == 0)
        return api_scan_cancel(connection);
    if (strcmp(url, "/api/games/bulk-user") == 0)
        return api_bulk_user(connection);
    if (strcmp(url, "/api/reset") == 0)
        return api_reset(connection);
    if (strcmp(url, "/api/libraries") == 0)
        return api_add_library(connection);
    if (strcmp(url, "/api/remove-library") == 0) {
        long id = query_long(connection, "id", 0);
        if (id <= 0)
            return send_error(connection, MHD_HTTP_BAD_REQUEST, "id required");
        return api_remove_library(connection, id);
    }
    long id = 0;
    const char *rest = NULL;
    if (parse_path_id(url, "/api/games/", &id, &rest)) {
        if (strcmp(rest, "/metadata") == 0)
            return api_update_metadata(connection, id);
        if (strcmp(rest, "/user") == 0)
            return api_update_user(connection, id);
        if (strcmp(rest, "/core") == 0)
            return api_set_game_core(connection, id);
        if (strcmp(rest, "/saves") == 0)
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "save upload must be a raw body");
        if (strncmp(rest, "/saves/", 7) == 0) {
            const char *kind = rest + 7;
            const char *slash = strchr(kind, '/');
            if (!slash)
                return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
            char kind_copy[32];
            size_t length = (size_t)(slash - kind);
            if (length >= sizeof(kind_copy))
                return send_error(connection, MHD_HTTP_BAD_REQUEST,
                                  "invalid save");
            memcpy(kind_copy, kind, length);
            kind_copy[length] = '\0';
            const char *restore = query_value(connection, "restore");
            if (!restore)
                return send_error(connection, MHD_HTTP_BAD_REQUEST,
                                  "a version is required");
            return api_restore_save(connection, id, kind_copy, slash + 1,
                                    restore);
        }
        if (strcmp(rest, "/art") == 0)
            return send_error(connection, MHD_HTTP_BAD_REQUEST,
                              "artwork upload must be a raw body");
    }
    if (strncmp(url, "/api/", 5) == 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    return send_error(connection, MHD_HTTP_METHOD_NOT_ALLOWED,
                      "method not allowed");
}

static enum MHD_Result route_delete(struct MHD_Connection *connection,
                                    const char *url)
{
    if (!writes_allowed(connection))
        return send_error(connection, MHD_HTTP_FORBIDDEN,
                          "writes are restricted to the server machine");
    if (!write_origin_allowed(connection))
        return send_error(connection, MHD_HTTP_FORBIDDEN,
                          "cross-origin writes are not allowed");
    if (strcmp(url, "/api/bios") == 0)
        return api_bios_delete(connection);
    long id = 0;
    const char *rest = NULL;
    if (parse_path_id(url, "/api/games/", &id, &rest) &&
        strncmp(rest, "/saves/", 7) == 0) {
        const char *kind = rest + 7;
        const char *slash = strchr(kind, '/');
        if (!slash)
            return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
        char kind_copy[32];
        size_t length = (size_t)(slash - kind);
        if (length >= sizeof(kind_copy))
            return send_error(connection, MHD_HTTP_BAD_REQUEST, "invalid save");
        memcpy(kind_copy, kind, length);
        kind_copy[length] = '\0';
        return api_delete_save(connection, id, kind_copy, slash + 1);
    }
    if (parse_path_id(url, "/api/libraries/", &id, &rest) && !*rest)
        return api_remove_library(connection, id);
    if (strncmp(url, "/api/", 5) == 0)
        return send_error(connection, MHD_HTTP_NOT_FOUND, "not found");
    return send_error(connection, MHD_HTTP_METHOD_NOT_ALLOWED,
                      "method not allowed");
}

static enum MHD_Result route_request(struct MHD_Connection *connection,
                                     const char *method, const char *url)
{
    if (strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0)
        return route_get(connection, url);
    if (strcmp(method, "POST") == 0)
        return route_post(connection, url);
    if (strcmp(method, "DELETE") == 0)
        return route_delete(connection, url);
    return send_error(connection, MHD_HTTP_METHOD_NOT_ALLOWED,
                      "method not allowed");
}

/* ---- libmicrohttpd callbacks ---------------------------------------- */

static const char *versioned_url(const char *url, char *buffer, size_t capacity)
{
    if (strncmp(url, "/api/v1/", 8) == 0) {
        int written = snprintf(buffer, capacity, "/api/%s", url + 8);
        if (written > 0 && (size_t)written < capacity)
            return buffer;
    }
    return url;
}

static enum MHD_Result access_handler(void *cls,
                                      struct MHD_Connection *connection,
                                      const char *url, const char *method,
                                      const char *version,
                                      const char *upload_data,
                                      size_t *upload_data_size,
                                      void **con_cls)
{
    (void)cls;
    (void)version;
    char version_buffer[CROM_PATH_MAX];
    url = versioned_url(url, version_buffer, sizeof(version_buffer));

    struct request_state *state = *con_cls;
    if (!state) {
        state = calloc(1, sizeof(*state));
        if (!state)
            return MHD_NO;
        *con_cls = state;
        if (access_log_enabled) {
            snprintf(state->method, sizeof(state->method), "%s", method);
            snprintf(state->url, sizeof(state->url), "%s", url);
            clock_gettime(CLOCK_MONOTONIC, &state->started);
            state->logged = 1;
        }
        int auth = request_authenticated(connection);
        if (auth <= 0 && strcmp(url, "/api/health") != 0) {
            char ip[64];
            connection_ip(connection, ip, sizeof(ip));
            if (auth < 0) {
                if (auth_rate_limited(ip)) {
                    state->done = 1;
                    return too_many_requests(connection);
                }
                auth_record_failure(ip);
            }
            state->done = 1;
            return authentication_required(connection);
        }
        if (auth > 0 && authentication.enabled) {
            char ip[64];
            connection_ip(connection, ip, sizeof(ip));
            auth_clear_failures(ip);
        }
        long game_id = 0;
        enum request_kind upload = upload_route_kind(method, url, &game_id);
        if (upload != REQUEST_NORMAL) {
            if (!writes_allowed(connection)) {
                state->done = 1;
                return send_error(connection, MHD_HTTP_FORBIDDEN,
                                  "writes are restricted to the server machine");
            }
            if (!write_origin_allowed(connection)) {
                state->done = 1;
                return send_error(connection, MHD_HTTP_FORBIDDEN,
                                  "cross-origin writes are not allowed");
            }
            enum MHD_Result result;
            if (upload == REQUEST_ROM_UPLOAD)
                result = begin_rom_upload(connection, state);
            else if (upload == REQUEST_ART_UPLOAD)
                result = begin_art_upload(connection, state, game_id);
            else if (upload == REQUEST_BIOS_UPLOAD)
                result = begin_bios_upload(connection, state);
            else
                result = begin_save_upload(connection, state, game_id);
            if (result != MHD_YES)
                state->done = 1;
            return result;
        }
        state->done = 1;
        return route_request(connection, method, url);
    }

    if (state->done) {
        if (upload_data_size && *upload_data_size) {
            *upload_data_size = 0;
            return MHD_YES;
        }
        return MHD_YES;
    }

    if (state->kind == REQUEST_NORMAL)
        return MHD_YES;

    if (upload_data_size && *upload_data_size) {
        size_t amount = *upload_data_size;
        long long limit = upload_limit(state->kind);
        if (!state->failed && (long long)amount > limit - state->size) {
            state->failed = 1;
            state->too_large = 1;
            snprintf(state->error, sizeof(state->error),
                     "upload exceeds the %lld MB limit for this file type",
                     limit / (1024 * 1024));
        }
        if (!state->failed && state->file) {
            size_t written = fwrite(upload_data, 1, amount, state->file);
            if (written != amount) {
                state->failed = 1;
                snprintf(state->error, sizeof(state->error),
                         "cannot write upload");
            }
        }
        if (!state->failed)
            state->size += (long long)amount;
        *upload_data_size = 0;
        return MHD_YES;
    }

    state->done = 1;
    return finish_upload(connection, state);
}

static void request_completed(void *cls, struct MHD_Connection *connection,
                              void **con_cls,
                              enum MHD_RequestTerminationCode code)
{
    (void)cls;
    (void)code;
    struct request_state *state = *con_cls;
    if (!state)
        return;
    if (state->logged) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed = (double)(now.tv_sec - state->started.tv_sec) * 1000.0 +
                         (double)(now.tv_nsec - state->started.tv_nsec) /
                             1000000.0;
        char ip[64];
        connection_ip(connection, ip, sizeof(ip));
        fprintf(stderr, "crom: %s %s %s %d %.1fms\n",
                ip[0] ? ip : "-", state->method, state->url, response_status,
                elapsed);
    }
    if (state->file)
        fclose(state->file);
    if (state->temporary[0] && access(state->temporary, F_OK) == 0)
        unlink(state->temporary);
    free(state);
    *con_cls = NULL;
}

/* ---- startup --------------------------------------------------------- */

static void stop_server(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

/* A password file keeps the secret out of the process list. */
static int read_password_file(const char *path, char *out, size_t capacity)
{
    FILE *file = fopen(path, "r");
    if (!file)
        return -1;
    char buffer[256];
    size_t limit = capacity ? capacity - 1 : 0;
    if (limit > sizeof(buffer) - 1)
        limit = sizeof(buffer) - 1;
    size_t used = fread(buffer, 1, limit, file);
    fclose(file);
    while (used && (buffer[used - 1] == '\n' || buffer[used - 1] == '\r' ||
                    buffer[used - 1] == ' ' || buffer[used - 1] == '\t'))
        --used;
    buffer[used] = '\0';
    if (!used)
        return -1;
    memcpy(out, buffer, used + 1);
    return 0;
}

/* Where the binary lives, so an installed layout can find its assets. */
static int executable_path(char *out, size_t capacity)
{
#if defined(__APPLE__)
    uint32_t size = (uint32_t)capacity;
    if (_NSGetExecutablePath(out, &size) != 0)
        return 0;
    char resolved[CROM_PATH_MAX];
    if (!realpath(out, resolved))
        return 0;
    snprintf(out, capacity, "%s", resolved);
    return 1;
#else
    ssize_t length = readlink("/proc/self/exe", out, capacity - 1);
    if (length <= 0)
        return 0;
    out[length] = '\0';
    return 1;
#endif
}

static int web_root_usable(const char *candidate, char *out, size_t capacity)
{
    char resolved[CROM_PATH_MAX];
    if (!realpath(candidate, resolved))
        return 0;
    char index[CROM_PATH_MAX];
    if (snprintf(index, sizeof(index), "%s/index.html", resolved) >=
        (int)sizeof(index))
        return 0;
    if (access(index, R_OK) != 0)
        return 0;
    snprintf(out, capacity, "%s", resolved);
    return 1;
}

/* Use the configured directory, then the layouts a packaged install creates. */
static int resolve_web_root(const char *configured, char *out, size_t capacity)
{
    if (web_root_usable(configured, out, capacity))
        return 0;
    char exe[CROM_PATH_MAX];
    if (executable_path(exe, sizeof(exe))) {
        char *slash = strrchr(exe, '/');
        if (slash)
            *slash = '\0';
        char candidate[CROM_PATH_MAX];
        if (snprintf(candidate, sizeof(candidate), "%s/web", exe) <
                (int)sizeof(candidate) &&
            web_root_usable(candidate, out, capacity))
            return 0;
        if (snprintf(candidate, sizeof(candidate), "%s/../share/crom/web",
                     exe) < (int)sizeof(candidate) &&
            web_root_usable(candidate, out, capacity))
            return 0;
    }
    static const char *fallbacks[] = {
        "/usr/local/share/crom/web",
        "/usr/share/crom/web",
    };
    for (size_t i = 0; i < sizeof(fallbacks) / sizeof(fallbacks[0]); ++i)
        if (web_root_usable(fallbacks[i], out, capacity))
            return 0;
    return -1;
}

static void usage(FILE *out)
{
    fprintf(out,
            "crom %s - a small ROM library manager\n\n"
            "usage: crom [options]\n\n"
            "  --library NAME=PATH   add a ROM library (repeatable)\n"
            "  --host ADDRESS        bind address (default 127.0.0.1)\n"
            "  --port PORT           bind port (default 8098)\n"
            "  --password PASSWORD   enable HTTP Basic authentication\n"
            "  --username NAME       Basic auth username (default crom)\n"
            "  --web-root PATH       web assets directory (default web)\n"
            "  --no-scan             do not scan libraries at startup\n"
            "  --watch[=SECONDS]     rescan when library files change (default 15)\n"
            "  --no-watch            disable the library watcher\n"
            "  --password-file PATH  read the Basic auth password from a file\n"
            "  --access-log          log one line per request\n"
            "  --allow-remote-writes permit uploads/scans from non-loopback clients\n"
            "  --version             print the version and exit\n"
            "  --help                show this help\n",
            CROM_VERSION);
}

int main(int argc, char **argv)
{
    const char *host = "127.0.0.1";
    unsigned long port = 8098;
    int scan_at_startup = 1;
    int watch = 1;
    unsigned watch_seconds = 15;
    char cli_libraries[32][CROM_PATH_MAX];
    size_t cli_library_count = 0;
    int access_log_flag = 0;
    const char *password_file = NULL;

    memset(&authentication, 0, sizeof(authentication));
    snprintf(authentication.username, sizeof(authentication.username), "crom");
    snprintf(web_root, sizeof(web_root), "%s", CROM_WEB_ROOT);

    for (int i = 1; i < argc; ++i) {
        const char *argument = argv[i];
        if (strcmp(argument, "--help") == 0 || strcmp(argument, "-h") == 0) {
            usage(stdout);
            return 0;
        }
        if (strcmp(argument, "--version") == 0 ||
            strcmp(argument, "-V") == 0) {
            printf("crom %s\n", CROM_VERSION);
            return 0;
        } else if (strcmp(argument, "--host") == 0 && i + 1 < argc) {
            host = argv[++i];
        } else if (strcmp(argument, "--port") == 0 && i + 1 < argc) {
            port = strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argument, "--library") == 0 && i + 1 < argc) {
            if (cli_library_count < 32)
                snprintf(cli_libraries[cli_library_count++], CROM_PATH_MAX,
                         "%s", argv[++i]);
        } else if (strncmp(argument, "--library=", 10) == 0) {
            if (cli_library_count < 32)
                snprintf(cli_libraries[cli_library_count++], CROM_PATH_MAX,
                         "%s", argument + 10);
        } else if (strcmp(argument, "--password") == 0 && i + 1 < argc) {
            snprintf(authentication.password,
                     sizeof(authentication.password), "%s", argv[++i]);
        } else if (strcmp(argument, "--username") == 0 && i + 1 < argc) {
            snprintf(authentication.username,
                     sizeof(authentication.username), "%s", argv[++i]);
        } else if (strcmp(argument, "--web-root") == 0 && i + 1 < argc) {
            snprintf(web_root, sizeof(web_root), "%s", argv[++i]);
        } else if (strcmp(argument, "--no-scan") == 0) {
            scan_at_startup = 0;
        } else if (strcmp(argument, "--watch") == 0) {
            watch = 1;
        } else if (strncmp(argument, "--watch=", 8) == 0) {
            long value = strtol(argument + 8, NULL, 10);
            if (value < 1 || value > 86400) {
                fputs("crom: --watch seconds must be between 1 and 86400\n",
                      stderr);
                return 2;
            }
            watch = 1;
            watch_seconds = (unsigned)value;
        } else if (strcmp(argument, "--no-watch") == 0) {
            watch = 0;
        } else if (strcmp(argument, "--access-log") == 0) {
            access_log_flag = 1;
        } else if (strcmp(argument, "--password-file") == 0 && i + 1 < argc) {
            password_file = argv[++i];
        } else if (strcmp(argument, "--allow-remote-writes") == 0) {
            allow_remote_writes = 1;
        } else {
            fprintf(stderr, "crom: unknown option: %s\n", argument);
            usage(stderr);
            return 2;
        }
    }
    if (port == 0 || port > 65535) {
        fputs("crom: invalid port\n", stderr);
        return 2;
    }
    const char *environment_password_file = getenv("CROM_PASSWORD_FILE");
    if (!password_file && environment_password_file && *environment_password_file)
        password_file = environment_password_file;
    if (!authentication.password[0] && password_file) {
        if (read_password_file(password_file, authentication.password,
                               sizeof(authentication.password)) != 0) {
            fprintf(stderr, "crom: cannot read password file: %s\n",
                    password_file);
            return 1;
        }
    }
    if (access_log_flag || getenv("CROM_ACCESS_LOG"))
        access_log_enabled = 1;
    const char *environment_password = getenv("CROM_PASSWORD");
    if (!authentication.password[0] && environment_password)
        snprintf(authentication.password, sizeof(authentication.password),
                 "%s", environment_password);
    const char *environment_username = getenv("CROM_USERNAME");
    if (environment_username && *environment_username)
        snprintf(authentication.username, sizeof(authentication.username),
                 "%s", environment_username);
    if (getenv("CROM_ALLOW_REMOTE_WRITES"))
        allow_remote_writes = 1;
    const char *watch_environment = getenv("CROM_WATCH_SECONDS");
    if (watch_environment && *watch_environment) {
        long value = strtol(watch_environment, NULL, 10);
        if (value == 0) {
            watch = 0;
        } else if (value >= 1 && value <= 86400) {
            watch = 1;
            watch_seconds = (unsigned)value;
        }
    }
    watch_interval = watch_seconds;
    authentication.enabled = authentication.password[0] != '\0';

    if (resolve_web_root(web_root, web_root_canonical,
                         sizeof(web_root_canonical)) != 0) {
        fprintf(stderr, "crom: cannot find the web assets (looked at %s, next "
                        "to the binary, /usr/local/share/crom/web and "
                        "/usr/share/crom/web); run from the checkout or pass "
                        "--web-root\n", web_root);
        return 1;
    }

    char error[512] = {0};
    /* Install the shutdown handlers and block the signals before any thread
       exists, so every thread inherits the blocked mask and only the main
       thread's sigsuspend below can consume them. */
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop_server;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigset_t stop_signals;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    sigprocmask(SIG_BLOCK, &stop_signals, NULL);

    if (db_open(&database, error, sizeof(error)) != 0) {
        fprintf(stderr, "crom: %s\n", error);
        return 1;
    }
    load_libraries_config();
    for (size_t i = 0; i < cli_library_count; ++i) {
        char name[160];
        char path[CROM_PATH_MAX];
        const char *equals = strchr(cli_libraries[i], '=');
        if (equals) {
            size_t length = (size_t)(equals - cli_libraries[i]);
            if (length >= sizeof(name))
                length = sizeof(name) - 1;
            memcpy(name, cli_libraries[i], length);
            name[length] = '\0';
            snprintf(path, sizeof(path), "%s", equals + 1);
        } else {
            snprintf(path, sizeof(path), "%s", cli_libraries[i]);
            const char *base = strrchr(path, '/');
            base = base ? base + 1 : path;
            snprintf(name, sizeof(name), "%s", base[0] ? base : "Games");
        }
        if (add_library(name, path, 1, 0, error, sizeof(error)) != 0)
            fprintf(stderr, "crom: cannot add library %s: %s\n", name, error);
    }

    /* Snapshot the libraries before scanning and before the watcher thread
       starts. The scan then covers everything that exists now, and any later
       change is visible against this baseline, so a file created during
       startup cannot fall between the scan and the watcher. */
    if (watch && library_count)
        watch_snapshot();

    if (scan_at_startup && library_count) {
        long total = 0;
        char scan_error[512] = {0};
        if (scan_libraries(0, 0, NULL, &total, NULL, NULL, NULL, NULL,
                           scan_error, sizeof(scan_error), 1) != 0)
            fprintf(stderr, "crom: scan warning: %s\n", scan_error);
        else {
            fprintf(stderr, "crom: indexed %ld games\n", total);
            /* Now that the index reflects the disk, drop state files whose
               game no longer exists. */
            prune_orphans();
        }
    }

    if (watch && library_count) {
        if (pthread_create(&watch_thread, NULL, watch_libraries, NULL) == 0) {
            watch_thread_started = 1;
            fprintf(stderr, "crom: watching libraries every %u seconds\n",
                    watch_interval);
        } else {
            fputs("crom: cannot start the library watcher\n", stderr);
        }
    }

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        fprintf(stderr, "crom: invalid IPv4 address: %s\n", host);
        db_close(&database);
        return 2;
    }

    struct MHD_Daemon *daemon = MHD_start_daemon(
        MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_THREAD_PER_CONNECTION |
            MHD_USE_ERROR_LOG,
        (uint16_t)port, NULL, NULL, access_handler, NULL,
        MHD_OPTION_NOTIFY_COMPLETED, request_completed, NULL,
        MHD_OPTION_SOCK_ADDR, (struct sockaddr *)&address,
        MHD_OPTION_CONNECTION_TIMEOUT, (unsigned int)1800,
        MHD_OPTION_END);
    if (!daemon) {
        fputs("crom: could not start HTTP server\n", stderr);
        db_close(&database);
        return 1;
    }

    fprintf(stderr, "crom %s listening on http://%s:%lu\n", CROM_VERSION, host,
            port);
    fprintf(stderr, "crom: %zu libraries, state at %s\n", library_count,
            database.db_path);
    if (authentication.enabled)
        fprintf(stderr, "crom: HTTP Basic authentication enabled\n");
    sigset_t empty;
    sigemptyset(&empty);
    while (!stopping)
        sigsuspend(&empty);

    stopping = 1;
    if (watch_thread_started)
        pthread_join(watch_thread, NULL);
    MHD_stop_daemon(daemon);
    stop_scan_job();
    db_close(&database);
    return 0;
}
