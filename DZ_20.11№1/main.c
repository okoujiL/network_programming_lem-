/* ==========================================================================
 *  main.c — ДЗ (пара 06): WebSocket-чат, кадры и сравнение JSON/Protobuf.
 *
 *  Режимы:
 *      prog.exe server 9200      — WebSocket-сервер на двух клиентов
 *      prog.exe client A 9200    — клиент A (шлёт текст и ping)
 *      prog.exe client B 9200    — клиент B
 *      prog.exe compare          — размер и скорость JSON против Protobuf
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

/* ============================ SHA-1 и Base64 ============================ */
static unsigned int rol32(unsigned int x, int n)
{
    return (x << n) | (x >> (32 - n));
}

typedef struct { unsigned int h[5]; } sha1_ctx;

static void sha1_block(sha1_ctx *c, const unsigned char *p)
{
    unsigned int w[80], a, b, cc, d, e, t;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((unsigned)p[i * 4] << 24) | ((unsigned)p[i * 4 + 1] << 16)
             | ((unsigned)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3]; e = c->h[4];
    for (i = 0; i < 80; i++) {
        unsigned int f, k;
        if (i < 20)      { f = (b & cc) | ((~b) & d); k = 0x5A827999u; }
        else if (i < 40) { f = b ^ cc ^ d;            k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDCu; }
        else             { f = b ^ cc ^ d;            k = 0xCA62C1D6u; }
        t = rol32(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol32(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_calc(const unsigned char *data, int len, unsigned char out[20])
{
    sha1_ctx c;
    unsigned char block[128];
    unsigned long long bits = (unsigned long long)len * 8;
    int total, i;

    c.h[0] = 0x67452301u; c.h[1] = 0xEFCDAB89u; c.h[2] = 0x98BADCFEu;
    c.h[3] = 0x10325476u; c.h[4] = 0xC3D2E1F0u;
    memset(block, 0, sizeof(block));
    memcpy(block, data, (size_t)len);
    block[len] = 0x80;
    total = (len + 9 <= 64) ? 64 : 128;
    for (i = 0; i < 8; i++)
        block[total - 1 - i] = (unsigned char)(bits >> (8 * i));
    sha1_block(&c, block);
    if (total == 128) sha1_block(&c, block + 64);
    for (i = 0; i < 5; i++) {
        out[i * 4]     = (unsigned char)(c.h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c.h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c.h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(c.h[i]);
    }
}

static void b64enc(const unsigned char *in, int n, char *out)
{
    static const char *t =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int i;
    char *p = out;
    for (i = 0; i + 2 < n; i += 3) {
        *p++ = t[in[i] >> 2];
        *p++ = t[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
        *p++ = t[((in[i + 1] & 15) << 2) | (in[i + 2] >> 6)];
        *p++ = t[in[i + 2] & 63];
    }
    if (i < n) {
        *p++ = t[in[i] >> 2];
        if (i + 1 < n) {
            *p++ = t[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
            *p++ = t[(in[i + 1] & 15) << 2];
        } else {
            *p++ = t[(in[i] & 3) << 4];
            *p++ = '=';
        }
        *p++ = '=';
    }
    *p = 0;
}

/* ============================== WebSocket =============================== */
static void send_all(sock_t s, const char *p, int n)
{
    while (n > 0) {
        int k = (int)send(s, p, n, SEND_FLAGS);
        if (k <= 0) return;
        p += k; n -= k;
    }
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

static int ws_read(sock_t s, int *op, char *out, int cap)
{
    unsigned char h[2], mask[4], e[8];
    unsigned long len;
    int i, masked;

    if (!recv_all(s, h, 2)) return -1;
    *op = h[0] & 0x0F;
    masked = (h[1] & 0x80) != 0;
    len = h[1] & 0x7F;
    if (len == 126) {
        if (!recv_all(s, e, 2)) return -1;
        len = ((unsigned long)e[0] << 8) | e[1];
    } else if (len == 127) {
        if (!recv_all(s, e, 8)) return -1;
        len = 0;
        for (i = 0; i < 8; i++) len = (len << 8) | e[i];
    }
    if (masked && !recv_all(s, mask, 4)) return -1;
    if ((int)len >= cap) return -1;
    if (len && !recv_all(s, (unsigned char *)out, (int)len)) return -1;
    if (masked)
        for (i = 0; i < (int)len; i++) out[i] ^= (char)mask[i & 3];
    out[len] = 0;
    return (int)len;
}

static void ws_write(sock_t s, int op, const char *data, int len, int mask)
{
    unsigned char h[14], key[4];
    char buf[512];
    int hn = 0, i;

    h[0] = (unsigned char)(0x80 | op);
    if (len < 126) {
        h[1] = (unsigned char)len;
        hn = 2;
    } else {
        h[1] = 126;
        h[2] = (unsigned char)(len >> 8);
        h[3] = (unsigned char)len;
        hn = 4;
    }
    if (mask) {
        h[1] |= 0x80;
        for (i = 0; i < 4; i++) key[i] = (unsigned char)(rand() & 0xFF);
        memcpy(h + hn, key, 4);
        hn += 4;
        send_all(s, (char *)h, hn);
        for (i = 0; i < len; i++) buf[i] = (char)(data[i] ^ key[i & 3]);
        if (len) send_all(s, buf, len);
    } else {
        send_all(s, (char *)h, hn);
        if (len) send_all(s, data, len);
    }
}

static const char *WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

static int ws_handshake_server(sock_t cl)
{
    char req[4096], key[64], concat[128], accept[64], resp[256];
    unsigned char digest[20];
    const char *p;
    int len = 0, i, n;

    while (len < 4095) {
        int k = (int)recv(cl, req + len, 4095 - len, 0);
        if (k <= 0) return 0;
        len += k;
        req[len] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    p = strstr(req, "Sec-WebSocket-Key:");
    if (!p) return 0;
    p += 18;
    while (*p == ' ') p++;
    i = 0;
    while (*p && *p != '\r' && *p != '\n' && i < 63) key[i++] = *p++;
    key[i] = 0;

    snprintf(concat, sizeof(concat), "%s%s", key, WS_GUID);
    sha1_calc((const unsigned char *)concat, (int)strlen(concat), digest);
    b64enc(digest, 20, accept);
    n = snprintf(resp, sizeof(resp),
                 "HTTP/1.1 101 Switching Protocols\r\n"
                 "Upgrade: websocket\r\n"
                 "Connection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
    send_all(cl, resp, n);
    return 1;
}

static int ws_handshake_client(sock_t s, const char *host, int port)
{
    unsigned char raw[16];
    char key[32], req[512], resp[1024];
    int i, len = 0, n;

    for (i = 0; i < 16; i++) raw[i] = (unsigned char)(rand() & 0xFF);
    b64enc(raw, 16, key);
    n = snprintf(req, sizeof(req),
                 "GET /chat HTTP/1.1\r\nHost: %s:%d\r\n"
                 "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
                 host, port, key);
    send_all(s, req, n);
    while (len < 1023) {
        int k = (int)recv(s, resp + len, 1023 - len, 0);
        if (k <= 0) return 0;
        len += k;
        resp[len] = 0;
        if (strstr(resp, "\r\n\r\n")) break;
    }
    return strstr(resp, "101") != NULL;
}

/* ============================ сервер ==================================== */
static void server_run(int port)
{
    sock_t srv, cli[2];
    int one = 1, ncli = 0, closed = 0, gone[2] = {0, 0}, i;
    struct sockaddr_in a;

    srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv == BAD_SOCK) { printf("server: socket error\n"); return; }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (struct sockaddr *)&a, sizeof(a)) != 0) {
        printf("server: bind error\n"); close_sock(srv); return;
    }
    listen(srv, 4);
    printf("server: ws://127.0.0.1:%d, waiting for 2 clients\n", port);
    fflush(stdout);

    while (ncli < 2) {
        sock_t cl = accept(srv, NULL, NULL);
        if (cl == BAD_SOCK) continue;
        if (!ws_handshake_server(cl)) { close_sock(cl); continue; }
        cli[ncli++] = cl;
        printf("server: client %d handshake ok\n", ncli);
        fflush(stdout);
    }

    ws_write(cli[0], 1, "WELCOME", 7, 0);
    ws_write(cli[1], 1, "WELCOME", 7, 0);
    printf("server: welcome sent\n");
    fflush(stdout);

    while (closed < 2) {
        fd_set r;
        int maxfd = 0, n;
        FD_ZERO(&r);
        for (i = 0; i < 2; i++) {
            if (gone[i]) continue;
            FD_SET(cli[i], &r);
            if ((int)cli[i] > maxfd) maxfd = (int)cli[i];
        }
        n = select(maxfd + 1, &r, NULL, NULL, NULL);
        if (n < 0) {
            if (last_err == ERR_INTR) continue;
            break;
        }
        for (i = 0; i < 2; i++) {
            int op, len;
            char buf[512];
            if (gone[i] || !FD_ISSET(cli[i], &r)) continue;
            len = ws_read(cli[i], &op, buf, sizeof(buf));
            if (len < 0) {
                close_sock(cli[i]); gone[i] = 1; closed++;
                continue;
            }
            if (op == 1) {
                int j;
                printf("server: text from %d: %s\n", i + 1, buf);
                for (j = 0; j < 2; j++)
                    if (!gone[j]) ws_write(cli[j], 1, buf, len, 0);
            } else if (op == 9) {
                printf("server: ping from %d -> pong\n", i + 1);
                ws_write(cli[i], 10, buf, len, 0);
            } else if (op == 8) {
                printf("server: close from %d\n", i + 1);
                ws_write(cli[i], 8, NULL, 0, 0);
                close_sock(cli[i]);
                gone[i] = 1;
                closed++;
            }
            fflush(stdout);
        }
    }
    close_sock(srv);
    printf("server: done\n");
    fflush(stdout);
}

/* ============================ клиент ==================================== */
static void client_run(const char *name, int port)
{
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    char msg[64];
    int tries, got = 0, pong = 0;
    int need_pong = (name[0] == 'A');

    for (tries = 0; tries < 100; tries++) {
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons((unsigned short)port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(s, (struct sockaddr *)&a, sizeof(a)) == 0) break;
        close_sock(s);
        s = socket(AF_INET, SOCK_STREAM, 0);
        SleepMs(20);
    }
    if (!ws_handshake_client(s, "127.0.0.1", port)) {
        printf("client %s: handshake failed\n", name);
        return;
    }
    printf("client %s: connected\n", name);
    fflush(stdout);

    snprintf(msg, sizeof(msg), "hello from %s", name);
    ws_write(s, 1, msg, (int)strlen(msg), 1);
    printf("client %s: sent \"%s\"\n", name, msg);
    fflush(stdout);

    if (name[0] == 'A') {
        ws_write(s, 9, "ping", 4, 1);
        printf("client %s: sent ping\n", name);
        fflush(stdout);
    }

    while (got < 2 || (need_pong && !pong)) {
        int op, len;
        char buf[512];
        len = ws_read(s, &op, buf, sizeof(buf));
        if (len < 0) break;
        if (op == 1) {
            if (strcmp(buf, "WELCOME") == 0) continue;
            printf("client %s: got \"%s\"\n", name, buf);
            got++;
        } else if (op == 10) {
            printf("client %s: pong\n", name);
            pong = 1;
        } else if (op == 8) {
            break;
        }
        fflush(stdout);
    }

    ws_write(s, 8, NULL, 0, 1);
    printf("client %s: close sent\n", name);
    fflush(stdout);

    for (;;) {
        int op, len;
        char buf[16];
        len = ws_read(s, &op, buf, sizeof(buf));
        if (len < 0 || op == 8) break;
    }
    close_sock(s);
}

/* ======================= JSON против Protobuf =========================== */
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

static int put_varint(unsigned char *p, unsigned v)
{
    int n = 0;
    while (v >= 0x80) { p[n++] = (unsigned char)((v & 0x7F) | 0x80); v >>= 7; }
    p[n++] = (unsigned char)v;
    return n;
}

static int enc_proto(int id, const char *name, const char *email, unsigned char *out)
{
    int n = 0, l;
    out[n++] = 0x08;                       /* field 1, varint */
    n += put_varint(out + n, (unsigned)id);
    l = (int)strlen(name);
    out[n++] = 0x12; out[n++] = (unsigned char)l; memcpy(out + n, name, l); n += l;
    l = (int)strlen(email);
    out[n++] = 0x1A; out[n++] = (unsigned char)l; memcpy(out + n, email, l); n += l;
    return n;
}

static void compare_run(void)
{
    const int N = 1000000;
    char json[256];
    unsigned char pbuf[256], jsonbuf[256];
    int i, plen, jlen;
    double t0, t1, tj, tp;
    volatile int sink = 0;

    snprintf(json, sizeof(json),
             "{\"id\":12345,\"name\":\"Alice\",\"email\":\"alice@example.com\"}");
    jlen = (int)strlen(json);
    plen = enc_proto(12345, "Alice", "alice@example.com", pbuf);

    t0 = now_sec();
    for (i = 0; i < N; i++) {
        snprintf((char *)jsonbuf, sizeof(jsonbuf),
                 "{\"id\":%d,\"name\":\"%s\",\"email\":\"%s\"}",
                 12345, "Alice", "alice@example.com");
        sink += jsonbuf[0];
    }
    t1 = now_sec();
    tj = (t1 - t0) / N;

    t0 = now_sec();
    {
        int (*volatile fenc)(int, const char *, const char *, unsigned char *) = enc_proto;
        for (i = 0; i < N; i++) {
            sink += fenc(12345, "Alice", "alice@example.com", pbuf);
        }
    }
    t1 = now_sec();
    tp = (t1 - t0) / N;

    printf("proto schema: message User { int32 id = 1; string name = 2; "
           "string email = 3; }\n");
    printf("JSON:     %d bytes, %.1f ns/op\n", jlen, tj * 1e9);
    printf("Protobuf: %d bytes, %.1f ns/op\n", plen, tp * 1e9);
    printf("ratio: %.2f by size, %.2f by time\n",
           (double)jlen / plen, tj / tp);
    (void)sink;
}

/* ============================== main ==================================== */
int main(int argc, char **argv)
{
    int port = 9200;

#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    srand(12345);

    if (argc < 2) {
        printf("usage: %s server [port] | client A|B [port] | compare\n", argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "server") == 0) {
        if (argc > 2) port = atoi(argv[2]);
        server_run(port);
    } else if (strcmp(argv[1], "client") == 0) {
        const char *name = (argc > 2) ? argv[2] : "A";
        if (argc > 3) port = atoi(argv[3]);
        client_run(name, port);
    } else if (strcmp(argv[1], "compare") == 0) {
        compare_run();
    } else {
        printf("unknown mode\n");
        return 1;
    }
    return 0;
}

