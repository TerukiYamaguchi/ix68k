#include "conf.h"
#include "fold.h"

#define EOF_MARK 0x1A

static int is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

static enum ix_conf_error add_line(const char *s, int len, struct ix_entry *entries, int *count) {
    while (len > 0 && is_blank(*s)) {
        s++;
        len--;
    }
    while (len > 0 && is_blank(s[len - 1]))
        len--;
    if (len == 0)
        return IX_CONF_OK;
    if (len >= IX_NAME_SIZE)
        return IX_CONF_TOO_LONG;
    if (*count >= IX_MAX_ENTRIES)
        return IX_CONF_TOO_MANY;

    struct ix_entry *e = &entries[*count];
    int kanji = 0;
    int dot = 0;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\0' || (!kanji && (c == '\\' || c == '/' || c == ':' || c == ' ' || c == '\t')))
            return IX_CONF_BAD_NAME;
        c = ix_fold(c, &kanji);
        if (c == '.')
            dot = 1;
        e->name[i] = (char)c;
    }
    e->name[len] = '\0';
    e->flags = dot ? 0 : IX_ENTRY_NOEXT;
    (*count)++;
    return IX_CONF_OK;
}

int ix_dir_length(const char *path) {
    int kanji = 0;
    int len = 0;
    for (int i = 0; path[i]; i++) {
        /* Shift_JIS の 2 バイト目の $5C は区切りではない */
        int second = kanji;
        ix_fold((unsigned char)path[i], &kanji);
        if (!second && (path[i] == '\\' || path[i] == '/' || path[i] == ':'))
            len = i + 1;
    }
    return len;
}

enum ix_conf_error ix_conf_parse(const char *text, int len, struct ix_entry *entries, int *count) {
    *count = 0;
    int start = 0;
    for (int i = 0; i <= len; i++) {
        int end = (i == len || text[i] == EOF_MARK);
        if (!end && text[i] != '\n')
            continue;
        int n = 0;
        while (start + n < i && text[start + n] != '#')
            n++;
        enum ix_conf_error err = add_line(text + start, n, entries, count);
        if (err != IX_CONF_OK)
            return err;
        if (end)
            break;
        start = i + 1;
    }
    return *count ? IX_CONF_OK : IX_CONF_EMPTY;
}
