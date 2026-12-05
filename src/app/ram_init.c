#include "app/ram_init.h"

#include <ctype.h>
#include <string.h>

/* SplitMix64 の定数（Steele, Lea, Flood "Fast Splittable Pseudorandom Number Generators"）。 */
#define SPLITMIX64_GAMMA 0x9E3779B97F4A7C15ull
#define SPLITMIX64_MUL1  0xBF58476D1CE4E5B9ull
#define SPLITMIX64_MUL2  0x94D049BB133111EBull

#define BYTES_PER_WORD 8u
#define BITS_PER_BYTE  8u

static const char *const kModeNames[] = {"off", "zero", "random"};

/* ASCII の大文字小文字を区別しない比較（strcasecmp はプラットフォームで名前が違う）。 */
static int equals_ignore_case(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

int x68k_ram_init_parse_mode(const char *text, x68k_ram_init_mode_t *out) {
    for (size_t i = 0; i < sizeof(kModeNames) / sizeof(kModeNames[0]); i++) {
        if (equals_ignore_case(text, kModeNames[i])) {
            *out = (x68k_ram_init_mode_t)i;
            return 1;
        }
    }
    return 0;
}

static int digit_value(char c, unsigned base, unsigned *out) {
    unsigned v;
    if (c >= '0' && c <= '9')
        v = (unsigned)(c - '0');
    else if (c >= 'a' && c <= 'f')
        v = (unsigned)(c - 'a') + 10u;
    else if (c >= 'A' && c <= 'F')
        v = (unsigned)(c - 'A') + 10u;
    else
        return 0;
    if (v >= base)
        return 0;
    *out = v;
    return 1;
}

int x68k_ram_init_parse_seed(const char *text, uint64_t *out) {
    unsigned base = 10u;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16u;
        text += 2;
    }
    if (*text == '\0')
        return 0;
    /* strtoull は先頭の空白・符号を受け付け、負数を折り返すため自前で解釈する。 */
    uint64_t value = 0;
    for (; *text; text++) {
        unsigned digit;
        if (!digit_value(*text, base, &digit))
            return 0;
        if (value > (UINT64_MAX - digit) / base)
            return 0;
        value = value * base + digit;
    }
    *out = value;
    return 1;
}

const char *x68k_ram_init_mode_name(x68k_ram_init_mode_t mode) {
    return (size_t)mode < sizeof(kModeNames) / sizeof(kModeNames[0]) ? kModeNames[mode] : "?";
}

uint64_t x68k_ram_init_splitmix64_next(uint64_t *state) {
    uint64_t z = (*state += SPLITMIX64_GAMMA);
    z = (z ^ (z >> 30)) * SPLITMIX64_MUL1;
    z = (z ^ (z >> 27)) * SPLITMIX64_MUL2;
    return z ^ (z >> 31);
}

uint64_t x68k_ram_init_make_seed(uint64_t entropy) {
    uint64_t state = entropy;
    return x68k_ram_init_splitmix64_next(&state);
}

static void fill_random(uint8_t *buf, size_t size, uint64_t seed) {
    uint64_t state = seed;
    size_t pos = 0;
    while (pos < size) {
        uint64_t word = x68k_ram_init_splitmix64_next(&state);
        for (unsigned i = 0; i < BYTES_PER_WORD && pos < size; i++) {
            unsigned shift = (BYTES_PER_WORD - 1u - i) * BITS_PER_BYTE;
            buf[pos++] = (uint8_t)(word >> shift);
        }
    }
}

void x68k_ram_init_fill(uint8_t *buf, size_t size, x68k_ram_init_mode_t mode, uint64_t seed) {
    switch (mode) {
    case X68K_RAM_INIT_ZERO:
        memset(buf, 0, size);
        break;
    case X68K_RAM_INIT_RANDOM:
        fill_random(buf, size, seed);
        break;
    case X68K_RAM_INIT_OFF:
        break;
    }
}
