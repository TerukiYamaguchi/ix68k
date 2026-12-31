/*
 * プリンタ出力先の単体テスト（POSIX）: 書式、ファイル追記、書き込み失敗、
 * 戻らない書き込み、TCP の接続待ち・受信停止・切断・再接続。
 * 待ちは状態が変わるまで回す（打ち切りは ctest の TIMEOUT）。
 */
#define _DEFAULT_SOURCE
#include "app/printer_sink.h"
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define BIG_SIZE (4 * 1024 * 1024)

static uint8_t s_data[BIG_SIZE];
static int s_end, s_pos;

static int src_peek(void *ctx, uint8_t *out, int max) {
    (void)ctx;
    int n = s_end - s_pos < max ? s_end - s_pos : max;
    memcpy(out, s_data + s_pos, (size_t)n);
    return n;
}
static void src_consume(void *ctx, int n) {
    (void)ctx;
    s_pos += n;
}
static int src_pending(void *ctx) {
    (void)ctx;
    return s_end - s_pos;
}
static const printer_source_t SOURCE = {src_peek, src_consume, src_pending, NULL};

static void pump_until_usable(int want) {
    while (printer_sink_pump(&SOURCE) != want)
        usleep(1000);
}
static void pump_until_sent(void) {
    while (s_pos < s_end) {
        printer_sink_pump(&SOURCE);
        usleep(100);
    }
}
static void reset_source(int size) {
    s_pos = 0;
    s_end = size;
}

static void test_bad_spec(void) {
    char err[256];
    const char *bad[] = {"",
                         "out.prn",
                         "file:",
                         "tcp:localhost",
                         "tcp::9000",
                         "tcp:localhost:",
                         "tcp:localhost:0",
                         "tcp:localhost:65536",
                         "tcp:localhost:9x",
                         "file:/dev/null",
                         "file:/nonexistent-dir/x"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(printer_sink_open(bad[i], err, sizeof(err)) != 0);
        assert(err[0] && !printer_sink_active());
    }
}

static void check_file(const char *path, const char *prefix, int size) {
    FILE *f = fopen(path, "rb");
    assert(f);
    for (const char *p = prefix; *p; p++)
        assert(fgetc(f) == *p);
    for (int i = 0; i < size; i++)
        assert(fgetc(f) == s_data[i]);
    assert(fgetc(f) == EOF);
    fclose(f);
}

static void test_file_append(void) {
    char path[] = "/tmp/ix68k_printer_XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && write(fd, "old", 3) == 3);
    close(fd);
    char spec[64], err[256];
    snprintf(spec, sizeof(spec), "file:%s", path);
    assert(printer_sink_open(spec, err, sizeof(err)) == 0);
    reset_source(100000);
    printer_sink_close(&SOURCE); /* 終了時に残りを送る */
    assert(!printer_sink_active() && s_pos == s_end);
    check_file(path, "old", 100000);
    unlink(path);
}

/* フックは出力スレッドで走るので、共有する値は atomic に読み書きする。 */
static int s_fail, s_block, s_entered, s_left, s_calls;
static uint8_t s_written[256];
static int s_written_len;

#define LOAD(v)     __atomic_load_n(&(v), __ATOMIC_SEQ_CST)
#define STORE(v, x) __atomic_store_n(&(v), (x), __ATOMIC_SEQ_CST)

static int hook(const uint8_t *buf, int n) {
    __atomic_add_fetch(&s_calls, 1, __ATOMIC_SEQ_CST);
    STORE(s_entered, 1);
    while (LOAD(s_block))
        usleep(1000);
    int take = n < 3 ? n : 3; /* 部分書き込み */
    int len = LOAD(s_written_len);
    if (LOAD(s_fail) || len + take > (int)sizeof(s_written))
        take = -1;
    else {
        memcpy(s_written + len, buf, (size_t)take);
        STORE(s_written_len, len + take);
    }
    STORE(s_left, 1);
    return take;
}

