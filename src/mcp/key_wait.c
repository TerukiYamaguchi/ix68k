#include "mcp/key_wait.h"
#include <string.h>

#define ROM_SEARCH_BASE 0xFE0000u
#define ROM_SEARCH_END  0x1000000u

/* IOCS と Human68k のワーク。 */
#define KEY_BUFFER_COUNT 0x812u  /* word */
#define KEY_BUFFER_READ  0x818u  /* long */
#define DOS_DEPTH        0x1C08u /* word。DOS コールの処理の深さ */
#define DOS_COMMAND      0x1C0Au /* byte。一番外側の DOS コールの番号 */

#define DOS_OPWORD_HIGH     0xFF00u
#define EXCEPTION_PC_PLAIN  4u /* 中断前の A7 から、積まれた PC まで（68000） */
#define EXCEPTION_PC_FORMAT 6u /* 同（フォーマットワードがある CPU） */
#define RETURN_SIZE         4u

#define PEEK_RANGE_MAX     0x40u /* 覗くサブルーチンの rts を探す上限 */
#define LOOP_BODY_LAST     4u    /* 待ちループ本体の最後の命令（先頭からの位置） */
#define LOOP_RETURN_OFFSET 2u    /* 覗くサブルーチンから戻る番地（同上） */
#define ANY_BYTE           0x100 /* パターンの任意の 1 バイト */
#define RTS_HIGH           0x4Eu
#define RTS_LOW            0x75u

/* 待ちループ: bsr.s peek / swap d0 / beq / clr.w d0 / (取り出し) / swap d0 / rts。
 * 絶対番地が long の形（IPLROM・XVI・CO）と word の形（030・16MHz 版）。 */
static const uint16_t k_loop_long[] = {0x61, ANY_BYTE, 0x48, 0x40, 0x67, 0xFA, 0x42, 0x40,
                                       0x23, 0xC8,     0x00, 0x00, 0x08, 0x18, 0x53, 0x79,
                                       0x00, 0x00,     0x08, 0x12, 0x48, 0x40, 0x4E, 0x75};
static const uint16_t k_loop_word[] = {0x61, ANY_BYTE, 0x48, 0x40, 0x67, 0xFA, 0x42,
                                       0x40, 0x21,     0xC8, 0x08, 0x18, 0x53, 0x78,
                                       0x08, 0x12,     0x48, 0x40, 0x4E, 0x75};
/* 覗くサブルーチンの先頭: clr.l d0 / tst.w $0812。 */
static const uint16_t k_peek_long[] = {0x42, 0x80, 0x4A, 0x79, 0x00, 0x00, 0x08, 0x12};
static const uint16_t k_peek_word[] = {0x42, 0x80, 0x4A, 0x78, 0x08, 0x12};

/* 標準入力を待つ DOS コール: _GETCHAR / _INKEY / _GETC / _GETS / _GETSS。
 * _FGETC などはファイルの読み出しにも使うので含めない。 */
static const uint8_t k_input_calls[] = {0x01, 0x07, 0x08, 0x0A, 0x1A};

#define PATTERN_LEN(p) ((uint32_t)(sizeof(p) / sizeof((p)[0])))

static int rom_matches(const key_wait_env_t *env, uint32_t addr, const uint16_t *pattern,
                       uint32_t len) {
    if (addr < ROM_SEARCH_BASE || addr + len > ROM_SEARCH_END)
        return 0;
    for (uint32_t i = 0; i < len; i++)
        if (pattern[i] != ANY_BYTE && env->rom_byte(env->ctx, addr + i) != pattern[i])
            return 0;
    return 1;
}

/* 偶数番地を検索し、一致した数を返す。最後の一致を *found に入れる。 */
static int rom_search(const key_wait_env_t *env, const uint16_t *pattern, uint32_t len,
                      uint32_t *found) {
    int count = 0;
    for (uint32_t addr = ROM_SEARCH_BASE; addr + len <= ROM_SEARCH_END; addr += 2) {
        if (rom_matches(env, addr, pattern, len)) {
            *found = addr;
            count++;
        }
    }
    return count;
}

