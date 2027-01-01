#include "prelude.h"
#include WIFI_C
static uint8_t *csr, *dma; static bool sim_ap = true, sim_send; static volatile bool sim_rx_flow; static uint64_t t0;
static unsigned link_up, link_down, lost_told, in_frames, deaf, corrupt, sent_ok, aired, max_tx_us, tx_calls, rx_gap;
static uint32_t *R(uint32_t a){ return (uint32_t*)(csr+a); }
static double now_s(void){ return (mach_absolute_time()-t0)/1e9; }
void hakios_host_keep_add(const char*f,...){ va_list a; va_start(a,f); printf("%7.3f ",now_s()); vprintf(f,a); printf("\n"); va_end(a); fflush(stdout);}
int hakios_wifi_tell(const char*f,...){ return 0; }
bool hakios_wifi_network(uint8_t*a,unsigned*b,uint8_t*c,unsigned*d){ return false; }
const struct hakios_board *hakios_board(void){ static struct hakios_board b; b.connsys.wifi_dma=0xbe000000u; b.connsys.wifi_dma_size=0x410000; return &b; }
void sweet_log_now(unsigned w){} void sweet_log_mark(uint32_t m,unsigned w){} uint32_t sweet_log_marked(void){return 0;}
void delay(int us){ if(us>=500) usleep(us); else { uint64_t e=mach_absolute_time()+us*1000ull; while(mach_absolute_time()<e); } }
vm_offset_t ml_io_map_unmappable(vm_offset_t p,vm_size_t s,unsigned f){return 0;} void ml_io_unmap(vm_offset_t a,vm_size_t s){}
uint8_t *mtk_connsys_file(const char*n,uint32_t*s){return NULL;}
void hakios_net_link_state(bool up){ static bool is; if(up==is)return; is=up; if(up)link_up++; else link_down++; printf("%7.3f LINK %s\n",now_s(),up?"up":"DOWN"); }
bool hakios_net_attach(const struct hakios_net_link*l){return true;}
void hakios_net_input(const uint8_t*f,size_t n){ static uint32_t last; uint32_t q; in_frames++; memcpy(&q,f+20,4); if(last&&q!=last+1) rx_gap+=q-last-1; last=q; }
void hakios_sta_attach(const struct hakios_sta_ops*o){} void hakios_sta_lost(int e){ lost_told++; printf("%7.3f THE SYSTEM IS TOLD: lost\n",now_s()); }
int hakios_sta_ask_join_standing(const struct hakios_sta_join*j){return 0;}
size_t strlcat(char*d,const char*s,size_t n){ strncat(d,s,n-strlen(d)-1); return 0; }
static uint8_t *P(uint32_t pa){ return dma+(pa-0xbe000000u); }

