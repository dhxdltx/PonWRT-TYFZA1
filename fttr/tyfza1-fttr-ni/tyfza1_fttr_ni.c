// SPDX-License-Identifier: GPL-2.0-or-later
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/platform_device.h>
#include <linux/delay.h>
#include <linux/rtnetlink.h>
#include <linux/slab.h>
#include <linux/if_vlan.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/of_mdio.h>
#include <linux/of.h>
#include <linux/phy.h>
#include <linux/uaccess.h>
#include <linux/fs.h>

#include "rtl9617c-ni.h"

#define DRV_NAME "tyfza1-fttr-ni"
static int debug;
module_param(debug, int, 0644);
MODULE_PARM_DESC(debug, "Enable packet TX/RX debug logging (0=off, 1=on)");
#define P6_PORT_NUM 6
#define FTTR_OMCI_ETHERTYPE 0x8888
#define FPGA_MDIO_PHY_ADDR 15
#define LIVE_MII_BUS_DEV_OFFSET 0x4c0

struct fpga_mdio_req {
	__u32 addr;
	__u32 data;
};

#define FPGA_IOC_READ  _IOWR('F', 1, struct fpga_mdio_req)
#define FPGA_IOC_WRITE _IOW('F', 2, struct fpga_mdio_req)

struct fttr_priv {
	struct device *ni_dev;
	struct mii_bus *mdio_bus;
	struct rtl9617c_ni_endpoint endpoint;
	struct net_device *fttr0;
	struct net_device *molt_omci;
};

static inline void fttr_put_mdio_bus(struct mii_bus *bus)
{
	if (bus)
		put_device((struct device *)((u8 *)bus + LIVE_MII_BUS_DEV_OFFSET));
}

static struct fttr_priv *g_fttr;
static DEFINE_MUTEX(g_fpga_mdio_lock);
static bool g_fpga_misc_registered;

/* Function pointers to bypass symbol export dependencies */
typedef int (*fn_aarch64_insn_patch_text_nosync)(void *addr, u32 insn);
static fn_aarch64_insn_patch_text_nosync p_patch_nosync =
	(fn_aarch64_insn_patch_text_nosync)0xffffffc08002dc20ULL;

typedef netdev_tx_t (*fn_rtl9617c_ni_transmit)(struct device *dev, struct net_device *owner,
					       struct sk_buff *skb, const struct rtl9617c_ni_frame *frame);
static fn_rtl9617c_ni_transmit p_rtl9617c_ni_transmit =
	(fn_rtl9617c_ni_transmit)0xffffffc08055fe84ULL;

typedef int (*fn_rtl9617c_ni_pon_attach)(struct device *dev, struct rtl9617c_ni_endpoint *endpoint);
static fn_rtl9617c_ni_pon_attach p_rtl9617c_ni_pon_attach =
	(fn_rtl9617c_ni_pon_attach)0xffffffc08055f570ULL;

typedef void (*fn_rtl9617c_ni_pon_detach)(struct device *dev);
static fn_rtl9617c_ni_pon_detach p_rtl9617c_ni_pon_detach =
	(fn_rtl9617c_ni_pon_detach)0xffffffc08055f780ULL;

typedef int (*fn_rtl9617c_ni_open)(struct device *dev);
static fn_rtl9617c_ni_open p_rtl9617c_ni_open =
	(fn_rtl9617c_ni_open)0xffffffc080561df0ULL;

typedef void (*fn_rtl9617c_ni_close)(struct device *dev, struct net_device *owner);
static fn_rtl9617c_ni_close p_rtl9617c_ni_close =
	(fn_rtl9617c_ni_close)0xffffffc0805609c0ULL;

#define PATCH_ADDR_1 ((void *)0xffffffc0805659bcULL)
#define PATCH_ADDR_2 ((void *)0xffffffc0805659c0ULL)
#define INSN_NEW_1 0xf100183f  /* cmp x1, #0x6 */
#define INSN_NEW_2 0x54000c8a  /* b.ge 0xffffffc080565b50 */
#define INSN_ORIG_1 0xfa470824 /* ccmp x1, #0x7, #0x4, eq */
#define INSN_ORIG_2 0x54000c80 /* b.eq 0xffffffc080565b50 */

