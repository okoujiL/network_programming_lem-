/* ==========================================================================
 *  main.c — ДЗ (пара 05): HTTP/1.1 сервер и REST-клиент.
 *
 *  Режимы:
 *      prog.exe server [port] [maxreq]  — HTTP-сервер
 *      prog.exe client [port]           — REST-клиент: CRUD + статика
 *
 *  Linux:   gcc -O2 main.c -o prog
 *  Windows: gcc -O2 main.c -o prog.exe -lws2_32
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
#define SleepMs(ms) usleep((ms) * 1000)
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define PORT 8080
#define BUFSZ 16384

/* ------------------------------------------------------------------ данные */
typedef struct { int id; char title[64]; } item_t;

static item_t g_items[32] = {
    {1, "first"}, {2, "second"}, {3, "third"}
};
static int g_nitems = 3;
static int g_next_id = 4;

/* --------------------------------------------------------------- утилиты */
static void send_all(sock_t s, const char *p, int n)
{
    while (n > 0) {
        int k = (int)send(s, p, n, SEND_FLAGS);
        if (k <= 0) return;
        p += k;
        n -= k;
    }
}

static const char *status_text(int code)
{
    switch (code) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    default:  return "Error";
    }
}

static void reply(sock_t cl, int code, const char *ctype,
                  const char *extra, const char *body, int blen)
{
    char head[1024];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %d\r\n"
                     "Connection: close\r\n"
                     "%s"
                     "\r\n",
                     code, status_text(code), ctype, blen,
                     extra ? extra : "");
    send_all(cl, head, n);
    if (blen > 0) send_all(cl, body, blen);
}

/* "title":"..." -> title; 0, если поля нет */
static int json_title(const char *body, char *out, int cap)
{
    const char *p = strstr(body, "\"title\"");
    const char *q;
    int i = 0;
    if (!p) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    q = strchr(p, '"');
    if (!q) return 0;
    q++;
    while (*q && *q != '"' && i < cap - 1) out[i++] = *q++;
    out[i] = 0;
    return i > 0;
}

static item_t *find_item(int id)
{
    int i;
    for (i = 0; i < g_nitems; i++)
        if (g_items[i].id == id) return &g_items[i];
    return NULL;
}

static int parse_id(const char *path)
{
    const char *p = strrchr(path, '/');
    if (!p || !p[1]) return -1;
    return atoi(p + 1);
}

