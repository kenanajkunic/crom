#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include "crom.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

int make_path(const char *base, const char *relative, char *out, size_t capacity)
{
    size_t length = strlen(base);
    while (length > 1 && base[length - 1] == '/')
        --length;
    while (*relative == '/')
        ++relative;
    int written = snprintf(out, capacity, "%.*s/%s", (int)length, base, relative);
    return written >= 0 && (size_t)written < capacity ? 0 : -1;
}

int path_within(const char *root, const char *candidate)
{
    size_t length = strlen(root);
    if (strncmp(root, candidate, length) != 0)
        return 0;
    if (candidate[length] == '\0' || candidate[length] == '/')
        return 1;
    return 0;
}

#if !defined(RENAME_NOREPLACE)
#define RENAME_NOREPLACE 1
#endif

/* Move source to target without replacing an existing target. Returns 0 when
   the rename happened, 1 when target already exists, and -1 on error. The
   destination name is claimed atomically, so a file that appears between the
   plan and the move is never overwritten. */
int move_no_clobber(const char *source, const char *target, int directory)
{
#if defined(__linux__) && defined(SYS_renameat2)
    if (syscall(SYS_renameat2, AT_FDCWD, source, AT_FDCWD, target,
                RENAME_NOREPLACE) == 0)
        return 0;
    if (errno == EEXIST)
        return 1;
    if (errno != ENOSYS && errno != EINVAL)
        return -1;
#elif defined(__APPLE__)
    if (renamex_np(source, target, RENAME_EXCL) == 0)
        return 0;
    if (errno == EEXIST)
        return 1;
    if (errno != ENOTSUP && errno != EINVAL)
        return -1;
#endif
    /* Legacy systems without a no-replace rename: reserve the name first,
       then let rename replace the empty reservation. */
    if (directory) {
        if (mkdir(target, 0755) != 0)
            return errno == EEXIST ? 1 : -1;
        if (rename(source, target) == 0)
            return 0;
        int saved = errno;
        rmdir(target);
        errno = saved;
        return -1;
    }
    if (link(source, target) != 0)
        return errno == EEXIST ? 1 : -1;
    if (unlink(source) == 0)
        return 0;
    int saved = errno;
    unlink(target);
    errno = saved;
    return -1;
}

/* Delete a file or directory tree below an open parent directory. Deciding
   what an entry is and unlinking it are separate operations, and the file may
   change in between; failures are therefore retried as the other kind. The
   descriptor-relative calls keep every lookup inside the tree being cleaned,
   and symlinks are removed, never followed. */
static int rm_rf_at(int parent, const char *name)
{
    if (unlinkat(parent, name, 0) == 0 || errno == ENOENT)
        return 0;
    if (errno != EISDIR && errno != EPERM)
        return -1;
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) {
        if (errno == ENOENT)
            return 0;
        if (errno == ENOTDIR || errno == ELOOP)
            return unlinkat(parent, name, 0) == 0 || errno == ENOENT ? 0 : -1;
        return -1;
    }
    DIR *directory = fdopendir(fd);
    if (!directory) {
        close(fd);
        return -1;
    }
    int result = 0;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0)
            continue;
        if (rm_rf_at(dirfd(directory), entry->d_name) != 0)
            result = -1;
    }
    closedir(directory);
    if (unlinkat(parent, name, AT_REMOVEDIR) != 0 && errno != ENOENT)
        result = -1;
    return result;
}

/* Delete a file or directory tree. Symlinks are removed, never followed, so
   this cannot be used to escape the tree being cleaned. */
int rm_rf(const char *path)
{
    return rm_rf_at(AT_FDCWD, path);
}

/* Identity of a ROM's content, used to keep a game's row (and with it its
   saves and user data) when the file is renamed or moved. Small files are
   hashed whole; large ones by size plus a sample from each end, so pointing
   crom at a multi-gigabyte disc image does not turn a scan into a hash run.
   This is an identity check, not a verification checksum. */
#define CONTENT_KEY_SAMPLE (4u << 20)

static int hash_chunk(sha256_ctx *ctx, int fd, size_t length,
                      unsigned char *buffer, size_t capacity)
{
    while (length) {
        size_t want = length < capacity ? length : capacity;
        ssize_t got = read(fd, buffer, want);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (got == 0)
            return -1;
        sha256_update(ctx, buffer, (size_t)got);
        length -= (size_t)got;
    }
    return 0;
}

int file_content_key(const char *path, long long size, char out[65])
{
    if (size < 0)
        return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    sha256_ctx ctx;
    sha256_init(&ctx);
    char header[32];
    int header_length = snprintf(header, sizeof(header), "%lld:", size);
    if (header_length > 0)
        sha256_update(&ctx, header, (size_t)header_length);
    unsigned char buffer[64 * 1024];
    int result = 0;
    if (size <= (long long)CONTENT_KEY_SAMPLE * 2) {
        result = hash_chunk(&ctx, fd, (size_t)size, buffer, sizeof(buffer));
    } else {
        if (hash_chunk(&ctx, fd, CONTENT_KEY_SAMPLE, buffer, sizeof(buffer)) != 0 ||
            lseek(fd, size - (long long)CONTENT_KEY_SAMPLE, SEEK_SET) < 0 ||
            hash_chunk(&ctx, fd, CONTENT_KEY_SAMPLE, buffer, sizeof(buffer)) != 0)
            result = -1;
    }
    close(fd);
    if (result != 0)
        return -1;
    unsigned char digest[32];
    sha256_final(&ctx, digest);
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest); ++i) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 15];
    }
    out[64] = '\0';
    return 0;
}