static int apply_kernel_patch(void)
{
	pr_info(DRV_NAME ": using native port 7 mapping (IPPB[6]=7, no text patching required)\n");
	return 0;
}

static void revert_kernel_patch(void)
{
}

static int fttr_netdev_open(struct net_device *dev)
{
	struct fttr_priv *priv = g_fttr;

	if (!priv || !priv->ni_dev)
		return -ENODEV;

	netif_carrier_on(dev);
	netif_start_queue(dev);
	return 0;
}

static int fttr_netdev_stop(struct net_device *dev)
{
	netif_stop_queue(dev);
	netif_carrier_off(dev);
	return 0;
}

static netdev_tx_t fttr_start_xmit(struct sk_buff *skb, struct net_device *dev)
{
	struct fttr_priv *priv = g_fttr;
	const struct rtl9617c_ni_frame frame = {
		.header_high = BIT(13),
		.header_low = (16 << 9) | (P6_PORT_NUM << 3) | BIT(29),
		.prefix = NULL,
		.prefix_length = 0,
		.raw_payload = false,
	};
	netdev_tx_t ret;

	if (!priv || !priv->ni_dev || !dev) {
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}

	/* Pad short frames to 60B (+4B HW FCS = 64B, matching OMCI/UMM1001M expectations) */
	if (skb->len < 60) {
		if (skb_put_padto(skb, 60) < 0)
			return NETDEV_TX_OK;
	}

	if (unlikely(debug))
		pr_info_ratelimited(DRV_NAME ": TX dev=%s len=%u data=%*ph\n",
				    dev->name, skb->len, min(skb->len, 32U), skb->data);

	ret = p_rtl9617c_ni_transmit(priv->ni_dev, dev, skb, &frame);
	return ret;
}

static const struct net_device_ops fttr_netdev_ops = {
	.ndo_open       = fttr_netdev_open,
	.ndo_stop       = fttr_netdev_stop,
	.ndo_start_xmit = fttr_start_xmit,
};

static void fttr_wake(struct rtl9617c_ni_endpoint *endpoint) {}

static void fttr_pon_receive(struct rtl9617c_ni_endpoint *endpoint,
			     struct napi_struct *napi,
			     struct sk_buff *skb,
			     unsigned int source)
{
	struct fttr_priv *priv = g_fttr;
	struct net_device *target;
	unsigned int port = source & 0xff;
	u16 proto;

	if (unlikely(!skb || skb->len < ETH_HLEN)) {
		if (skb) dev_kfree_skb_any(skb);
		return;
	}

	proto = (skb->data[12] << 8) | skb->data[13];

	if (unlikely(debug))
		pr_info_ratelimited(DRV_NAME ": PON RX source=0x%x len=%u proto=0x%04x data=%*ph\n",
				    source, skb->len, proto, min(skb->len, 24U), skb->data);

	if (port != P6_PORT_NUM && port != 7) {
		dev_kfree_skb_any(skb);
		return;
	}

	if (!priv || !priv->fttr0) {
		dev_kfree_skb_any(skb);
		return;
	}

	/* Check for VLAN tagged OMCI (e.g. VLAN 6 0x8100 followed by 0x8888) */
	if (proto == 0x8100 && skb->len >= 18) {
		u16 inner_proto = (skb->data[16] << 8) | skb->data[17];
		if (inner_proto == FTTR_OMCI_ETHERTYPE)
			proto = FTTR_OMCI_ETHERTYPE;
	}

	if (proto == FTTR_OMCI_ETHERTYPE)
		target = priv->molt_omci;
	else
		target = priv->fttr0;

	if (!target || !netif_running(target)) {
		dev_kfree_skb_any(skb);
		return;
	}

	skb->protocol = eth_type_trans(skb, target);
	target->stats.rx_packets++;
	target->stats.rx_bytes += skb->len;

	netif_receive_skb(skb);
}

/**
 * sw_poll - Wait for switch table access busy bit (BIT 31) to clear.
 */
static int sw_poll(void __iomem *sw, u32 reg)
{
	int i;

	for (i = 0; i < 1000; i++) {
		if (!(readl(sw + reg) & BIT(31)))
			return 0;
		udelay(1);
	}
	return -ETIMEDOUT;
}

