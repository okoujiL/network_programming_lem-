/* ДЗ 2 (Windows): TCP-сервер, обслуживает ровно три соединения. Winsock 2.
 * Сборка MinGW:  gcc -Wall -Wextra -o server_win.exe server_win.c -lws2_32
 * Сборка MSVC:   cl /W4 /utf-8 server_win.c
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif

#define PORT 9000
#define BACKLOG 16
#define CLIENTS 3

/* В Winsock ошибки лежат не в errno, а в WSAGetLastError() */
static void werr(const char *what)
{
    int e = WSAGetLastError();
    if (e == WSAEADDRINUSE)
        fprintf(stderr, "%s: порт %d уже занят другим процессом (WSAEADDRINUSE, 10048)\n", what, PORT);
    else
        fprintf(stderr, "%s: ошибка Winsock %d\n", what, e);
}

/* accept() с повтором при WSAEINTR (аналог EINTR) */
static SOCKET accept_retry(SOCKET s, struct sockaddr *a, int *len)
{
    SOCKET c;
    do {
        c = accept(s, a, len);
    } while (c == INVALID_SOCKET && WSAGetLastError() == WSAEINTR);
    return c;
}

/* recv() с повтором при WSAEINTR */
static int recv_retry(SOCKET s, char *buf, int n)
{
    int r;
    do {
        r = recv(s, buf, n, 0);
    } while (r == SOCKET_ERROR && WSAGetLastError() == WSAEINTR);
    return r;
}

int main(void)
{
    SetConsoleOutputCP(CP_UTF8);    /* чтобы русский текст не превращался в кракозябры */

    /* Обязательный шаг Windows: инициализация Winsock (версия 2.2) */
    WSADATA wsa;
    int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (rc != 0) {
        fprintf(stderr, "WSAStartup: ошибка %d\n", rc);
        return 1;
    }

    /* 1. socket(): возвращает SOCKET, ошибка - INVALID_SOCKET (а не -1) */
    SOCKET fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == INVALID_SOCKET) {
        werr("socket");
        WSACleanup();
        return 1;
    }

    /* На Windows SO_REUSEADDR позволяет двум процессам занять один порт,
     * поэтому вместо него используется SO_EXCLUSIVEADDRUSE: занятый порт
     * даёт честную ошибку bind(). Ставится до bind(). */
    BOOL yes = TRUE;
    if (setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&yes, sizeof yes) == SOCKET_ERROR) {
        werr("setsockopt(SO_EXCLUSIVEADDRUSE)");
        closesocket(fd);
        WSACleanup();
        return 1;
    }

    /* 2. bind() на все интерфейсы, порт 9000 */
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) == SOCKET_ERROR) {
        werr("bind");
        closesocket(fd);
        WSACleanup();
        return 1;
    }

    /* 3. listen(): 16 - длина очереди ожидания */
    if (listen(fd, BACKLOG) == SOCKET_ERROR) {
        werr("listen");
        closesocket(fd);
        WSACleanup();
        return 1;
    }
    printf("Сервер слушает порт %d, будет обслужено клиентов: %d\n", PORT, CLIENTS);
    fflush(stdout);

    /* 4. accept(): ровно три клиента */
    for (int i = 0; i < CLIENTS; i++) {
        struct sockaddr_in peer;
        int len = sizeof peer;      /* в Winsock длина - обычный int */
        SOCKET client = accept_retry(fd, (struct sockaddr *)&peer, &len);
        if (client == INVALID_SOCKET) {
            werr("accept");
            i--;                    /* неудачный accept не считается за клиента */
            continue;
        }

        char ip[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip) == NULL) {
            werr("inet_ntop");
            strcpy(ip, "?");
        }
        unsigned int port = ntohs(peer.sin_port);
        printf("[%d/%d] подключился %s:%u\n", i + 1, CLIENTS, ip, port);

        char hello[64];
        int n = snprintf(hello, sizeof hello, "hello, %s:%u\n", ip, port);
        if (send(client, hello, n, 0) == SOCKET_ERROR)
            werr("send");

        /* читаем до конца потока: recv() == 0 - клиент закрыл соединение */
        char buf[256];
        for (;;) {
            int r = recv_retry(client, buf, (int)sizeof buf - 1);
            if (r == SOCKET_ERROR) {
                werr("recv");
                break;
            }
            if (r == 0) {
                printf("[%d/%d] %s:%u закрыл соединение\n", i + 1, CLIENTS, ip, port);
                break;
            }
            buf[r] = '\0';
            printf("[%d/%d] получено %d байт: %s", i + 1, CLIENTS, r, buf);
        }
        fflush(stdout);

        if (closesocket(client) == SOCKET_ERROR)    /* вместо close() */
            werr("closesocket(client)");
    }

    /* после третьего клиента закрываем слушающий сокет */
    if (closesocket(fd) == SOCKET_ERROR)
        werr("closesocket(listen)");
    WSACleanup();
    printf("Три клиента обслужены, сервер остановлен\n");
    return 0;
}
