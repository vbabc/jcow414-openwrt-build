// SPDX-License-Identifier: GPL-2.0-only
/* EN7528 GPON observation only. No device binding, polling or write method. */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>

static void __iomem *wan, *gpon;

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
	if (!matched)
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
	return 0;
}

static void __exit observe_exit(void)
{
	iounmap(gpon);
	iounmap(wan);
}

module_init(observe_init);
module_exit(observe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("JCOW414 EN7528 read-only GPON and WAN counter sample");
