/*
 * ixturbodrv.x: 設定したプログラムの実行中だけ最速にする常駐プログラム（Issue #20）。
 * このファイルは常駐と解除の処理で、常駐範囲の外に置かれる。標準ライブラリは使わない。
 */
#include <x68k/dos.h>

#include "drv.h"
#include "find.h"

#define EXIT_ERROR 1

#define CONFIG_MAX 4096
#define PATH_MAX_LEN 192

#define PSP_EXE_PATH 0x70
#define BLOCK_TO_PSP 0x10
#define HEADER_TO_BLOCK_DATA 0xF0 /* ヘッダ − これ = _MFREE に渡すメモリ管理ポインタ + 16 */

/* DEVICE= の初期化要求 */
#define REQ_ERROR_LOW  3
#define REQ_ERROR_HIGH 4
#define REQ_END        14
#define REQ_PARAM      18
#define DEVICE_ERROR_LOW  0x0C
#define DEVICE_ERROR_HIGH 0x70

int ix_command_main(void);
void ix_device_init(uint8_t *request);

/* DEVICE= では bss が 0 とは限らないので、使う前に必ず書く */
static char config_text[CONFIG_MAX];
static char config_path[PATH_MAX_LEN];
static struct ix_entry entries[IX_MAX_ENTRIES];
static int entry_count;

static void print(const char *s) {
    _dos_print(s);
}

static void message(const char *s) {
    print(DRV_NAME ": ");
    print(s);
    print("\r\n");
}

static uint32_t offset_of(const char *symbol) {
    return (uint32_t)symbol - (uint32_t)&ix_header;
}

static struct ix_layout layout(void) {
    struct ix_layout l = {offset_of(ix_strategy), offset_of(ix_interrupt), offset_of(ix_resident_end)};
    return l;
}

static int supported(void) {
    uint32_t id = 0;
    uint16_t version = 0;
    if (_dos_bus_err((void *)TURBO_REG_ID, &id, sizeof(id)) != 0 || id != TURBO_ID ||
        _dos_bus_err((void *)TURBO_REG_VERSION, &version, sizeof(version)) != 0 ||
        version < TURBO_MIN_VERSION) {
        message("対応していない環境です");
        return 0;
    }
    return 1;
}

/* dir（末尾が区切り）と name をつなぐ。収まらなければ 0 */
static int join_path(const char *dir, int dir_len, const char *name) {
    int n = 0;
    for (int i = 0; i < dir_len; i++) {
        if (n >= PATH_MAX_LEN - 1)
            return 0;
        config_path[n++] = dir[i];
    }
    while (*name) {
        if (n >= PATH_MAX_LEN - 1)
            return 0;
        config_path[n++] = *name++;
    }
    config_path[n] = '\0';
    return 1;
}

static int is_absolute(const char *path) {
    return path[0] == '\\' || path[0] == '/' || (path[0] && path[1] == ':');
}

static int load_config(const char *dir, int dir_len, const char *given) {
    const char *name = given ? given : DRV_CONFIG;
    if (!join_path(dir, is_absolute(name) ? 0 : dir_len, name)) {
        message("設定ファイルのパスが長すぎます");
        return 0;
    }
    int fd = _dos_open(config_path, 0);
    if (fd < 0) {
        message("設定ファイルを読めません");
        return 0;
    }
    int len = _dos_read(fd, config_text, CONFIG_MAX);
    _dos_close(fd);
    if (len < 0 || len >= CONFIG_MAX) {
        message("設定ファイルを読めないか、大きすぎます");
        return 0;
    }
    switch (ix_conf_parse(config_text, len, entries, &entry_count)) {
    case IX_CONF_OK:
        return 1;
    case IX_CONF_EMPTY:
        message("設定ファイルにプログラム名がありません");
        break;
    case IX_CONF_TOO_MANY:
        message("設定ファイルのプログラム名が多すぎます");
        break;
    case IX_CONF_TOO_LONG:
        message("設定ファイルのプログラム名が長すぎます");
        break;
    case IX_CONF_BAD_NAME:
        message("設定ファイルにはファイル名か、ドライブ名からのフルパスを書いてください");
        break;
    }
    return 0;
}