static void find_wait_loop(key_wait_t *kw, const key_wait_env_t *env) {
    uint32_t at_long = 0, at_word = 0;
    const int n_long = rom_search(env, k_loop_long, PATTERN_LEN(k_loop_long), &at_long);
    const int n_word = rom_search(env, k_loop_word, PATTERN_LEN(k_loop_word), &at_word);
    if (n_long + n_word != 1)
        return;
    const uint32_t head = n_long ? at_long : at_word;
    const uint8_t disp = env->rom_byte(env->ctx, head + 1);
    if (disp == 0 || (disp & 1u) || disp >= 0x80u)
        return;
    const uint32_t peek = head + 2u + disp;
    if (!rom_matches(env, peek, n_long ? k_peek_long : k_peek_word,
                     n_long ? PATTERN_LEN(k_peek_long) : PATTERN_LEN(k_peek_word)))
        return;
    for (uint32_t addr = peek;
         addr + 2u <= peek + PEEK_RANGE_MAX && addr + 2u <= ROM_SEARCH_END; addr += 2) {
        if (env->rom_byte(env->ctx, addr) == RTS_HIGH &&
            env->rom_byte(env->ctx, addr + 1) == RTS_LOW) {
            kw->loop_head = head;
            kw->loop_len = n_long ? PATTERN_LEN(k_loop_long) : PATTERN_LEN(k_loop_word);
            kw->peek_start = peek;
            kw->peek_end = addr + 2u;
            return;
        }
    }
}

void key_wait_init(key_wait_t *kw, const key_wait_env_t *env) {
    memset(kw, 0, sizeof(*kw));
    find_wait_loop(kw, env);
}

void key_wait_discard(key_wait_t *kw) {
    kw->have_level = 0;
    kw->peeked = 0;
}

void key_wait_reset(key_wait_t *kw) {
    key_wait_discard(kw);
    kw->have_generation = 0;
    kw->issued = 0;
}

uint32_t key_wait_history(const key_wait_t *kw) {
    return kw->issued;
}

void key_wait_set_history(key_wait_t *kw, uint32_t history) {
    kw->issued = history;
}

static int read_data_be(const key_wait_env_t *env, uint32_t addr, uint32_t size,
                        uint32_t *value) {
    uint8_t buf[4];
    if (env->read_data(env->ctx, addr, buf, size) != 0)
        return -1;
    *value = 0;
    for (uint32_t i = 0; i < size; i++)
        *value = (*value << 8) | buf[i];
    return 0;
}

/* 入力の世代を更新し、未処理の入力がなければ 1。世代が変わったら観測を捨てる。 */
static int sync_input(key_wait_t *kw, const key_wait_env_t *env) {
    uint32_t buffered = 0, pointer = 0;
    if (read_data_be(env, KEY_BUFFER_COUNT, 2, &buffered) != 0 ||
        read_data_be(env, KEY_BUFFER_READ, 4, &pointer) != 0)
        return 0;
    const uint32_t rx = env->rx_count(env->ctx);
    if (kw->have_generation && (rx != kw->rx_count || pointer != kw->read_pointer))
        key_wait_discard(kw);
    kw->have_generation = 1;
    kw->rx_count = rx;
    kw->read_pointer = pointer;
    return buffered == 0 && !env->input_busy(env->ctx);
}

/* 論理番地の内容が ROM と同じか（別の割り当てや書き換えた写しを除く）。 */
static int code_matches_rom(const key_wait_env_t *env, uint32_t start, uint32_t end) {
    uint8_t buf[16];
    for (uint32_t addr = start; addr < end;) {
        uint32_t len = end - addr;
        if (len > sizeof(buf))
            len = sizeof(buf);
        if (env->read_code(env->ctx, addr, buf, len) != 0)
            return 0;
        for (uint32_t i = 0; i < len; i++)
            if (buf[i] != env->rom_byte(env->ctx, addr + i))
                return 0;
        addr += len;
    }
    return 1;
}

static int loop_code_matches(const key_wait_t *kw, const key_wait_env_t *env) {
    return code_matches_rom(env, kw->loop_head, kw->loop_head + kw->loop_len) &&
           code_matches_rom(env, kw->peek_start, kw->peek_end);
}

static int pc_in_loop_body(const key_wait_t *kw, uint32_t pc) {
    return pc >= kw->loop_head && pc <= kw->loop_head + LOOP_BODY_LAST;
}

static int pc_in_peek(const key_wait_t *kw, uint32_t pc) {
    return pc >= kw->peek_start && pc < kw->peek_end;
}

static int returns_to_loop(const key_wait_t *kw, const key_wait_env_t *env, uint32_t stack) {
    uint32_t back = 0;
    return read_data_be(env, stack, RETURN_SIZE, &back) == 0 &&
           back == kw->loop_head + LOOP_RETURN_OFFSET;
}