/* ---- the device: 64 frames of packet memory for what comes in; full = the radio hears nothing and TX 0 is not fetched */
#define PSE 64
static struct { uint8_t f[1700]; int n, ring; } q[PSE]; static unsigned qh, qt; static uint32_t rxd[2], txd_[3];
static bool give(int ring,const void*f,int n){ if(qt-qh>=PSE){ return false; } memcpy(q[qt%PSE].f,f,n); q[qt%PSE].n=n; q[qt%PSE].ring=ring; qt++; return true; }
static void give_wait(int ring,const void*f,int n);
static void rx_out(void){ while(qh!=qt){ int r=q[qh%PSE].ring; uint32_t b=0x4400+r*16, cnt=*R(b+4), c=*(volatile uint32_t*)R(b+8); if(rxd[r]==c) return; volatile uint32_t*d=(volatile uint32_t*)P(*R(b)+rxd[r]*16); memcpy(P(d[0]),q[qh%PSE].f,q[qh%PSE].n); __sync_synchronize(); d[1]=(1u<<31)|(1u<<30)|(q[qh%PSE].n<<16); rxd[r]=(rxd[r]+1)%cnt; qh++; } }
static void give_wait(int ring,const void*f,int n){ while(!give(ring,f,n)) rx_out(); }
static const uint8_t AP[6]={2,0xaa,0,0,0,9};
static void event(uint8_t eid,uint8_t seq,const void*b,int n){ uint8_t f[200]={0}; int t=16+12+n; f[0]=t; f[3]=0xe0; f[16+4]=eid; f[16+5]=seq; memcpy(f+28,b,n); give_wait(1,f,t); }
static void mgmt(uint8_t sub,const uint8_t*b,int n){ uint8_t f[600]={0}; int t=16+24+24+n; f[0]=t; f[1]=t>>8; uint16_t ty=(2<<13)|(4<<9)|1; f[2]=ty; f[3]=ty>>8; f[16+12]=120; uint8_t*m=f+40; m[0]=sub<<4; memcpy(m+4,wf_address,6); memcpy(m+10,AP,6); memcpy(m+16,AP,6); memcpy(m+24,b,n); f[8]=1; give_wait(0,f,t); }
static void beacon(void){ uint8_t b[12+2+5+2+8+3]={0}; int a=0; b[8]=100; b[10]=1; a=12; b[a++]=0;b[a++]=5;memcpy(b+a,"Prova",5);a+=5; b[a++]=1;b[a++]=8; memcpy(b+a,"\x82\x84\x8b\x96\x0c\x12\x18\x24",8); a+=8; b[a++]=3;b[a++]=1;b[a++]=6; mgmt(8,b,a); }
static struct { uint16_t id; uint32_t pa; uint16_t len; uint64_t due; } air[1024]; static unsigned ah, at_; static uint32_t air_seq;
static void *device(void*x){ uint64_t rxnext=0; static uint32_t rseq; for(;;){ uint64_t t=mach_absolute_time(); rx_out();
  for(int i=0;i<2;i++){ int hw=i?15:0; uint32_t b=0x4300+hw*16, c=*(volatile uint32_t*)R(b+8), cnt=*R(b+4); if(!cnt||txd_[i]==c) continue; if(!i&&(qt-qh>=PSE-2||at_-ah>=700)) continue;
    volatile uint32_t*d=(volatile uint32_t*)P(*R(b)+txd_[i]*16); uint8_t*f=P(d[0]);
    if(hw==15){ uint8_t cp[2100]; memcpy(cp,f,d[1]>>16&0x3fff); txd_[i]=(txd_[i]+1)%cnt; *R(b+12)=txd_[i];
      if(cp[7]==2&&cp[37]==0xa0&&cp[5]==0xa0){ uint8_t cid=cp[36]; if(cid==0x1c&&cp[64+2]==0){ uint8_t g[24]={0}; event(0x10,0,g,24);} if(cid==3){ if(sim_ap) beacon(); uint8_t g[64]={cp[64]}; event(0x0d,0,g,64);} }
      else if(sim_ap){ uint8_t s=cp[32]>>4; if(s==11){ uint8_t r[6]={0,0,2,0,0,0}; mgmt(11,r,6);} if(s==0){ uint8_t r[6]={1,0,0,0,1,0xc0}; mgmt(1,r,6);} } }
    else { uint16_t id; memcpy(&id,f+32,2); uint32_t pa; memcpy(&pa,f+40,4); uint16_t l; memcpy(&l,f+44,2); air[at_%1024].id=id&0x7fff; air[at_%1024].pa=pa; air[at_%1024].len=l&0x3fff; air[at_%1024].due=t+ (at_%7==0?30000000ull:2000000ull); at_++; txd_[i]=(txd_[i]+1)%cnt; *R(b+12)=txd_[i]; } }
  /* the air: in order, each fetched only now; told on RX 1, one frame (12 bytes) or two at a time, as the phone's chip does (1/1/2027) */
  uint8_t rep[8+4*32]={0}; int n=0; while(ah!=at_&&air[ah%1024].due<=t&&n<(ah%5<3?1:2)){ uint32_t s; memcpy(&s,P(air[ah%1024].pa)+20,4); if(s!=air_seq) corrupt++; air_seq=s+1; aired++; memcpy(rep+8+4*n,&air[ah%1024].id,2); rep[10+4*n]=1; n++; ah++; }
  if(n){ rep[0]=8+4*n; rep[2]=n; rep[3]=6<<5; rep[4]=n; rep[6]=1; give_wait(1,rep,8+4*n); }
  if(sim_rx_flow&&t>=rxnext){ rxnext=t+250000; uint8_t f[1600]={0}; int l=1500,tt=16+l; f[0]=tt; f[1]=tt>>8; uint16_t ty=(2<<13)|1; f[2]=ty; f[3]=ty>>8; f[6]=0x80; f[8]=1; uint8_t*e=f+16; memcpy(e,wf_address,6); memcpy(e+6,AP,6); e[12]=8; e[12+11]=6; rseq++; memcpy(e+20,&rseq,4); if(!give(0,f,tt)) deaf++; }
  } return NULL; }
