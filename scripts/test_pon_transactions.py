#!/usr/bin/env python3
"""Exercise actual control transactions and MAC updates with controlled threads."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
relative = Path('port/overlay/target/linux/rtl9617c/files-6.18/drivers/net/ethernet/realtek')
headers = root / relative
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--revision')
parser.add_argument('--case', choices=('transactions', 'address', 'serdes-sync', 'mpcp'), action='append')
args = parser.parse_args()


def read(name):
    if args.revision:
        return subprocess.check_output(['git', 'show', f'{args.revision}:{relative / name}'], cwd=root, text=True)
    return (headers / name).read_text()


def function(text, name):
    start = re.search(r'^.*\b' + re.escape(name) + r'\([^;]*?\)\s*\{', text, re.M).start()
    end = text.index('{', start) + 1
    depth = 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end] + '\n'


common = r'''
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rtl9617c-pon-mode.h"
#include "rtl9617c-mpcp-backoff.h"
typedef uint32_t u32;typedef uint16_t u16;typedef uint8_t u8;
#define BIT(n) (1U<<(n))
#define GENMASK(h,l) ((~0U>>(31-(h))) & (~0U<<(l)))
struct mutex {pthread_mutex_t native;bool held;};
static pthread_t starter;
static pthread_mutex_t gate=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed=PTHREAD_COND_INITIALIZER;
static bool window,attempted,finished;
static void mutex_lock(struct mutex *lock) {
    if (pthread_equal(pthread_self(),starter)) {
        pthread_mutex_lock(&gate);attempted=true;pthread_cond_broadcast(&changed);pthread_mutex_unlock(&gate);
    }
    assert(pthread_mutex_lock(&lock->native)==0);lock->held=true;
}
static void mutex_unlock(struct mutex *lock) {assert(lock->held);lock->held=false;assert(pthread_mutex_unlock(&lock->native)==0);}
#define lockdep_assert_held(lock) assert((lock)->held)
struct delayed_work {bool pending;};
struct rtl9617c_pon {
    struct mutex lock,control_lock;enum rtl_pon_mode mode;
    void *mac,*control,*epon_control,*gpon_control,*serdes_init,*optical_control,*top_irq,*dev;
    bool mpcp_enabled,mpcp_configured,mac_prepared,traffic_enabled,serdes_configured,gearbox_ready,rx_synced,puc_configured,pdc_configured,fe_enabled,xgpon_pending_valid;
    u32 registered,waiting,serdes_status;int sync_result,serdes_error,mpcp_irq,cleanup_error,policy_error;
    uint64_t epon_epoch,epon_llid_epoch[32];
    u32 epon_crypto_llids,epon_sync_failures;
    u32 last_mpcp_irq,register_frames,epon_llid_cleanup,epon_rx_resets,registration_attempts;
    u32 last_optical_irq,optical_irq_count,mpcp_irq_count;
    void *optical_irq;
    int epon_llid_cleanup_error;
    u32 epon_holdover_active,epon_offline_pending,epon_holdover_enabled,epon_holdover_ms[32];
    int epon_holdover_error;
    unsigned int epon_tx_action;
    unsigned long epon_health_at,epon_holdover_start[32];
    int *tx_disable;
    unsigned int llid_count,los_invert,profile_rows;u8 onu_mac[6];
    struct rtl_mpcp_backoff backoff;struct delayed_work mpcp_work,serdes_work,epon_tx_work,epon_holdover_work;
};
static struct rtl9617c_pon *current;
static unsigned long jiffies;
#define msecs_to_jiffies(ms) (ms)
static int rtl_pon_epon_crypto_forget(struct rtl9617c_pon *pon,u32 mask)
{pon->epon_crypto_llids &= ~mask;return 0;}
int rtl_pon_stop_locked(struct rtl9617c_pon *pon);
static int rtl_pon_itu_paths_invalidate(struct rtl9617c_pon *pon,enum rtl_pon_mode mode){(void)mode;assert(pon->lock.held);return pon->policy_error;}
static int rtl_pon_fe_configure_locked(struct rtl9617c_pon *pon,bool enable) {
    lockdep_assert_held(&pon->control_lock);
    if(pon->cleanup_error)return pon->cleanup_error;
    pon->fe_enabled=enable;return 0;
}
static void gpiod_set_value_cansleep(int *gpio,int value) {*gpio=value;}
static void rtl_pon_gpon_stop_locked(struct rtl9617c_pon *pon) {(void)pon;}
static void rtl_pon_xgpon_stop_locked(struct rtl9617c_pon *pon) {(void)pon;}
static unsigned int canceled;
static unsigned int data_resets;
static u32 stale_puc,stale_pdc;
static void *state_reader(void *unused) {
    (void)unused;mutex_lock(&current->lock);mutex_unlock(&current->lock);return NULL;
}
static void cancel_delayed_work_sync(struct delayed_work *work) {
    /* Model a running callback that needs the state mutex to finish. */
    pthread_t worker;assert(!current->lock.held);
    assert(pthread_create(&worker,NULL,state_reader,NULL)==0);
    assert(pthread_join(worker,NULL)==0);work->pending=false;canceled++;
}
static void schedule_delayed_work(struct delayed_work *work,unsigned int delay) {(void)delay;work->pending=true;}
#define HZ 1000
#define msleep(ms) ((void)0)
#define udelay(us) ((void)0)
#define dev_info(...) ((void)0)
static bool mac_blocked,csr_stuck;
static void check_access(const void *p) {
    assert(!mac_blocked || (uintptr_t)p-(uintptr_t)current->mac>=0x3000);
    assert(!csr_stuck || (uintptr_t)p-(uintptr_t)current->mac-0xa000>=0x1000);
}
static u32 readl(const void *p) {check_access(p);u32 value;memcpy(&value,p,4);return value;}
static void writel(u32 value,void *p) {
    check_access(p);
    if(current && p==current->control) {
        u32 previous=readl(p);
        if(csr_stuck)value&=~BIT(2);
        if((previous&BIT(8)) && !(value&BIT(8))) {stale_puc=0;data_resets++;}
        if((previous&BIT(9)) && !(value&BIT(9)))stale_pdc=0;
    }
    memcpy(p,&value,4);
}
static void rtl_pon_update(void *p,u32 mask,u32 value) {writel((readl(p)&~mask)|(value&mask),p);}
#define readl_poll_timeout(addr,status,condition,delay,timeout) ({(status)=readl(addr);(condition)?0:-ETIMEDOUT;})
static int is_valid_ether_addr(const u8 *mac) {return !(mac[0]&1) && memcmp(mac,"\0\0\0\0\0\0",6);}
static u16 get_unaligned_be16(const u8 *p) {return p[0]*256+p[1];}
static u32 get_unaligned_be32(const u8 *p) {return (u32)p[0]<<24|(u32)p[1]<<16|p[2]<<8|p[3];}
static void rtl_pon_oam_carrier(struct rtl9617c_pon *pon) {assert(pon->lock.held);}
static void synchronize_irq(int irq) {(void)irq;assert(!current->lock.held);}
struct firmware {};
static const struct firmware firmware;
static int request_firmware_direct(const struct firmware **fw,const char *name,void *dev) {(void)name;(void)dev;*fw=&firmware;return 0;}
static void release_firmware(const struct firmware *fw) {assert(fw==&firmware);}
static int rtl_pon_profile_validate(const struct firmware *fw) {(void)fw;return 0;}
static void rtl_pon_profile_load(struct rtl9617c_pon *pon,const struct firmware *fw) {(void)fw;pon->profile_rows=1;}
static int polarity_error;
static int rtl_pon_burst_polarity(struct rtl9617c_pon *pon,unsigned int page) {
    (void)page;assert(!(readl(pon->serdes_init)&BIT(5)));return polarity_error;
}
static void rtl_pon_gearbox_release(struct rtl9617c_pon *pon) {pon->gearbox_ready=true;}
static int rtl_pon_epon_traffic_locked(struct rtl9617c_pon *pon,bool enable) {
    assert(!enable);pon->traffic_enabled=false;
    int ret=pon->fe_enabled?rtl_pon_fe_configure_locked(pon,false):0;
    /* Cut exactly after stop, while another thread tries public MPCP start. */
    pthread_mutex_lock(&gate);window=true;pthread_cond_broadcast(&changed);
    while(!attempted) pthread_cond_wait(&changed,&gate);
    if (!pon->control_lock.held) while(!finished) pthread_cond_wait(&changed,&gate);
    pthread_mutex_unlock(&gate);return ret;
}
static int rtl_pon_epon_traffic(struct rtl9617c_pon *pon,bool enable) {return rtl_pon_epon_traffic_locked(pon,enable);}
'''

transaction_test = r'''
static int start_result;
static void *concurrent_start(void *arg) {
    struct rtl9617c_pon *pon=arg;
    pthread_mutex_lock(&gate);while(!window) pthread_cond_wait(&changed,&gate);pthread_mutex_unlock(&gate);
    start_result=rtl_pon_mpcp_configure(pon);
    pthread_mutex_lock(&gate);finished=true;pthread_cond_broadcast(&changed);pthread_mutex_unlock(&gate);return NULL;
}
int main(void) {
    u32 mac[0xc000/4]={},top[2]={},control=0,epon=0,gpon=0,serdes=0,optical=0;int disabled=0;
    struct rtl9617c_pon pon={.mode=RTL_PON_EPON_D10G,.mac=mac,.top_irq=top,
        .control=&control,.epon_control=&epon,.gpon_control=&gpon,.serdes_init=&serdes,.optical_control=&optical,
        .llid_count=1,.mac_prepared=true,.serdes_configured=true,.onu_mac={2,1,2,3,4,5},.tx_disable=&disabled};
    current=&pon;assert(pthread_mutex_init(&pon.lock.native,NULL)==0);assert(pthread_mutex_init(&pon.control_lock.native,NULL)==0);
    mac[PSDS_STATUS/4]=PSDS_SYNC_GOAL;
    for(unsigned int mode=RTL_PON_GPON;mode<RTL_PON_MODE_COUNT;mode++) {
        pon.mode=RTL_PON_EPON_D10G;pon.mac_prepared=true;pon.mpcp_enabled=pon.mpcp_configured=true;
        pon.mpcp_work.pending=true;pon.fe_enabled=true;top[1]=1;window=attempted=finished=false;
        control=0x30f;epon=0x200ef;stale_puc=0xdeadbeef;stale_pdc=0xcafebabe;
        assert(pthread_create(&starter,NULL,concurrent_start,&pon)==0);
        assert(rtl_pon_serdes_configure(&pon,mode)==0);
        assert(pthread_join(starter,NULL)==0);
        assert(start_result<0 && pon.mode==(enum rtl_pon_mode)mode && !pon.mpcp_enabled && !pon.mpcp_configured);
        assert(!pon.mpcp_work.pending && !(top[1]&1) && pon.serdes_work.pending && !pon.fe_enabled);
        assert(!pon.control_lock.held && !pon.lock.held);
        assert(!stale_puc && !stale_pdc && !(control&(BIT(8)|BIT(9))));
    }
    assert(data_resets==3);
    assert(canceled==12); /* SerDes, MPCP, TX restore and holdover per mode. */
    pon.mode=RTL_PON_GPON;control=0x30e;stale_puc=1;stale_pdc=2;
    assert(!rtl_pon_serdes_configure(&pon,RTL_PON_EPON_D10G));
    assert(pon.mode==RTL_PON_EPON_D10G && !stale_puc && !stale_pdc &&
           !(control&(BIT(8)|BIT(9))) && data_resets==4);
    pon.mode=RTL_PON_XGSPON;pon.fe_enabled=true;pon.cleanup_error=-EIO;
    control=0x30e;stale_puc=0x1234;stale_pdc=0x5678;
    assert(rtl_pon_serdes_configure(&pon,RTL_PON_EPON_D10G)==-EIO);
    assert(pon.mode==RTL_PON_XGSPON && pon.fe_enabled && disabled && pon.serdes_error==-EIO);
    assert(stale_puc==0x1234 && stale_pdc==0x5678 && control==0x30e && data_resets==4);
    pon.cleanup_error=0;pon.policy_error=-ENOMEM;
    assert(rtl_pon_serdes_configure(&pon,RTL_PON_EPON_D10G)==-ENOMEM);
    assert(pon.mode==RTL_PON_XGSPON && !pon.fe_enabled && pon.serdes_error==-ENOMEM);
    assert(stale_puc==0x1234 && stale_pdc==0x5678 && control==0x30e && data_resets==4);
    pon.policy_error=0;
    for(unsigned int mode=RTL_PON_EPON_D10G;mode<=RTL_PON_EPON_BI10G;mode++) {
        for(unsigned int power=0;power<2;power++) {
            u32 initial=BIT(4)|(power<<5);
            serdes=initial;polarity_error=-ETIMEDOUT;
            assert(rtl_pon_serdes_configure(&pon,mode)==-ETIMEDOUT);
            assert(serdes==initial && !pon.serdes_configured && !pon.serdes_work.pending);
            assert(pon.serdes_error==-ETIMEDOUT && !pon.gearbox_ready && !pon.mac_prepared);
            polarity_error=0;
            csr_stuck=true;
            assert(rtl_pon_serdes_configure(&pon,mode)==-EIO);
            assert(serdes==initial && !pon.serdes_configured && !pon.serdes_work.pending);
            csr_stuck=false;
            assert(!rtl_pon_serdes_configure(&pon,mode));
            assert(serdes==(initial|BIT(5)) && pon.serdes_configured && pon.serdes_work.pending);
        }
    }
    puts("Actual SerDes/MPCP transaction: concurrent restart blocked; old PUC/PDC reset before mode handoff; failed FE/NI cleanup preserves old mode and hardware ownership");
    pthread_mutex_destroy(&pon.lock.native);pthread_mutex_destroy(&pon.control_lock.native);
}
'''

sync_model = r'''
#include <stddef.h>
struct work_struct {int unused;};
#define to_delayed_work(p) ((struct delayed_work *)(p))
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
'''
mpcp_model = r'''
#define time_after_eq(now,until) ((long)((now)-(until))>=0)
#define time_before(now,until) ((long)((now)-(until))<0)
#define MAX_JIFFY_OFFSET (1UL<<30)
#define min(left,right) ((left)<(right)?(left):(right))
#define mod_delayed_work(queue,work,delay) schedule_delayed_work(work,delay)
#define cancel_delayed_work(work) ((work)->pending=false)
#define FIELD_GET(mask,value) (((value)&(mask))>>__builtin_ctz(mask))
#define dev_err_ratelimited(...) ((void)0)
#define usleep_range(low,high) ((void)0)
#define U32_MAX UINT32_MAX
#define INIT_DELAYED_WORK(work,callback) ((work)->pending=false)
#define devm_request_threaded_irq(dev,irq,handler,thread,flags,name,data) 0
static void rtl_pon_epon_tx_init(struct rtl9617c_pon *pon){}
typedef int irqreturn_t;
enum {IRQ_NONE,IRQ_HANDLED};
static int cleanup_error;
static unsigned int resets,refreshes;
static int rtl_mpcp_remove_mac(struct rtl9617c_pon *pon,unsigned int channel){return cleanup_error;}
static void rtl_mpcp_registration_event(struct rtl9617c_pon *pon,u32 mask){}
static void rtl_pon_pdc_refresh(struct rtl9617c_pon *pon){refreshes++;}
static int rtl_pon_epon_pm(struct rtl9617c_pon *pon,unsigned long long *counters){return 0;}
static void rtl_epon_link_events(struct rtl9617c_pon *pon){assert(pon->mpcp_enabled);}
static void rtl_pon_xgpon_optical_irq(struct rtl9617c_pon *pon,u32 optical){assert(0);}
static void rtl_pon_xgpon_irq(struct rtl9617c_pon *pon){assert(0);}
static void rtl_pon_gpon_irq(struct rtl9617c_pon *pon){assert(0);}
static void mpcp_update(void *address,u32 mask,u32 value){
 if(address==current->mac+0x14c0 && (value&BIT(7)))resets++;
 rtl_pon_update(address,mask,value);
}
#define rtl_pon_update mpcp_update
static void mpcp_write(u32 value,void *address){
 if(address==current->mac+MPCP_IRQ || address==current->optical_irq || address==current->top_irq)
  value=readl(address)&~value;
 writel(value,address);
}
#define writel mpcp_write
'''
mpcp_test = r'''
int main(void){
 for(unsigned mode=RTL_PON_EPON_1G;mode<=RTL_PON_EPON_BI10G;mode++){
  u32 mac[0xc000/4]={},top[2]={},optical[2]={},control=0,epon=0x30000;
  struct rtl9617c_pon pon={.mode=mode,.llid_count=1,.mac=mac,.top_irq=top,.optical_irq=optical,
   .control=&control,.epon_control=&epon,.onu_mac={2,1,2,3,4,5}};
  current=&pon;jiffies=0;assert(!pthread_mutex_init(&pon.lock.native,NULL));
  struct work_struct *work=(struct work_struct *)&pon.mpcp_work;
  pon.control_lock.held=true;
  mac_blocked=true;
  assert(!rtl_pon_mpcp_init(&pon,24) && top[1]==BIT(3));
  pon.mac_prepared=true;
  for(unsigned bit=0;bit<9;bit++){
   if(bit==4)continue;
   control=bit==8?0x30e:0x30f;epon=0x200ef&~BIT(bit);
   pon.registered=pon.waiting=1;
   assert(!rtl_pon_mpcp_stop_locked(&pon) && !pon.registered && !pon.waiting);
   assert(rtl_pon_mpcp_configure_locked(&pon)==-EAGAIN && !pon.mpcp_enabled);
  }
  mac_blocked=false;control=0x30f;epon=0x200ef;
  mac[MPCP_10G/4]=0x10000e06;
  assert(!rtl_pon_mpcp_configure_locked(&pon) && pon.mpcp_enabled && pon.waiting==1);
  assert(mac[MAC_HIGH/4]==0x0201 && mac[MAC_LOW/4]==0x02030405);
  assert(mac[MPCP_10G/4]==0x10000c06 && mac[MPCP_IE/4]==MPCP_EVENT_MASK);
  assert(!rtl_pon_mpcp_stop_locked(&pon) && !mac[MPCP_IE/4] && mac[OFFLINE/4]==1);
  assert(!rtl_pon_mpcp_configure_locked(&pon) && !mac[OFFLINE/4]);
  mac[0x10/4]=mode==RTL_PON_EPON_1G?BIT(1):BIT(2);
  rtl_mpcp_work(work);assert(pon.waiting==1 && !pon.registration_attempts && !mac[MPCP_START/4]);
  mac[0x10/4]=mode==RTL_PON_EPON_1G?BIT(2):BIT(1);
  rtl_mpcp_work(work);assert(pon.registration_attempts==1 && mac[MPCP_START/4]==1);
  mac[REGISTER_STATUS/4]=1;mac[MPCP_IRQ/4]=BIT(0);
  rtl_mpcp_work(work);assert(pon.registered==1 && !pon.waiting);
  pon.epon_crypto_llids=1;
  mac[0x14c0/4]=0x12340000;
  for(unsigned flags=0;flags<=12;flags+=4){
   resets=0;mac[MPCP_IRQ/4]=flags;
   rtl_mpcp_work(work);
   assert(resets==(mode!=RTL_PON_EPON_1G && (flags&BIT(2))));
   assert(!mac[MPCP_IRQ/4] && mac[0x14c0/4]==0x12340000 && pon.registration_attempts==1);
  }
  pon.epon_crypto_llids=0;resets=0;mac[MPCP_IRQ/4]=BIT(2);
  rtl_mpcp_work(work);assert(!resets);
  mac[0x10/4]|=BIT(0);rtl_mpcp_work(work);
  assert(pon.registered && pon.epon_holdover_active && pon.epon_holdover_work.pending);
  jiffies=199;mac[0x10/4]&=~BIT(0);rtl_mpcp_work(work);
  assert(pon.registered && !pon.epon_holdover_active && !pon.epon_holdover_work.pending);
  jiffies=200;mac[0x10/4]|=BIT(0);rtl_mpcp_work(work);
  jiffies=400;rtl_mpcp_work(work);
  assert(pon.epon_holdover_error==-ETIMEDOUT && pon.epon_offline_pending && mac[OFFLINE/4]==1);
  mac[REGISTER_STATUS/4]=0;rtl_mpcp_work(work);
  assert(!pon.epon_offline_pending && !pon.epon_holdover_error && pon.waiting==1 && pon.registration_attempts==1);
  mac[0x10/4]&=~BIT(0);mac[RTL_MPCP_PACKET_FLAG/4]=4U<<16;
  mac[MPCP_IRQ/4]=BIT(1);mac[MPCP_START/4]=1;jiffies=500;
  rtl_mpcp_work(work);assert(pon.backoff.nacks==1 && !mac[MPCP_START/4]);
  jiffies=60499;rtl_mpcp_work(work);assert(pon.registration_attempts==1);
  jiffies=60500;pon.epon_llid_cleanup=1;cleanup_error=-EIO;
  rtl_mpcp_work(work);assert(pon.registration_attempts==1 && pon.epon_llid_cleanup_error==-EIO);
  cleanup_error=0;rtl_mpcp_work(work);assert(pon.registration_attempts==2 && mac[MPCP_START/4]==1 && !mac[OFFLINE/4]);
  mac[REGISTER_STATUS/4]=1;rtl_mpcp_work(work);assert(!pon.waiting && pon.registration_attempts==2);
  for(unsigned enabled=0;enabled<2;enabled++)for(unsigned combined=0;combined<2;combined++){
   pon.mpcp_enabled=pon.mac_prepared=enabled;refreshes=0;
   top[0]=top[1]=BIT(3)|combined;optical[0]=optical[1]=BIT(1);
   assert(rtl_mpcp_irq_thread(0,&pon)==IRQ_HANDLED && !optical[0] && !top[0] && refreshes==enabled);
  }
  pthread_mutex_destroy(&pon.lock.native);
 }
 puts("MPCP: reset gates, initial registration, GATE and MPCP timers, LOS holdover, NACK expiry, LLID cleanup, retry and inactive optical IRQ passed");
}
'''
sync_test = r'''
int main(void) {
 starter=pthread_self();
 for(unsigned int mode=0;mode<RTL_PON_MODE_COUNT;mode++) {
  u32 mac[0xc000/4]={},epon=0xa5a50001;
  struct rtl9617c_pon pon={.mode=mode,.mac=mac,.epon_control=&epon,.serdes_configured=true,.sync_result=-ETIMEDOUT};
  pthread_mutex_init(&pon.lock.native,NULL);current=&pon;
  mac[PSDS_STATUS/4]=PSDS_SYNC_GOAL|BIT(0);
  rtl_pon_serdes_work((struct work_struct *)&pon.serdes_work);
  assert(!pon.rx_synced && pon.sync_result==-ENOLINK && epon==0xa5a50001);
  mac[PSDS_STATUS/4]=PSDS_SYNC_GOAL&~BIT(12);
  rtl_pon_serdes_work((struct work_struct *)&pon.serdes_work);
  assert(!pon.rx_synced && pon.sync_result==-ENOLINK && epon==0xa5a50001);
  mac[PSDS_STATUS/4]=PSDS_SYNC_GOAL;
  rtl_pon_serdes_work((struct work_struct *)&pon.serdes_work);
  assert(pon.rx_synced && !pon.sync_result && pon.serdes_work.pending);
  assert(epon==(rtl_pon_mode_is_epon(mode)?0xa5a50001U:0xa5a50000U));
  rtl_pon_serdes_work((struct work_struct *)&pon.serdes_work);
  assert(epon==(rtl_pon_mode_is_epon(mode)?0xa5a50001U:0xa5a50000U) && !pon.lock.held);
  pthread_mutex_destroy(&pon.lock.native);
 }
 puts("Actual SerDes worker: late ITU synchronization completes EPON CSR reset; LOS/missing clocks and all EPON modes preserve their ownership");
}
'''

address_model = r'''
#define ETH_ALEN 6
#define NET_ADDR_SET 3
#define NETDEV_CHANGEADDR 8
struct rtl_oam_port {bool mac_configured;struct rtl9617c_pon *pon;unsigned int llid;bool control;};
struct net_device {struct rtl_oam_port private;u8 address[6];bool locked;int addr_assign_type;unsigned int updates,notifications;char name[16];const void *netdev_ops,*sysfs_groups[1];unsigned int max_mtu,flags;};
struct device {void *data;};struct device_attribute {};
struct rtl9617c_pon {struct mutex control_lock,lock;bool mpcp_enabled;u8 onu_mac[6],data_mac[6];struct net_device *oam_devices[32],*data_devices[32];void *dev,*ni_dev;};
static bool rtnl;
#define ASSERT_RTNL() assert(rtnl)
#define rtnl_dereference(p) (assert(rtnl),(p))
#define rcu_dereference(p) (p)
#define rcu_read_lock() ((void)0)
#define rcu_read_unlock() ((void)0)
#define dev_get_drvdata(dev) ((struct rtl9617c_pon *)(dev)->data)
static void rtnl_lock(void) {assert(!rtnl);rtnl=true;}
static void rtnl_unlock(void) {assert(rtnl);rtnl=false;}
static void *netdev_priv(struct net_device *dev) {return &dev->private;}
static void netdev_lock(struct net_device *dev) {assert(rtnl&&!dev->locked);dev->locked=true;}
static void netdev_unlock(struct net_device *dev) {assert(dev->locked);dev->locked=false;}
static void ether_addr_copy(u8 *dst,const u8 *src) {memcpy(dst,src,6);}
static void eth_addr_add(u8 *mac,long offset) {
 for(int i=5;i>=0 && offset;i--){offset+=mac[i];mac[i]=offset;offset>>=8;}
}
static void eth_hw_addr_set(struct net_device *dev,const u8 *mac) {memcpy(dev->address,mac,6);dev->updates++;}
static int eth_mac_addr(struct net_device *dev,void *address) {
 if(!address)return -EINVAL;
 eth_hw_addr_set(dev,address);return 0;
}
static void call_netdevice_notifiers(int event,struct net_device *dev) {assert(rtnl&&dev->locked&&event==NETDEV_CHANGEADDR);dev->notifications++;}
static int mac_pton(const char *text,u8 *out) {unsigned int b[6];if(sscanf(text,"%x:%x:%x:%x:%x:%x",b,b+1,b+2,b+3,b+4,b+5)!=6)return 0;for(unsigned int i=0;i<6;i++)out[i]=b[i];return 1;}
static int is_valid_ether_addr(const u8 *mac) {return !(mac[0]&1)&&memcmp(mac,"\0\0\0\0\0\0",6);}
#define ETH_DATA_LEN 1500
#define IFF_NOARP 0x80
#define SET_NETDEV_DEV(dev,parent) ((void)(parent))
static const int rtl_oam_ops,rtl_data_ops,rtl_oam_group;
static struct net_device *alloc_etherdev(unsigned int size){(void)size;return calloc(1,sizeof(struct net_device));}
static void free_netdev(struct net_device *dev){free(dev);}
static void netif_carrier_off(struct net_device *dev){(void)dev;}
static int rtl9617c_ni_fe_add_port(void *engine,struct net_device *dev,unsigned int index){(void)engine;(void)dev;(void)index;return 0;}

'''
address_test = r'''
int main(void) {
    struct rtl9617c_pon pon={};struct device device={&pon};struct net_device ports[3]={},data[3]={};
    pon.oam_devices[0]=ports;pon.oam_devices[7]=ports+1;pon.oam_devices[31]=ports+2;
    pon.data_devices[0]=data;pon.data_devices[7]=data+1;pon.data_devices[31]=data+2;
    pthread_mutex_init(&pon.lock.native,NULL);pthread_mutex_init(&pon.control_lock.native,NULL);
    struct net_device *initial=rtl_oam_allocate(&pon,0,false);
    assert(initial && !memcmp(initial->address,"\0\0\0\0\0\0",6));
    free_netdev(initial);
    const char *factory="00:11:22:33:44:ff";
    assert(data_mac_store(&device,NULL,factory,17)==17);
    const u8 expected[3][6]={{0,0x11,0x22,0x33,0x44,0xff},
                           {0,0x11,0x22,0x33,0x45,6},
                           {0,0x11,0x22,0x33,0x45,0x1e}};
    for(unsigned int i=0;i<3;i++) {
        assert(!memcmp(data[i].address,expected[i],6));
        assert(data[i].updates==1 && data[i].notifications==1 && !data[i].locked);
        assert(ports[i].updates==0);
    }
    struct net_device *late=rtl_oam_allocate(&pon,31,false);
    assert(late && !memcmp(late->address,expected[2],6));
    free_netdev(late);
    assert(onu_mac_store(&device,NULL,"02:11:22:33:44:f0",17)==17);
    const u8 oam[3][6]={{2,0x11,0x22,0x33,0x44,0xf0},
                      {2,0x11,0x22,0x33,0x44,0xf7},
                      {2,0x11,0x22,0x33,0x45,0x0f}};
    for(unsigned int i=0;i<3;i++) {
        assert(!memcmp(ports[i].address,oam[i],6));
        assert(!memcmp(data[i].address,expected[i],6) && data[i].updates==1);
    }
    const u8 configured[6]={2,0x55,0x44,0x33,0x22,0x11};
    rtnl_lock();netdev_lock(data+1);
    assert(rtl_data_set_address(data+1,NULL)==-EINVAL && !data[1].private.mac_configured);
    assert(rtl_data_set_address(data+1,(void *)configured)==0 && data[1].private.mac_configured);
    netdev_unlock(data+1);rtnl_unlock();
    assert(data_mac_store(&device,NULL,factory,17)==17);
    assert(!memcmp(data[1].address,configured,6));
    assert(data_mac_store(&device,NULL,"00:00:00:00:00:00",17)==-EINVAL);
    pon.mpcp_enabled=true;
    assert(data_mac_store(&device,NULL,factory,17)==17);
    assert(onu_mac_store(&device,NULL,"02:11:22:33:44:01",17)==-EBUSY);
    assert(!rtnl&&!pon.lock.held&&!pon.control_lock.held);
    pthread_mutex_destroy(&pon.lock.native);pthread_mutex_destroy(&pon.control_lock.native);
    puts("Factory PON Ethernet MAC: independent of ONU registration, full-address carry, explicit overrides and locked notifications passed");
}
'''

controller = read('rtl9617c-pon.c')
serdes = read('rtl9617c-pon-serdes.c')
mpcp = read('rtl9617c-pon-mpcp.c')
oam = read('rtl9617c-pon-oam.c')
epon = read('rtl9617c-pon-epon.c')
if 'bool rtl_pon_epon_ready(' in epon:
    common += re.search(r'^#define EPON_RESET_N .*$', epon, re.M).group() + '\n'
    common += function(epon, 'rtl_pon_epon_ready')
records = []
with tempfile.TemporaryDirectory(prefix='control-tests-', dir=root / 'artifacts') as directory:
    directory = Path(directory)
    for case in args.case or ['transactions', 'address', 'mpcp']:
        if case == 'transactions':
            constants = '\n'.join(re.findall(r'^#define .*$', serdes + '\n' + mpcp, re.M))
            definitions = function(mpcp, 'rtl_pon_llid_mask')
            locked = '_locked' if 'rtl_pon_mpcp_stop_locked(' in mpcp else ''
            definitions += function(mpcp, 'rtl_pon_mpcp_stop' + locked) + function(mpcp, 'rtl_pon_mpcp_configure' + locked)
            definitions += function(serdes, 'rtl_pon_serdes_configure' + locked)
            if locked:
                if 'int rtl_pon_stop_locked' in controller:
                    definitions += function(controller, 'rtl_pon_stop_locked')
                definitions += function(controller, 'rtl_pon_mpcp_configure') + function(controller, 'rtl_pon_serdes_configure')
            source = common + constants + '\n' + definitions + transaction_test
        elif case == 'mpcp':
            constants = '\n'.join(re.findall(r'^#define .*$', mpcp, re.M))
            names = ('rtl_pon_llid_mask', 'rtl_mpcp_read', 'rtl_mpcp_write', 'rtl_mpcp_holdover', 'rtl_mpcp_refresh',
                     'rtl_mpcp_work', 'rtl_mpcp_irq_thread', 'rtl_pon_mpcp_init',
                     'rtl_pon_mpcp_stop_locked', 'rtl_pon_mpcp_configure_locked')
            source = common + sync_model + constants + '\n' + mpcp_model + ''.join(function(mpcp, name) for name in names) + mpcp_test
        elif case == 'serdes-sync':
            constants = '\n'.join(re.findall(r'^#define .*$', serdes, re.M))
            source = common + sync_model + constants + '\n' + function(serdes, 'rtl_pon_serdes_work') + sync_test
        else:
            if not args.revision:
                assert '.ndo_set_mac_address =' not in oam.split('static const struct net_device_ops rtl_oam_ops = {')[1].split('};',1)[0]
            # Reuse the host mutex primitive; the RX/MMIO model is unnecessary.
            prefix = common[:common.index('struct delayed_work')]
            helper = function(oam, 'rtl_data_set_address') + function(oam, 'rtl_port_address') if 'static void rtl_port_address' in oam else ''
            source = prefix + address_model + helper + function(oam, 'rtl_pon_oam_address') + function(oam, 'rtl_pon_data_address') + function(controller, 'onu_mac_store') + function(controller, 'data_mac_store') + function(oam, 'rtl_oam_allocate') + address_test
        cfile = directory / f'{case}.c'
        binary = directory / case
        cfile.write_text(source)
        subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-parameter',
                        '-O1', '-g', '-pthread', '-fsanitize=address,undefined', '-I', str(headers), str(cfile), '-o', str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
        if result.returncode:
            print(result.stderr,end='')
            raise SystemExit(result.returncode)
        print(result.stdout,end='')
        records.append({'case':case,'passed':True,'output':result.stdout.strip()})
if not args.revision:
    (root / 'logs/pon-control-transaction-tests.json').write_text(json.dumps({'tests':records,
        'production_source_sha256':{name:hashlib.sha256(read(name).encode()).hexdigest() for name in (
            'rtl9617c-pon.c','rtl9617c-pon-serdes.c','rtl9617c-pon-mpcp.c','rtl9617c-pon-epon.c','rtl9617c-pon-oam.c')},
        'sanitizers':['ASan','UBSan'],'hardware_access':False},indent=2)+'\n')
