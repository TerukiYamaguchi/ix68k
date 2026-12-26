/* 英字の大文字化。Shift_JIS の 2 バイト目は変換しないので、直前が 1 バイト目かを持ち回る。 */
#ifndef IXTURBO_FOLD_H
#define IXTURBO_FOLD_H

static inline unsigned char ix_fold(unsigned char c, int *in_kanji) {
    if (*in_kanji) {
        *in_kanji = 0;
        return c;
    }
    if ((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) {
        *in_kanji = 1;
        return c;
    }
    return (c >= 'a' && c <= 'z') ? (unsigned char)(c - 'a' + 'A') : c;
}

#endif
