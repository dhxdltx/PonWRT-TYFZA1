#define main transaction_probe_main
#include "fttr_transaction_probe.c"
#undef main
static int ploam(uint32_t a,uint32_t b,uint32_t c){
 for(int i=0;i<300;i++){if(!(rd(0x40007)&2))break;usleep(50);}
 wr(0x40008,a);wr(0x40009,b);wr(0x4000a,c);wr(0x40007,0);wr(0x40007,1);
 for(int i=0;i<300;i++){if(!(rd(0x40007)&2))break;usleep(50);}wr(0x40007,0);return 0;
}
int main(int argc,char **argv){
 setbuf(stdout,NULL);fd=open("/dev/fpga_mdio",O_RDWR);if(fd<0)return 2;
 if(argc==5 && !strcmp(argv[1],"--send")){ploam(strtoul(argv[2],0,0),strtoul(argv[3],0,0),strtoul(argv[4],0,0));return 0;}
 unsigned f=rd(0x400f0),r=f&511;
 printf("FIFO initial=%08x rd=%u wr=%u\n",f,r,(f>>9)&511);
 for(int j=0;j<100;j++){
  if(j%10==0)ploam(0xff012000,0x00aaab59,0x83000000);
  f=rd(0x400f0);unsigned end=(f>>9)&511;
  for(int k=0;k<64 && r!=end;k++){
   uint32_t a=rd(0x40c00+r);r=(r+1)&511;
   uint32_t b=rd(0x40c00+r);r=(r+1)&511;
   uint32_t c=rd(0x40c00+r);r=(r+1)&511;
   printf("PLOAM %08x %08x %08x\n",a,b,c);wr(0x400f0,r);
  }
  if(j%10==0)printf("state ds=%08x us=%08x eqd=%08x phy=%08x\n",rd(0x40401),rd(0x40803),rd(0x40802),rd(0x40010));
  usleep(100000);
 }
 return 0;
}
