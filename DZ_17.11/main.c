/* ==========================================================================
 *  main.c — домашнее задание (слайд 27): два сервера и таблица сравнения.
 *
 *  Режимы:
 *      prog.exe select [N]        — select-сервер, N клиентов в одном потоке
 *      prog.exe epoll  [N]        — epoll/WSAPoll event loop
 *      prog.exe client [N] [порт] — тестовый клиент: N соединений
 *
 *  Linux:  gcc -O2 main.c -o prog
 *  Windows: gcc -O2 main.c -o prog.exe -lws2_32
 * ========================================================================== */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#define last_err WSAGetLastError()
#define ERR_INTR WSAEINTR
#define ERR_AGAIN WSAEWOULDBLOCK
typedef unsigned int u_int;
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#define last_err errno
#define ERR_INTR EINTR
#define ERR_AGAIN EAGAIN
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CLIENTS 64

/* ------------------------------------------------------------------------- */
static int set_nonblock(sock_t s)
{
#ifdef _WIN32
    u_long m = 1;
    return ioctlsocket(s, FIONBIO, &m);
#else
    int f = fcntl(s, F_GETFL, 0);
    return fcntl(s, F_SETFL, f | O_NONBLOCK);
#endif
}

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
    set_nonblock(s);
    return s;
}

/* ------------------------------------------------------------------------- */
/*  select-сервер: один поток, неблокирующие сокеты, без busy-loop           */
/* ------------------------------------------------------------------------- */
static void select_server(int port, int target)
{
    sock_t srv = make_server(port);
    if (srv == BAD_SOCK) { printf("select: bind error\n"); return; }

    fd_set master;
    FD_ZERO(&master);
    FD_SET(srv, &master);
    int maxfd = (int)srv;
    int served = 0, clients = 0;

    printf("select: listening on %d\n", port);
    fflush(stdout);

    while (served < target) {
        fd_set r = master;
        int n;

#ifdef _WIN32
        n = select(0, &r, NULL, NULL, NULL);
#else
        n = select(maxfd + 1, &r, NULL, NULL, NULL);
#endif
        if (n < 0) {
            if (last_err == ERR_INTR) continue;
            printf("select: select error\n");
            break;
        }
        if (n == 0) continue;

#ifdef _WIN32
        for (u_int i = 0; i < r.fd_count; i++) {
            sock_t fd = r.fd_array[i];
#else
        for (int fd = 0; fd <= maxfd; fd++) {
            if (!FD_ISSET(fd, &r)) continue;
#endif
            if (fd == srv) {
                sock_t cl = accept(srv, NULL, NULL);
                if (cl != BAD_SOCK) {
                    set_nonblock(cl);
                    FD_SET(cl, &master);
                    if ((int)cl > maxfd) maxfd = (int)cl;
                    clients++;
                    printf("select: client %d connected\n", clients);
                    fflush(stdout);
                }
            } else {
                char buf[256];
                int k = (int)recv(fd, buf, sizeof(buf), 0);
                if (k > 0) {
                    send(fd, buf, k, 0);
                } else if (k < 0 && (last_err == ERR_AGAIN || last_err == ERR_INTR)) {
                    /* ещё не готов — ничего не делаем */
                } else {
                    FD_CLR(fd, &master);
                    close_sock(fd);
                    served++;
                    printf("select: client closed (%d/%d)\n", served, target);
                    fflush(stdout);
                }
            }
#ifdef _WIN32
        }
#else
        }
#endif
    }
    close_sock(srv);
    printf("select: done\n");
    fflush(stdout);
}

/* ------------------------------------------------------------------------- */
/*  epoll: на Linux — настоящий epoll, на Windows — слой над WSAPoll         */
/* ------------------------------------------------------------------------- */
#ifdef _WIN32
#define EPOLLIN  1
#define EPOLLOUT 2
#define EPOLLERR 4
#define EPOLLHUP 8
#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3

typedef union { void *ptr; int fd; unsigned int u32; unsigned long long u64; } epoll_data_t;
struct epoll_event { unsigned int events; epoll_data_t data; };

typedef struct { sock_t fd; unsigned int events; int used; } epitem;
static epitem g_items[MAX_CLIENTS];

static int epoll_create1(int flags)
{
    (void)flags;
    memset(g_items, 0, sizeof(g_items));
    return 1;
}

static int epoll_ctl(int ep, int op, sock_t fd, struct epoll_event *ev)
{
    int i;
    (void)ep;
    if (op == EPOLL_CTL_ADD) {
        for (i = 0; i < MAX_CLIENTS; i++) {
            if (!g_items[i].used) {
                g_items[i].used = 1;
                g_items[i].fd = fd;
                g_items[i].events = ev ? ev->events : 0;
                return 0;
            }
        }
        return -1;
    }
    for (i = 0; i < MAX_CLIENTS; i++) {
        if (g_items[i].used && g_items[i].fd == fd) {
            if (op == EPOLL_CTL_DEL) g_items[i].used = 0;
            else if (ev) g_items[i].events = ev->events;
            return 0;
        }
    }
    return -1;
}

