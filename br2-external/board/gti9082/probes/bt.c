#include <stdbool.h>
#include <sys/cdefs.h>
#ifdef CM
#include <hardware/bluetooth_cm.h>
#else
#include <hardware/bluetooth.h>
#endif
#include "b.h"
static volatile int st=-1,disc=-1,found,names;static const bt_interface_t*I;static volatile int gen;
struct al{int g;unsigned ms;alarm_cb cb;void*d;};
static void*alt(void*p){struct al*a=p;usleep(a->ms*1000);if(a->g==gen)a->cb(a->d);return 0;}
static bool al(uint64_t ms,bool w,alarm_cb cb,void*d){struct al*a=malloc(sizeof*a);a->g=++gen;a->ms=ms;a->cb=cb;a->d=d;unsigned long t;pthread_create(&t,0,alt,a);return true;}
static int wl(const char*n){return 0;}
static void state(bt_state_t s){st=s;printf("bluetooth state %d\n",s);fflush(0);}
static void prop(bt_status_t s,int n,bt_property_t*p){for(int i=0;i<n;i++)if(p[i].type==BT_PROPERTY_BDNAME)printf("bluetooth name: %d letters\n",p[i].len);else if(p[i].type==BT_PROPERTY_BDADDR)printf("bluetooth address read, %d bytes\n",p[i].len);}
static void rp(bt_status_t s,bt_bdaddr_t*a,int n,bt_property_t*p){}
static void df(int n,bt_property_t*p){found++;for(int i=0;i<n;i++)if(p[i].type==BT_PROPERTY_BDNAME&&p[i].len>0)names++;}
static void ds(bt_discovery_state_t s){disc=s;printf("bluetooth search %d\n",s);fflush(0);}
static void nop(){}
static void te(bt_cb_thread_evt e){}
int main(int c,char**v){unsigned g[]={1002,3001,3002,3003,3005,3008,1004,1015};setgroups(8,g);setgid(1002);setuid(1002);
 const hw_module_t*m;int r=hw_get_module("bluetooth",&m);if(r){printf("module %d\n",r);return 1;}hw_device_t*d;r=m->methods->open(m,"bluetooth",&d);if(r){printf("open %d\n",r);return 1;}
 I=((bluetooth_device_t*)d)->get_bluetooth_interface();printf("interface size %d, header %d\n",(int)I->size,(int)sizeof*I);fflush(0);if(I->size!=sizeof*I)return 2;
 static bt_callbacks_t cb;void**q=(void**)&cb;for(int i=1;i<sizeof cb/4;i++)q[i]=nop;cb.size=sizeof cb;cb.adapter_state_changed_cb=state;cb.adapter_properties_cb=prop;cb.remote_device_properties_cb=rp;cb.device_found_cb=df;cb.discovery_state_changed_cb=ds;cb.thread_evt_cb=te;
 printf("init %d\n",I->init(&cb));static bt_os_callouts_t oc={sizeof oc,al,wl,wl};printf("callouts %d\n",I->set_os_callouts(&oc));fflush(0);
#ifdef CM
 printf("enable %d\n",I->enable(false));
#else
 printf("enable %d\n",I->enable());
#endif
 fflush(0);for(int i=0;i<100&&st!=1;i++)usleep(100000);if(st!=1){printf("bluetooth did not start\n");fflush(0);_exit(1);}
 I->get_adapter_properties();usleep(500000);printf("A2DP profile %s, hands-free profile %s\n",I->get_profile_interface("a2dp")?"present":"missing",I->get_profile_interface("handsfree")?"present":"missing");
 I->start_discovery();for(int i=0;i<160&&disc!=0;i++)usleep(100000);printf("bluetooth devices reported %d, with a name %d\n",found,names);fflush(0);
 I->disable();for(int i=0;i<60&&st!=0;i++)usleep(100000);fflush(0);_exit(0);}
