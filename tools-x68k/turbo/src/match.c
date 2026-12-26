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

/* フルパスの指定は dir と name を続けたもの、そうでなければ name と比べる */
static int match_one(const struct ix_entry *e, const char *dir, const char *name) {
    const char *s = name;
    const char *rest = 0; /* dir を読み終えた後に続ける文字列 */
    if (e->flags & IX_ENTRY_PATH) {
        s = dir;
        rest = name;
    }
    int kanji = 0;
    const char *p = e->name;
    for (;;) {
        if (rest && *s == '\0') {
            s = rest;
            rest = 0;
        }
        if (*p == '\0')
            break;
        unsigned char c = ix_fold((unsigned char)*s++, &kanji);
        if (c == '/')
            c = '\\';
        if ((unsigned char)*p++ != c)
            return 0;
    }
    if (*s == '\0')
        return 1;
    /* 拡張子を省いた指定は、ファイル名の残りが最後の拡張子だけなら一致 */
    return (e->flags & IX_ENTRY_NOEXT) && !rest && !kanji && *s == '.' && !has_dot(s + 1);
}

int ix_match(const struct ix_entry *entries, int count, const char *exe_dir, const char *exe_name) {
    for (int i = 0; i < count; i++) {
        if (match_one(&entries[i], exe_dir, exe_name))
            return 1;
    }
    return 0;
}
