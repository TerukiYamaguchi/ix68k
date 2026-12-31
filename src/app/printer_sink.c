#ifndef _WIN32
#define _DEFAULT_SOURCE
#else
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <io.h>
#endif

#include "app/printer_sink.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#include "platform/win_compat.h" /* fopen を UTF-8 のパスに対応させる */
typedef SOCKET sock_t;
#define SOCK_NONE INVALID_SOCKET
#else
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int sock_t;
#define SOCK_NONE (-1)
#endif

#define CHUNK_SIZE         4096
#define IDLE_SLEEP_MS      5
#define RETRY_MS           1000
#define CONNECT_TIMEOUT_MS 3000
#define CONNECT_SLICE_MS   50
#define CLOSE_TIMEOUT_MS   2000
#define CLOSE_POLL_MS      10
#define PREFIX_FILE        "file:"
#define PREFIX_TCP         "tcp:"

typedef enum { SINK_FILE, SINK_TCP } sink_kind_t;

/* 期限を過ぎてもスレッドが触り続けられるよう、すべて静的領域に置く。 */
static struct {
    int active;
    sink_kind_t kind;
    FILE *file;
    struct addrinfo *addrs;
    sock_t sock; /* 出力スレッドだけが使う */
    printer_write_fn write_hook;
    void (*presend_hook)(void);
    int (*send_hook)(int n);
    /* 以下は mutex で守る。job は done < len の間だけスレッドが読み、
     * それ以外は呼び出し側が書き換える。 */
    uint8_t job[CHUNK_SIZE];
    int len, done, taken;
    int usable, stop, exited;
    uint64_t close_deadline; /* 0=終了処理の前 */
#ifdef _WIN32
    SRWLOCK lock;
    HANDLE thread;
#else
    pthread_mutex_t lock;
    pthread_t thread;
#endif
} s = {
    .sock = SOCK_NONE,
#ifdef _WIN32
    .lock = SRWLOCK_INIT,
#else
    .lock = PTHREAD_MUTEX_INITIALIZER,
#endif
};

/* ---- OS 差の吸収 ---- */

#ifdef _WIN32
static void lock(void) {
    AcquireSRWLockExclusive(&s.lock);
}
static int try_lock(void) {
    return TryAcquireSRWLockExclusive(&s.lock) != 0;
}
static void unlock(void) {
    ReleaseSRWLockExclusive(&s.lock);
}
static uint64_t now_ms(void) {
    return GetTickCount64();
}
static void sleep_ms(int ms) {
    Sleep((DWORD)ms);
}
static void sock_close(sock_t fd) {
    closesocket(fd);
}
static int sock_would_block(void) {
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR || e == WSAEINPROGRESS;
}
static int sock_set_nonblocking(sock_t fd) {
    u_long on = 1;
    return ioctlsocket(fd, FIONBIO, &on) == 0;
}
#else
static void lock(void) {
    pthread_mutex_lock(&s.lock);
}
static int try_lock(void) {
    return pthread_mutex_trylock(&s.lock) == 0;
}
static void unlock(void) {
    pthread_mutex_unlock(&s.lock);
}
static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
static void sleep_ms(int ms) {
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}
static void sock_close(sock_t fd) {
    close(fd);
}
static int sock_would_block(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == EINPROGRESS;
}
static int sock_set_nonblocking(sock_t fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}
#endif

static const char *error_text(int error, char *buf, size_t size) {
#ifdef _WIN32
    if (strerror_s(buf, size, error) != 0)
        snprintf(buf, size, "errno %d", error);
#else
    snprintf(buf, size, "%s", strerror(error));
#endif
    return buf;
}

/* ---- 出力スレッド ---- */

static void set_usable(int usable) {
    lock();
    s.usable = usable;
    unlock();
}

static int stop_requested(void) {
    lock();
    int stop = s.stop;
    unlock();
    return stop;
}

/* 停止の後と終了期限の後は、次の送信・書き込みを始めない。 */
static int may_write(void) {
    lock();
    int ok = !s.stop && (s.close_deadline == 0 || now_ms() < s.close_deadline);
    unlock();
    return ok;
}

static void add_done(int n) {
    lock();
    s.done += n;
    unlock();
}

