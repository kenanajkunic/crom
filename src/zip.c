#include "crom.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint32_t crc_table[256];
static pthread_once_t crc_once = PTHREAD_ONCE_INIT;

static void crc_setup(void)
{
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit)
            value = (value & 1) ? (0xedb88320u ^ (value >> 1))
                                : (value >> 1);
        crc_table[i] = value;
    }
}

static uint32_t crc_update(uint32_t crc, const unsigned char *data,
                           size_t length)
{
    for (size_t i = 0; i < length; ++i)
        crc = crc_table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return crc;
}

static int put_u16(FILE *file, uint16_t value)
{
    unsigned char bytes[2] = {(unsigned char)(value & 0xff),
                              (unsigned char)((value >> 8) & 0xff)};
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes) ? 0 : -1;
}

static int put_u32(FILE *file, uint32_t value)
{
    unsigned char bytes[4] = {(unsigned char)(value & 0xff),
                              (unsigned char)((value >> 8) & 0xff),
                              (unsigned char)((value >> 16) & 0xff),
                              (unsigned char)((value >> 24) & 0xff)};
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes) ? 0 : -1;
}

typedef struct {
    char *name;
    uint32_t crc;
    uint32_t size;
    uint16_t time;
    uint16_t date;
    uint64_t offset;
} zip_record;

static void dos_time(time_t when, uint16_t *time_out, uint16_t *date_out)
{
    struct tm tm;
    if (!localtime_r(&when, &tm)) {
        *time_out = 0;
        *date_out = (1 << 5) | 1;
        return;
    }
    int year = tm.tm_year + 1900;
    if (year < 1980)
        year = 1980;
    *time_out = (uint16_t)((tm.tm_hour << 11) | (tm.tm_min << 5) |
                           (tm.tm_sec / 2));
    *date_out = (uint16_t)(((year - 1980) << 9) | ((tm.tm_mon + 1) << 5) |
                           tm.tm_mday);
}

