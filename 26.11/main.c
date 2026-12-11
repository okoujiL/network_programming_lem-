/* ==========================================================================
 *  main.c — ДЗ (пара 07): gRPC-подобный сервис, async-клиент и сравнение.
 *
 *  Контракт (два типа вызовов):
 *      Add(a, b)  -> sum          — unary
 *      Range(n)   -> n items      — server streaming
 *
 *  Транспорт: TCP + кадры «длина (4 байта) + protobuf-подобное тело».
 *  Настоящий gRPC требует HTTP/2 и grpc-библиотек; их в системе нет,
 *  поэтому взята упрощённая бинарная схема с теми же идеями.
 *
 *  Режимы:
 *      prog.exe server 9300 [conns]
 *      prog.exe client sync
 *      prog.exe client async
 *      prog.exe compare
 *
 *  Windows: gcc -O2 main.c -o prog.exe -lws2_32
 *  Linux:   gcc -O2 main.c -o prog
 * ========================================================================== */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#define SEND_FLAGS 0
#define last_err WSAGetLastError()
#define ERR_INTR WSAEINTR
#define SleepMs(ms) Sleep(ms)
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#define SEND_FLAGS MSG_NOSIGNAL
#define last_err errno
#define ERR_INTR EINTR
#define SleepMs(ms) usleep((ms) * 1000)
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>

#define PORT 9300
#define MAXC 64

/* ------------------------------- время --------------------------------- */
static double now_sec(void)
{
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

/* ------------------------------- varint -------------------------------- */
static int put_varint(unsigned char *p, unsigned v)
{
    int n = 0;
    while (v >= 0x80) { p[n++] = (unsigned char)((v & 0x7F) | 0x80); v >>= 7; }
    p[n++] = (unsigned char)v;
    return n;
}

static int get_varint(const unsigned char *p, int len, unsigned *v)
{
    unsigned r = 0;
    int shift = 0, i = 0;
    while (i < len && i < 5) {
        unsigned char b = p[i++];
        r |= (unsigned)(b & 0x7F) << shift;
        if (!(b & 0x80)) { *v = r; return i; }
        shift += 7;
    }
    return -1;
}

/* ------------------------------- кадры --------------------------------- */
static void send_all(sock_t s, const char *p, int n)
{
    while (n > 0) {
        int k = (int)send(s, p, n, SEND_FLAGS);
        if (k <= 0) return;
        p += k; n -= k;
    }
}

static void send_frame(sock_t s, const unsigned char *pl, int n)
{
    unsigned char h[4];
    h[0] = (unsigned char)(n >> 24);
    h[1] = (unsigned char)(n >> 16);
    h[2] = (unsigned char)(n >> 8);
    h[3] = (unsigned char)n;
    send_all(s, (const char *)h, 4);
    send_all(s, (const char *)pl, n);
}

static int recv_all(sock_t s, unsigned char *b, int n)
{
    while (n > 0) {
        int k = (int)recv(s, (char *)b, n, 0);
        if (k <= 0) return 0;
        b += k; n -= k;
    }
    return 1;
}

static int read_frame(sock_t s, unsigned char *pl, int cap)
{
    unsigned char h[4];
    int n;
    if (!recv_all(s, h, 4)) return -1;
    n = (h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3];
    if (n <= 0 || n >= cap) return -1;
    if (!recv_all(s, pl, n)) return -1;
    return n;
}

/* ------------------------------ сервер --------------------------------- */
typedef struct { sock_t fd; } worker_arg;
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_closed = 0;

static void handle_call(sock_t fd, const unsigned char *pl, int n)
{
    unsigned a, b, v;
    int used;
    unsigned char out[256];
    int on = 0;

    if (n < 1) return;
    if (pl[0] == 1) {                     /* Add */
        used = get_varint(pl + 1, n - 1, &a);
        if (used < 0) return;
        used = get_varint(pl + 1 + used, n - 1 - used, &b);
        if (used < 0) return;
        out[on++] = 1;
        on += put_varint(out + on, a + b);
        send_frame(fd, out, on);
        printf("server: Add(%u,%u) = %u\n", a, b, a + b);
    } else if (pl[0] == 2) {              /* Range */
        unsigned i;
        if (get_varint(pl + 1, n - 1, &v) < 0) return;
        printf("server: Range(%u)\n", v);
        for (i = 0; i < v; i++) {
            out[0] = 3;
            on = 1;
            on += put_varint(out + on, i);
            on += put_varint(out + on, i * i);
            send_frame(fd, out, on);
        }
        out[0] = 4;
        send_frame(fd, out, 1);
    }
    fflush(stdout);
}

static void *worker(void *arg)
{
    sock_t fd = ((worker_arg *)arg)->fd;
    unsigned char buf[4096];
    int len = 0;
    free(arg);

    for (;;) {
        int k = (int)recv(fd, (char *)buf + len, sizeof(buf) - len, 0);
        if (k <= 0) break;
        len += k;
        while (len >= 4) {
            int plen = (buf[0] << 24) | (buf[1] << 16) | (buf[2] << 8) | buf[3];
            if (plen <= 0 || plen > (int)sizeof(buf) - 4 || len < 4 + plen) break;
            SleepMs(2);                   /* имитация полезной работы */
            handle_call(fd, buf + 4, plen);
            memmove(buf, buf + 4 + plen, len - 4 - plen);
            len -= 4 + plen;
        }
    }
    close_sock(fd);
    pthread_mutex_lock(&g_m);
    g_closed++;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_m);
    return NULL;
}