/* --------------------------------------------------------- HTTP-сервер */
static void handle_request(sock_t cl)
{
    char req[BUFSZ];
    int len = 0;
    int total = 0;
    char *hdr_end, *body;
    char method[16] = {0}, path[512] = {0};
    int status;

    for (;;) {
        int k = (int)recv(cl, req + len, BUFSZ - 1 - len, 0);
        if (k <= 0) return;
        len += k;
        req[len] = 0;
        hdr_end = strstr(req, "\r\n\r\n");
        if (hdr_end) {
            body = hdr_end + 4;
            {
                const char *clen = strstr(req, "Content-Length:");
                if (!clen) clen = strstr(req, "content-length:");
                if (clen) {
                    int need = atoi(clen + 15);
                    if (need > BUFSZ - 1) need = BUFSZ - 1;
                    total = (int)(body - req) + need;
                    while (len < total) {
                        k = (int)recv(cl, req + len, BUFSZ - 1 - len, 0);
                        if (k <= 0) break;
                        len += k;
                        req[len] = 0;
                    }
                }
            }
            break;
        }
    }

    if (sscanf(req, "%15s %511s", method, path) != 2) {
        reply(cl, 400, "text/plain", NULL, "bad request\n", 12);
        return;
    }
    printf("server: %s %s -> ", method, path);

    if (strstr(path, "..")) {
        reply(cl, 400, "text/plain", NULL, "bad path\n", 9);
        printf("400\n"); return;
    }

    if (strcmp(method, "GET") == 0) {
        if (strcmp(path, "/hello.txt") == 0) {
            const char *b = "Hello from static file\n";
            reply(cl, 200, "text/plain", NULL, b, (int)strlen(b));
            status = 200;
        } else if (strcmp(path, "/index.html") == 0) {
            const char *b = "<h1>HTTP server</h1>\n";
            reply(cl, 200, "text/html", NULL, b, (int)strlen(b));
            status = 200;
        } else if (strcmp(path, "/data.json") == 0) {
            const char *b = "{\"ok\":true}\n";
            reply(cl, 200, "application/json", NULL, b, (int)strlen(b));
            status = 200;
        } else if (strcmp(path, "/api/items") == 0) {
            char json[2048];
            int n = snprintf(json, sizeof(json), "[");
            int i;
            for (i = 0; i < g_nitems; i++)
                n += snprintf(json + n, sizeof(json) - n,
                              "%s{\"id\":%d,\"title\":\"%s\"}",
                              i ? "," : "", g_items[i].id, g_items[i].title);
            n += snprintf(json + n, sizeof(json) - n, "]");
            reply(cl, 200, "application/json", NULL, json, n);
            status = 200;
        } else if (strncmp(path, "/api/items/", 11) == 0) {
            int id = parse_id(path);
            item_t *it = find_item(id);
            if (!it) {
                reply(cl, 404, "application/json", NULL, "{\"error\":\"not found\"}", 22);
                status = 404;
            } else {
                char json[128];
                int n = snprintf(json, sizeof(json),
                                 "{\"id\":%d,\"title\":\"%s\"}", it->id, it->title);
                reply(cl, 200, "application/json", NULL, json, n);
                status = 200;
            }
        } else {
            reply(cl, 404, "text/plain", NULL, "not found\n", 10);
            status = 404;
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/items") == 0) {
        char title[64];
        if (!json_title(body, title, sizeof(title))) {
            reply(cl, 400, "application/json", NULL, "{\"error\":\"title\"}", 18);
            status = 400;
        } else if (g_nitems >= 32) {
            reply(cl, 400, "application/json", NULL, "{\"error\":\"full\"}", 17);
            status = 400;
        } else {
            char json[128], loc[64];
            int id = g_next_id++;
            item_t *it = &g_items[g_nitems++];
            it->id = id;
            snprintf(it->title, sizeof(it->title), "%s", title);
            snprintf(json, sizeof(json), "{\"id\":%d,\"title\":\"%s\"}", id, title);
            snprintf(loc, sizeof(loc), "Location: /api/items/%d\r\n", id);
            reply(cl, 201, "application/json", loc, json, (int)strlen(json));
            status = 201;
        }
    } else if (strcmp(method, "PUT") == 0 && strncmp(path, "/api/items/", 11) == 0) {
        int id = parse_id(path);
        item_t *it = find_item(id);
        char title[64];
        if (!it) {
            reply(cl, 404, "application/json", NULL, "{\"error\":\"not found\"}", 22);
            status = 404;
        } else if (!json_title(body, title, sizeof(title))) {
            reply(cl, 400, "application/json", NULL, "{\"error\":\"title\"}", 18);
            status = 400;
        } else {
            char json[128];
            snprintf(it->title, sizeof(it->title), "%s", title);
            snprintf(json, sizeof(json), "{\"id\":%d,\"title\":\"%s\"}", id, title);
            reply(cl, 200, "application/json", NULL, json, (int)strlen(json));
            status = 200;
        }
    } else if (strcmp(method, "DELETE") == 0 && strncmp(path, "/api/items/", 11) == 0) {
        int id = parse_id(path);
        int i, found = 0;
        for (i = 0; i < g_nitems; i++) {
            if (g_items[i].id == id) {
                memmove(&g_items[i], &g_items[i + 1],
                        (g_nitems - i - 1) * sizeof(item_t));
                g_nitems--;
                found = 1;
                break;
            }
        }
        if (!found) {
            reply(cl, 404, "application/json", NULL, "{\"error\":\"not found\"}", 22);
            status = 404;
        } else {
            reply(cl, 204, "text/plain", NULL, NULL, 0);
            status = 204;
        }
    } else {
        reply(cl, 400, "text/plain", NULL, "bad request\n", 12);
        status = 400;
    }
    printf("%d\n", status);
    fflush(stdout);
}

static void server_run(int port, int maxreq)
{
    sock_t srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1, i;
    struct sockaddr_in a;

    if (srv == BAD_SOCK) { printf("server: socket error\n"); return; }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (struct sockaddr *)&a, sizeof(a)) != 0) {
        printf("server: bind error\n"); close_sock(srv); return;
    }
    listen(srv, 16);
    printf("server: http://127.0.0.1:%d, requests=%d\n", port, maxreq);
    fflush(stdout);

    for (i = 0; i < maxreq; i++) {
        sock_t cl = accept(srv, NULL, NULL);
        if (cl == BAD_SOCK) break;
        handle_request(cl);
        close_sock(cl);
    }
    close_sock(srv);
    printf("server: done\n");
    fflush(stdout);
}

