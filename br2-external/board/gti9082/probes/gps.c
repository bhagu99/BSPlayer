#include "b.h"
typedef struct{uint32_t tag;uint16_t a,b;const char*id,*name,*author;void*methods;}mod;int hw_get_module(const char*,const mod**);
typedef struct{uint32_t tag,ver;void*m;uint32_t r[12];int(*close)(void*);void*(*iface)(void*);}dev;
typedef struct{size_t size;int(*init)(void*);int(*start)(void);int(*stop)(void);void(*cleanup)(void);}gi;
static int nmea,loc,sv,maxsv;static float best;
static void l(void*p){loc++;}static void st(uint16_t*p){printf("gps status %d\n",p[2]);fflush(0);}
typedef struct{size_t size;int num;struct{size_t size;int prn;float snr,e,a;}s[32];}svs;
static void s(svs*p){sv++;if(p->num>maxsv)maxsv=p->num;for(int i=0;i<p->num&&i<32;i++)if(p->s[i].snr>best)best=p->s[i].snr;}
static void n(int64_t t,const char*x,int k){nmea++;}static void cap(uint32_t c){printf("gps capabilities %x\n",c);fflush(0);}static void nop(void){}
static unsigned long th(const char*nm,void*(*f)(void*),void*a){unsigned long t=0;pthread_create(&t,0,f,a);return t;}
int main(int c,char**v){const mod*m;unsigned g[]={1000,1001,1021,3003};setgroups(4,g);setgid(1000);setuid(1000);
 int r=hw_get_module("gps",&m);if(r){printf("gps module %d\n",r);return 1;}dev*d=0;r=(*(int(**)(const mod*,const char*,dev**))m->methods)(m,"gps",&d);if(r||!d){printf("gps open %d\n",r);return 1;}
 gi*g2=d->iface(d);static void*cb[10];cb[0]=(void*)40;cb[1]=l;cb[2]=st;cb[3]=s;cb[4]=n;cb[5]=cap;cb[6]=nop;cb[7]=nop;cb[8]=th;cb[9]=nop;
 printf("gps iface size %d init %d\n",(int)g2->size,g2->init(cb));printf("gps start %d\n",g2->start());fflush(0);
 for(int i=0;i<45&&!loc;i++)usleep(1000000);printf("gps result: %d sentences, %d satellite reports, up to %d satellites, best signal %d dB, %d positions\n",nmea,sv,maxsv,(int)best,loc);g2->stop();usleep(500000);return 0;}
