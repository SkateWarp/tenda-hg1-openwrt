/* SPDX-License-Identifier: GPL-2.0-only */
/* Minimal Linux syscall harness for pure-C tests under standard QEMU.
 * The target musl uses Lexra LXC0 TLS, which QEMU's 4Kc does not implement.
 * This intentionally does NOT test target libc, TLS or the RLX kernel ABI. */
#include <stddef.h>

static long syscall3(long nr, long x, long y, long z)
{
    register long v0 __asm__("$2") = nr;
    register long a0 __asm__("$4") = x;
    register long a1 __asm__("$5") = y;
    register long a2 __asm__("$6") = z;
    register long a3 __asm__("$7");
    __asm__ volatile ("syscall" : "+r"(v0), "=r"(a3) : "r"(a0), "r"(a1), "r"(a2) : "memory");
    return a3 ? -v0 : v0;
}

__attribute__((noreturn)) static void finish(int code)
{
    syscall3(4001, code, 0, 0);
    for (;;) {}
}

void *memset(void *dst, int value, size_t n)
{
    volatile unsigned char *p = dst;
    for (size_t i=0;i<n;i++) p[i]=value;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    volatile unsigned char *d = dst;
    const volatile unsigned char *s = src;
    for (size_t i=0;i<n;i++) d[i]=s[i];
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    volatile unsigned char *d = dst;
    const volatile unsigned char *s = src;
    if ((unsigned long)d < (unsigned long)s) {
        for (size_t i=0;i<n;i++) d[i]=s[i];
    } else {
        while (n) { n--; d[n]=s[n]; }
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const volatile unsigned char *p=a, *q=b;
    for(size_t i=0;i<n;i++) if(p[i]!=q[i]) return (int)p[i]-(int)q[i];
    return 0;
}

/* A small reusable heap for freestanding tests. The kernel allocates upload
 * blocks from the slab; these tests only request blocks up to 1 KiB. */
static union { long long align; unsigned char bytes[1024]; } heap[80];
static unsigned char used[sizeof(heap) / sizeof(heap[0])];

void *malloc(size_t size)
{
    if (size > sizeof(heap[0]))
        return NULL;
    for (size_t i = 0; i < sizeof(used); i++) {
        if (!used[i]) {
            used[i] = 1;
            return heap[i].bytes;
        }
    }
    return NULL;
}

void free(void *ptr)
{
    if (!ptr)
        return;
    for (size_t i = 0; i < sizeof(used); i++) {
        if (ptr == heap[i].bytes && used[i]) {
            used[i] = 0;
            return;
        }
    }
    finish(3);
}

int abs(int value) { return value < 0 ? -value : value; }
size_t strlen(const char *s) { size_t n=0; while(s[n]) n++; return n; }
int strcmp(const char *a, const char *b) { while(*a && *a==*b){a++;b++;} return (unsigned char)*a-(unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n) { while(n && *a && *a==*b){a++;b++;n--;} return n?(unsigned char)*a-(unsigned char)*b:0; }

int puts(const char *s)
{
    size_t n=0;
    while(s[n]) n++;
    if(syscall3(4004,1,(long)s,n)<0) finish(2);
    syscall3(4004,1,(long)"\n",1);
    return 0;
}

__attribute__((noreturn)) void __assert_fail(const char *expr, const char *file,
                                           int line, const char *function)
{
    (void)line;
    puts("MIPS assertion failed:"); puts(file); puts(function); puts(expr);
    finish(1);
}

extern int main(void);
__attribute__((noreturn)) void _start(void) { finish(main()); }
