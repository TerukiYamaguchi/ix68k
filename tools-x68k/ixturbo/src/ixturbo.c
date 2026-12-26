/*
 * ixturbo.x: 実行速度をゲストから切り替えるコマンド（Issue #20）。
 * レジスタ仕様は docs/ix68k-internals/design/turbo_design.md。
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <x68k/dos.h>

#include "find.h"
#include "resident_len.h"

/* 改名に備え、ツール名はここだけで定義する */
#define TOOL_NAME "ixturbo"

#define TURBO_BASE        0x00EA2000u
#define TURBO_REG_ID      (TURBO_BASE + 0x0u)
#define TURBO_REG_VERSION (TURBO_BASE + 0x4u)
#define TURBO_REG_MODE    (TURBO_BASE + 0x6u)
#define TURBO_REG_STATE   (TURBO_BASE + 0x8u)

#define TURBO_ID          0x54555242u /* 'TURB' */
#define TURBO_MIN_VERSION 1u

#define TURBO_MODE_AUTO 0u
#define TURBO_MODE_ON   1u
#define TURBO_MODE_OFF  2u

#define VECTOR_CTRLC 0xFFF1 /* CTRL+C によるアボート */
#define VECTOR_ERROR 0xFFF2 /* エラーによるアボート */

#define EXIT_ERROR       1
#define COMMAND_NOTFOUND 0x0600 /* COMMAND.X がコマンドを見つけられないときの $06nn */
#define EXIT_CLASS_MASK  0xFF00

/* レジスタはスーパーバイザで読み書きする。区間はこの 2 関数の中だけにする。 */
static uint8_t reg_read8(uint32_t addr) {
    int ssp = _dos_super(0);
    uint8_t v = *(volatile uint8_t *)addr;
    if (ssp >= 0)
        _dos_super(ssp);
    return v;
}

static void reg_write8(uint32_t addr, uint8_t v) {
    int ssp = _dos_super(0);
    *(volatile uint8_t *)addr = v;
    if (ssp >= 0)
        _dos_super(ssp);
}

/* 識別値と版を、バスエラーを受け止める DOS _BUS_ERR で読む。読めなければ書き込まない。 */
static int detect(void) {
    uint32_t id = 0;
    uint16_t version = 0;
    if (_dos_bus_err((void *)TURBO_REG_ID, &id, sizeof(id)) != 0 || id != TURBO_ID)
        return 0;
    if (_dos_bus_err((void *)TURBO_REG_VERSION, &version, sizeof(version)) != 0)
        return 0;
    return version >= TURBO_MIN_VERSION;
}

/* ixturbodrv が常駐しているか */
static enum ix_find_result find_driver(void) {
    const struct ix_layout layout = {IX_STRATEGY_OFFSET, IX_INTERRUPT_OFFSET, IX_RESIDENT_LENGTH};
    struct ix_device *dev, *head, *tail;
    int count;
    int ssp = _dos_super(0);
    enum ix_find_result result = ix_find(&layout, &dev, &head, &tail, &count);
    if (ssp >= 0)
        _dos_super(ssp);
    return result;
}

static void print_status(void) {
    static const char *const mode_name[] = {"自動", "常に最速", "常に実時間"};
    uint8_t mode = reg_read8(TURBO_REG_MODE);
    printf("モード: %s\n", mode <= TURBO_MODE_OFF ? mode_name[mode] : "不明");
    printf("現在の速度: %s\n", reg_read8(TURBO_REG_STATE) ? "最速" : "実時間");
    static const char *const resident_name[] = {"あり", "なし", "判定できません"};
    printf("常駐: %s\n", resident_name[find_driver()]);
}

static void print_usage(void) {
    printf("使い方: " TOOL_NAME " [/on | /off | /auto | コマンド [引数...]]\n");
}

/* SHELL は「実行ファイル [スイッチ...]」の形。先頭の 1 語のファイル名で判定する。 */
static int shell_is_command_x(void) {
    const char *shell = getenv("SHELL");
    if (!shell)
        return 1;
    shell += strspn(shell, " \t");
    const char *end = shell + strcspn(shell, " \t");
    const char *base = shell;
    for (const char *p = shell; p < end; p++) {
        if (*p == '\\' || *p == '/' || *p == ':')
            base = p + 1;
    }
    size_t len = (size_t)(end - base);
    return (len == strlen("command.x") && strncasecmp(base, "command.x", len) == 0) ||
           (len == strlen("command") && strncasecmp(base, "command", len) == 0);
}

/*
 * 中断ベクタ。子プロセスに継承されるので、子の中断でも呼ばれる。自分が中断されたとき
 * （子の読み込み中の「中止」など）だけモードを戻し、どちらの場合も差し替え前のハンドラへ
 * 飛ぶ。Human68k は _INTVCS の時点の SR と SSP を PSP に記録して中断時に戻すので、
 * 差し替えた後に差し替え前の値を書き戻し、元のハンドラが同じ状態で呼ばれるようにする。
 */