static void tcp_disconnect(const char *reason, uint64_t *retry_at) {
    *retry_at = now_ms() + RETRY_MS;
    sock_close(s.sock);
    s.sock = SOCK_NONE;
    set_usable(0);
    fprintf(stderr, "printer: 切断しました（%s）\n", reason);
}

/* 接続の完了か失敗を最大 CONNECT_SLICE_MS 待つ。1=決着、0=まだ、-1=待てない。 */
static int poll_connect(sock_t fd) {
#ifdef _WIN32
    fd_set writable, failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(fd, &writable);
    FD_SET(fd, &failed);
    struct timeval tv = {.tv_sec = 0, .tv_usec = CONNECT_SLICE_MS * 1000};
    int n = select(0, NULL, &writable, &failed, &tv);
#else
    /* FD_SETSIZE 以上の番号でも扱えるように poll を使う。 */
    struct pollfd p = {.fd = fd, .events = POLLOUT};
    int n = poll(&p, 1, CONNECT_SLICE_MS);
#endif
    if (n > 0)
        return 1;
    return n == 0 || sock_would_block() ? 0 : -1;
}

/* 非ブロッキングの接続の完了を、期限まで待つ。 */
static int wait_connected(sock_t fd, uint64_t deadline) {
    while (now_ms() < deadline && !stop_requested()) {
        int result = poll_connect(fd);
        if (result < 0)
            return 0;
        if (result > 0) {
            int error = 0;
            socklen_t len = sizeof(error);
            return getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *)&error, &len) == 0 &&
                   error == 0;
        }
    }
    return 0;
}

static void tcp_connect(void) {
    /* アドレスの候補が複数でも、期限は接続の試行全体で 1 つ。 */
    const uint64_t deadline = now_ms() + CONNECT_TIMEOUT_MS;
    int candidates = 0;
    for (const struct addrinfo *a = s.addrs; a; a = a->ai_next)
        candidates++;
    for (const struct addrinfo *a = s.addrs; a; a = a->ai_next, candidates--) {
        /* 先の候補が期限を使い切らないように、残り時間を残りの候補で分ける。 */
        const uint64_t now = now_ms();
        const uint64_t until =
            now < deadline ? now + (deadline - now) / (uint64_t)candidates : now;
        sock_t fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd == SOCK_NONE)
            continue;
#ifdef SO_NOSIGPIPE
        int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, (const void *)&on, sizeof(on));
#endif
        if (sock_set_nonblocking(fd) && (connect(fd, a->ai_addr, (int)a->ai_addrlen) == 0 ||
                                         (sock_would_block() && wait_connected(fd, until)))) {
            s.sock = fd;
            set_usable(1);
            fprintf(stderr, "printer: 接続しました\n");
            return;
        }
        sock_close(fd);
    }
}

/* 相手からのデータは使わない。切断の検知だけに読む。 */
static void tcp_check_peer(uint64_t *retry_at) {
    char discard[256];
    int n = (int)recv(s.sock, discard, (int)sizeof(discard), 0);
    if (n == 0)
        tcp_disconnect("相手が閉じました", retry_at);
    else if (n < 0 && !sock_would_block())
        tcp_disconnect("受信エラー", retry_at);
}

/* 送れたバイト数を返す。 */
static int tcp_step(const uint8_t *buf, int n, uint64_t *retry_at) {
    if (s.sock == SOCK_NONE) {
        if (now_ms() < *retry_at)
            return 0;
        tcp_connect();
        *retry_at = now_ms() + RETRY_MS;
        if (s.sock == SOCK_NONE)
            return 0;
    }
    tcp_check_peer(retry_at);
    if (s.sock == SOCK_NONE || n <= 0)
        return 0;
    if (s.presend_hook)
        s.presend_hook();
    if (!may_write())
        return 0;
    if (s.send_hook && (n = s.send_hook(n)) <= 0)
        return 0;
#ifdef MSG_NOSIGNAL
    int sent = (int)send(s.sock, (const char *)buf, n, MSG_NOSIGNAL);
#else
    int sent = (int)send(s.sock, (const char *)buf, n, 0);
#endif
    if (sent >= 0)
        return sent;
    if (!sock_would_block()) {
        tcp_disconnect("送信エラー", retry_at);
    }
    return 0;
}