int mkdir_p(const char *path, char *error, size_t error_size)
{
    char copy[CROM_PATH_MAX];
    if (snprintf(copy, sizeof(copy), "%s", path) >= (int)sizeof(copy)) {
        if (error && error_size)
            snprintf(error, error_size, "path too long");
        return -1;
    }
    size_t length = strlen(copy);
    while (length > 1 && copy[length - 1] == '/')
        copy[--length] = '\0';
    for (char *at = copy + 1; *at; ++at) {
        if (*at != '/')
            continue;
        *at = '\0';
        if (mkdir(copy, 0755) != 0 && errno != EEXIST) {
            if (error && error_size)
                snprintf(error, error_size, "cannot create %s: %s", copy,
                         strerror(errno));
            return -1;
        }
        *at = '/';
    }
    if (mkdir(copy, 0755) != 0 && errno != EEXIST) {
        if (error && error_size)
            snprintf(error, error_size, "cannot create %s: %s", copy,
                     strerror(errno));
        return -1;
    }
    struct stat info;
    if (stat(copy, &info) != 0 || !S_ISDIR(info.st_mode)) {
        if (error && error_size)
            snprintf(error, error_size, "not a directory: %s", copy);
        return -1;
    }
    return 0;
}

char *read_file(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    char *buffer = malloc((size_t)length + 1);
    if (!buffer) {
        fclose(file);
        return NULL;
    }
    size_t read = fread(buffer, 1, (size_t)length, file);
    fclose(file);
    if (read != (size_t)length) {
        free(buffer);
        return NULL;
    }
    buffer[read] = '\0';
    if (size)
        *size = read;
    return buffer;
}

int write_file_atomic(const char *path, const char *data, size_t size)
{
    char temporary[CROM_PATH_MAX];
    int written = snprintf(temporary, sizeof(temporary), "%s.tmp.%ld", path,
                           (long)getpid());
    if (written < 0 || (size_t)written >= sizeof(temporary))
        return -1;
    int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;
    size_t offset = 0;
    while (offset < size) {
        ssize_t chunk = write(fd, data + offset, size - offset);
        if (chunk < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            unlink(temporary);
            return -1;
        }
        offset += (size_t)chunk;
    }
    if (fsync(fd) != 0) {
        close(fd);
        unlink(temporary);
        return -1;
    }
    close(fd);
    if (rename(temporary, path) != 0) {
        unlink(temporary);
        return -1;
    }
    return 0;
}

void sanitize_filename(const char *input, char *out, size_t capacity)
{
    if (!capacity)
        return;
    const char *name = input ? input : "";
    const char *slash = strrchr(name, '/');
    if (slash)
        name = slash + 1;
    const char *backslash = strrchr(name, '\\');
    if (backslash)
        name = backslash + 1;
    while (*name == '.' || *name == ' ')
        ++name;
    size_t used = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p && used + 1 < capacity; ++p) {
        if (*p < 0x20 || *p == 0x7f)
            continue;
        out[used++] = (char)*p;
    }
    while (used && (out[used - 1] == ' ' || out[used - 1] == '.'))
        --used;
    out[used] = '\0';
    if (!out[0])
        snprintf(out, capacity, "file");
}

const char *mime_type(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot)
        return "application/octet-stream";
    if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0)
        return "text/html; charset=utf-8";
    if (strcasecmp(dot, ".css") == 0)
        return "text/css; charset=utf-8";
    if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0)
        return "text/javascript; charset=utf-8";
    if (strcasecmp(dot, ".json") == 0)
        return "application/json; charset=utf-8";
    if (strcasecmp(dot, ".webmanifest") == 0)
        return "application/manifest+json";
    if (strcasecmp(dot, ".svg") == 0)
        return "image/svg+xml";
    if (strcasecmp(dot, ".png") == 0)
        return "image/png";
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0)
        return "image/jpeg";
    if (strcasecmp(dot, ".webp") == 0)
        return "image/webp";
    if (strcasecmp(dot, ".gif") == 0)
        return "image/gif";
    if (strcasecmp(dot, ".ico") == 0)
        return "image/x-icon";
    if (strcasecmp(dot, ".mp4") == 0)
        return "video/mp4";
    if (strcasecmp(dot, ".webm") == 0)
        return "video/webm";
    if (strcasecmp(dot, ".wasm") == 0)
        return "application/wasm";
    if (strcasecmp(dot, ".woff2") == 0)
        return "font/woff2";
    if (strcasecmp(dot, ".txt") == 0)
        return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

const char *content_type_for_rom(const char *path)
{
    (void)path;
    return "application/octet-stream";
}