/* 常駐してよければ 1。連なりの先頭と末尾を返す */
static int can_install(struct ix_device **head, struct ix_device **tail) {
    struct ix_layout l = layout();
    struct ix_device *dev;
    int count;
    switch (ix_find(&l, &dev, head, tail, &count)) {
    case IX_ABSENT:
        /* 1 個足しても、検出でたどれる数に収まること */
        if (ix_chain_has_room(count))
            return 1;
        message("デバイスが多すぎるので常駐できません");
        return 0;
    case IX_FOUND:
        message("すでに常駐しています");
        return 0;
    default:
        message("常駐の有無を判定できません");
        return 0;
    }
}

static void init_work(uint16_t form, uint32_t owner, const struct ix_device *head) {
    struct ix_work *w = &ix_header.work;
    w->magic = IX_MAGIC;
    w->version = IX_VERSION;
    w->form = form;
    w->owner = owner;
    w->active = 0;
    w->nul = (uint32_t)head;
    w->count = (uint16_t)entry_count;
    for (int i = 0; i < entry_count; i++)
        w->entries[i] = entries[i];
}

/* 4 本を差し替える。割り込み禁止のスーパーバイザで呼び、区間内で DOS コールを呼ばない */
static void hook_vectors(void) {
    static char *const hook[IX_VEC_COUNT] = {ix_exec_hook, ix_exit_hook, ix_exit2_hook,
                                             ix_keeppr_hook};
    for (int i = 0; i < IX_VEC_COUNT; i++) {
        ix_header.work.old[i] = *ix_vector(i);
        *ix_vector(i) = (uint32_t)hook[i];
    }
}

static int install_command(const char *given) {
    const uint8_t *psp = (const uint8_t *)_dos_getpdb();
    const char *dir = (const char *)psp + PSP_EXE_PATH;
    int dir_len = 0;
    while (dir[dir_len])
        dir_len++;
    if (!load_config(dir, dir_len, given))
        return EXIT_ERROR;

    _dos_super(0);
    struct ix_device *head, *tail;
    if (!can_install(&head, &tail))
        return EXIT_ERROR; /* _EXIT2 はスーパーバイザのままでよい */
    init_work(IX_FORM_COMMAND, (uint32_t)psp, head);
    message("常駐しました");

    ix_irq_off(); /* 常駐終了まで禁止のまま（SR は _KEEPPR が戻す） */
    hook_vectors();
    ix_header.next = IX_LINK_END;
    tail->next = (uint32_t)&ix_header;
    _dos_keeppr((int)offset_of(ix_resident_end), 0);
    return EXIT_ERROR; /* ここには来ない */
}

/* 現在のプロセスの祖先（自分を含む）に target があるか */
static int is_ancestor(uint32_t target) {
    uint32_t block = (uint32_t)_dos_getpdb() - BLOCK_TO_PSP;
    for (int i = 0; i < IX_CHAIN_MAX && block; i++) {
        if (block + BLOCK_TO_PSP == target)
            return 1;
        block = *(const uint32_t *)(block + 4) & 0x00FFFFFFu;
    }
    return 0;
}

/* 常駐部のデバイスを開いているハンドルがあるか（解放すると呼び出し先がなくなる） */
static int is_open(const struct ix_device *dev) {
    for (int fd = 0; fd < 256; fd++) {
        const uint8_t *fcb = (const uint8_t *)_dos_get_fcb_adr(fd);
        if ((int)fcb < 0)
            continue;
        if (fcb[0] && (fcb[1] & 0x80) && *(const uint32_t *)(fcb + 2) == (uint32_t)dev)
            return 1;
    }
    return 0;
}

