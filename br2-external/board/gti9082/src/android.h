/* android.h - what the helper programs need of Android's C library and driver
 * interface. They are linked against the phone's own libraries (its drivers
 * only load there), which are never copied from it: dev/bionic.sh makes empty
 * stand-ins with the same names to link with. Layouts: Android 5.1, 32 bits. */
#ifndef BSP_ANDROID_H
#define BSP_ANDROID_H
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef long ssize_t_;
int vsnprintf(char *, size_t, const char *, va_list);
int snprintf(char *, size_t, const char *, ...) __attribute__((format(printf, 3, 4)));
void *malloc(size_t);
void *calloc(size_t, size_t);
void *realloc(void *, size_t);
void free(void *);
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);
char *strchr(const char *, int);
char *strstr(const char *, const char *);
int atoi(const char *);
long strtol(const char *, char **, int);
double strtod(const char *, char **);
int open(const char *, int, ...);
ssize_t_ read(int, void *, size_t);
ssize_t_ write(int, const void *, size_t);
int close(int);
int dup2(int, int);
int rename(const char *, const char *);
int unlink(const char *);
int mkdir(const char *, unsigned);
int chmod(const char *, unsigned);
int usleep(unsigned);
int setuid(unsigned);
int setgid(unsigned);
int setgroups(size_t, const unsigned *);
long syscall(long, ...);
void _exit(int) __attribute__((noreturn));
int *__errno(void);
#define errno (*__errno())
int socket(int, int, int);
int bind(int, const void *, unsigned);
int listen(int, int);
int accept(int, void *, unsigned *);
int setsockopt(int, int, int, const void *, unsigned);
int getsockopt(int, int, int, void *, unsigned *);
ssize_t_ send(int, const void *, size_t, int);
ssize_t_ recv(int, void *, size_t, int);
ssize_t_ sendmsg(int, const void *, int);
ssize_t_ recvmsg(int, void *, int);
int shutdown(int, int);
int pipe(int *);
int poll(void *, unsigned long, int);
int fcntl(int, int, ...);
int ioctl(int, int, ...);
void *mmap(void *, size_t, int, int, int, long);
int munmap(void *, size_t);
int pthread_create(void *, const void *, void *(*)(void *), void *);
int pthread_join(unsigned long, void **);
int pthread_mutex_lock(void *);
int pthread_mutex_unlock(void *);
int pthread_cond_wait(void *, void *);
int pthread_cond_signal(void *);
int pthread_cond_broadcast(void *);
int setpriority(int, int, int);
int fork(void);
int execl(const char *, const char *, ...);
int prctl(int, ...);
void *signal(int, void *);
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
const char *dlerror(void);

typedef struct { int fd; short ev, rev; } pollfd_t;
enum { P_IN = 1, P_HUP = 16 };
typedef struct { int volatile v; } lock_t; /* pthread_mutex_t and pthread_cond_t; 0 = new */
#define LOCK(l) pthread_mutex_lock(&(l))
#define UNLOCK(l) pthread_mutex_unlock(&(l))
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

static inline int64_t ms(void) /* CLOCK_MONOTONIC */
{
    int32_t t[2] = { 0, 0 };
    syscall(263, 1, t);
    return t[0] * 1000LL + t[1] / 1000000;
}

static void say(const char *f, ...) __attribute__((format(printf, 1, 2), unused));
static void say(const char *f, ...)
{
    char b[700];
    int64_t t = ms();
    int n = snprintf(b, sizeof b, "[%6d.%03d] ", (int)(t / 1000), (int)(t % 1000));
    va_list a;
    va_start(a, f);
    int m = vsnprintf(b + n, sizeof b - 2 - (size_t)n, f, a);
    va_end(a);
    n += m < 0 ? 0 : MIN(m, (int)sizeof b - 3 - n);
    b[n++] = '\n';
    write(2, b, (size_t)n);
}

/* a socket without a file, which programs in BSPlayer's own folder reach too */
static int abstract_listen(const char *name) __attribute__((unused));
static int abstract_listen(const char *name)
{
    struct { uint16_t family; char path[108]; } a;
    memset(&a, 0, sizeof a);
    a.family = 1;
    size_t n = strlen(name);
    memcpy(a.path + 1, name, n);
    int fd = socket(1, 1 | 02000000, 0);
    if (fd < 0 || bind(fd, &a, (unsigned)(3 + n)) < 0 || listen(fd, 2) < 0) {
        say("cannot listen on %s: error %d", name, errno);
        return -1;
    }
    return fd;
}
/* the other side has to be root, like the player */
static int root_accept(int l) __attribute__((unused));
static int root_accept(int l)
{
    struct { int pid; unsigned uid, gid; } c = { 0, 1, 1 };
    unsigned n = sizeof c;
    int fd = accept(l, NULL, NULL);
    if (fd < 0)
        return -1;
    fcntl(fd, 2, 1);
    if (getsockopt(fd, 1, 17, &c, &n) < 0 || c.uid != 0) {
        say("refused a program of user %u", c.uid);
        close(fd);
        return -1;
    }
    return fd;
}

/* hardware/hardware.h */
typedef struct hw_module {
    uint32_t tag;
    uint16_t api, hal;
    const char *id, *name, *author;
    struct { int (*open)(const struct hw_module *, const char *, void **); } *methods;
    void *dso;
    uint32_t res[25];
} hw_module_t;
typedef struct {
    uint32_t tag, version;
    hw_module_t *module;
    uint32_t res[12];
    int (*close)(void *);
} hw_device_t;
static int hw_module(const char *cls, const char *inst, const hw_module_t **m) __attribute__((unused));
static int hw_module(const char *cls, const char *inst, const hw_module_t **m)
{
    int (*get)(const char *, const char *, const hw_module_t **) = NULL;
    void *h = dlopen("libhardware.so", 2);
    if (h)
        *(void **)&get = dlsym(h, "hw_get_module_by_class");
    return get ? get(cls, inst, m) : -1;
}

#ifdef BSP_MAIN
int main(int, char **);
__attribute__((used)) static void bsp_start(long *sp) { _exit(main((int)sp[0], (char **)(sp + 1))); }
__attribute__((naked)) void _start(void) { __asm__("mov r0, sp\nbic sp, sp, #7\nbl bsp_start\n"); }
#endif
#endif