static void server_run(int port, int target)
{
    sock_t srv = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    int one = 1, accepted = 0;

    if (srv == BAD_SOCK) { printf("server: socket error\n"); return; }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (struct sockaddr *)&a, sizeof(a)) != 0) {
        printf("server: bind error\n"); close_sock(srv); return;
    }
    listen(srv, 32);
    printf("server: listening on %d, expect %d connections\n", port, target);
    fflush(stdout);

    while (accepted < target) {
        sock_t cl = accept(srv, NULL, NULL);
        worker_arg *w;
        pthread_t t;
        if (cl == BAD_SOCK) continue;
        w = (worker_arg *)malloc(sizeof(*w));
        if (!w) { close_sock(cl); continue; }
        w->fd = cl;
        if (pthread_create(&t, NULL, worker, w) == 0) pthread_detach(t);
        else { close_sock(cl); free(w); }
        accepted++;
    }
    close_sock(srv);

    pthread_mutex_lock(&g_m);
    while (g_closed < target)
        pthread_cond_wait(&g_cv, &g_m);
    pthread_mutex_unlock(&g_m);

    printf("server: done, %d connections\n", g_closed);
    fflush(stdout);
}

/* ------------------------------ клиенты -------------------------------- */
static sock_t connect_to(int port)
{
    sock_t s;
    struct sockaddr_in a;
    s = socket(AF_INET, SOCK_STREAM, 0);
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close_sock(s);
        return BAD_SOCK;
    }
    return s;
}

static void send_add(sock_t s, unsigned a, unsigned b)
{
    unsigned char pl[32];
    int n = 0;
    pl[n++] = 1;
    n += put_varint(pl + n, a);
    n += put_varint(pl + n, b);
    send_frame(s, pl, n);
}

static void send_range(sock_t s, unsigned n)
{
    unsigned char pl[16];
    int k = 0;
    pl[k++] = 2;
    k += put_varint(pl + k, n);
    send_frame(s, pl, k);
}

static void client_sync(int port)
{
    sock_t s = connect_to(port);
    unsigned char pl[128];
    int n;
    unsigned v;

    if (s == BAD_SOCK) { printf("sync: connect failed\n"); return; }

    send_add(s, 2, 3);
    n = read_frame(s, pl, sizeof(pl));
    if (n > 0 && pl[0] == 1 && get_varint(pl + 1, n - 1, &v) > 0)
        printf("sync: Add(2,3) = %u\n", v);

    send_range(s, 5);
    printf("sync: Range(5) =");
    for (;;) {
        n = read_frame(s, pl, sizeof(pl));
        if (n < 0) { printf(" error\n"); break; }
        if (pl[0] == 4) { printf("\n"); break; }
        if (pl[0] == 3) {
            unsigned i, sq;
            int used = get_varint(pl + 1, n - 1, &i);
            if (used > 0 && get_varint(pl + 1 + used, n - 1 - used, &sq) > 0)
                printf(" %u", sq);
        }
    }
    close_sock(s);
    printf("sync: done\n");
    fflush(stdout);
}

