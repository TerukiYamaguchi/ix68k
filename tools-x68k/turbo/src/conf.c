#include "conf.h"
#include "fold.h"

#define EOF_MARK 0x1A

static int is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

static int is_separator(char c) {
    return c == '\\' || c == '/';
}

static int is_full_path(const char *s, int len) {
    return len >= 3 && ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':' &&
           is_separator(s[2]);
}

/* 区切りで挟まれた要素として使えるか（空、"."、".." は使えない） */
static int is_element(const char *s, int len) {
    return len > 0 && !(s[0] == '.' && (len == 1 || (len == 2 && s[1] == '.')));
}

/* 指定を e に書く。フルパスは区切りを '\\' にそろえる */
static enum ix_conf_error set_entry(struct ix_entry *e, const char *s, int len) {
    int path = is_full_path(s, len);
    int kanji = 0;
    int dot = 0;
    int base = 0; /* 最後の要素の先頭 */
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        int second = kanji; /* Shift_JIS の 2 バイト目の $5C は区切りではない */
        if (c == '\0' || (!second && (c == ' ' || c == '\t')))
            return IX_CONF_BAD_NAME;
        c = ix_fold(c, &kanji);
        if (!second && is_separator((char)c)) {
            /* 区切りは、フルパスのドライブ名の後だけ */
            if (!path || (i > 2 && !is_element(e->name + base, i - base)))
                return IX_CONF_BAD_NAME;
            c = '\\';
            base = i + 1;
            dot = 0;
        } else if (!second && c == ':' && !(path && i == 1)) {
            return IX_CONF_BAD_NAME;
        } else if (c == '.') {
            dot = 1;
        }
        e->name[i] = (char)c;
    }
    e->name[len] = '\0';
    if (!is_element(e->name + base, len - base))
        return IX_CONF_BAD_NAME;
    if (base > IX_DIR_MAX || len - base > IX_BASE_MAX)
        return IX_CONF_TOO_LONG;
    e->flags = (unsigned char)((dot ? 0 : IX_ENTRY_NOEXT) | (path ? IX_ENTRY_PATH : 0));
    return IX_CONF_OK;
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

    enum ix_conf_error err = set_entry(&entries[*count], s, len);
    if (err == IX_CONF_OK)
        (*count)++;
    return err;
}

/* 行のうち、コメントより前の長さ。'#' は行の先頭か空白の後だけがコメント */
static int body_length(const char *s, int len) {
    int n = 0;
    while (n < len && !(s[n] == '#' && (n == 0 || is_blank(s[n - 1]))))
        n++;
    return n;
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
        int n = body_length(text + start, i - start);
        enum ix_conf_error err = add_line(text + start, n, entries, count);
        if (err != IX_CONF_OK)
            return err;
        if (end)
            break;
        start = i + 1;
    }
    return *count ? IX_CONF_OK : IX_CONF_EMPTY;
}