static int release(void) {
    struct ix_layout l = layout();
    struct ix_device *dev, *head, *tail;

    int count;
    _dos_super(0);
    switch (ix_find(&l, &dev, &head, &tail, &count)) {
    case IX_FOUND:
        break;
    case IX_ABSENT:
        message("常駐していません");
        return EXIT_ERROR;
    default:
        message("常駐の有無を判定できません");
        return EXIT_ERROR;
    }
    if (dev->work.active && is_ancestor(dev->work.active)) {
        message("対象の実行中は解除できません");
        return EXIT_ERROR;
    }
    uint16_t form = dev->work.form;
    if (form == IX_FORM_COMMAND && is_open(dev)) {
        message("デバイス IXTURBO が開かれているので解除できません");
        return EXIT_ERROR;
    }

    static const char *const hook[IX_VEC_COUNT] = {ix_exec_hook, ix_exit_hook, ix_exit2_hook,
                                                   ix_keeppr_hook};
    uint16_t sr = ix_irq_off();
    for (int i = 0; i < IX_VEC_COUNT; i++) {
        if (*ix_vector(i) != (uint32_t)dev + offset_of(hook[i])) {
            ix_irq_restore(sr);
            message("後から別の常駐があるので解除できません");
            return EXIT_ERROR;
        }
    }
    /* 連なりから外せないまま解放すると、解放したヘッダが残る */
    struct ix_device *prev = ix_find_prev(head, dev);
    if (!prev) {
        ix_irq_restore(sr);
        message("デバイスの連なりが変わったので解除できません");
        return EXIT_ERROR;
    }
    ix_remove(dev, prev);
    ix_irq_restore(sr);

    if (form == IX_FORM_COMMAND && _dos_mfree((char *)dev - HEADER_TO_BLOCK_DATA) < 0) {
        message("解除しましたが、メモリを解放できません");
        return EXIT_ERROR;
    }
    message("解除しました");
    return 0;
}

static int is_space(char c) {
    return c == ' ' || c == '\t';
}

int ix_command_main(void) {
    static char arg[256];
    const struct dos_comline *line = _dos_getpdb()->comline;
    int n = 0;
    int i = 0;
    while (i < line->len && is_space(line->buffer[i]))
        i++;
    while (i < line->len && !is_space(line->buffer[i]))
        arg[n++] = line->buffer[i++];
    arg[n] = '\0';
    while (i < line->len && is_space(line->buffer[i]))
        i++;
    if (i < line->len) {
        message("使い方: " DRV_NAME " [/r | 設定ファイル]");
        return EXIT_ERROR;
    }

    if (arg[0] == '/' || arg[0] == '-') {
        if ((arg[1] == 'r' || arg[1] == 'R') && arg[2] == '\0') {
            if (!supported())
                return EXIT_ERROR;
            return release();
        }
        message("使い方: " DRV_NAME " [/r | 設定ファイル]");
        return EXIT_ERROR;
    }
    if (!supported())
        return EXIT_ERROR;
    return install_command(n ? arg : 0);
}

/* 引数は NUL で区切った語の並び（末尾は二重の NUL）。先頭は自分のパス */
static int init_device(const char *param) {
    if (!supported())
        return 0;

    const char *self = param;
    const char *p = self;
    int dir_len = ix_dir_length(self);
    while (*p)
        p++;
    p++;
    if (!load_config(self, dir_len, *p ? p : 0))
        return 0;

    struct ix_device *head, *tail;
    if (!can_install(&head, &tail))
        return 0;
    init_work(IX_FORM_DEVICE, 0, head);
    message("常駐しました");

    uint16_t sr = ix_irq_off();
    hook_vectors();
    ix_irq_restore(sr);
    return 1;
}

void ix_device_init(uint8_t *request) {
    int ok = init_device(*(const char **)(request + REQ_PARAM));
    request[REQ_ERROR_LOW] = ok ? 0 : DEVICE_ERROR_LOW;
    request[REQ_ERROR_HIGH] = ok ? 0 : DEVICE_ERROR_HIGH;
    *(uint32_t *)(request + REQ_END) = (uint32_t)(ok ? ix_resident_end : (char *)&ix_header);
}
