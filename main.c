/* ==========================================================================
 *  main.c — домашнее задание 8 (слайд 20): C вызывает ассемблер.
 *
 *  Один файл: memcpy на inline-ассемблере + проверка корректности + замеры.
 *  Функция memcpy_asm — глобальный символ, внутри rep movsb.
 *
 *  Сборка в MSYS2 (UCRT64):
 *      gcc -O2 -Wall -Wextra -std=c11 main.c -o prog.exe
 * ========================================================================== */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#define _POSIX_C_SOURCE 199309L
#include <time.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* --------------------------------------------------------------------------
 *  void *memcpy_asm(void *dst, const void *src, size_t n)
 *  rep movsb копирует rcx байт из [rsi] в [rdi]; ограничения "+D"/"+S"/"+c"
 *  заставляют компилятор положить аргументы именно в эти регистры.
 * -------------------------------------------------------------------------- */
__attribute__((noinline))
void *memcpy_asm(void *dst, const void *src, size_t n)
{
    void *ret = dst;
    __asm__ __volatile__("rep movsb"
                         : "+D"(dst), "+S"(src), "+c"(n)
                         :
                         : "memory");
    return ret;
}

#ifdef _WIN32
#define ALIGN_ALLOC(sz) _aligned_malloc((sz), 64)
#define ALIGN_FREE(p)   _aligned_free(p)
#else
#define ALIGN_ALLOC(sz) aligned_alloc(64, (((sz) + 63) / 64) * 64)
#define ALIGN_FREE(p)   free(p)
#endif

static double g_freq = 1.0;

static double now_sec(void)
{
#ifdef _WIN32
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / g_freq;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

__attribute__((noinline))
static void *copy_c(void *d, const void *s, size_t n)
{
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++) dd[i] = ss[i];
    return d;
}

/* ------------------------- проверка корректности ------------------------- */
static int g_checks = 0, g_fails = 0;
static unsigned char *g_a, *g_b;

static void check(size_t n, unsigned seed)
{
    for (size_t i = 0; i < n; i++)
        g_a[i] = (unsigned char)((i * 131u + seed * 17u) & 0xFFu);
    memset(g_b, 0xA5, n + 32);

    void *p = memcpy_asm(g_b, g_a, n);

    int ok = (p == (void *)g_b) && (n == 0 || memcmp(g_a, g_b, n) == 0);
    for (size_t i = n; ok && i < n + 32; i++)
        if (g_b[i] != 0xA5) ok = 0;

    g_checks++;
    if (!ok) {
        g_fails++;
        printf("FAIL n=%zu seed=%u\n", n, seed);
    }
}

/* ------------------------------ замеры ---------------------------------- */
static double measure(void *(*fn)(void *, const void *, size_t),
                      unsigned char *d, const unsigned char *s,
                      size_t n, size_t iters)
{
    double t[20];
    for (size_t i = 0; i < iters; i++) fn(d, s, n);      /* прогрев */

    for (int r = 0; r < 20; r++) {
        double t0 = now_sec();
        for (size_t i = 0; i < iters; i++) fn(d, s, n);
        t[r] = (now_sec() - t0) / (double)iters;
    }
    for (int i = 1; i < 20; i++) {                       /* сортировка */
        double x = t[i];
        int j = i - 1;
        while (j >= 0 && t[j] > x) { t[j + 1] = t[j]; j--; }
        t[j + 1] = x;
    }
    return (t[9] + t[10]) / 2.0;
}

int main(void)
{
    size_t cap = (1u << 20) + 128;
    g_a = (unsigned char *)malloc(cap);
    g_b = (unsigned char *)malloc(cap);
    if (!g_a || !g_b) return 2;

    printf("== correctness: memcpy_asm vs memcpy ==\n");
    for (size_t n = 0; n <= 512; n++) check(n, (unsigned)n);
    static const size_t extra[] = {
        1000, 1023, 1024, 4095, 4096, 65535, 65536, 1048575, 1048576
    };
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++)
        check(extra[i], (unsigned)extra[i]);

    unsigned seed = 12345;
    for (int i = 0; i < 100; i++) {
        seed = seed * 1103515245u + 12345u;
        check(seed % (1u << 20), seed);
    }
    printf("checks: %d   failures: %d\n", g_checks, g_fails);
    printf("RESULT: %s\n\n", g_fails ? "FAIL" : "OK");

    /* ------------------------------ замеры ------------------------------ */
#ifdef _WIN32
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_freq = (double)f.QuadPart;
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    SetThreadAffinityMask(GetCurrentThread(), 1);
#endif

    static const size_t sizes[] = {
        64, 4096, 65536, 1048576, 16777216, 67108864
    };
    const double target = 64.0 * 1024 * 1024;    /* байт на измерение */

    unsigned char *src = (unsigned char *)ALIGN_ALLOC(67108864 + 256);
    unsigned char *dst = (unsigned char *)ALIGN_ALLOC(67108864 + 256);
    if (!src || !dst) return 2;
    for (size_t i = 0; i < 67108864 + 256; i++) src[i] = (unsigned char)(i * 31u);

    printf("== memcpy: libc vs inline asm, median of 20 runs, 64 MiB per run ==\n");
    printf("%10s %12s %12s %12s\n", "size", "libc", "asm", "C -O2");
    printf("%10s %12s %12s %12s\n", "", "MB/s", "MB/s", "MB/s");

    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        size_t n = sizes[si];
        size_t iters = (size_t)(target / (double)n);
        if (iters < 1) iters = 1;

        double tl = measure(memcpy,     dst, src, n, iters);
        double ta = measure(memcpy_asm, dst, src, n, iters);
        double tc = measure(copy_c,     dst, src, n, iters);

        char name[32];
        if (n >= 1048576) snprintf(name, sizeof(name), "%zu MiB", n >> 20);
        else if (n >= 1024) snprintf(name, sizeof(name), "%zu KiB", n >> 10);
        else snprintf(name, sizeof(name), "%zu B", n);

        printf("%10s %12.1f %12.1f %12.1f\n",
               name, (double)n / tl / 1e6,
               (double)n / ta / 1e6, (double)n / tc / 1e6);
    }

    ALIGN_FREE(src);
    ALIGN_FREE(dst);
    free(g_a);
    free(g_b);
    return g_fails ? 1 : 0;
}