static int pc_in_wait_loop(const key_wait_t *kw, const key_wait_env_t *env, uint32_t pc) {
    if (pc_in_loop_body(kw, pc))
        return 1;
    /* 覗くサブルーチンは _B_KEYSNS も呼ぶので、戻り番地で待ちループからの呼び出しと区別する */
    return pc_in_peek(kw, pc) && returns_to_loop(kw, env, env->a7(env->ctx));
}

/* 割り込み処理中: 例外フレームの戻り先が、L の位置で中断した待ちループか。 */
static int interrupted_loop(const key_wait_t *kw, const key_wait_env_t *env) {
    if (!kw->have_level || env->a7(env->ctx) >= kw->level)
        return 0;
    const uint32_t offset =
        env->format_frame(env->ctx) ? EXCEPTION_PC_FORMAT : EXCEPTION_PC_PLAIN;
    uint32_t pc = 0;
    if (read_data_be(env, kw->level - offset, 4, &pc) == 0 && pc_in_loop_body(kw, pc))
        return 1;
    /* 覗くサブルーチンはスタックを使わないので、戻り番地の下がフレーム */
    return returns_to_loop(kw, env, kw->level - RETURN_SIZE) &&
           read_data_be(env, kw->level - RETURN_SIZE - offset, 4, &pc) == 0 &&
           pc_in_peek(kw, pc);
}

void key_wait_sample(key_wait_t *kw, const key_wait_env_t *env) {
    if (!kw->loop_head)
        return;
    if (!env->supervisor(env->ctx)) {
        kw->have_level = 0;
        return;
    }
    const uint32_t pc = env->pc(env->ctx);
    /* 大半の採取はここで終わる。メモリを読むのは候補の番地のときだけ */
    if (!pc_in_loop_body(kw, pc) && !pc_in_peek(kw, pc)) {
        if (kw->have_level && env->a7(env->ctx) >= kw->level)
            kw->have_level = 0;
        return;
    }
    /* 未処理の入力がある間は記録しない。FIFO に次のバイトが残ったまま待ちループに戻った後、
     * それを読んでからバッファに積むまでの間に、古い観測で成立させないため */
    if (!sync_input(kw, env) || !loop_code_matches(kw, env))
        return;
    /* 割り込みハンドラの _B_KEYSNS は、割り込みマスクで除く */
    if (env->irq_mask(env->ctx) == 0)
        kw->peeked = 1;
    if (pc_in_wait_loop(kw, env, pc)) {
        kw->level = env->a7(env->ctx) + (pc_in_peek(kw, pc) ? RETURN_SIZE : 0u);
        kw->have_level = 1;
    } else if (kw->have_level && env->a7(env->ctx) >= kw->level) {
        kw->have_level = 0;
    }
}

/* 入力系 DOS コールの番号なら、その添字。違えば -1。 */
static int input_call_index(uint32_t number) {
    for (int i = 0; i < (int)sizeof(k_input_calls); i++)
        if (k_input_calls[i] == number)
            return i;
    return -1;
}

void key_wait_linef(key_wait_t *kw, const key_wait_env_t *env, uint16_t opword) {
    if ((opword & DOS_OPWORD_HIGH) != DOS_OPWORD_HIGH)
        return;
    const int index = input_call_index(opword & 0xFFu);
    if (index < 0)
        return;
    kw->issued |= 1u << index;
    uint32_t depth = 0;
    /* 深さ 0 での発行は新しい入力要求の始まり。それより前の覗きは使わない。
     * 深さが読めないときも、前の要求の覗きは引き継がない */
    if (read_data_be(env, DOS_DEPTH, 2, &depth) != 0 || depth == 0)
        kw->peeked = 0;
}

static int in_input_call(const key_wait_t *kw, const key_wait_env_t *env) {
    uint32_t depth = 0, number = 0;
    if (!kw->peeked || read_data_be(env, DOS_DEPTH, 2, &depth) != 0 || depth == 0 ||
        read_data_be(env, DOS_COMMAND, 1, &number) != 0)
        return 0;
    const int index = input_call_index(number);
    return index >= 0 && (kw->issued & (1u << index)) != 0;
}

int key_wait_is_waiting(key_wait_t *kw, const key_wait_env_t *env) {
    if (!sync_input(kw, env))
        return 0;
    if (kw->loop_head && env->supervisor(env->ctx) &&
        (pc_in_wait_loop(kw, env, env->pc(env->ctx)) || interrupted_loop(kw, env)) &&
        loop_code_matches(kw, env))
        return 1;
    return in_input_call(kw, env);
}