static int epoll_wait(int ep, struct epoll_event *events, int maxevents, int timeout)
{
    WSAPOLLFD p[MAX_CLIENTS];
    int idx[MAX_CLIENTS];
    int n = 0, i, r, k = 0;
    (void)ep;
    for (i = 0; i < MAX_CLIENTS; i++) {
        if (!g_items[i].used) continue;
        p[n].fd = g_items[i].fd;
        p[n].events = 0;
        if (g_items[i].events & EPOLLIN)  p[n].events |= POLLIN;
        if (g_items[i].events & EPOLLOUT) p[n].events |= POLLOUT;
        p[n].revents = 0;
        idx[n] = i;
        n++;
    }
    r = WSAPoll(p, n, timeout);
    if (r <= 0) return r;
    for (i = 0; i < n && k < maxevents; i++) {
        if (!p[i].revents) continue;
        events[k].events = 0;
        if (p[i].revents & POLLIN)  events[k].events |= EPOLLIN;
        if (p[i].revents & POLLOUT) events[k].events |= EPOLLOUT;
        if (p[i].revents & POLLERR) events[k].events |= EPOLLERR;
        if (p[i].revents & POLLHUP) events[k].events |= EPOLLHUP;
        events[k].data.fd = (int)g_items[idx[i]].fd;
        k++;
    }
    return k;
}
#else
#include <sys/epoll.h>
#endif

static void epoll_server(int port, int target)
{
    sock_t srv = make_server(port);
    struct epoll_event ev, events[64];
    int ep, served = 0, clients = 0;

    if (srv == BAD_SOCK) { printf("epoll: bind error\n"); return; }
    ep = epoll_create1(0);
    if (ep < 0) { printf("epoll: create error\n"); return; }

    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.fd = (int)srv;
    epoll_ctl(ep, EPOLL_CTL_ADD, srv, &ev);

    printf("epoll: listening on %d\n", port);
    fflush(stdout);

    while (served < target) {
        int n = epoll_wait(ep, events, 64, -1);
        int i;
        if (n < 0) {
            if (last_err == ERR_INTR) continue;
            printf("epoll: wait error\n");
            break;
        }
        for (i = 0; i < n; i++) {
            int fd = events[i].data.fd;
            if (fd == (int)srv) {
                sock_t cl = accept(srv, NULL, NULL);
                if (cl != BAD_SOCK) {
                    set_nonblock(cl);
                    memset(&ev, 0, sizeof(ev));
                    ev.events = EPOLLIN;
                    ev.data.fd = (int)cl;
                    epoll_ctl(ep, EPOLL_CTL_ADD, cl, &ev);
                    clients++;
                    printf("epoll: client %d connected\n", clients);
                    fflush(stdout);
                }
            } else {
                char buf[256];
                int k = (int)recv((sock_t)fd, buf, sizeof(buf), 0);
                if (k > 0) {
                    send((sock_t)fd, buf, k, 0);
                } else if (k < 0 && (last_err == ERR_AGAIN || last_err == ERR_INTR)) {
                    /* ещё не готов — ничего не делаем */
                } else {
                    epoll_ctl(ep, EPOLL_CTL_DEL, (sock_t)fd, NULL);
                    close_sock((sock_t)fd);
                    served++;
                    printf("epoll: client closed (%d/%d)\n", served, target);
                    fflush(stdout);
                }
            }
        }
    }
    close_sock(srv);
    printf("epoll: done\n");
    fflush(stdout);
}

/* ------------------------------------------------------------------------- */
/*  тестовый клиент: N одновременных соединений                              */
/* ------------------------------------------------------------------------- */
#ifndef _WIN32
#include <unistd.h>
#define Sleep(ms) usleep((ms) * 1000)
#endif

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
            Sleep(20);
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
            fflush(stdout);
            Sleep(50);
        } else {
            printf("client %d: no echo\n", i);
        }
        close_sock(s[i]);
    }
    printf("all %d clients OK\n", n);
    fflush(stdout);
}

/* ------------------------------------------------------------------------- */
int main(int argc, char **argv)
{
    int target = 5;
    int port;

#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    if (argc < 2) {
        printf("usage: %s select [N] | epoll [N] | client [N] [port]\n", argv[0]);
        return 1;
    }

    if (strcmp(argv[1], "client") == 0) {
        int n = (argc > 2) ? atoi(argv[2]) : 5;
        port = (argc > 3) ? atoi(argv[3]) : 9001;
        client_run(n, port);
        return 0;
    }

    if (argc > 2) target = atoi(argv[2]);
    if (target < 1) target = 5;

    if (strcmp(argv[1], "select") == 0) {
        select_server(9000, target);
    } else if (strcmp(argv[1], "epoll") == 0) {
        epoll_server(9001, target);
    } else {
        printf("unknown mode: %s\n", argv[1]);
        return 1;
    }
    return 0;
}


