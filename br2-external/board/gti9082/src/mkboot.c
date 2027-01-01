/* mkboot: makes BSPlayer's start image on the phone, from the phone's own one.
 *
 *   mkboot make ANDROID.img OUT.img DIR   DIR has init.bsplayer.rc, bsp-start, busybox, bsp-tool
 *   mkboot info FILE|PARTITION            android | recovery | bsplayer N | unknown
 *   mkboot version                        N of the images this program makes
 *
 * The phone's image is never published: every phone builds from its own. Kernel
 * and Android's init stay as they are; what is left out is the interface:
 * zygote, surfaceflinger, the start animation and the programs only they use. */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

/* raise it when a start image of this version is needed: an update writes the
 * start partition only then */
#define BOOT_VERSION 6
#define PAGE 4096u
#define LIMIT (8u * 1024 * 1024)
#define MAXRD (64u * 1024 * 1024)
#define MAXFILES 512

static const char *const drop[] = { "surfaceflinger", "bootanim", "installd", "keystore", "lmkd", "tvserver", "vclmk", "sdcard",
                                    "fuse_sdcard1", "racoon", "mtpd", "console", "ril-daemon", "flash_recovery", "media", NULL };

typedef struct { unsigned char *p; size_t n; } buf_t;
typedef struct { char name[256]; uint32_t f[13]; buf_t b; } file_t;
static file_t files[MAXFILES];
static int nfiles;

static void die(const char *m, const char *a)
{
    fprintf(stderr, "mkboot: %s%s%s\n", m, a ? ": " : "", a ? a : "");
    exit(1);
}

static void *need(void *p)
{
    if (!p)
        die("out of memory", NULL);
    return p;
}