static int file_write(const uint8_t *buf, int n) {
    if (s.write_hook)
        return s.write_hook(buf, n);
#ifdef _WIN32
    return _write(_fileno(s.file), buf, (unsigned)n);
#else
    ssize_t written = write(fileno(s.file), buf, (size_t)n);
    return written < 0 && errno == EINTR ? 0 : (int)written;
#endif
}

static int file_step(const uint8_t *buf, int n, uint64_t *retry_at) {
    if (n <= 0 || now_ms() < *retry_at || !may_write())
        return 0;
    int written = file_write(buf, n);
    if (written < 0) {
        if (*retry_at == 0) {
            char text[128];
            fprintf(stderr, "printer: ファイルに書き込めません: %s\n",
                    error_text(errno, text, sizeof(text)));
        }
        *retry_at = now_ms() + RETRY_MS;
        set_usable(0);
        return 0;
    }
    if (*retry_at != 0) {
        *retry_at = 0;
        set_usable(1);
    }
    return written;
}

static void sink_loop(void) {
    uint64_t retry_at = 0;
    for (;;) {
        lock();
        int stop = s.stop;
        int offset = s.done;
        int n = s.len - s.done;
        unlock();
        if (stop)
            break;
        int written = s.kind == SINK_TCP ? tcp_step(s.job + offset, n, &retry_at)
                                         : file_step(s.job + offset, n, &retry_at);
        if (written > 0)
            add_done(written);
        else
            sleep_ms(IDLE_SLEEP_MS);
    }
    lock();
    s.exited = 1;
    unlock();
}

#ifdef _WIN32
static DWORD WINAPI sink_thread(LPVOID arg) {
    (void)arg;
    sink_loop();
    return 0;
}
#else
static void *sink_thread(void *arg) {
    (void)arg;
    sink_loop();
    return NULL;
}
#endif

/* ---- 開く・閉じる ---- */

static int open_file(const char *path, char *err, size_t errsz) {
    struct stat st;
#ifndef _WIN32
    /* FIFO などは開くだけで止まるので、開く前に確かめる。 */
    if (stat(path, &st) == 0 && !S_ISREG(st.st_mode)) {
        snprintf(err, errsz, "通常ファイルではありません: %s", path);
        return 1;
    }
#endif
#ifndef _WIN32
    /* ファイルサイズの上限を超えた書き込みは、シグナルで終了させず EFBIG で返させる。
     * macOS はシグナルをプロセス宛てに送るので、スレッドで遮るだけでは足りない。 */
    signal(SIGXFSZ, SIG_IGN);
#endif
    s.file = fopen(path, "ab");
    if (!s.file) {
        char text[128];
        snprintf(err, errsz, "ファイルを開けません: %s: %s", path,
                 error_text(errno, text, sizeof(text)));
        return 1;
    }
#ifdef _WIN32
    if (fstat(_fileno(s.file), &st) != 0 || (st.st_mode & _S_IFMT) != _S_IFREG) {
        snprintf(err, errsz, "通常ファイルではありません: %s", path);
        fclose(s.file);
        s.file = NULL;
        return 1;
    }
#endif
    return 0;
}

static int resolve_tcp(const char *target, char *err, size_t errsz) {
    const char *colon = strrchr(target, ':');
    char host[256];
    char *end = NULL;
    long port = colon ? strtol(colon + 1, &end, 10) : 0;
    if (!colon || colon == target || (size_t)(colon - target) >= sizeof(host) || !end ||
        end == colon + 1 || *end || port < 1 || port > 65535) {
        snprintf(err, errsz, "tcp:HOST:PORT の形式で指定してください: tcp:%s", target);
        return 1;
    }
    memcpy(host, target, (size_t)(colon - target));
    host[colon - target] = '\0';
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
    if (getaddrinfo(host, colon + 1, &hints, &s.addrs) != 0) {
        snprintf(err, errsz, "ホスト名を解決できません: %s", host);
        return 1;
    }
    return 0;
}

static void release_resources(void) {
    if (s.sock != SOCK_NONE)
        sock_close(s.sock);
    s.sock = SOCK_NONE;
    if (s.addrs)
        freeaddrinfo(s.addrs);
    s.addrs = NULL;
    if (s.file)
        fclose(s.file);
    s.file = NULL;
#ifdef _WIN32
    if (s.kind == SINK_TCP)
        WSACleanup();
#endif
}

