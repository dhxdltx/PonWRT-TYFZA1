#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <arpa/inet.h>
#include <poll.h>
#include <time.h>
struct req { uint32_t addr,data; };
static int fd;
static uint32_t rd(uint32_t a){struct req q={a,0};if(ioctl(fd,_IOWR('F',1,struct req),&q)<0)exit(2);return q.data;}
static void wr(uint32_t a,uint32_t v){struct req q={a,v};if(ioctl(fd,_IOW('F',2,struct req),&q)<0)exit(2);}
static uint32_t crc(const uint8_t *p,int n){uint32_t c=~0U;while(n--){c^=(uint32_t)*p++<<24;for(int i=0;i<8;i++)c=(c&0x80000000)?(c<<1)^0x04c11db7:c<<1;}return ~c;}
static long ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000L+t.tv_nsec/1000000;}
int main(int argc,char **argv){
 int onu=argc>1?strtoul(argv[1],0,0):0,count=argc>2?atoi(argv[2]):1;
 unsigned tx=argc>3?strtoul(argv[3],0,0):0xbe01;
 int mode64=argc>4?atoi(argv[4]):0;
 setbuf(stdout,NULL);fd=open("/dev/fpga_mdio",O_RDWR);if(fd<0)return 2;
 int s=socket(AF_PACKET,SOCK_RAW,htons(3));if(s<0)return 2;
 struct ifreq ifr={0};strcpy(ifr.ifr_name,"molt_omci");if(ioctl(s,SIOCGIFINDEX,&ifr)<0)return 2;
 struct sockaddr_ll a={.sll_family=AF_PACKET,.sll_protocol=htons(3),.sll_ifindex=ifr.ifr_ifindex,.sll_halen=6};
 if(bind(s,(void*)&a,sizeof(a))<0)return 2;
 unsigned old=rd(0x30005);wr(0x30005,mode64?0x13:0x1b);
 uint8_t f[70]={0},da[]={0,0x11,0x11,0x11,0x11,0x11};memcpy(f,da,6);memcpy(a.sll_addr,da,6);
 uint32_t hi=rd(0x30001),lo=rd(0x30000);
 f[6]=hi>>8;f[7]=hi;f[8]=lo>>24;f[9]=lo>>16;f[10]=lo>>8;f[11]=lo;f[12]=0x88;f[13]=0x88;f[14]=onu>>8;f[15]=onu;
 if(argc>6 && atoi(argv[6])){uint8_t tmp[6];memcpy(tmp,f,6);memcpy(f,f+6,6);memcpy(f+6,tmp,6);memcpy(a.sll_addr,f,6);}
 int off=mode64?16:18;if(!mode64)f[17]=0x30;
 uint8_t *p=f+off;p[0]=tx>>8;p[1]=tx;p[2]=argc>5?strtoul(argv[5],0,0):0x49;p[3]=0x0a;p[4]=1;p[8]=0x80;p[43]=0x28;
 if(argc>7){unsigned cls=strtoul(argv[7],0,0);p[4]=cls>>8;p[5]=cls;}
 if(argc>8){unsigned inst=strtoul(argv[8],0,0);p[6]=inst>>8;p[7]=inst;}
 if(argc>9){size_t n=strlen(argv[9]);if(n%2||n>64)return 2;memset(p+8,0,32);for(size_t i=0;i<n/2;i++){unsigned byte;if(sscanf(argv[9]+2*i,"%2x",&byte)!=1)return 2;p[8+i]=byte;}}
 uint32_t c=htonl(crc(p,44));memcpy(p+44,&c,4);if(!mode64){f[67]=1;f[68]=2;f[69]=3;}
 long start=ms();for(int i=0;i<count;i++){sendto(s,f,mode64?64:70,0,(void*)&a,sizeof(a));usleep(5000);}
 printf("sent onu=%d tx=%04x count=%d mode=%d\n",onu,tx,count,mode64?64:70);
 int received=0,matched=0;
 while(ms()-start<3000){struct pollfd pollfd={.fd=s,.events=POLLIN};if(poll(&pollfd,1,100)<=0)continue;
  uint8_t b[2048];struct sockaddr_ll from;socklen_t z=sizeof(from);int n=recvfrom(s,b,sizeof(b),0,(void*)&from,&z);
  if(n<24||from.sll_pkttype==PACKET_OUTGOING)continue;received++;
  unsigned got=b[16]*256+b[17];matched+=got==tx;
  printf("%ldms RX n=%d onu=%u tx=%04x type=%02x class=%u inst=%04x result=%02x\n",ms()-start,n,b[14]*256+b[15],got,b[18],b[20]*256+b[21],b[22]*256+b[23],b[24]);
  if(got==tx){printf("PDU ");for(int k=16;k<n;k++)printf("%02x",b[k]);puts("");break;}
 }
 printf("received=%d matched=%d\n",received,matched);wr(0x30005,old);close(s);close(fd);return 0;
}