static uint32_t le(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t pages(uint32_t n) { return (n + PAGE - 1) / PAGE * PAGE; }

static buf_t slurp(const char *path, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        die("cannot open", path);
    buf_t b = { need(malloc(max + 1)), 0 };
    b.n = fread(b.p, 1, max + 1, f);
    if (ferror(f))
        die("cannot read", path);
    if (b.n > max)
        die("too big", path);
    fclose(f);
    b.p[b.n] = 0;
    return b;
}

/* ---------------- the image: a page with sizes, the kernel, the RAM disk ---------------- */

/* NULL = fine, else what is wrong */
static const char *split(const buf_t *d, buf_t *k, buf_t *r)
{
    if (d->n < PAGE || memcmp(d->p, "ANDROID!", 8))
        return "not an Android start image";
    uint32_t ks = le(d->p + 8), rs = le(d->p + 16), ss = le(d->p + 24);
    if (le(d->p + 36) != PAGE || ss || !ks || !rs || ks > LIMIT || rs > LIMIT || (size_t)PAGE + pages(ks) + rs > d->n)
        return "unexpected layout of the start image";
    k->p = d->p + PAGE, k->n = ks;
    r->p = d->p + PAGE + pages(ks), r->n = rs;
    return NULL;
}

static const char *gunzip(const buf_t *in, buf_t *out)
{
    z_stream z;
    memset(&z, 0, sizeof z);
    size_t cap = 4u * 1024 * 1024;
    out->p = need(malloc(cap));
    out->n = 0;
    z.next_in = in->p, z.avail_in = (uInt)in->n;
    if (inflateInit2(&z, 31) != Z_OK)
        return "zlib";
    for (;;) {
        z.next_out = out->p + out->n, z.avail_out = (uInt)(cap - out->n);
        int r = inflate(&z, Z_NO_FLUSH);
        out->n = cap - z.avail_out;
        if (r == Z_STREAM_END)
            break;
        if (r != Z_OK || (z.avail_out && !z.avail_in) || cap >= MAXRD) {
            inflateEnd(&z);
            return "the RAM disk is damaged";
        }
        if (!z.avail_out)
            out->p = need(realloc(out->p, cap *= 2));
    }
    inflateEnd(&z);
    return NULL;
}

static buf_t gzip(const buf_t *in)
{
    z_stream z;
    memset(&z, 0, sizeof z);
    if (deflateInit2(&z, 9, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        die("zlib", NULL);
    size_t cap = deflateBound(&z, (uLong)in->n) + 32;
    buf_t o = { need(malloc(cap)), 0 };
    z.next_in = in->p, z.avail_in = (uInt)in->n;
    z.next_out = o.p, z.avail_out = (uInt)cap;
    if (deflate(&z, Z_FINISH) != Z_STREAM_END)
        die("zlib", NULL);
    o.n = cap - z.avail_out;
    deflateEnd(&z);
    return o;
}

static const char *cpio_read(const buf_t *b)
{
    size_t o = 0;
    for (nfiles = 0;;) {
        if (o + 110 > b->n || memcmp(b->p + o, "070701", 6))
            return "the RAM disk is not a cpio archive";
        file_t f;
        memset(&f, 0, sizeof f);
        for (int i = 0; i < 13; i++) {
            char h[9] = "";
            memcpy(h, b->p + o + 6 + 8 * i, 8);
            f.f[i] = (uint32_t)strtoul(h, NULL, 16);
        }
        size_t nl = f.f[11], fs = f.f[6], s = (o + 110 + nl + 3) & ~(size_t)3;
        if (!nl || nl > sizeof f.name || s > b->n || fs > b->n - s)
            return "the RAM disk is damaged";
        memcpy(f.name, b->p + o + 110, nl);
        f.name[nl - 1] = 0;
        if (!strcmp(f.name, "TRAILER!!!"))
            return NULL;
        if (nfiles == MAXFILES)
            return "too many files in the RAM disk";
        f.b.p = b->p + s, f.b.n = fs;
        files[nfiles++] = f;
        o = (s + fs + 3) & ~(size_t)3;
    }
}

static void put(buf_t *o, size_t *cap, const void *p, size_t n, size_t align)
{
    size_t want = (o->n + n + align) / align * align;
    if (want > *cap)
        o->p = need(realloc(o->p, *cap = want * 2));
    memcpy(o->p + o->n, p, n);
    o->n += n;
    while (o->n % align)
        o->p[o->n++] = 0;
}

static buf_t cpio_write(void)
{
    buf_t o = { NULL, 0 };
    size_t cap = 0;
    for (int i = 0; i <= nfiles; i++) {
        file_t end = { .name = "TRAILER!!!" }, *f = i < nfiles ? &files[i] : &end;
        if (i == nfiles)
            f->f[4] = 1;
        f->f[6] = (uint32_t)f->b.n;
        f->f[11] = (uint32_t)strlen(f->name) + 1;
        char h[128] = "070701";
        for (int k = 0; k < 13; k++)
            snprintf(h + 6 + 8 * k, 9, "%08x", (unsigned)f->f[k]);
        put(&o, &cap, h, 110, 1);
        put(&o, &cap, f->name, f->f[11], 4);
        put(&o, &cap, f->b.n ? (const void *)f->b.p : "", f->b.n, 4);
    }
    put(&o, &cap, "", 0, 256);
    return o;
}

static file_t *find(const char *name)
{
    for (int i = 0; i < nfiles; i++)
        if (!strcmp(files[i].name, name))
            return &files[i];
    return NULL;
}

/* ---------------- Android's start scripts ---------------- */

static int dropped(const char *w, size_t n, int zygote)
{
    for (int i = 0; drop[i]; i++)
        if (strlen(drop[i]) == n && !memcmp(drop[i], w, n))
            return 1;
    return zygote && n == 6 && !memcmp(w, "zygote", 6);
}

/* the word at *p; moves *p behind it and the blanks after it */
static size_t word(const char **p, const char *e, const char **w)
{
    *w = *p;
    while (*p < e && !isspace((unsigned char)**p))
        (*p)++;
    size_t n = (size_t)(*p - *w);
    while (*p < e && isspace((unsigned char)**p))
        (*p)++;
    return n;
}
static int is(const char *w, size_t n, const char *s) { return strlen(s) == n && !memcmp(w, s, n); }

/* takes the services in drop[] out, and every command that names them */
static buf_t clean_rc(const buf_t *in, int main_rc)
{
    static const char usb[] = "import /init.usb.rc", zyg[] = "import /init.${ro.zygote}.rc", own[] = "import /init.bsplayer.rc\n";
    buf_t o = { need(malloc(in->n + sizeof own + 2)), 0 };
    int skip = 0, done = 0;
    for (const char *p = (const char *)in->p, *end = p + in->n; p < end;) {
        const char *e = memchr(p, '\n', (size_t)(end - p)), *next = e ? e + 1 : end, *q = p, *w;
        if (!e)
            e = end;
        while (e > p && e[-1] == '\r')
            e--;
        size_t len = (size_t)(e - p), n;
        int keep = 1;
        if (len && !isspace((unsigned char)*p)) {
            n = word(&q, e, &w);
            if (is(w, n, "service") || is(w, n, "on") || is(w, n, "import")) {
                int sv = is(w, n, "service");
                n = word(&q, e, &w);
                skip = sv && dropped(w, n, 0);
            }
            if (main_rc && len == sizeof zyg - 1 && !memcmp(p, zyg, len))
                keep = 0;
        } else {
            while (q < e && isspace((unsigned char)*q))
                q++;
            n = word(&q, e, &w);
            if (is(w, n, "onrestart")) {
                n = word(&q, e, &w);
                if (!is(w, n, "restart"))
                    n = 0;
            }
            if (is(w, n, "start") || is(w, n, "stop") || is(w, n, "restart")) {
                n = word(&q, e, &w);
                keep = !dropped(w, n, 1);
            }
        }
        if (keep && !skip) {
            memcpy(o.p + o.n, p, len);
            o.n += len;
            if (next > e)
                o.p[o.n++] = '\n';
            if (main_rc && !done && len == sizeof usb - 1 && !memcmp(p, usb, len)) {
                memcpy(o.p + o.n, own, sizeof own - 1);
                o.n += sizeof own - 1;
                done = 1;
            }
        }
        p = next;
    }
    if (main_rc && !done)
        die("init.rc has an unknown form", NULL);
    return o;
}

/* ---------------- */

static const char *load(const char *path, buf_t *img, buf_t *kernel)
{
    buf_t rd, cp;
    *img = slurp(path, LIMIT);
    const char *e = split(img, kernel, &rd);
    if (!e)
        e = gunzip(&rd, &cp);
    return e ? e : cpio_read(&cp);
}

static void info(const char *path)
{
    buf_t img, k;
    if (load(path, &img, &k)) {
        puts("unknown");
        return;
    }
    file_t *v = find("bsplayer-boot");
    if (v)
        printf("bsplayer %d\n", atoi(strndup((char *)v->b.p, v->b.n)));
    else if (find("init.bsplayer.rc"))
        puts("bsplayer 1"); /* before the images had a number */
    else
        puts(find("sbin/recovery") ? "recovery" : find("init.rc") && find("init.zygote32.rc") ? "android" : "unknown");
}

static int make(const char *in, const char *out, const char *dir)
{
    static char num[16];
    snprintf(num, sizeof num, "%d\n", BOOT_VERSION);
    static const struct { const char *name, *src; uint32_t mode; } add[] = {
        { "init.bsplayer.rc", "init.bsplayer.rc", 0100750 }, { "sbin/busybox", "busybox", 0100755 },
        { "sbin/bsp-tool", "bsp-tool", 0100755 },            { "sbin/bsp-start", "bsp-start", 0100755 },
        { "bsplayer-boot", NULL, 0100644 } };
    buf_t img, k, k2, img2;
    const char *e = load(in, &img, &k);
    if (e)
        die(e, in);
    if (!find("init.rc") || !find("init.capri_ss_baffin.rc") || !find("init.zygote32.rc") || !find("sbin") || find("init.bsplayer.rc"))
        die("this is not the Android start image of a GT-I9082", in);
    uint32_t ino = 0, model[13];
    memcpy(model, find("init.rc")->f, sizeof model);
    for (int i = 0; i < nfiles; i++) {
        size_t n = strlen(files[i].name);
        if (!strcmp(files[i].name, "init.zygote32.rc")) {
            memmove(&files[i], &files[i + 1], (size_t)(--nfiles - i) * sizeof files[0]);
            i--;
            continue;
        }
        ino = files[i].f[0] > ino ? files[i].f[0] : ino;
        if (n > 3 && !strcmp(files[i].name + n - 3, ".rc"))
            files[i].b = clean_rc(&files[i].b, !strcmp(files[i].name, "init.rc"));
    }
    for (size_t i = 0; i < sizeof add / sizeof add[0]; i++) {
        char p[512];
        if (nfiles == MAXFILES)
            die("too many files in the RAM disk", NULL);
        file_t *f = &files[nfiles++];
        memset(f, 0, sizeof *f);
        snprintf(f->name, sizeof f->name, "%s", add[i].name);
        memcpy(f->f, model, sizeof model);
        f->f[0] = ++ino, f->f[1] = add[i].mode;
        if (add[i].src) {
            snprintf(p, sizeof p, "%s/%s", dir, add[i].src);
            f->b = slurp(p, LIMIT);
        } else
            f->b.p = (unsigned char *)num, f->b.n = strlen(num);
        if (!f->b.n)
            die("empty file", add[i].name);
    }
    int want = nfiles;
    buf_t cp = cpio_write(), rd = gzip(&cp);
    size_t total = (size_t)PAGE + pages((uint32_t)k.n) + pages((uint32_t)rd.n);
    if (total > LIMIT)
        die("the start image does not fit into the partition", NULL);
    unsigned char *o = need(calloc(1, LIMIT));
    memcpy(o, img.p, PAGE);
    for (int i = 0; i < 4; i++)
        o[16 + i] = (unsigned char)(rd.n >> (8 * i));
    memcpy(o + PAGE, k.p, k.n);
    memcpy(o + PAGE + pages((uint32_t)k.n), rd.p, rd.n);
    FILE *f = fopen(out, "wb");
    if (!f || fwrite(o, 1, LIMIT, f) != LIMIT || fflush(f) || fsync(fileno(f)) || fclose(f))
        die("cannot write", out);
    /* read it back as the phone will */
    e = load(out, &img2, &k2);
    if (e || k2.n != k.n || memcmp(k2.p, k.p, k.n) || nfiles != want || !find("bsplayer-boot"))
        die("the new start image is not right", e);
    printf("%s: %zu of %u bytes used, %d files in the RAM disk\n", out, total, LIMIT, nfiles);
    return 0;
}

int main(int c, char **v)
{
    if (c == 5 && !strcmp(v[1], "make"))
        return make(v[2], v[3], v[4]);
    if (c == 3 && !strcmp(v[1], "info"))
        return info(v[2]), 0;
    if (c == 2 && !strcmp(v[1], "version"))
        return printf("%d\n", BOOT_VERSION), 0;
    fprintf(stderr, "mkboot make ANDROID.img OUT.img DIR | mkboot info FILE | mkboot version\n");
    return 2;
}