int printer_sink_open(const char *spec, char *err, size_t errsz) {
    if (s.active) {
        snprintf(err, errsz, "出力先はすでに開いています");
        return 1;
    }
    s.len = s.done = s.taken = 0;
    s.stop = s.exited = 0;
    s.close_deadline = 0;
    if (strncmp(spec, PREFIX_FILE, strlen(PREFIX_FILE)) == 0 && spec[strlen(PREFIX_FILE)]) {
        s.kind = SINK_FILE;
        if (open_file(spec + strlen(PREFIX_FILE), err, errsz))
            return 1;
    } else if (strncmp(spec, PREFIX_TCP, strlen(PREFIX_TCP)) == 0) {
        s.kind = SINK_TCP;
#ifdef _WIN32
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            snprintf(err, errsz, "Winsock を初期化できません");
            return 1;
        }
#endif
        if (resolve_tcp(spec + strlen(PREFIX_TCP), err, errsz)) {
            release_resources();
            return 1;
        }
    } else {
        snprintf(err, errsz, "file:PATH か tcp:HOST:PORT で指定してください: %s", spec);
        return 1;
    }
    s.usable = s.kind == SINK_FILE;
#ifdef _WIN32
    s.thread = CreateThread(NULL, 0, sink_thread, NULL, 0, NULL);
    int failed = s.thread == NULL;
#else
    int failed = pthread_create(&s.thread, NULL, sink_thread, NULL) != 0;
#endif
    if (failed) {
        snprintf(err, errsz, "出力スレッドを開始できません");
        release_resources();
        return 1;
    }
    s.active = 1;
    return 0;
}

int printer_sink_active(void) {
    return s.active;
}

int printer_sink_pump(const printer_source_t *source) {
    if (!s.active || !try_lock())
        return -1;
    int progress = s.done - s.taken;
    s.taken = s.done;
    int usable = s.usable;
    int idle = s.done == s.len;
    unlock();

    if (progress > 0)
        source->consume(source->ctx, progress);
    if (!idle)
        return usable;
    /* 空いている間の job はスレッドが読まないので、ロックの外で書ける。 */
    int n = source->peek(source->ctx, s.job, CHUNK_SIZE);
    if (n > 0 && try_lock()) {
        s.len = n;
        s.done = s.taken = 0;
        unlock();
    }
    return usable;
}

void printer_sink_close(const printer_source_t *source) {
    if (!s.active)
        return;
    const uint64_t deadline = now_ms() + CLOSE_TIMEOUT_MS;
    lock();
    s.close_deadline = deadline;
    unlock();
    /* 期限を過ぎた周回では、次の分を渡さない。 */
    while (source && source->pending(source->ctx) > 0 && now_ms() < deadline) {
        printer_sink_pump(source);
        sleep_ms(CLOSE_POLL_MS);
    }

    /* 停止を知らせて完了数を確定してから、残りを記録する。 */
    lock();
    s.stop = 1;
    int progress = s.done - s.taken;
    s.taken = s.done;
    int unconfirmed = s.len - s.done;
    int exited = s.exited;
    unlock();
    if (source) {
        if (progress > 0)
            source->consume(source->ctx, progress);
        int left = source->pending(source->ctx);
        if (left > 0)
            fprintf(stderr, "printer: 未送信のまま終了します（%d バイト、うち送信中 %d）\n",
                    left, unconfirmed);
    }
    while (!exited && now_ms() < deadline) {
        sleep_ms(CLOSE_POLL_MS);
        lock();
        exited = s.exited;
        unlock();
    }
    if (!exited) {
        /* 処理中のスレッドが触る資源は、プロセス終了まで残す。 */
        fprintf(stderr, "printer: 書き込みが終わらないため、完了を待たずに終了します\n");
#ifdef _WIN32
        CloseHandle(s.thread);
#else
        pthread_detach(s.thread);
#endif
        return;
    }
#ifdef _WIN32
    WaitForSingleObject(s.thread, INFINITE);
    CloseHandle(s.thread);
#else
    pthread_join(s.thread, NULL);
#endif
    release_resources();
    s.active = 0;
}

void printer_sink_set_send_hook(int (*hook)(int n)) {
    s.send_hook = hook;
}

void printer_sink_set_presend_hook(void (*hook)(void)) {
    s.presend_hook = hook;
}

void printer_sink_set_write_hook(printer_write_fn hook) {
    s.write_hook = hook;
}