static void *poller(void*x){ for(;;){ wf_link_poll(); usleep(2000);} return NULL; }
static uint32_t sseq;
static void *sender(void*x){ static uint8_t f[1514]; struct fake_mbuf m={f}; f[12]=8; for(;;){ if(!sim_send){usleep(1000);continue;} memcpy(f+20,&sseq,4); uint64_t a=mach_absolute_time(); if(wf_link_transmit(&m,1200)){ sseq++; sent_ok++; } unsigned us=(mach_absolute_time()-a)/1000; tx_calls++; if(us>max_tx_us)max_tx_us=us; if(tx_calls%4==0) usleep(300);} return NULL; }
static void stats(const char*w){ printf("%7.3f == %s: sent %u (calls %u, longest %u us), aired %u, WRONG CONTENT %u; came in %u, missed in order %u, DEAF %u; link up %u down %u told %u\n",now_s(),w,sent_ok,tx_calls,max_tx_us,aired,corrupt,in_frames,rx_gap,deaf,link_up,link_down,lost_told); max_tx_us=0; }
int main(void){ pthread_t h; t0=mach_absolute_time(); csr=calloc(1,0x100000); dma=calloc(1,0x410000); wf_csr=(vm_offset_t)csr; wf_dma=(vm_offset_t)dma; wf_rings_init(); pthread_create(&h,0,device,0);
  lck_mtx_lock(&wf_lock); wf_scan(); lck_mtx_unlock(&wf_lock); printf("heard %u\n",wf_heard_count); wf_phase=HAKIOS_STA_IDLE;
#ifdef NEW
  thread_t th; kernel_thread_start(wf_rejoin_runs,NULL,&th); wf_rejoin_thread_made=true;
#endif
  wf_up=true; pthread_create(&h,0,poller,0); pthread_create(&h,0,sender,0);
  struct hakios_sta_join j={0}; memcpy(j.ssid,"Prova",5); j.ssid_length=5; j.security=HAKIOS_STA_OPEN; printf("join: %d\n",wf_op_join(&j));
  sim_send=sim_rx_flow=true; sleep(3); stats("3 s of traffic both ways");
  uint8_t r[2]={6,0};
  #define DEAUTH do{ sim_rx_flow=false; usleep(30000); mgmt(12,r,2);}while(0)
  DEAUTH; sleep(1); sim_rx_flow=true; sleep(1); stats("a deauthentication");
#ifdef NEW
  { uint8_t b[4]={0,0,0,0}; sim_rx_flow=false; usleep(30000); event(0x13,0,b,4);} usleep(600000); stats("beacons lost");
  sim_ap=false; DEAUTH; sleep(3); stats("the access point gone, 3 s"); sim_ap=true; sleep(4); stats("back after 3 s");
  sim_ap=false; DEAUTH; sleep(21); stats("gone for good"); 
  sim_ap=true; printf("join: %d\n",wf_op_join(&j)); usleep(200000); sim_ap=false; DEAUTH; usleep(300000); printf("left while joining again: %d\n",wf_op_leave()); usleep(300000); stats("left");
  struct hakios_sta_state st; wf_op_state(&st); printf("phase %d\n",st.phase);
  { sim_ap=true; printf("join: %d\n",wf_op_join(&j)); struct hakios_sta_state s2; wf_op_state(&s2); printf("phase %d rssi %d\n",s2.phase,s2.bss.rssi);}
#endif
  return 0; }
