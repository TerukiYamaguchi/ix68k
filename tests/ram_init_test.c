/*
 * メインRAMの初期化（app/ram_init.c、Issue #12）の単体テスト。
 * SplitMix64 の出力列が公開されている値と一致すること、上位バイトから順に
 * （ビッグエンディアンで）書くこと、文字列の解釈を確かめる。
 */
#include "app/ram_init.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* SplitMix64 の既知の出力列（seed=0 と seed=1234567 の先頭3語）。 */
static const uint64_t kSeed0Outputs[] = {0xE220A8397B1DCDAFull, 0x6E789E6AA1B965F4ull,
                                         0x06C45D188009454Full};
static const uint64_t kSeed1234567Outputs[] = {6457827717110365317ull, 3203168211198807973ull,
                                               9817491932198370423ull};

#define OUTPUT_COUNT (sizeof(kSeed0Outputs) / sizeof(kSeed0Outputs[0]))

static void test_splitmix64(void) {
    uint64_t state = 0;
    for (size_t i = 0; i < OUTPUT_COUNT; i++)
        assert(x68k_ram_init_splitmix64_next(&state) == kSeed0Outputs[i]);
    state = 1234567u;
    for (size_t i = 0; i < OUTPUT_COUNT; i++)
        assert(x68k_ram_init_splitmix64_next(&state) == kSeed1234567Outputs[i]);
    puts("test_splitmix64: OK");
}

/* 8の倍数でない長さも、出力列の先頭から上位バイト順に切り詰めて書く。 */
static void test_fill_random_big_endian(void) {
    uint8_t buf[OUTPUT_COUNT * 8u - 3u];
    memset(buf, 0xA5, sizeof(buf));
    x68k_ram_init_fill(buf, sizeof(buf), X68K_RAM_INIT_RANDOM, 0);
    for (size_t i = 0; i < sizeof(buf); i++) {
        uint64_t word = kSeed0Outputs[i / 8u];
        unsigned shift = (7u - (unsigned)(i % 8u)) * 8u;
        assert(buf[i] == (uint8_t)(word >> shift));
    }
    assert(buf[0] == 0xE2 && buf[7] == 0xAF && buf[8] == 0x6E);

    /* 同じシードなら同じ内容、違うシードなら違う内容。 */
    uint8_t a[64], b[64];
    x68k_ram_init_fill(a, sizeof(a), X68K_RAM_INIT_RANDOM, 42u);
    x68k_ram_init_fill(b, sizeof(b), X68K_RAM_INIT_RANDOM, 42u);
    assert(memcmp(a, b, sizeof(a)) == 0);
    x68k_ram_init_fill(b, sizeof(b), X68K_RAM_INIT_RANDOM, 43u);
    assert(memcmp(a, b, sizeof(a)) != 0);
    puts("test_fill_random_big_endian: OK");
}

static void test_fill_zero_and_off(void) {
    uint8_t buf[17];
    memset(buf, 0xA5, sizeof(buf));
    x68k_ram_init_fill(buf, sizeof(buf), X68K_RAM_INIT_OFF, 0);
    for (size_t i = 0; i < sizeof(buf); i++)
        assert(buf[i] == 0xA5);
    x68k_ram_init_fill(buf, sizeof(buf), X68K_RAM_INIT_ZERO, 0);
    for (size_t i = 0; i < sizeof(buf); i++)
        assert(buf[i] == 0);
    puts("test_fill_zero_and_off: OK");
}

static void test_parse(void) {
    x68k_ram_init_mode_t mode;
    assert(x68k_ram_init_parse_mode("off", &mode) && mode == X68K_RAM_INIT_OFF);
    assert(x68k_ram_init_parse_mode("ZERO", &mode) && mode == X68K_RAM_INIT_ZERO);
    assert(x68k_ram_init_parse_mode("Random", &mode) && mode == X68K_RAM_INIT_RANDOM);
    assert(!x68k_ram_init_parse_mode("", &mode));
    assert(!x68k_ram_init_parse_mode("rand", &mode));
    assert(!x68k_ram_init_parse_mode("randomx", &mode));
    assert(strcmp(x68k_ram_init_mode_name(X68K_RAM_INIT_RANDOM), "random") == 0);

    uint64_t seed;
    assert(x68k_ram_init_parse_seed("0", &seed) && seed == 0);
    assert(x68k_ram_init_parse_seed("12345", &seed) && seed == 12345u);
    assert(x68k_ram_init_parse_seed("18446744073709551615", &seed) && seed == UINT64_MAX);
    assert(x68k_ram_init_parse_seed("0x0123456789abcdef", &seed) &&
           seed == 0x0123456789ABCDEFull);
    assert(x68k_ram_init_parse_seed("0XFFFFFFFFFFFFFFFF", &seed) && seed == UINT64_MAX);
    static const char *const bad[] = {"",
                                      "0x",
                                      "-1",
                                      "+1",
                                      " 1",
                                      "1 ",
                                      "12a",
                                      "1e3",
                                      "0x1g",
                                      "18446744073709551616",
                                      "0x10000000000000000"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        assert(!x68k_ram_init_parse_seed(bad[i], &seed));
    puts("test_parse: OK");
}

static void test_make_seed(void) {
    assert(x68k_ram_init_make_seed(1u) != x68k_ram_init_make_seed(2u));
    assert(x68k_ram_init_make_seed(0) == kSeed0Outputs[0]);
    puts("test_make_seed: OK");
}

int main(void) {
    test_splitmix64();
    test_fill_random_big_endian();
    test_fill_zero_and_off();
    test_parse();
    test_make_seed();
    puts("ram_init_test: 全テストOK");
    return 0;
}