int zip_create(const char *output, const zip_entry_t *entries, size_t count,
               char *error, size_t error_size)
{
    if (!output || !entries || !count) {
        if (error)
            snprintf(error, error_size, "nothing to archive");
        return -1;
    }
    pthread_once(&crc_once, crc_setup);

    zip_record *records = calloc(count, sizeof(*records));
    if (!records) {
        if (error)
            snprintf(error, error_size, "out of memory");
        return -1;
    }
    FILE *file = fopen(output, "wb");
    if (!file) {
        free(records);
        if (error)
            snprintf(error, error_size, "cannot create archive: %s",
                     strerror(errno));
        return -1;
    }

    int failed = 0;
    size_t written = 0;
    for (size_t i = 0; i < count && !failed; ++i) {
        struct stat info;
        if (!entries[i].path || !entries[i].name ||
            stat(entries[i].path, &info) != 0 || !S_ISREG(info.st_mode) ||
            info.st_size < 0 ||
            (uint64_t)info.st_size > 0xffffffffu) {
            failed = 1;
            if (error)
                snprintf(error, error_size, "cannot read %s",
                         entries[i].path ? entries[i].path : "archive input");
            break;
        }
        int input = open(entries[i].path, O_RDONLY);
        if (input < 0) {
            failed = 1;
            if (error)
                snprintf(error, error_size, "cannot read %s: %s",
                         entries[i].path, strerror(errno));
            break;
        }
        uint16_t time_value, date_value;
        dos_time(info.st_mtime, &time_value, &date_value);
        uint64_t offset = (uint64_t)ftello(file);
        size_t name_length = strlen(entries[i].name);
        if (offset == (uint64_t)-1 ||
            put_u32(file, 0x04034b50u) != 0 || put_u16(file, 20) != 0 ||
            put_u16(file, 0) != 0 || put_u16(file, 0) != 0 ||
            put_u16(file, time_value) != 0 || put_u16(file, date_value) != 0 ||
            put_u32(file, 0) != 0 || put_u32(file, 0) != 0 ||
            put_u32(file, 0) != 0 || put_u16(file, (uint16_t)name_length) != 0 ||
            put_u16(file, 0) != 0 ||
            fwrite(entries[i].name, 1, name_length, file) != name_length) {
            failed = 1;
            if (error)
                snprintf(error, error_size, "cannot write archive");
            close(input);
            break;
        }
        uint32_t crc = 0xffffffffu;
        uint32_t copied = 0;
        unsigned char buffer[65536];
        ssize_t amount;
        while ((amount = read(input, buffer, sizeof(buffer))) > 0) {
            crc = crc_update(crc, buffer, (size_t)amount);
            if (fwrite(buffer, 1, (size_t)amount, file) != (size_t)amount) {
                failed = 1;
                break;
            }
            copied += (uint32_t)amount;
        }
        if (amount < 0)
            failed = 1;
        close(input);
        if (failed || copied != (uint32_t)info.st_size) {
            failed = 1;
            if (error)
                snprintf(error, error_size, "cannot copy %s", entries[i].path);
            break;
        }
        crc ^= 0xffffffffu;
        uint64_t end = (uint64_t)ftello(file);
        if (end == (uint64_t)-1 ||
            fseeko(file, (off_t)(offset + 14), SEEK_SET) != 0 ||
            put_u32(file, crc) != 0 || put_u32(file, copied) != 0 ||
            put_u32(file, copied) != 0 ||
            fseeko(file, (off_t)end, SEEK_SET) != 0) {
            failed = 1;
            if (error)
                snprintf(error, error_size, "cannot finish archive");
            break;
        }
        records[written].name = strdup(entries[i].name);
        if (!records[written].name) {
            failed = 1;
            if (error)
                snprintf(error, error_size, "out of memory");
            break;
        }
        records[written].crc = crc;
        records[written].size = copied;
        records[written].time = time_value;
        records[written].date = date_value;
        records[written].offset = offset;
        ++written;
    }

    uint64_t directory_offset = 0;
    uint64_t directory_size = 0;
    if (!failed) {
        directory_offset = (uint64_t)ftello(file);
        if (directory_offset == (uint64_t)-1)
            failed = 1;
    }
    for (size_t i = 0; i < written && !failed; ++i) {
        size_t name_length = strlen(records[i].name);
        if (put_u32(file, 0x02014b50u) != 0 || put_u16(file, 20) != 0 ||
            put_u16(file, 20) != 0 || put_u16(file, 0) != 0 ||
            put_u16(file, 0) != 0 || put_u16(file, records[i].time) != 0 ||
            put_u16(file, records[i].date) != 0 ||
            put_u32(file, records[i].crc) != 0 ||
            put_u32(file, records[i].size) != 0 ||
            put_u32(file, records[i].size) != 0 ||
            put_u16(file, (uint16_t)name_length) != 0 || put_u16(file, 0) != 0 ||
            put_u16(file, 0) != 0 || put_u16(file, 0) != 0 ||
            put_u16(file, 0) != 0 || put_u32(file, 0) != 0 ||
            put_u32(file, (uint32_t)records[i].offset) != 0 ||
            fwrite(records[i].name, 1, name_length, file) != name_length)
            failed = 1;
    }
    if (!failed) {
        uint64_t directory_end = (uint64_t)ftello(file);
        directory_size = directory_end - directory_offset;
        if (put_u32(file, 0x06054b50u) != 0 || put_u16(file, 0) != 0 ||
            put_u16(file, 0) != 0 || put_u16(file, (uint16_t)written) != 0 ||
            put_u16(file, (uint16_t)written) != 0 ||
            put_u32(file, (uint32_t)directory_size) != 0 ||
            put_u32(file, (uint32_t)directory_offset) != 0 ||
            put_u16(file, 0) != 0)
            failed = 1;
    }

    fflush(file);
    fsync(fileno(file));
    fclose(file);
    for (size_t i = 0; i < written; ++i)
        free(records[i].name);
    free(records);
    if (failed) {
        unlink(output);
        if (error && !error[0])
            snprintf(error, error_size, "cannot build archive");
        return -1;
    }
    return 0;
}
