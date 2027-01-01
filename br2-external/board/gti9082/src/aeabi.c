/* aeabi.c - the arithmetic a Cortex-A9 has no instruction for; the compiler
 * calls these by name. Only for the programs made by dev/bionic.sh. */
typedef unsigned int u32;
typedef unsigned long long u64;

__attribute__((used)) static u64 udiv64(u64 n, u64 d, u64 *rem)
{
    u64 q = 0, r = 0;
    if (!d)
        d = 1;
    if (!(n >> 32) && !(d >> 32)) {
        u32 a = (u32)n, b = (u32)d, x = 0, y = 0;
        for (int i = 31; i >= 0; i--) {
            int top = (int)(y >> 31);
            y = y << 1 | (a >> i & 1);
            if (top || y >= b) {
                y -= b;
                x |= 1u << i;
            }
        }
        *rem = y;
        return x;
    }
    for (int i = 63; i >= 0; i--) {
        int top = (int)(r >> 63);
        r = r << 1 | (n >> i & 1);
        if (top || r >= d) {
            r -= d;
            q |= 1ull << i;
        }
    }
    *rem = r;
    return q;
}

u32 __aeabi_uidiv(u32 n, u32 d)
{
    u64 r;
    return (u32)udiv64(n, d, &r);
}
int __aeabi_idiv(int n, int d)
{
    u64 r;
    u32 q = (u32)udiv64(n < 0 ? 0u - (u32)n : (u32)n, d < 0 ? 0u - (u32)d : (u32)d, &r);
    return (n < 0) != (d < 0) ? (int)(0u - q) : (int)q;
}
u64 __aeabi_uidivmod(u32 n, u32 d) /* r0 = the quotient, r1 = the rest */
{
    u64 r, q = udiv64(n, d, &r);
    return q | r << 32;
}
u64 __aeabi_idivmod(int n, int d)
{
    int q = __aeabi_idiv(n, d);
    return (u32)q | (u64)(u32)(n - q * d) << 32;
}
/* r0:r1 = the quotient, r2:r3 = the rest: a result of 16 bytes in registers */
__attribute__((used)) static void div_u(u64 n, u64 d, u64 *o) { o[0] = udiv64(n, d, &o[1]); }
__attribute__((used)) static void div_s(long long n, long long d, u64 *o)
{
    u64 r, q = udiv64(n < 0 ? 0 - (u64)n : (u64)n, d < 0 ? 0 - (u64)d : (u64)d, &r);
    o[0] = (n < 0) != (d < 0) ? 0 - q : q;
    o[1] = n < 0 ? 0 - r : r;
}
#define DIV(name, f)                                                                      \
    __attribute__((naked)) void name(void)                                                \
    {                                                                                     \
        __asm__("push {r4, lr}\nsub sp, sp, #24\nadd r4, sp, #8\nstr r4, [sp]\nbl " #f \
                "\nldm r4, {r0, r1, r2, r3}\nadd sp, sp, #24\npop {r4, pc}\n");             \
    }
DIV(__aeabi_uldivmod, div_u)
DIV(__aeabi_ldivmod, div_s)

void *memcpy(void *, const void *, unsigned);
void *memmove(void *, const void *, unsigned);
void *memset(void *, int, unsigned);
void __aeabi_memcpy(void *d, const void *s, unsigned n) { memcpy(d, s, n); }
void __aeabi_memcpy4(void *d, const void *s, unsigned n) { memcpy(d, s, n); }
void __aeabi_memcpy8(void *d, const void *s, unsigned n) { memcpy(d, s, n); }
void __aeabi_memmove(void *d, const void *s, unsigned n) { memmove(d, s, n); }
void __aeabi_memmove4(void *d, const void *s, unsigned n) { memmove(d, s, n); }
void __aeabi_memclr(void *d, unsigned n) { memset(d, 0, n); }
void __aeabi_memclr4(void *d, unsigned n) { memset(d, 0, n); }
void __aeabi_memclr8(void *d, unsigned n) { memset(d, 0, n); }
void __aeabi_memset(void *d, unsigned n, int v) { memset(d, v, n); }
void __aeabi_memset4(void *d, unsigned n, int v) { memset(d, v, n); }
