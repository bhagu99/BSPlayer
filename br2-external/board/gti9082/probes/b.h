// small C programs against the phone's own bionic libraries
#include <stdint.h>
#include <stddef.h>
typedef _Bool bool_;
int printf(const char*,...);int fflush(void*);void exit(int);int usleep(unsigned);void*malloc(size_t);void*memcpy(void*,const void*,size_t);void*memset(void*,int,size_t);int strcmp(const char*,const char*);
int open(const char*,int,...);int read(int,void*,size_t);int close(int);int setuid(unsigned);int setgid(unsigned);int setgroups(size_t,const unsigned*);long syscall(long,...);int pthread_create(void*,const void*,void*(*)(void*),void*);void _exit(int);int atoi(const char*);
void*dlopen(const char*,int);void*dlsym(void*,const char*);const char*dlerror(void);
static inline double now(void){int32_t t[2];syscall(263,1,t);return t[0]+t[1]/1e9;}
int main(int,char**);
__attribute__((used)) void cstart(long*sp){int r=main((int)sp[0],(char**)(sp+1));fflush(0);_exit(r);}
__attribute__((naked)) void _start(void){__asm__("mov r0,sp\nbic sp,sp,#7\nbl cstart\n");}
