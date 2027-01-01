#include <stdbool.h>
#include <sys/cdefs.h>
#include <sys/types.h>
#include <hardware/camera.h>
#include "b.h"
char*strstr(const char*,const char*);void free(void*);
static volatile int frames,fsize,jpeg,shut;static int raw;
static void rel(camera_memory_t*m){if(m){free(m->handle);free(m);}}
void*mmap(void*,size_t,int,int,int,long);
static camera_memory_t*mem(int fd,size_t sz,unsigned n,void*u){camera_memory_t*m=malloc(sizeof*m);m->size=sz*n;m->handle=0;m->release=rel;if(fd>=0)m->data=mmap(0,sz*n,3,1,fd,0);else{m->data=malloc(sz*n);m->handle=m->data;}return m;}
static void no(int32_t t,int32_t a,int32_t b,void*u){if(t==2)shut++;if(t==1)printf("camera error %d\n",a);}
static void da(int32_t t,const camera_memory_t*d,unsigned i,camera_frame_metadata_t*m,void*u){if(t==0x10){frames++;if(d)fsize=d->size;}if(t==0x100&&d){uint8_t*p=d->data;jpeg=(p[0]==0xff&&p[1]==0xd8)?d->size:-1;}}
static void ts(int64_t t,int32_t m,const camera_memory_t*d,unsigned i,void*u){}
static void par(const char*p,const char*k){char*q=strstr(p,k);if(q){printf("  ");for(int i=0;i<110&&q[i]&&q[i]!=';';i++)printf("%c",q[i]);printf("\n");}}
int main(int c,char**v){const hw_module_t*m;int r=hw_get_module("camera",&m);if(r){printf("module %d\n",r);return 1;}camera_module_t*cm=(void*)m;printf("cameras %d\n",cm->get_number_of_cameras());fflush(0);
 hw_device_t*h=0;r=m->methods->open(m,v[1],&h);printf("open %s: %d\n",v[1],r);fflush(0);if(r)return 1;camera_device_t*d=(void*)h;camera_device_ops_t*o=d->ops;
 o->set_callbacks(d,no,da,ts,mem,0);char*p=o->get_parameters(d);par(p,"picture-size=");par(p,"preview-size=");par(p,"video-size-values=");par(p,"focus-mode-values=");par(p,"flash-mode-values=");fflush(0);
 if(o->set_preview_window)printf("window %d\n",o->set_preview_window(d,0));fflush(0);
 o->enable_msg_type(d,0x1|0x2|0x10|0x100);r=o->start_preview(d);printf("preview %d\n",r);fflush(0);usleep(4000000);printf("preview pictures in 4 s: %d, %d bytes each\n",frames,fsize);fflush(0);
 r=o->take_picture(d);printf("take picture %d\n",r);fflush(0);for(int i=0;i<80&&!jpeg;i++)usleep(100000);printf("photo: %d bytes of JPEG\n",jpeg);fflush(0);o->stop_preview(d);o->release(d);_exit(0);}
