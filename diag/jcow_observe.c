// SPDX-License-Identifier: GPL-2.0-only
/* Observation by default. Two mutually exclusive, time-limited trials. */
#include <linux/workqueue.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>

static void __iomem *wan, *gpon;
static unsigned int trial;
module_param(trial, uint, 0400);
MODULE_PARM_DESC(trial, "0 observe; 1 secondary timeslice; 2 congestion policy");
static u32 original, candidate, offset;
static void restore(struct work_struct *work)
{
	if (readl(wan + offset) == candidate) {
		writel(original, wan + offset);
		if (readl(wan + offset) != original)
			pr_err("jcow_observe: rollback readback failed\n");
	}
}
static DECLARE_DELAYED_WORK(expiry, restore);

static int limits(char *buf, const struct kernel_param *kp)
{
	if (!wan)
		return -ENODEV;
	return scnprintf(buf, PAGE_SIZE,
		"primary=%08x secondary=%08x cong=%08x channels=%08x meter=%08x aux=%08x\n",
		readl(wan + 0x98), readl(wan + 0x620), readl(wan + 0xa0),
		readl(wan + 0x160), readl(wan + 0x94), readl(wan + 0x150));
}
static const struct kernel_param_ops limit_ops = { .get = limits };
module_param_cb(limits, &limit_ops, NULL, 0400);

/* Resolve the two existing driver resources by name, then check exact layout.
 * The MAC and DMA remain owned by the native drivers throughout.
 */
static void __iomem *map_window(const char *compat, const char *name,
                               resource_size_t expected, size_t len,
                               unsigned int offset)
{
	struct device_node *np;
	struct resource r;
	int i, err;

	np = of_find_compatible_node(NULL, NULL, compat);
	if (!np)
		return NULL;
	i = of_property_match_string(np, "reg-names", name);
	err = i < 0 ? i : of_address_to_resource(np, i, &r);
	of_node_put(np);
	if (err || r.start != expected || resource_size(&r) != len)
		return NULL;
	return ioremap(r.start + offset, 0x1000);
}

/* RC1 struct qregs. Leave interrupt status, MIB clear and indirect
 * access registers to the driver. Sample only when a reader asks.
 */
static int pressure(char *buf, const struct kernel_param *kp)
{
	u32 lo = ~0U, hi = 0, peak = 0, done = 0, busy = 0, zero = 0;
	unsigned int i;
	if (!wan)
		return -ENODEV;
	for (i = 0; i < 32; i++) {
		u32 free = readl(wan + 0xf0);
		u32 used = readl(wan + 0xf4);
		u32 pending = (readl(wan + 0x6c) >> 16) & 0xfff;
		lo = min(lo, free);
		hi = max(hi, free);
		peak = max(peak, used);
		done = max(done, pending);
		zero += !free;
		busy += readl(wan + 0x10) != readl(wan + 0x14);
		if (i < 31)
			usleep_range(900, 1100);
	}
	return scnprintf(buf, PAGE_SIZE,
		"free_min=%u free_max=%u used_max=%u done_max=%u busy=%u zero=%u "
		"cfg=%08x hwf=%08x pool=%08x done_cfg=%08x cong=%08x thr=%08x ch=%08x q=%08x mask=%08x\n",
		lo, hi, peak, done, busy, zero, readl(wan + 4),
		readl(wan + 0x28), readl(wan + 0x30), readl(wan + 0x64),
		readl(wan + 0xa0), readl(wan + 0xa4), readl(wan + 0xa8),
		readl(wan + 0xac), readl(wan + 0x54));
}
static const struct kernel_param_ops pressure_ops = { .get = pressure };
module_param_cb(pressure, &pressure_ops, NULL, 0400);

/* GPON MAC only. Preserve latched flags; never touch PHY clear-on-read
 * counters, interrupt status, optical controls or the PLOAM FIFOs.
 * CRC and HEC are local receiver counters, not OLT feedback.
 */
static int mac_sample(char *buf, const struct kernel_param *kp)
{
	if (!gpon)
		return -ENODEV;
	return scnprintf(buf, PAGE_SIZE,
		"guard=%u overhead=%u delay=%u sync=%u filter=%u grp0=%u grp1=%u "
		"rxgem=%u crc=%u gtc=%u hec1=%u hec2=%u hecuc=%u\n",
		readl(gpon + 0x094), readl(gpon + 0x090),
		readl(gpon + 0x208), readl(gpon + 0x35c),
		readl(gpon + 0x220), readl(gpon + 0x228), readl(gpon + 0x22c),
		readl(gpon + 0x300), readl(gpon + 0x304), readl(gpon + 0x308),
		readl(gpon + 0x330), readl(gpon + 0x334), readl(gpon + 0x338));
}
static const struct kernel_param_ops mac_ops = { .get = mac_sample };
module_param_cb(mac, &mac_ops, NULL, 0400);

/* One non-atomic sample per read. No exported pointers or arbitrary offsets.
 * Grant status fields describe modes and grant numbers, not bytes granted.
 */
static int read_stats(char *buf, const struct kernel_param *kp)
{
	if (!wan || !gpon)
		return -ENODEV;
	return scnprintf(buf, PAGE_SIZE,
			 "buf=%08x cpu=%u hw=%u gbl=%08x grant_status=%08x tx_gem=%u tx_burst=%u\n",
			 readl(wan + 0x90), readl(wan + 0x10), readl(wan + 0x14),
			 readl(gpon + 0x04), readl(gpon + 0x234),
			 readl(gpon + 0x30c), readl(gpon + 0x310));
}

static const struct kernel_param_ops stats_ops = { .get = read_stats };
module_param_cb(stats, &stats_ops, NULL, 0400);

static int __init observe_init(void)
{
	struct device_node *root = of_find_node_by_path("/");
	bool matched = root && of_device_is_compatible(root, "jiofiber,jcow414");

	of_node_put(root);
	if (!matched || trial > 2)
		return -ENODEV;
	wan = map_window("econet,en7528-eth", "qdma1", 0x1fb55000, 0x1000, 0);
	if (!wan)
		return -ENODEV;
	gpon = map_window("airoha,en7528-xpon", "mac", 0x1fb60000, 0x10000, 0x4000);
	if (!gpon) {
		iounmap(wan);
		wan = NULL;
		return -ENODEV;
	}
	if (trial) {
		offset = trial == 1 ? 0x620 : 0xa0;
		candidate = trial == 1 ? 0x31 : 0xe00700fa;
		original = readl(wan + offset);
		if (original != (trial == 1 ? 0x1f40 : 0xc000) ||
		    readl(wan + 0x90) != 0x80100080 ||
		    readl(wan + 0x10) != readl(wan + 0x14))
			goto fail;
		writel(candidate, wan + offset);
		if (readl(wan + offset) != candidate) {
			writel(original, wan + offset);
			readl(wan + offset);
			goto fail;
		}
		schedule_delayed_work(&expiry, 90 * HZ);
	}
	return 0;
fail:
	iounmap(gpon);
	iounmap(wan);
	return -EBUSY;
}

static void __exit observe_exit(void)
{
	if (trial) {
		cancel_delayed_work_sync(&expiry);
		restore(NULL);
	}
	iounmap(gpon);
	iounmap(wan);
}

module_init(observe_init);
module_exit(observe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("JCOW414 QDMA observer and bounded single-setting trials");