/**
 * fttr_setup_switch_port6 - Program RTL9617C switch LDPID6->PDPID6, ILPB[6], and PONCLE[6].
 */
static int fttr_setup_switch_port6(void)
{
	void __iomem *sw;
	u32 pdpid = 0, ilpb0 = 0, poncle_act = 0;
	int i, ret = 0;

	sw = ioremap(0x4f4300000ULL, 0x10000);
	if (!sw)
		return -ENOMEM;

	/* 1. LDPID 6 -> PDPID 6 (across all 4 table slices) */
	for (i = 0; i < 256; i += 64) {
		writel((i & 64) ? 8 : P6_PORT_NUM, sw + 0x1658);
		writel(BIT(31) | BIT(30) | i | P6_PORT_NUM, sw + 0x1654);
		ret |= sw_poll(sw, 0x1654);
	}

	/* 2. IPPB[6] = 7 (Map physical Port 6 to logical PON port 7) */
	writel(7, sw + 0x11e0);
	writel(BIT(31) | BIT(30) | P6_PORT_NUM, sw + 0x11dc);
	ret |= sw_poll(sw, 0x11dc);

	/* 3. ILPB[6] and ILPB[7] matching working lan4 ILPB[0] */
	for (i = 6; i <= 7; i++) {
		writel(0xc1000b80, sw + 0x11f8);
		writel(0xc1800deb, sw + 0x11f4);
		writel(0x1800a363, sw + 0x11f0);
		writel(0x00108003, sw + 0x11ec);
		writel(1,          sw + 0x11e8);
		writel(BIT(31) | BIT(30) | i, sw + 0x11e4);
		ret |= sw_poll(sw, 0x11e4);
	}

	/* 4. PONCLE TCAM: match lspid=6 and lspid=7 -> redirect ldpid=16 (CPU0) */
	for (i = 6; i <= 7; i++) {
		writel(~(i << 6), sw + 0x1e10);
		writel(~0U, sw + 0x1e0c);
		writel(~0U, sw + 0x1e08);
		writel(BIT(31) | BIT(30) | i, sw + 0x1e04);
		ret |= sw_poll(sw, 0x1e04);

		writel((~0xfc0U) | (i << 6), sw + 0x1e10);
		writel(~0U, sw + 0x1e0c);
		writel(~0U, sw + 0x1e08);
		writel(BIT(31) | BIT(30) | (512 + i), sw + 0x1e04);
		ret |= sw_poll(sw, 0x1e04);

		writel(0, sw + 0x1e20);
		writel((3U << 5) | (16U << 8), sw + 0x1e1c);
		writel(BIT(6), sw + 0x1e18);
		writel(BIT(31) | BIT(30) | i, sw + 0x1e14);
		ret |= sw_poll(sw, 0x1e14);
	}

	/* Port membership is checked even for PONCLE redirects to CPU16.
	 * An empty entry silently drops P6/P7 traffic (L2 drop reason 17).
	 * Preserve existing destinations and enable only this CPU/PON path.
	 */
	for (i = 6; i <= 16; i++) {
		u32 members;

		if (i != 6 && i != 7 && i != 16)
			continue;
		writel(BIT(31) | i, sw + 0x1574);
		ret = sw_poll(sw, 0x1574);
		if (ret)
			goto out;
		members = readl(sw + 0x157c);
		members |= (i == 16) ? (BIT(6) | BIT(7)) : BIT(16);
		writel(members, sw + 0x157c);
		writel(BIT(31) | BIT(30) | i, sw + 0x1574);
		ret = sw_poll(sw, 0x1574);
		if (ret)
			goto out;
	}

	/* 5. Release Port 6 resets & configure Port 6 MAC */
	{
		u32 rst = readl(sw + 0xa008);
		writel(rst & ~((1U << 6) | (1U << 12) | (1U << 18)), sw + 0xa008);
		writel(0x10000000U, sw + 0xa920);
		writel(0x00000004U, sw + 0xa924);
		writel(0x00001101U, sw + 0xa928);
		writel(0x04059901U, sw + 0xa934);
		writel(readl(sw + 0x2300) | 0x40U, sw + 0x2300);
		writel(readl(sw + 0x6108) | (0x40U << 8), sw + 0x6108);
		writel(0x000000ffU, sw + 0x234c);
		writel(readl(sw + 0xa1f4) | (1U << 20), sw + 0xa1f4);
	}

	/* Read back & verify programmed entries */
	writel(BIT(31) | P6_PORT_NUM, sw + 0x1654);
	ret |= sw_poll(sw, 0x1654);
	pdpid = readl(sw + 0x1658);

	writel(BIT(31) | P6_PORT_NUM, sw + 0x11e4);
	ret |= sw_poll(sw, 0x11e4);
	ilpb0 = readl(sw + 0x11f8);

	writel(BIT(31) | P6_PORT_NUM, sw + 0x1e14);
	ret |= sw_poll(sw, 0x1e14);
	poncle_act = readl(sw + 0x1e1c);

	pr_info(DRV_NAME ": Port6 switch cfg: pdpid=%u ilpb0=0x%08x poncle_act=0x%08x ret=%d\n",
		pdpid, ilpb0, poncle_act, ret);

out:
	iounmap(sw);
	return ret;
}

