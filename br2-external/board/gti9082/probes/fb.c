#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
int main(){int f=open("/dev/graphics/fb0",O_RDWR);struct fb_var_screeninfo v;struct fb_fix_screeninfo x;
 if(f<0||ioctl(f,FBIOGET_VSCREENINFO,&v)||ioctl(f,FBIOGET_FSCREENINFO,&x)){perror("fb");return 1;}
 uint32_t*p=mmap(0,x.smem_len,3,1,f,0);if(p==MAP_FAILED){perror("mmap");return 1;}
 uint32_t col[4]={0xffff0000,0xff00ff00,0xff0000ff,0xffffffff};
 for(int y=0;y<(int)v.yres;y++)for(int i=0;i<(int)v.xres;i++)p[y*(x.line_length/4)+i]=col[y/200];
 v.yoffset=0;int r=ioctl(f,FBIOPAN_DISPLAY,&v);printf("fb %ux%u drawn, pan %d, readback %08x %08x\n",v.xres,v.yres,r,p[0],p[700*480]);fflush(stdout);sleep(14);return 0;}