static void client_async(int port)
{
    enum { N = 10 };
    sock_t fds[N];
    int done = 0, i;

    for (i = 0; i < N; i++) {
        fds[i] = connect_to(port);
        if (fds[i] == BAD_SOCK) { printf("async: connect failed\n"); return; }
        send_add(fds[i], (unsigned)i, (unsigned)i * 2);
    }
    printf("async: %d requests in flight\n", N);

    while (done < N) {
        fd_set r;
        int maxfd = 0, k;
        FD_ZERO(&r);
        for (i = 0; i < N; i++) {
            if (fds[i] == BAD_SOCK) continue;
            FD_SET(fds[i], &r);
            if ((int)fds[i] > maxfd) maxfd = (int)fds[i];
        }
        k = select(maxfd + 1, &r, NULL, NULL, NULL);
        if (k < 0) { printf("async: select error\n"); break; }
        for (i = 0; i < N; i++) {
            unsigned char pl[64];
            int n;
            unsigned v;
            if (fds[i] == BAD_SOCK || !FD_ISSET(fds[i], &r)) continue;
            n = read_frame(fds[i], pl, sizeof(pl));
            if (n > 0 && pl[0] == 1 && get_varint(pl + 1, n - 1, &v) > 0)
                printf("async: req %d -> %u\n", i, v);
            close_sock(fds[i]);
            fds[i] = BAD_SOCK;
            done++;
        }
    }
    printf("async: done\n");
    fflush(stdout);
}

static void compare_run(int port)
{
    enum { N = 10 };
    double t0, t1, ts, tp;
    int i;

    t0 = now_sec();
    {
        sock_t s = connect_to(port);
        unsigned char pl[64];
        if (s == BAD_SOCK) { printf("compare: connect failed\n"); return; }
        for (i = 0; i < N; i++) {
            send_add(s, (unsigned)i, 1);
            read_frame(s, pl, sizeof(pl));
        }
        close_sock(s);
    }
    t1 = now_sec();
    ts = t1 - t0;

    t0 = now_sec();
    {
        sock_t fds[N];
        int done = 0;
        for (i = 0; i < N; i++) {
            fds[i] = connect_to(port);
            send_add(fds[i], (unsigned)i, 1);
        }
        while (done < N) {
            fd_set r;
            int maxfd = 0, k;
            FD_ZERO(&r);
            for (i = 0; i < N; i++) {
                if (fds[i] == BAD_SOCK) continue;
                FD_SET(fds[i], &r);
                if ((int)fds[i] > maxfd) maxfd = (int)fds[i];
            }
            k = select(maxfd + 1, &r, NULL, NULL, NULL);
            if (k < 0) break;
            for (i = 0; i < N; i++) {
                unsigned char pl[64];
                if (fds[i] == BAD_SOCK || !FD_ISSET(fds[i], &r)) continue;
                read_frame(fds[i], pl, sizeof(pl));
                close_sock(fds[i]);
                fds[i] = BAD_SOCK;
                done++;
            }
        }
    }
    t1 = now_sec();
    tp = t1 - t0;

    printf("sequential: %d calls, %.2f ms\n", N, ts * 1000);
    printf("parallel:   %d calls, %.2f ms\n", N, tp * 1000);
    printf("speedup: %.2fx\n", ts / tp);
    fflush(stdout);
}

/* -------------------------------- main ---------------------------------- */
int main(int argc, char **argv)
{
    int port = PORT;
    int target = 100;

#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    if (argc < 2) {
        printf("usage: %s server [port] [conns] | client sync|async [port] | compare [port]\n", argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "server") == 0) {
        if (argc > 2) port = atoi(argv[2]);
        if (argc > 3) target = atoi(argv[3]);
        server_run(port, target);
    } else if (strcmp(argv[1], "client") == 0) {
        const char *mode = (argc > 2) ? argv[2] : "sync";
        if (argc > 3) port = atoi(argv[3]);
        if (strcmp(mode, "async") == 0) client_async(port);
        else client_sync(port);
    } else if (strcmp(argv[1], "compare") == 0) {
        if (argc > 2) port = atoi(argv[2]);
        compare_run(port);
    } else {
        printf("unknown mode\n");
        return 1;
    }
    return 0;
}