/**
 * fpga_mdio_ioctl - Serialize 4-op FPGA MDIO access over kernel mii_bus with phylib.
 */
static long fpga_mdio_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct fttr_priv *priv = g_fttr;
	struct mii_bus *bus = priv ? priv->mdio_bus : NULL;
	struct fpga_mdio_req req;
	int ret, lo = 0, hi = 0;

	if (!bus)
		return -ENODEV;

	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;

	mutex_lock(&g_fpga_mdio_lock);
	switch (cmd) {
	case FPGA_IOC_WRITE:
		ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 16, req.addr & 0xffff);
		if (!ret)
			ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 17, (req.addr >> 16) & 0x7fff);
		if (!ret)
			ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 18, req.data & 0xffff);
		if (!ret)
			ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 19, (req.data >> 16) & 0xffff);
		if (!ret &&
		    ((req.addr >= 0x40400 && req.addr <= 0x4047f) ||
		     (req.addr >= 0x40800 && req.addr <= 0x408ff) ||
		     (req.addr >= 0x41000 && req.addr <= 0x417ff))) {
			u32 mask = (req.addr >= 0x41000) ? 4 : ((req.addr >= 0x40800) ? 1 : 2);
			int retry;
			for (retry = 0; retry < 50; retry++) {
				ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 16, 0x0040);
				if (!ret)
					ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 17, 0x8004);
				lo = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 20);
				hi = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 21);
				if (lo >= 0 && hi >= 0 &&
				    ((((u32)hi << 16) | ((u32)lo & 0xffff)) & mask))
					break;
				udelay(100);
			}
		}
		break;
	case FPGA_IOC_READ:
		if ((req.addr >= 0x40400 && req.addr <= 0x4047f) ||
		    (req.addr >= 0x40800 && req.addr <= 0x408ff) ||
		    (req.addr >= 0x41000 && req.addr <= 0x417ff)) {
			u32 mask = (req.addr >= 0x41000) ? 4 : ((req.addr >= 0x40800) ? 1 : 2);
			u16 readout_reg = (req.addr >= 0x41000) ? 0x0074 : ((req.addr >= 0x40800) ? 0x0073 : 0x0072);
			int retry;
			ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 16, req.addr & 0xffff);
			if (!ret)
				ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 17,
						    ((req.addr >> 16) & 0x7fff) | 0x8000);
			/* Complete the addressed MDIO read before selecting CPU_OP_DONE,
			 * matching the factory rtk_taurus_misc_ioctl transaction sequence.
			 */
			if (!ret) {
				lo = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 20);
				hi = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 21);
				if (lo < 0 || hi < 0) {
					ret = lo < 0 ? lo : hi;
					break;
				}
			}
			for (retry = 0; retry < 50; retry++) {
				ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 16, 0x0040);
				if (!ret)
					ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 17, 0x8004);
				lo = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 20);
				hi = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 21);
				if (lo >= 0 && hi >= 0 &&
				    ((((u32)hi << 16) | ((u32)lo & 0xffff)) & mask))
					break;
				udelay(100);
			}
			ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 16, readout_reg);
			if (!ret)
				ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 17, 0x8004);
			lo = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 20);
			hi = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 21);
			if (lo >= 0 && hi >= 0)
				req.data = (((u32)hi & 0xffffU) << 16) | ((u32)lo & 0xffffU);
		} else {
			ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 16, req.addr & 0xffff);
			if (!ret)
				ret = mdiobus_write(bus, FPGA_MDIO_PHY_ADDR, 17,
						    ((req.addr >> 16) & 0x7fff) | 0x8000);
			if (!ret) {
				lo = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 20);
				if (lo < 0)
					ret = lo;
			}
			if (!ret) {
				hi = mdiobus_read(bus, FPGA_MDIO_PHY_ADDR, 21);
				if (hi < 0)
					ret = hi;
			}
			if (!ret)
				req.data = (((u32)hi & 0xffffU) << 16) | ((u32)lo & 0xffffU);
		}
		break;
	default:
		ret = -ENOTTY;
		break;
	}
	mutex_unlock(&g_fpga_mdio_lock);

	if (ret < 0)
		return ret;

	if (cmd == FPGA_IOC_READ && copy_to_user((void __user *)arg, &req, sizeof(req)))
		return -EFAULT;

	return 0;
}

