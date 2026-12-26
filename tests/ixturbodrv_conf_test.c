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
    return ix_match(entries, count, "A:\\BIN\\", name);
}

static void test_parse(void) {
    CHECK(parse("# comment\r\n\r\n  make.x  # tail\r\ncc\n") == IX_CONF_OK);
    CHECK(count == 2);
    CHECK(strcmp(entries[0].name, "MAKE.X") == 0 && entries[0].flags == 0);
    CHECK(strcmp(entries[1].name, "CC") == 0 && entries[1].flags == IX_ENTRY_NOEXT);
    CHECK(parse("make\x1a" "ignored") == IX_CONF_OK && count == 1);
    CHECK(parse("") == IX_CONF_EMPTY);
    CHECK(parse("# only\n") == IX_CONF_EMPTY);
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

static int match_at(const char *dir, const char *name) {
    return ix_match(entries, count, dir, name);
}

/* head の後ろに c を n 個並べ、tail を付けた指定を解析する */
static enum ix_conf_error parse_long(const char *head, int n, const char *tail) {
    char line[256];
    size_t len = strlen(head);
    memcpy(line, head, len);
    memset(line + len, 'a', (size_t)n);
    strcpy(line + len + n, tail);
    return parse(line);
}

static void test_path_parse(void) {
    CHECK(parse("c:/usr\\bin/make.x\n") == IX_CONF_OK);
    CHECK(strcmp(entries[0].name, "C:\\USR\\BIN\\MAKE.X") == 0 && entries[0].flags == IX_ENTRY_PATH);
    CHECK(parse("c:\\a.dir\\make\n") == IX_CONF_OK &&
          entries[0].flags == (IX_ENTRY_PATH | IX_ENTRY_NOEXT));
    static const char *const bad[] = {
        "bin\\make.x", "\\bin\\make.x",   "c:make.x",         "c:\\",         "c:\\bin\\",
        "c:\\bin\\\\a.x", "c:\\.\\a.x", "c:\\..\\a.x", "c:\\bin\\..", "c:\\bin\\d:a.x",
        "1:\\a.x",     "c:\\my bin\\a.x", "make.x:",          ".",            "..",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(parse(bad[i]) == IX_CONF_BAD_NAME);

    /* ディレクトリ部分は 64 バイト（"C:\\" 3 + 60 + 区切り 1）まで */
    CHECK(parse_long("c:\\", 60, "\\a.x") == IX_CONF_OK);
    CHECK(parse_long("c:\\", 61, "\\a.x") == IX_CONF_TOO_LONG);
    /* 最後の要素は 22 バイトまで */
    CHECK(parse_long("c:\\", 22, "") == IX_CONF_OK);
    CHECK(parse_long("c:\\", 23, "") == IX_CONF_TOO_LONG);
    CHECK(parse_long("", 100, "") == IX_CONF_TOO_LONG);

    /* '#' は行の先頭か空白の後だけがコメント */
    CHECK(parse("c:\\a#b\\make.x #tail\n\t#x\n") == IX_CONF_OK && count == 1);
    CHECK(strcmp(entries[0].name, "C:\\A#B\\MAKE.X") == 0);
    CHECK(parse("make.x#gnu\n") == IX_CONF_OK && strcmp(entries[0].name, "MAKE.X#GNU") == 0);
}

/* 87 バイトちょうど（上限の 1 バイト超）は、最後の登録枠の外へ書かずに拒否する */
static void test_too_long_writes_nothing_past_end(void) {
    static struct {
        struct ix_entry e[IX_MAX_ENTRIES];
        unsigned char guard;
    } area;
    char text[IX_MAX_ENTRIES * 2 + 128] = "";
    for (int i = 0; i < IX_MAX_ENTRIES - 1; i++)
        strcat(text, "a\n");
    size_t len = strlen(text);
    memcpy(text + len, "c:\\", 3);
    memset(text + len + 3, 'd', 60);       /* ディレクトリは 64 バイト */
    text[len + 63] = '\\';
    memset(text + len + 64, 'n', 23);      /* 要素は 23 バイト */
    text[len + 87] = '\0';
    CHECK(strlen(text + len) == 87);

    area.guard = 0x5A;
    int n = 0;
    CHECK(ix_conf_parse(text, (int)strlen(text), area.e, &n) == IX_CONF_TOO_LONG);
    CHECK(area.guard == 0x5A);
}

static void test_path_match(void) {
    CHECK(parse("c:\\usr\\bin\\make.x\n") == IX_CONF_OK);
    CHECK(match_at("C:\\usr\\bin\\", "make.x"));
    CHECK(match_at("c:/USR/BIN/", "MAKE.X"));
    CHECK(!match_at("C:\\bin\\", "make.x"));
    CHECK(!match_at("D:\\usr\\bin\\", "make.x"));
    CHECK(!match_at("C:\\usr\\bin\\sub\\", "make.x"));
    CHECK(!match_at("C:\\usr\\", "make.x"));
    CHECK(!match_at("C:\\usr\\bin\\", "make.r"));
    CHECK(!match_at("", ""));

    /* 拡張子は最後の要素で省く。PSP の拡張子なしは末尾が '.' */
    CHECK(parse("c:\\bin\\make\n") == IX_CONF_OK);
    CHECK(match_at("C:\\bin\\", "make.x"));
    CHECK(match_at("C:\\bin\\", "make."));
    CHECK(!match_at("C:\\bin\\", "maker.x"));
    CHECK(!match_at("C:\\bin\\make.d\\", "a.x"));
    CHECK(!match_at("C:\\bin\\make\\", "a.x"));

    /* 名前だけの行との併用 */
    CHECK(parse("c:\\usr\\make.x\ncc\n") == IX_CONF_OK);
    CHECK(match_at("A:\\", "cc.x"));
    CHECK(!match_at("A:\\", "make.x"));

    /* 「表」（$95 $5C）を含むディレクトリ */
    CHECK(parse("c:\\\x95\x5c\\a.x\n") == IX_CONF_OK);
    CHECK(match_at("C:\\\x95\x5c\\", "a.x"));
    /* 「表」が最後の要素。2 バイト目を区切りと見なすと、区切りで終わる指定になる */
    CHECK(parse("c:\\\x95\x5c\n") == IX_CONF_OK);
    CHECK(match_at("C:\\", "\x95\x5c.x"));

    /* PSP に入る最大（ディレクトリ 64 + 名前 22） */
    char dir[IX_DIR_MAX + 1] = "c:\\";
    memset(dir + 3, 'd', IX_DIR_MAX - 4);
    strcpy(dir + IX_DIR_MAX - 1, "\\");
    const char *name = "abcdefghijklmnopqr.xyz";
    char line[IX_NAME_SIZE];
    snprintf(line, sizeof(line), "%s%s", dir, name);
    CHECK(strlen(line) == IX_NAME_SIZE - 1);
    CHECK(parse(line) == IX_CONF_OK);
    CHECK(match_at(dir, name));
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
    test_path_parse();
    test_too_long_writes_nothing_past_end();
    test_path_match();
    test_dir_length();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    puts("ixturbodrv_conf_test: OK");
    return 0;
}
