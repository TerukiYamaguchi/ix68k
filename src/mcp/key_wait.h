/* ゲストがキー入力を待っているかの判定（MCP の KEY CHECK / KEY WAIT、Issue #24）。
 * CPU・バスへの依存は key_wait_env_t に閉じ込め、合成した ROM で単体試験できるようにする。
 *
 * 判定は状態だけを使い、経過時間・回数・割合の閾値は持たない。2 経路:
 *   A: ROM の _B_KEYINP がキーバッファを待つループにいる（割り込みで中断中を含む）
 *   D: Human68k の入力系 DOS コール（OS ワーク $1C08 / $1C0A）の中にいる */
#ifndef IX68K_MCP_KEY_WAIT_H
#define IX68K_MCP_KEY_WAIT_H

#include <stdint.h>

typedef struct {
    void *ctx;
    /* CPU から見た物理の ROM。起動時の検索と、照合の比較元。 */
    uint8_t (*rom_byte)(void *ctx, uint32_t addr);
    /* 論理番地の非侵襲読み出し（スーパーバイザのプログラム空間 / データ空間）。
     * 成功は 0、変換できなければ -1。 */
    int (*read_code)(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len);
    int (*read_data)(void *ctx, uint32_t addr, uint8_t *buf, uint32_t len);
    uint32_t (*pc)(void *ctx);
    uint32_t (*a7)(void *ctx);
    int (*supervisor)(void *ctx);
    int (*irq_mask)(void *ctx);
    /* 例外フレームにフォーマットワードがある（68010 以降）。 */
    int (*format_frame)(void *ctx);
    /* キーボードから受信 FIFO へ受理したバイト数の累計。 */
    uint32_t (*rx_count)(void *ctx);
    /* 入力の送出中（PASTE・-type・受信の未読）。 */
    int (*input_busy)(void *ctx);
} key_wait_env_t;

typedef struct {
    /* ROM の検索結果。0 なら判定できない。 */
    uint32_t loop_head, loop_len, peek_start, peek_end;

    /* 入力の世代。どちらかが変わったら L と覗きの観測を捨てる。 */
    int have_generation;
    uint32_t rx_count, read_pointer;

    /* A: 待ちループ本体の A7（L）。割り込み中の判定に使う。 */
    int have_level;
    uint32_t level;

    /* D: 現在の入力要求の中でキーバッファを覗いた。 */
    int peeked;
    /* D: ゲストが発行した入力系 DOS コール（番号ごとの 1 ビット）。 */
    uint32_t issued;
} key_wait_t;

/* ROM を検索して状態を初期化する。 */
void key_wait_init(key_wait_t *kw, const key_wait_env_t *env);
/* 観測を捨てる（入力の投入・停止中の書き込み・STEP）。 */
void key_wait_discard(key_wait_t *kw);
/* 加えて入力の世代と DOS コールの発行履歴を忘れる（RESET）。 */
void key_wait_reset(key_wait_t *kw);
/* CPU 実行のチャンクごとに呼ぶ。 */
void key_wait_sample(key_wait_t *kw, const key_wait_env_t *env);
/* Line-F 例外の命令語。 */
void key_wait_linef(key_wait_t *kw, const key_wait_env_t *env, uint16_t opword);
/* スナップショットに保存・復元する DOS コールの発行履歴。 */
uint32_t key_wait_history(const key_wait_t *kw);
void key_wait_set_history(key_wait_t *kw, uint32_t history);
/* いま入力を待っていれば 1。 */
int key_wait_is_waiting(key_wait_t *kw, const key_wait_env_t *env);

#endif
