#include "crom.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int sb_reserve(strbuf *sb, size_t extra)
{
    if (sb->failed)
        return -1;
    if (sb->len + extra + 1 <= sb->cap)
        return 0;
    size_t capacity = sb->cap ? sb->cap : 256;
    while (capacity < sb->len + extra + 1) {
        if (capacity > SIZE_MAX / 2) {
            sb->failed = 1;
            return -1;
        }
        capacity *= 2;
    }
    char *grown = realloc(sb->data, capacity);
    if (!grown) {
        sb->failed = 1;
        return -1;
    }
    sb->data = grown;
    sb->cap = capacity;
    return 0;
}

void sb_init(strbuf *sb)
{
    memset(sb, 0, sizeof(*sb));
}

void sb_free(strbuf *sb)
{
    free(sb->data);
    memset(sb, 0, sizeof(*sb));
}

void sb_reset(strbuf *sb)
{
    sb->len = 0;
    sb->failed = 0;
    if (sb->data)
        sb->data[0] = '\0';
}

int sb_putc(strbuf *sb, char c)
{
    if (sb_reserve(sb, 1) != 0)
        return -1;
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
    return 0;
}

int sb_puts(strbuf *sb, const char *text)
{
    size_t length = text ? strlen(text) : 0;
    if (sb_reserve(sb, length) != 0)
        return -1;
    if (length)
        memcpy(sb->data + sb->len, text, length);
    sb->len += length;
    sb->data[sb->len] = '\0';
    return 0;
}

int sb_printf(strbuf *sb, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    va_list copy;
    va_copy(copy, args);
    int needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0) {
        sb->failed = 1;
        va_end(args);
        return -1;
    }
    if (sb_reserve(sb, (size_t)needed) != 0) {
        va_end(args);
        return -1;
    }
    vsnprintf(sb->data + sb->len, (size_t)needed + 1, format, args);
    sb->len += (size_t)needed;
    va_end(args);
    return 0;
}

int sb_json_string(strbuf *sb, const char *text)
{
    if (sb_putc(sb, '"') != 0)
        return -1;
    const unsigned char *p = (const unsigned char *)(text ? text : "");
    for (; *p; ++p) {
        switch (*p) {
        case '"': sb_puts(sb, "\\\""); break;
        case '\\': sb_puts(sb, "\\\\"); break;
        case '\b': sb_puts(sb, "\\b"); break;
        case '\f': sb_puts(sb, "\\f"); break;
        case '\n': sb_puts(sb, "\\n"); break;
        case '\r': sb_puts(sb, "\\r"); break;
        case '\t': sb_puts(sb, "\\t"); break;
        default:
            if (*p < 0x20)
                sb_printf(sb, "\\u%04x", *p);
            else
                sb_putc(sb, (char)*p);
        }
        if (sb->failed)
            return -1;
    }
    return sb_putc(sb, '"');
}

const char *sb_cstr(strbuf *sb)
{
    return sb->data ? sb->data : "";
}
