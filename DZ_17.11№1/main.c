/* ==========================================================================
 *  main.c — домашнее задание (слайд 27): поток на соединение + мьютекс.
 *
 *  Режимы:
 *      prog.exe server [N]        — сервер: поток на клиента, общий счётчик
 *      prog.exe client [N] [port] — тестовые N клиентов
 *
 *  Linux:   gcc -O2 main.c -o prog -pthread
 *  Windows: gcc -O2 main.c -o prog.exe -lws2_32 -pthread
 * ========================================================================== */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#endif

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    sock_t fd;
    int id;
} client_t;

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv = PTHREAD_COND_INITIALIZER;
static int g_active = 0;     /* сколько клиентов сейчас обслуживается */
static int g_done = 0;       /* сколько уже закрыто */
static int g_target = 3;     /* сколько всего клиентов ждём */

#ifdef _WIN32
#define SleepMs(ms) Sleep(ms)
#else
#define SleepMs(ms) usleep((ms) * 1000)
#endif

/* ------------------------------------------------------------------------- */
static void *worker(void *arg)
{
    client_t *c = (client_t *)arg;
    char buf[256];
    int a, d;

    for (;;) {
        int n = (int)recv(c->fd, buf, sizeof(buf), 0);
        if (n > 0) {
            send(c->fd, buf, n, 0);
            continue;
        }
#ifdef _WIN32
        if (n < 0 && WSAGetLastError() == WSAEINTR) continue;
#else
        if (n < 0 && errno == EINTR) continue;
#endif
        break;
    }

    close_sock(c->fd);

    pthread_mutex_lock(&g_m);
    g_active--;
    g_done++;
    a = g_active;
    d = g_done;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_m);

    printf("server: client %d closed (active=%d, done=%d/%d)\n",
           c->id, a, d, g_target);
    fflush(stdout);
    free(c);
    return NULL;
}

/* ------------------------------------------------------------------------- */
static sock_t make_server(int port)
{
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    struct sockaddr_in a;

    if (s == BAD_SOCK) return BAD_SOCK;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close_sock(s);
        return BAD_SOCK;
    }
    listen(s, 16);
    return s;
}

static void server_run(int port, int target)
{
    sock_t srv = make_server(port);
    int id;

    if (srv == BAD_SOCK) { printf("server: bind error\n"); return; }
    g_target = target;

    printf("server: listening on %d, expect %d clients\n", port, target);
    fflush(stdout);

    for (id = 1; id <= target; id++) {
        sock_t cl;
        client_t *c;
        pthread_t tid;
        int a;

        do {
            cl = accept(srv, NULL, NULL);
        } while (cl == BAD_SOCK
#ifdef _WIN32
                 && WSAGetLastError() == WSAEINTR
#else
                 && errno == EINTR
#endif
                 );

        if (cl == BAD_SOCK) {
            printf("server: accept error\n");
            break;
        }

        c = (client_t *)malloc(sizeof(*c));
        if (!c) { close_sock(cl); break; }
        c->fd = cl;
        c->id = id;

        pthread_mutex_lock(&g_m);
        g_active++;
        a = g_active;
        pthread_mutex_unlock(&g_m);
        printf("server: client %d connected (active=%d)\n", id, a);
        fflush(stdout);

        if (pthread_create(&tid, NULL, worker, c) != 0) {
            close_sock(cl);
            free(c);
            pthread_mutex_lock(&g_m);
            g_active--;
            pthread_mutex_unlock(&g_m);
            break;
        }
        pthread_detach(tid);
    }

    close_sock(srv);

    pthread_mutex_lock(&g_m);
    while (g_done < target)
        pthread_cond_wait(&g_cv, &g_m);
    pthread_mutex_unlock(&g_m);

    printf("server: done (%d clients)\n", g_done);
    fflush(stdout);
}

/* ------------------------------------------------------------------------- */
static void client_run(int n, int port)
{
    sock_t s[16];
    int i;

    if (n > 16) n = 16;
    for (i = 0; i < n; i++) {
        int tries;
        s[i] = BAD_SOCK;
        for (tries = 0; tries < 100; tries++) {
            struct sockaddr_in a;
            s[i] = socket(AF_INET, SOCK_STREAM, 0);
            memset(&a, 0, sizeof(a));
            a.sin_family = AF_INET;
            a.sin_port = htons((unsigned short)port);
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (connect(s[i], (struct sockaddr *)&a, sizeof(a)) == 0) break;
            close_sock(s[i]);
            s[i] = BAD_SOCK;
            SleepMs(20);
        }
        if (s[i] == BAD_SOCK) { printf("client %d: connect failed\n", i); return; }
    }

    for (i = 0; i < n; i++) {
        char msg[64], buf[256];
        int len = snprintf(msg, sizeof(msg), "hello %d", i);
        int got;
        send(s[i], msg, len, 0);
        got = (int)recv(s[i], buf, sizeof(buf) - 1, 0);
        if (got > 0) {
            buf[got] = 0;
            printf("client %d: sent \"%s\", echo \"%s\"\n", i, msg, buf);
        } else {
            printf("client %d: no echo\n", i);
        }
        fflush(stdout);
        SleepMs(40);
        close_sock(s[i]);
    }
    printf("all %d clients OK\n", n);
    fflush(stdout);
}

/* ------------------------------------------------------------------------- */
int main(int argc, char **argv)
{
    int target = 3;
    int port = 9100;

#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    if (argc < 2) {
        printf("usage: %s server [N] | client [N] [port]\n", argv[0]);
        return 1;
    }

    if (strcmp(argv[1], "server") == 0) {
        if (argc > 2) target = atoi(argv[2]);
        if (target < 1) target = 3;
        server_run(port, target);
    } else if (strcmp(argv[1], "client") == 0) {
        int n = (argc > 2) ? atoi(argv[2]) : 3;
        if (argc > 3) port = atoi(argv[3]);
        client_run(n, port);
    } else {
        printf("unknown mode: %s\n", argv[1]);
        return 1;
    }
    return 0;
}