static void test_write_failure_and_hang(void) {
    char err[256];
    printer_sink_set_write_hook(hook);
    char path[] = "/tmp/ix68k_printer_XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    close(fd);
    char spec[64];
    snprintf(spec, sizeof(spec), "file:%s", path);
    assert(printer_sink_open(spec, err, sizeof(err)) == 0);
    STORE(s_fail, 1);
    reset_source(100);
    pump_until_usable(0);
    assert(s_pos == 0);
    STORE(s_fail, 0);
    pump_until_usable(1);
    pump_until_sent();
    assert(LOAD(s_written_len) == 100 && memcmp(s_written, s_data, 100) == 0);

    STORE(s_block, 1);
    STORE(s_entered, 0);
    reset_source(10);
    while (!LOAD(s_entered)) {
        printer_sink_pump(&SOURCE);
        usleep(1000);
    }
    for (int i = 0; i < 100; i++)
        printer_sink_pump(&SOURCE); /* 戻らない書き込みの間も呼び出しは返る */
    printer_sink_close(&SOURCE);    /* 期限で打ち切って返る */
    assert(s_pos == 0);
    const int calls = LOAD(s_calls);
    STORE(s_left, 0);
    STORE(s_block, 0);
    while (!LOAD(s_left))
        usleep(1000);
    usleep(100000);
    assert(LOAD(s_calls) == calls); /* 打ち切った後は次の書き込みを始めない */
    printer_sink_set_write_hook(NULL);
    unlink(path);
}