static const struct file_operations fpga_mdio_fops = {
	.owner          = THIS_MODULE,
	.unlocked_ioctl = fpga_mdio_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl   = fpga_mdio_ioctl,
#endif
};

static struct miscdevice fpga_mdio_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name  = "fpga_mdio",
	.fops  = &fpga_mdio_fops,
	.mode  = 0600,
};

static struct net_device *fttr_create_netdev(const char *name,
					     const struct net_device_ops *ops,
					     const u8 *mac)
{
	struct net_device *dev;
	int ret;

	dev = alloc_etherdev(0);
	if (!dev) return NULL;

	strscpy(dev->name, name, IFNAMSIZ);
	dev->netdev_ops = ops;
	if (mac) eth_hw_addr_set(dev, mac);
	else eth_hw_addr_random(dev);

	dev->min_mtu = 68;
	dev->max_mtu = 2000;
	dev->mtu = 1500;

	ret = register_netdev(dev);
	if (ret) { free_netdev(dev); return NULL; }
	return dev;
}

static int __init fttr_driver_init(void)
{
	struct fttr_priv *priv;
	struct device_node *mdio_np;
	int ret;
	static const u8 mac_fttr0[ETH_ALEN] = {0x54, 0x08, 0xd3, 0x5a, 0x13, 0x10};
	static const u8 mac_omci[ETH_ALEN]  = {0x54, 0x08, 0xd3, 0x5a, 0x13, 0x10};

	pr_info(DRV_NAME ": loading...\n");

	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv) return -ENOMEM;
	g_fttr = priv;

	priv->ni_dev = bus_find_device_by_name(&platform_bus_type, NULL, "4f4300000.ethernet");
	if (!priv->ni_dev) {
		pr_err(DRV_NAME ": 4f4300000.ethernet device not found!\n");
		kfree(priv);
		g_fttr = NULL;
		return -ENODEV;
	}

	mdio_np = of_find_node_by_path("/soc/mdio@4f4329118");
	if (!mdio_np) {
		pr_err(DRV_NAME ": /soc/mdio@4f4329118 DT node not found!\n");
		put_device(priv->ni_dev);
		kfree(priv);
		g_fttr = NULL;
		return -ENODEV;
	}

	priv->mdio_bus = of_mdio_find_bus(mdio_np);
	of_node_put(mdio_np);
	if (!priv->mdio_bus) {
		pr_err(DRV_NAME ": of_mdio_find_bus failed for /soc/mdio@4f4329118!\n");
		put_device(priv->ni_dev);
		kfree(priv);
		g_fttr = NULL;
		return -ENODEV;
	}

	ret = misc_register(&fpga_mdio_misc);
	if (ret) {
		pr_err(DRV_NAME ": misc_register fpga_mdio failed (%d)\n", ret);
		fttr_put_mdio_bus(priv->mdio_bus);
		put_device(priv->ni_dev);
		kfree(priv);
		g_fttr = NULL;
		return ret;
	}
	g_fpga_misc_registered = true;

	priv->endpoint.netdev = NULL;
	priv->endpoint.receive = fttr_pon_receive;
	priv->endpoint.wake = fttr_wake;

	ret = apply_kernel_patch();
	if (ret) {
		pr_err(DRV_NAME ": patch failed (%d)\n", ret);
		goto err_patch;
	}

	ret = p_rtl9617c_ni_pon_attach(priv->ni_dev, &priv->endpoint);
	if (ret) {
		pr_err(DRV_NAME ": pon_attach failed (%d)\n", ret);
		goto err_attach;
	}

	ret = p_rtl9617c_ni_open(priv->ni_dev);
	if (ret < 0) {
		pr_err(DRV_NAME ": rtl9617c_ni_open failed (%d)\n", ret);
		goto err_fttr0;
	}

	ret = fttr_setup_switch_port6();
	if (ret)
		pr_warn(DRV_NAME ": fttr_setup_switch_port6 warning (%d)\n", ret);

	priv->fttr0 = fttr_create_netdev("fttr0", &fttr_netdev_ops, mac_fttr0);
	if (!priv->fttr0) {
		pr_err(DRV_NAME ": failed to create fttr0\n");
		ret = -ENOMEM;
		goto err_fttr0;
	}

	priv->molt_omci = fttr_create_netdev("molt_omci", &fttr_netdev_ops, mac_omci);
	if (!priv->molt_omci) {
		pr_err(DRV_NAME ": failed to create molt_omci\n");
		ret = -ENOMEM;
		goto err_omci;
	}

	pr_info(DRV_NAME ": ready (/dev/fpga_mdio + fttr0 + molt_omci)!\n");
	return 0;