/* --------------------------------------------------------- REST-клиент */
static int find_header(const char *resp, const char *name, char *out, int cap)
{
    const char *p = resp;
    int nlen = (int)strlen(name);
    while ((p = strstr(p, name)) != NULL) {
        if (p == resp || p[-1] == '\n') {
            const char *v = p + nlen;
            int i = 0;
            while (*v == ' ' || *v == ':') v++;
            while (*v && *v != '\r' && *v != '\n' && i < cap - 1)
                out[i++] = *v++;
            out[i] = 0;
            return 1;
        }
        p += nlen;
    }
    return 0;
}

static int request(int port, const char *method, const char *path,
                   const char *body, char *resp, int cap)
{
    sock_t s = BAD_SOCK;
    struct sockaddr_in a;
    char req[1024];
    int n, tries, status = 0;

    for (tries = 0; tries < 100; tries++) {
        s = socket(AF_INET, SOCK_STREAM, 0);
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons((unsigned short)port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(s, (struct sockaddr *)&a, sizeof(a)) == 0) break;
        close_sock(s);
        s = BAD_SOCK;
        SleepMs(20);
    }
    if (s == BAD_SOCK) return 0;

    n = snprintf(req, sizeof(req),
                 "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                 "Connection: close\r\n", method, path);
    if (body) {
        n += snprintf(req + n, sizeof(req) - n,
                      "Content-Type: application/json\r\n"
                      "Content-Length: %d\r\n", (int)strlen(body));
    }
    n += snprintf(req + n, sizeof(req) - n, "\r\n");
    if (body) {
        n += snprintf(req + n, sizeof(req) - n, "%s", body);
    }
    send_all(s, req, n);

    {
        int len = 0;
        while (len < cap - 1) {
            int k = (int)recv(s, resp + len, cap - 1 - len, 0);
            if (k <= 0) break;
            len += k;
        }
        resp[len] = 0;
    }
    close_sock(s);
    sscanf(resp, "HTTP/%*d.%*d %d", &status);
    return status;
}

static const char *body_of(const char *resp)
{
    const char *p = strstr(resp, "\r\n\r\n");
    return p ? p + 4 : "";
}

static void show(const char *label, int status, const char *resp, int show_body)
{
    char ctype[64] = "";
    find_header(resp, "Content-Type:", ctype, sizeof(ctype));
    printf("%-26s -> %d", label, status);
    if (ctype[0]) printf(" %s", ctype);
    printf("\n");
    if (show_body) {
        const char *b = body_of(resp);
        if (*b) printf("   body: %s\n", b);
    }
}

static void client_run(int port)
{
    char resp[BUFSZ];
    int st;

    st = request(port, "GET", "/hello.txt", NULL, resp, sizeof(resp));
    show("GET /hello.txt", st, resp, 0);

    st = request(port, "GET", "/index.html", NULL, resp, sizeof(resp));
    show("GET /index.html", st, resp, 0);

    st = request(port, "GET", "/nope", NULL, resp, sizeof(resp));
    show("GET /nope", st, resp, 0);

    st = request(port, "GET", "/../secret", NULL, resp, sizeof(resp));
    show("GET /../secret", st, resp, 0);

    st = request(port, "GET", "/api/items", NULL, resp, sizeof(resp));
    show("GET /api/items", st, resp, 1);

    st = request(port, "POST", "/api/items", "{\"title\":\"new\"}", resp, sizeof(resp));
    show("POST /api/items", st, resp, 1);

    st = request(port, "PUT", "/api/items/4", "{\"title\":\"updated\"}", resp, sizeof(resp));
    show("PUT /api/items/4", st, resp, 1);

    st = request(port, "DELETE", "/api/items/4", NULL, resp, sizeof(resp));
    show("DELETE /api/items/4", st, resp, 0);

    printf("client: done\n");
    fflush(stdout);
}

/* -------------------------------------------------------------------- main */
int main(int argc, char **argv)
{
    int port = PORT;

#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    if (argc < 2) {
        printf("usage: %s server [port] [maxreq] | client [port]\n", argv[0]);
        return 1;
    }
    if (argc > 2) port = atoi(argv[2]);

    if (strcmp(argv[1], "server") == 0) {
        int maxreq = (argc > 3) ? atoi(argv[3]) : 8;
        server_run(port, maxreq);
    } else if (strcmp(argv[1], "client") == 0) {
        client_run(port);
    } else {
        printf("unknown mode\n");
        return 1;
    }
    return 0;
}