static struct dos_psp *self_psp;
static uint8_t saved_mode;
static void *prev_ctrlc __asm__("ix_prev_ctrlc") __attribute__((used));
static void *prev_error __asm__("ix_prev_error") __attribute__((used));
static uint16_t prev_abort_sr;
static uint16_t abort_ccr __asm__("ix_abort_ccr") __attribute__((used));
static void *prev_abort_ssp;

void ix_ctrlc_entry(void) __asm__("ix_ctrlc_entry");
void ix_error_entry(void) __asm__("ix_error_entry");
static void on_abort(void) __asm__("ix_on_abort") __attribute__((used));

/* 飛び先を先に積み、レジスタを保ったまま rts で飛ぶ。CCR は直前に、中断したプロセスの値へ戻す */
__asm__("    .text\n"
        "ix_ctrlc_entry:\n"
        "    move.l  ix_prev_ctrlc,-(%sp)\n"
        "    bra.s   1f\n"
        "ix_error_entry:\n"
        "    move.l  ix_prev_error,-(%sp)\n"
        "1:  movem.l %d0-%d7/%a0-%a6,-(%sp)\n"
        "    jsr     ix_on_abort\n"
        "    movem.l (%sp)+,%d0-%d7/%a0-%a6\n"
        "    move.w  ix_abort_ccr,%ccr\n"
        "    rts\n");

static void set_vectors(void *ctrlc, void *error) {
    _dos_intvcs(VECTOR_CTRLC, ctrlc);
    _dos_intvcs(VECTOR_ERROR, error);
    self_psp->abort_sr = prev_abort_sr;
    self_psp->abort_ssp = prev_abort_ssp;
}

static void unhook_vectors(void) {
    set_vectors(prev_ctrlc, prev_error);
}

static void on_abort(void) {
    struct dos_psp *current = _dos_getpdb();
    if (current == self_psp) {
        reg_write8(TURBO_REG_MODE, saved_mode);
        unhook_vectors();
    }
    /* Human68k が中断時に使った値。子が別のベクタを設定すると、子の値は自分と異なる */
    abort_ccr = current->abort_sr;
}

static void hook_vectors(void) {
    self_psp = _dos_getpdb();
    prev_abort_sr = self_psp->abort_sr;
    prev_abort_ssp = self_psp->abort_ssp;
    /* 飛び先が空の瞬間を作らないよう、先に現在値を控えてから差し替える */
    prev_ctrlc = _dos_intvcg(VECTOR_CTRLC);
    prev_error = _dos_intvcg(VECTOR_ERROR);
    set_vectors((void *)ix_ctrlc_entry, (void *)ix_error_entry);
}

/* 最速でコマンドを実行し、呼ぶ前のモードに戻す。起動の失敗は EXIT_ERROR。 */
static int run_turbo(const char *command) {
    saved_mode = reg_read8(TURBO_REG_MODE);
    hook_vectors();
    reg_write8(TURBO_REG_MODE, TURBO_MODE_ON);
    fflush(stdout);
    int rc = system(command);
    reg_write8(TURBO_REG_MODE, saved_mode);
    unhook_vectors();
    if (rc < 0 || (shell_is_command_x() && (rc & EXIT_CLASS_MASK) == COMMAND_NOTFOUND)) {
        printf(TOOL_NAME ": コマンドを実行できません\n");
        return EXIT_ERROR;
    }
    return rc;
}

static int set_option(const char *option) {
    if (strcasecmp(option, "on") == 0) {
        reg_write8(TURBO_REG_MODE, TURBO_MODE_ON);
    } else if (strcasecmp(option, "off") == 0) {
        reg_write8(TURBO_REG_MODE, TURBO_MODE_OFF);
    } else if (strcasecmp(option, "auto") == 0) {
        switch (find_driver()) {
        case IX_FOUND:
            reg_write8(TURBO_REG_MODE, TURBO_MODE_AUTO);
            break;
        case IX_ABSENT:
            printf(TOOL_NAME ": 常駐していないので /auto は使えません\n");
            return EXIT_ERROR;
        default:
            printf(TOOL_NAME ": 常駐の有無を判定できないので /auto は使えません\n");
            return EXIT_ERROR;
        }
    } else {
        print_usage();
        return EXIT_ERROR;
    }
    return 0;
}

int main(void) {
    /* 引数は PSP のコマンドラインをそのまま使う（引用符と空白を保つ） */
    const struct dos_comline *comline = _dos_getpdb()->comline;
    char tail[sizeof(comline->buffer) + 1];
    memcpy(tail, comline->buffer, comline->len);
    tail[comline->len] = '\0';
    const char *arg = tail + strspn(tail, " \t");

    if (!detect()) {
        printf(TOOL_NAME ": 対応していない環境です\n");
        return EXIT_ERROR;
    }
    if (*arg == '\0') {
        print_status();
        return 0;
    }
    if (*arg == '/' || *arg == '-') {
        /* 1 行に複数のコマンドを並べると末尾に空白が付く */
        size_t end = strlen(tail);
        while (end > 0 && (tail[end - 1] == ' ' || tail[end - 1] == '\t'))
            tail[--end] = '\0';
        return set_option(arg + 1);
    }
    return run_turbo(arg);
}
