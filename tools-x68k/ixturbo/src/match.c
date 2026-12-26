/* 常駐部に置く。文字列定数や静的変数を持たないこと（常駐範囲の外に置かれる）。 */
#include "conf.h"
#include "fold.h"

static int has_dot(const char *s) {
    while (*s) {
        if (*s++ == '.')
            return 1;
    }
    return 0;
}

static int match_one(const struct ix_entry *e, const char *name) {
    int kanji = 0;
    const char *p = e->name;
    while (*p) {
        if ((unsigned char)*p++ != ix_fold((unsigned char)*name++, &kanji))
            return 0;
    }
    if (*name == '\0')
        return 1;
    /* 拡張子を省いた指定は、残りが最後の拡張子だけなら一致 */
    return (e->flags & IX_ENTRY_NOEXT) && !kanji && *name == '.' && !has_dot(name + 1);
}

int ix_match(const struct ix_entry *entries, int count, const char *exe_name) {
    for (int i = 0; i < count; i++) {
        if (match_one(&entries[i], exe_name))
            return 1;
    }
    return 0;
}
