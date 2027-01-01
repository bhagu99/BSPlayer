// read-only questions to rild: no dialling, no messages
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <time.h>
#include <grp.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <arpa/inet.h>
static int f;
static void req(int r,int ser,int n,const int*a){int32_t b[16];b[1]=r;b[2]=ser;int k=3;if(n>=0){b[k++]=n;for(int i=0;i<n;i++)b[k++]=a[i];}b[0]=htonl((k-1)*4);if(write(f,b,k*4)<0)perror("write");}
static int rd(void*p,int n){int g=0;while(g<n){int r=read(f,(char*)p+g,n-g);if(r<=0)return -1;g+=r;}return 0;}
static const int32_t*str(const int32_t*p,char*o){int n=*p++;o[0]=0;if(n<0){strcpy(o,"(null)");return p;}const uint16_t*u=(void*)p;int i;for(i=0;i<n&&i<60;i++)o[i]=u[i]<127?u[i]:'?';o[i]=0;return p+((n+1)*2+3)/4;}
int main(int c,char**v){
 setgroups(0,0);setgid(1001);if(setuid(1001))perror("setuid");
 f=socket(AF_UNIX,SOCK_STREAM,0);struct sockaddr_un a={AF_UNIX};strcpy(a.sun_path,v[1]);
 if(connect(f,(void*)&a,sizeof a)){perror("connect");return 1;}
 puts("connected");int on=1;
 int t0=time(0),sent=0;static int32_t b[4096];
 while(time(0)-t0<18){int e=time(0)-t0;
  if(sent==0&&e>=1){req(51,51,-1,0);req(1,1,-1,0);req(61,61,1,&on);sent=1;}
  if(sent==1&&e>=3&&c>2){req(23,23,1,&on);sent=2;} else if(sent==1&&e>=3)sent=2;
  if(sent==2&&e>=14){req(19,19,-1,0);req(20,20,-1,0);req(21,21,-1,0);req(22,22,-1,0);req(9,9,-1,0);sent=3;}
  struct pollfd p={f,POLLIN};if(poll(&p,1,300)<=0)continue;
  int32_t n;if(rd(&n,4)){puts("closed");return 1;}n=ntohl(n);if(n>(int)sizeof b||rd(b,n)){puts("bad");return 1;}
  if(b[0]==1){printf("unsol %d",b[1]);if(b[1]==1000)printf(" radio state %d",b[2]);puts("");continue;}
  printf("reply to %d error %d len %d:",b[1],b[2],n);char s[64];const int32_t*q=b+3;
  if(b[2]==0){switch(b[1]){case 51:str(q,s);printf(" %s",s);break;
   case 22:case 20:case 21:{int k=*q++;for(int i=0;i<k&&i<4;i++){q=str(q,s);printf(" [%s]",(b[1]!=22&&(i==1||i==2))?"hidden":s);}break;}
   case 1:printf(" card %d pin %d",q[0],q[1]);break;case 19:printf(" gsm %d",q[0]);break;case 9:printf(" calls %d",q[0]);}}
  puts("");fflush(stdout);}
 return 0;}
