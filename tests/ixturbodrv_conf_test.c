/* tools-x68k/ixturbo の設定ファイル解析と一致判定（Issue #20 第3段階） */
#include <stdio.h>
#include <string.h>

#include "conf.h"

static int failures;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                              \
        }                                                            \
    } while (0)

static struct ix_entry entries[IX_MAX_ENTRIES];
static int count;

static enum ix_conf_error parse(const char *text) {
    return ix_conf_parse(text, (int)strlen(text), entries, &count);
}

static int match(const char *name) {
    return ix_match(entries, count, name);
}

static void test_parse(void) {
    CHECK(parse("# comment\r\n\r\n  make.x  # tail\r\ncc\n") == IX_CONF_OK);
    CHECK(count == 2);
    CHECK(strcmp(entries[0].name, "MAKE.X") == 0 && entries[0].flags == 0);
    CHECK(strcmp(entries[1].name, "CC") == 0 && entries[1].flags == IX_ENTRY_NOEXT);
    CHECK(parse("make\x1a" "ignored") == IX_CONF_OK && count == 1);
    CHECK(parse("") == IX_CONF_EMPTY);
    CHECK(parse("# only\n") == IX_CONF_EMPTY);
    CHECK(parse("a:\\make.x\n") == IX_CONF_BAD_NAME);
    CHECK(parse("make x\n") == IX_CONF_BAD_NAME);
    static const char with_nul[] = "cc\0xyz\n";
    CHECK(ix_conf_parse(with_nul, (int)sizeof(with_nul) - 1, entries, &count) == IX_CONF_BAD_NAME);
    CHECK(parse("abcdefghijklmnopqrstuvw\n") == IX_CONF_TOO_LONG);
    CHECK(parse("abcdefghijklmnopqrstuv\n") == IX_CONF_OK);

    char many[IX_MAX_ENTRIES * 4 + 8] = "";
    for (int i = 0; i < IX_MAX_ENTRIES; i++)
        strcat(many, "a\n");
    CHECK(parse(many) == IX_CONF_OK && count == IX_MAX_ENTRIES);
    strcat(many, "a\n");
    CHECK(parse(many) == IX_CONF_TOO_MANY);
}

static void test_match(void) {
    CHECK(parse("make.x\ncc\n") == IX_CONF_OK);
    CHECK(match("make.x"));
    CHECK(match("MAKE.X"));
    CHECK(!match("make.r"));
    CHECK(!match("make"));
    CHECK(!match("gmake.x"));
    CHECK(!match("make.xx"));
    CHECK(match("cc.x"));
    CHECK(match("CC.R"));
    CHECK(match("cc"));
    CHECK(!match("cc1.x"));
    CHECK(!match("cc.tar.x"));
    CHECK(!match(""));

    /* Shift_JIS の 2 バイト目（0x61 = 'a'）は大文字にしない */
    CHECK(parse("\x83\x61.x\n") == IX_CONF_OK);
    CHECK(match("\x83\x61.X"));
    CHECK(!match("\x83\x41.x"));
    /* 拡張子を省いた指定 */
    CHECK(parse("\x83\x61\n") == IX_CONF_OK);
    CHECK(match("\x83\x61.x"));
}

static void test_dir_length(void) {
    CHECK(ix_dir_length("A:\\BIN\\ixturbodrv.x") == 7);
    CHECK(ix_dir_length("A:x.x") == 2);
    CHECK(ix_dir_length("x.x") == 0);
    /* 「表」は $95 $5C。2 バイト目を区切りと見なさない */
    CHECK(ix_dir_length("A:\\BIN\\\x95\x5c.x") == 7);
}

int main(void) {
    test_parse();
    test_match();
    test_dir_length();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    puts("ixturbodrv_conf_test: OK");
    return 0;
}