/* ファイルサイズの上限に達しても、プロセスは終了せず再試行に回る。 */
static void test_file_size_limit(void) {
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        char path[] = "/tmp/ix68k_printer_XXXXXX";
        int fd = mkstemp(path);
        assert(fd >= 0);
        close(fd);
        struct rlimit limit = {.rlim_cur = 1000, .rlim_max = 1000};
        assert(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        char spec[64], err[256];
        snprintf(spec, sizeof(spec), "file:%s", path);
        assert(printer_sink_open(spec, err, sizeof(err)) == 0);
        reset_source(5000);
        pump_until_usable(0);
        assert(s_pos == 1000);
        unlink(path);
        _exit(0);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static int listen_on(int *port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons((uint16_t)*port)};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    assert(getsockname(fd, (struct sockaddr *)&addr, &len) == 0);
    *port = ntohs(addr.sin_port);
    assert(listen(fd, 1) == 0);
    return fd;
}

static int readable(int fd) {
    struct pollfd p = {.fd = fd, .events = POLLIN};
    return poll(&p, 1, 1) > 0;
}

static int accept_while_pumping(int server) {
    while (!readable(server))
        printer_sink_pump(&SOURCE);
    int fd = accept(server, NULL, NULL);
    assert(fd >= 0);
    return fd;
}

static void receive(int fd, int from, int size) {
    static uint8_t buf[65536];
    int got = from;
    while (got < size) {
        printer_sink_pump(&SOURCE);
        if (!readable(fd))
            continue;
        ssize_t n = read(fd, buf, sizeof(buf));
        assert(n > 0 && got + n <= size);
        assert(memcmp(buf, s_data + got, (size_t)n) == 0);
        got += (int)n;
    }
}

static void test_tcp(void) {
    /* 待ち受けのないポートを作る */
    int port = 0;
    int server = listen_on(&port);
    close(server);
    char spec[64], err[256];
    snprintf(spec, sizeof(spec), "tcp:127.0.0.1:%d", port);
    reset_source(10);
    assert(printer_sink_open(spec, err, sizeof(err)) == 0);
    pump_until_usable(0);
    assert(s_pos == 0);

    server = listen_on(&port);
    int client = accept_while_pumping(server);
    receive(client, 0, 10);
    pump_until_sent();
    pump_until_usable(1);

    /* 受信を止めてから読む。相手は何も返さないが、同じ接続で全部届く。 */
    reset_source(BIG_SIZE);
    for (int i = 0; i < 2000; i++) {
        printer_sink_pump(&SOURCE);
        usleep(100);
    }
    receive(client, 0, BIG_SIZE);
    assert(!readable(server));

    /* 切断と再接続 */
    pump_until_sent();
    close(client);
    pump_until_usable(0);
    reset_source(1000);
    client = accept_while_pumping(server);
    receive(client, 0, 1000);
    pump_until_sent();

    /* 送っている途中で切れたら、再接続の後は切れた位置より先が末尾まで続けて届く。 */
    reset_source(BIG_SIZE);
    while (s_pos == 0)
        printer_sink_pump(&SOURCE);
    close(client);
    pump_until_usable(0);
    const int sent_before = s_pos;
    assert(sent_before < BIG_SIZE);
    client = accept_while_pumping(server);
    static uint8_t tail[BIG_SIZE];
    int got = 0;
    while (s_pos < s_end || got < s_end - sent_before) {
        printer_sink_pump(&SOURCE);
        if (!readable(client))
            continue;
        ssize_t n = read(client, tail + got, (size_t)(BIG_SIZE - got));
        assert(n > 0);
        got += (int)n;
    }
    /* 切断の検知までに送れた分は失われ得るので、開始位置は受信量から決まる。 */
    assert(memcmp(tail, s_data + BIG_SIZE - got, (size_t)got) == 0);

    printer_sink_close(&SOURCE);
    assert(!printer_sink_active());
    close(client);
    close(server);
}

static int s_connected, s_release, s_partial_left;

/* 最初の送信を 3 バイトで打ち切り、その後は送らない。 */
static int send_three_then_stall(int n) {
    int left = LOAD(s_partial_left);
    int take = n < left ? n : left;
    STORE(s_partial_left, left - take);
    return take;
}

/* 依頼の一部だけを送って切れたら、再接続の後は残りの先頭から届く。 */
static void test_partial_send_then_disconnect(void) {
    int port = 0;
    int server = listen_on(&port);
    char spec[64], err[256];
    snprintf(spec, sizeof(spec), "tcp:127.0.0.1:%d", port);
    STORE(s_partial_left, 3);
    printer_sink_set_send_hook(send_three_then_stall);
    reset_source(100);
    assert(printer_sink_open(spec, err, sizeof(err)) == 0);
    int client = accept_while_pumping(server);
    receive(client, 0, 3);
    while (s_pos < 3)
        printer_sink_pump(&SOURCE);
    close(client);
    pump_until_usable(0);
    assert(s_pos == 3);
    STORE(s_partial_left, BIG_SIZE);
    client = accept_while_pumping(server);
    receive(client, 3, 100);
    pump_until_sent();
    printer_sink_close(&SOURCE);
    printer_sink_set_send_hook(NULL);
    close(client);
    close(server);
}

static void block_before_send(void) {
    STORE(s_connected, 1);
    while (!LOAD(s_release))
        usleep(1000);
}

/* 接続待ちなどで終了期限を過ぎたら、送信を始めない。 */
static void test_no_send_after_deadline(void) {
    int port = 0;
    int server = listen_on(&port);
    char spec[64], err[256];
    snprintf(spec, sizeof(spec), "tcp:127.0.0.1:%d", port);
    printer_sink_set_presend_hook(block_before_send);
    reset_source(10);
    assert(printer_sink_open(spec, err, sizeof(err)) == 0);
    while (!LOAD(s_connected)) {
        printer_sink_pump(&SOURCE);
        usleep(1000);
    }
    printer_sink_close(&SOURCE); /* 期限で打ち切って返る */
    STORE(s_release, 1);
    int client = accept(server, NULL, NULL);
    assert(client >= 0);
    usleep(100000);
    assert(!readable(client));
    close(client);
    close(server);
}

int main(void) {
    for (int i = 0; i < BIG_SIZE; i++)
        s_data[i] = (uint8_t)(i * 7 + i / 251);
    test_bad_spec();
    test_file_append();
    test_file_size_limit();
    test_tcp();
    test_partial_send_then_disconnect();
    /* 打ち切ったスレッドが残り、出力先を開き直せないので、別のプロセスで走らせる */
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        test_no_send_after_deadline();
        _exit(0);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    test_write_failure_and_hang(); /* 同じ理由で最後に置く */
    puts("printer_sink_test: OK");
    return 0;
}