err_omci:
	unregister_netdev(priv->fttr0);
	free_netdev(priv->fttr0);
err_fttr0:
	p_rtl9617c_ni_pon_detach(priv->ni_dev);
err_attach:
	revert_kernel_patch();
err_patch:
	misc_deregister(&fpga_mdio_misc);
	g_fpga_misc_registered = false;
	fttr_put_mdio_bus(priv->mdio_bus);
	put_device(priv->ni_dev);
	kfree(priv);
	g_fttr = NULL;
	return ret;
}

static void __exit fttr_driver_exit(void)
{
	struct fttr_priv *priv = g_fttr;
	if (!priv) return;

	if (g_fpga_misc_registered) {
		misc_deregister(&fpga_mdio_misc);
		g_fpga_misc_registered = false;
	}

	/* Stop native RX callbacks before freeing either destination netdev.
	 * synchronize_net() after free_netdev() is too late: a callback may
	 * still be using priv->fttr0 or priv->molt_omci on another CPU.
	 */
	if (priv->ni_dev) {
		p_rtl9617c_ni_pon_detach(priv->ni_dev);
		synchronize_net();
	}

	if (priv->molt_omci) {
		netif_carrier_off(priv->molt_omci);
		netif_tx_disable(priv->molt_omci);
		unregister_netdev(priv->molt_omci);
		free_netdev(priv->molt_omci);
		priv->molt_omci = NULL;
	}

	if (priv->fttr0) {
		netif_carrier_off(priv->fttr0);
		netif_tx_disable(priv->fttr0);
		unregister_netdev(priv->fttr0);
		free_netdev(priv->fttr0);
		priv->fttr0 = NULL;
	}

	synchronize_net();

	if (priv->ni_dev) {
		revert_kernel_patch();
		put_device(priv->ni_dev);
		priv->ni_dev = NULL;
	}

	if (priv->mdio_bus) {
		fttr_put_mdio_bus(priv->mdio_bus);
		priv->mdio_bus = NULL;
	}

	kfree(priv);
	g_fttr = NULL;

	pr_info(DRV_NAME ": unloaded cleanly\n");
}

module_init(fttr_driver_init);
module_exit(fttr_driver_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Google DeepMind & Community");
MODULE_DESCRIPTION("Realtek RTL9617C FTTR Optical Bridge Network Interface");
