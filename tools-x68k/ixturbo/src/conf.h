/* ixturbodrv の設定ファイル解析と一致判定。ホストの単体テストからも使う（依存なし）。 */
#ifndef IXTURBO_CONF_H
#define IXTURBO_CONF_H

#define IX_MAX_ENTRIES 32
/* 長さの上限は、標準の Human68k 3.02 が PSP に入れる最大と同じ */
#define IX_BASE_MAX    22 /* ファイル名だけの指定と、フルパスの最後の要素 */
#define IX_DIR_MAX     64 /* ドライブ名から末尾の区切りまで */
#define IX_NAME_SIZE   (IX_DIR_MAX + IX_BASE_MAX + 1) /* NUL を含む */
#define IX_ENTRY_NOEXT 1  /* 拡張子を省いた指定。どの拡張子にも一致する */
#define IX_ENTRY_PATH  2  /* フルパスの指定 */

struct ix_entry {
    unsigned char flags;
    char name[IX_NAME_SIZE]; /* 英字は大文字にそろえて持つ */
};

enum ix_conf_error {
    IX_CONF_OK = 0,
    IX_CONF_EMPTY,     /* 有効な行がない */
    IX_CONF_TOO_MANY,  /* 32 個を超える */
    IX_CONF_TOO_LONG,  /* 名前が長すぎる */
    IX_CONF_BAD_NAME,  /* ファイル名でもドライブ名からのフルパスでもない */
};

/* text（長さ len）を解析して entries に書く。成功なら件数を *count に返す。 */
enum ix_conf_error ix_conf_parse(const char *text, int len, struct ix_entry *entries, int *count);

/* path のうち、ファイル名を除いた長さ（末尾の区切りまで）。区切りがなければ 0 */
int ix_dir_length(const char *path);

/* 実行パス exe_dir（末尾が区切り）とファイル名 exe_name が、一覧のどれかに一致すれば 1。 */
int ix_match(const struct ix_entry *entries, int count, const char *exe_dir, const char *exe_name);

#endif
