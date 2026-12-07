// SPDX-License-Identifier: GPL-2.0-only
/* Identify the rear camera CSI-2 receiver on the Lumia 1020. */

#include <linux/clk.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/sizes.h>
#include <media/mipi-csi2.h>

#include "lumia-csi-probe.h"

#define CSID_HW_VERSION		0x000
#define CSID_CORE_CTRL		0x004
#define CSID_RESET_CMD		0x008
#define CSID_CID_LUT_VC0	0x00c
#define CSID_CID0_CFG		0x01c
#define CSID_IRQ_CLEAR		0x05c
#define CSID_IRQ_MASK		0x060
#define CSID_IRQ_STATUS		0x064
#define CSID_MAPPED_PKT_HDR	0x06c
#define CSID_PKT_COUNT		0x08c
#define CSID_ECC_COUNT		0x090
#define CSID_CRC_COUNT		0x094
#define CSID_TG_CTRL		0x09c
#define CSID_TG_VC_CFG		0x0a0
#define CSID_TG_DT0_SIZE	0x0a8
#define CSID_TG_DT0_TYPE	0x0ac
#define CSID_TG_DT0_PATTERN	0x0b0
#define CSID_TG_ENABLE		0x00a06437
#define CSID_TG_DISABLE		0x00a06436
#define CSID_TG_INCREMENTING	1
#define CSID_CID_CFG_RAW10	0x23
#define CSID_CID_CFG_RAW8	0x13
#define CSID_RESET_ALL		0x7fff
#define CSID_RESET_DONE		BIT(11)
#define CSID_VERSION_2_0	0x02000011
#define CSID_CORE_FOUR_LANES	(BIT(28) | GENMASK(13, 10) | (0xe4 << 2) | 3)
#define CSIPHY_DATA_CFG2(lane)	(0x004 + (lane) * 0x40)
#define CSIPHY_DATA_CFG3(lane)	(0x008 + (lane) * 0x40)
#define CSIPHY_CLOCK_CFG2	0x104
#define CSIPHY_CLOCK_CFG3	0x108
#define CSIPHY_GLOBAL_RESET	0x140
#define CSIPHY_POWER_CFG	0x144
#define CSIPHY_HW_VERSION	0x17c
#define CSIPHY_INIT_TIMER	0x1e0
#define CSIPHY_WAKE_TIMER	0x1e8
#define ISPIF_RESET_CMD		0x000
#define ISPIF_INTF_CMD		0x004
#define ISPIF_INPUT_SEL		0x00c
#define ISPIF_RDI0_CID_MASK	0x014
#define ISPIF_RDI0_STATUS	0x028
#define ISPIF_IRQ_MASK		0x100
#define ISPIF_IRQ_CLEAR		0x104
#define ISPIF_IRQ_STATUS	0x108
#define ISPIF_IRQ_CLEAR_CMD	0x124
#define ISPIF_RESET_LOGIC	0x1ff
#define ISPIF_RESET_DONE	BIT(27)
#define ISPIF_RDI0_VC0_SOF	BIT(13)
#define ISPIF_RDI0_OVERFLOW	BIT(25)
#define ISPIF_RDI0_INPUT_SEL	GENMASK(7, 4)
#define ISPIF_RDI0_VC0_CMD	GENMASK(9, 8)
#define ISPIF_RDI0_START	(1U << 8)
#define ISPIF_RDI0_ABORT	(2U << 8)
#define ISPIF_RDI0_IDLE		GENMASK(3, 0)
#define VFE_HW_VERSION		0x000
#define VFE_GLOBAL_RESET	0x004
#define VFE_CGC_OVERRIDE	0x00c
#define VFE_IRQ_CMD		0x018
#define VFE_IRQ_MASK0		0x01c
#define VFE_IRQ_MASK1		0x020
#define VFE_IRQ_CLEAR0		0x024
#define VFE_IRQ_CLEAR1		0x028
#define VFE_IRQ_STATUS0		0x02c
#define VFE_IRQ_STATUS1		0x030
#define VFE_BUS_CMD		0x038
#define VFE_BUS_CFG		0x03c
#define VFE_XBAR_WM0		0x040
#define VFE_WM0_CFG		0x04c
#define VFE_WM0_PING_ADDR	0x050
#define VFE_WM0_PONG_ADDR	0x054
#define VFE_WM0_UB_CFG		0x058
#define VFE_WM0_IMAGE_SIZE	0x05c
#define VFE_WM0_BUFFER_CFG	0x060
#define VFE_PING_PONG_STATUS	0x180
#define VFE_AXI_CMD		0x1d8
#define VFE_AXI_STATUS		0x1dc
#define VFE_REG_UPDATE		0x260
#define VFE_PIXEL_IF_CFG	0x6fc
#define VFE33_VERSION		0x00030408
#define VFE_RESET_ALL		0x3ff
#define VFE_RESET_DONE		BIT(23)
#define VFE_WM0_DONE		BIT(6)
#define VFE_WM0_OVERFLOW	BIT(8)
#define VFE_AXI_ERROR		BIT(22)
#define VFE_RDI0_REG_UPDATE	BIT(1)
#define VFE_RDI0_FRAME_BASED	BIT(16)
#define VFE_RDI0_ENABLE		BIT(2)
#define VFE_WM_FRAME_BASED	BIT(1)
#define VFE_WM_ENABLE		BIT(0)
#define VFE_CAPTURE_FILL	0xa5
#define VFE_CAPTURE_WIDTH	320
#define VFE_CAPTURE_HEIGHT	240
#define VFE_BINNED_WIDTH	3864
#define VFE_BINNED_HEIGHT	2684
#define VFE_FULL_WIDTH		7728
#define VFE_FULL_HEIGHT		5368
#define VFE_GFS_CTL		0x198
#define VFE_GFS_ENABLED		BIT(8)
#define VFE_GFS_CLAMPED		BIT(5)

struct lumia_csi {
	void __iomem *csid;
	void __iomem *csiphy;
	void __iomem *ispif;
	void __iomem *vfe;
	struct regulator *vdd;
	struct clk_bulk_data ispif_clocks[9];
	struct clk_bulk_data clocks[4];
	void *capture;
	dma_addr_t capture_dma;
	size_t capture_slot;
	size_t capture_stride;
	size_t capture_size;
	bool dma_pending;
	struct dentry *capture_dir;
	struct debugfs_blob_wrapper frame;
};

static bool reset_test;
module_param(reset_test, bool, 0444);
MODULE_PARM_DESC(reset_test, "Test CSID 2.0 reset and re-read the PHY ID after reset");

static bool pattern_test;
module_param(pattern_test, bool, 0444);
MODULE_PARM_DESC(pattern_test, "Run a short internal RAW10 pattern test on CSID 2.0");

static bool ispif_test;
module_param(ispif_test, bool, 0444);
MODULE_PARM_DESC(ispif_test, "Monitor ISPIF RDI0 during the external sensor test");

static bool capture_test;
module_param(capture_test, bool, 0444);
MODULE_PARM_DESC(capture_test, "Capture a cropped or binned RAW10 frame through VFE33 RDI0");

static bool wm_zero_size;
module_param(wm_zero_size, bool, 0444);
MODULE_PARM_DESC(wm_zero_size, "Leave WM0_IMAGE_SIZE/WM0_BUFFER_CFG at 0 in frame-based RDI0 mode");

static bool allow_short;
module_param(allow_short, bool, 0444);
MODULE_PARM_DESC(allow_short, "Expose partial DMA frame in debugfs even if shorter than expected");

static int lumia_csid_test_reset(struct device *dev, void __iomem *csid)
{
	u32 mask, status;
	int ret;

	mask = readl(csid + CSID_IRQ_MASK);
	writel(0, csid + CSID_IRQ_MASK);
	writel(CSID_RESET_DONE, csid + CSID_IRQ_CLEAR);
	ret = readl_poll_timeout(csid + CSID_IRQ_STATUS, status,
				 !(status & CSID_RESET_DONE), 10, 1000);
	if (!ret) {
		writel(CSID_RESET_ALL, csid + CSID_RESET_CMD);
		ret = readl_poll_timeout(csid + CSID_IRQ_STATUS, status,
					 status & CSID_RESET_DONE, 10, 100000);
	}
	writel(CSID_RESET_DONE, csid + CSID_IRQ_CLEAR);
	writel(mask, csid + CSID_IRQ_MASK);
	if (ret)
		return dev_err_probe(dev, ret, "CSID0 reset status %#010x\n", status);
	dev_info(dev, "CSID0 reset complete, status %#010x\n", status);
	return 0;
}

static int lumia_csid_test_pattern(struct device *dev, void __iomem *csid)
{
	const u32 width = 320, height = 240;
	const u32 bytes_per_line = width * 10 / 8;
	u32 start, packets, stopped, header, ecc, crc, ctrl, disabled;
	int ret;

	/* Route VC0 RAW10 to CID0 and give the generator one packet per line. */
	writel(MIPI_CSI2_DT_RAW10, csid + CSID_CID_LUT_VC0);
	writel(CSID_CID_CFG_RAW10, csid + CSID_CID0_CFG);
	writel((32U << 24) | (1023U << 13), csid + CSID_TG_VC_CFG);
	writel((bytes_per_line << 16) | height, csid + CSID_TG_DT0_SIZE);
	writel(MIPI_CSI2_DT_RAW10, csid + CSID_TG_DT0_TYPE);
	writel(CSID_TG_INCREMENTING, csid + CSID_TG_DT0_PATTERN);

	start = readl(csid + CSID_PKT_COUNT);
	writel(CSID_TG_ENABLE, csid + CSID_TG_CTRL);
	ctrl = readl(csid + CSID_TG_CTRL);
	usleep_range(30000, 35000);
	packets = readl(csid + CSID_PKT_COUNT);
	header = readl(csid + CSID_MAPPED_PKT_HDR);
	ecc = readl(csid + CSID_ECC_COUNT);
	crc = readl(csid + CSID_CRC_COUNT);
	writel(CSID_TG_DISABLE, csid + CSID_TG_CTRL);
	disabled = readl(csid + CSID_TG_CTRL);
	usleep_range(1000, 2000);
	stopped = readl(csid + CSID_PKT_COUNT);
	dev_info(dev, "CSID0 internal RAW10 %ux%u: control %#010x, packets %u -> %u -> %u, header %#010x, ECC %#x, CRC %#x\n",
		 width, height, ctrl, start, packets, stopped, header, ecc, crc);
	ret = lumia_csid_test_reset(dev, csid);
	if (ret)
		return ret;
	if (packets == start)
		return dev_err_probe(dev, -ENODATA, "CSID0 test packet counter did not advance\n");
	if (ctrl != CSID_TG_ENABLE || disabled != CSID_TG_DISABLE || ecc || crc)
		return dev_err_probe(dev, -EIO, "CSID0 generator control or packet error\n");
	return 0;
}

static int lumia_csi_enable(struct device *dev, struct lumia_csi *csi)
{
	int ret;

	ret = regulator_enable(csi->vdd);
	if (ret)
		return dev_err_probe(dev, ret, "Cannot enable CSI supply\n");
	ret = clk_bulk_prepare_enable(ARRAY_SIZE(csi->clocks), csi->clocks);
	if (ret) {
		regulator_disable(csi->vdd);
		return dev_err_probe(dev, ret, "Cannot enable CSI clocks\n");
	}
	return 0;
}

static void lumia_csi_disable(struct lumia_csi *csi)
{
	clk_bulk_disable_unprepare(ARRAY_SIZE(csi->clocks), csi->clocks);
	regulator_disable(csi->vdd);
}

static void lumia_ispif_clear(void __iomem *ispif, u32 status)
{
	writel(status, ispif + ISPIF_IRQ_CLEAR);
	writel(1, ispif + ISPIF_IRQ_CLEAR_CMD);
}

static int lumia_vfe_check_power(struct device *dev)
{
	struct platform_device *mmcc;
	struct device_node *node;
	struct regmap *map;
	u32 power;
	int ret = -ENODEV;

	node = of_parse_phandle(dev->of_node, "nokia,mmcc", 0);
	if (!node)
		return -EINVAL;
	mmcc = of_find_device_by_node(node);
	of_node_put(node);
	if (!mmcc)
		return -EPROBE_DEFER;
	map = dev_get_regmap(&mmcc->dev, NULL);
	if (map)
		ret = regmap_read(map, VFE_GFS_CTL, &power);
	put_device(&mmcc->dev);
	if (ret)
		return ret;
	if ((power & (VFE_GFS_ENABLED | VFE_GFS_CLAMPED)) != VFE_GFS_ENABLED)
		return dev_err_probe(dev, -EHOSTDOWN, "VFE power rail is off or clamped (%#x)\n", power);
	dev_info(dev, "VFE power rail on and unclamped (%#x)\n", power);
	return 0;
}

static int lumia_ispif_start(struct device *dev, void __iomem *ispif)
{
	u32 status, input, idle;
	int ret;

	idle = readl(ispif + ISPIF_RDI0_STATUS);
	if ((idle & ISPIF_RDI0_IDLE) != ISPIF_RDI0_IDLE)
		return dev_err_probe(dev, -EBUSY, "ISPIF RDI0 route status %#x\n", idle);
	writel(ISPIF_RESET_DONE | ISPIF_RDI0_VC0_SOF | ISPIF_RDI0_OVERFLOW,
	       ispif + ISPIF_IRQ_MASK);
	lumia_ispif_clear(ispif, readl(ispif + ISPIF_IRQ_STATUS));
	writel(ISPIF_RESET_LOGIC, ispif + ISPIF_RESET_CMD);
	ret = readl_poll_timeout(ispif + ISPIF_IRQ_STATUS, status,
				 status & ISPIF_RESET_DONE, 10, 10000);
	if (ret) {
		writel(0, ispif + ISPIF_IRQ_MASK);
		return dev_err_probe(dev, ret, "ISPIF reset IRQ %#010x\n", status);
	}
	dev_info(dev, "ISPIF reset complete, IRQ %#010x\n", status);
	lumia_ispif_clear(ispif, status);
	input = readl(ispif + ISPIF_INPUT_SEL) & ~ISPIF_RDI0_INPUT_SEL;
	writel(input, ispif + ISPIF_INPUT_SEL);
	writel(BIT(0), ispif + ISPIF_RDI0_CID_MASK);
	writel((u32)~ISPIF_RDI0_VC0_CMD | ISPIF_RDI0_START, ispif + ISPIF_INTF_CMD);
	status = readl(ispif + ISPIF_IRQ_STATUS);
	if (status & ISPIF_RDI0_VC0_SOF) {
		writel((u32)~ISPIF_RDI0_VC0_CMD | ISPIF_RDI0_ABORT, ispif + ISPIF_INTF_CMD);
		writel(0, ispif + ISPIF_RDI0_CID_MASK);
		writel(0, ispif + ISPIF_IRQ_MASK);
		lumia_ispif_clear(ispif, status);
		return dev_err_probe(dev, -EIO, "ISPIF reported a frame before sensor start\n");
	}
	dev_info(dev, "ISPIF RDI0 routed from CSID0 CID0, IRQ before stream %#010x\n", status);
	return 0;
}

static int lumia_ispif_stop(struct device *dev, void __iomem *ispif)
{
	u32 status, idle;
	int ret;

	status = readl(ispif + ISPIF_IRQ_STATUS);
	writel((u32)~ISPIF_RDI0_VC0_CMD | ISPIF_RDI0_ABORT, ispif + ISPIF_INTF_CMD);
	ret = readl_poll_timeout(ispif + ISPIF_RDI0_STATUS, idle,
				 (idle & ISPIF_RDI0_IDLE) == ISPIF_RDI0_IDLE, 10, 100000);
	writel(0, ispif + ISPIF_RDI0_CID_MASK);
	writel(0, ispif + ISPIF_IRQ_MASK);
	lumia_ispif_clear(ispif, status);
	dev_info(dev, "ISPIF RDI0 after stream: IRQ %#010x, VC0 start-of-frame %u, overflow %u, stop status %#x\n",
		 status, !!(status & ISPIF_RDI0_VC0_SOF), !!(status & ISPIF_RDI0_OVERFLOW), idle);
	if (ret)
		return ret;
	if (!(status & ISPIF_RDI0_VC0_SOF))
		return -ENODATA;
	return status & ISPIF_RDI0_OVERFLOW ? -EOVERFLOW : 0;
}

static void lumia_vfe_clear_irqs(void __iomem *vfe)
{
	writel(U32_MAX, vfe + VFE_IRQ_CLEAR0);
	writel(U32_MAX, vfe + VFE_IRQ_CLEAR1);
	writel(1, vfe + VFE_IRQ_CMD);
}

static int lumia_vfe_alloc_capture(struct device *dev, struct lumia_csi *csi,
				   unsigned int bpp, unsigned int width, unsigned int height)
{
	bool cropped = width == VFE_CAPTURE_WIDTH && height == VFE_CAPTURE_HEIGHT;
	bool binned = width == VFE_BINNED_WIDTH && height == VFE_BINNED_HEIGHT;
	bool full = width == VFE_FULL_WIDTH && height == VFE_FULL_HEIGHT;

	if (bpp != 10 || (!cropped && !binned && !full))
		return -EINVAL;
	csi->capture_stride = ALIGN(width * 10 / 8, 8);
	csi->capture_size = csi->capture_stride * height;
	csi->capture_slot = PAGE_ALIGN(csi->capture_size) + SZ_1M;
	csi->capture = dma_alloc_coherent(dev, 2 * csi->capture_slot, &csi->capture_dma, GFP_KERNEL);
	if (!csi->capture)
		return dev_err_probe(dev, -ENOMEM,
				     "Cannot allocate two VFE33 DMA buffers (%zu bytes total)\n",
				     2 * csi->capture_slot);
	return 0;
}

static void lumia_vfe_free_capture(struct device *dev, struct lumia_csi *csi)
{
	if (csi->capture) {
		dma_free_coherent(dev, 2 * csi->capture_slot, csi->capture, csi->capture_dma);
		csi->capture = NULL;
	}
}

static int lumia_vfe_reset(void __iomem *vfe)
{
	u32 status;
	int ret;

	writel(0, vfe + VFE_IRQ_MASK0);
	writel(VFE_RESET_DONE, vfe + VFE_IRQ_MASK1);
	lumia_vfe_clear_irqs(vfe);
	writel(VFE_RESET_ALL, vfe + VFE_GLOBAL_RESET);
	ret = readl_poll_timeout(vfe + VFE_IRQ_STATUS1, status,
				 status & VFE_RESET_DONE, 10, 100000);
	writel(0, vfe + VFE_IRQ_MASK1);
	lumia_vfe_clear_irqs(vfe);
	return ret;
}

static int lumia_vfe_start(struct device *dev, struct lumia_csi *csi)
{
	void __iomem *vfe = csi->vfe;
	u32 words = csi->capture_stride / 8;
	u32 height = csi->capture_size / csi->capture_stride;
	int ret;

	if (csi->frame.data || csi->dma_pending)
		return -EBUSY;
	if (readl(vfe + VFE_HW_VERSION) != VFE33_VERSION)
		return -EOPNOTSUPP;
	ret = lumia_vfe_reset(vfe);
	if (ret)
		return dev_err_probe(dev, ret, "VFE33 did not acknowledge reset\n");
	memset(csi->capture, VFE_CAPTURE_FILL, 2 * csi->capture_slot);
	dma_wmb();

	writel(0x07ffffff, vfe + VFE_CGC_OVERRIDE);
	writel(0x9, vfe + VFE_BUS_CFG);
	writel(VFE_RDI0_FRAME_BASED | VFE_RDI0_ENABLE | 3, vfe + VFE_PIXEL_IF_CFG);
	writel(0xa0, vfe + VFE_XBAR_WM0);
	writel(127, vfe + VFE_WM0_UB_CFG);
	if (!wm_zero_size) {
		writel((((DIV_ROUND_UP(words, 2) - 1) & 0x3ff) << 16) | ((height - 1) & 0xfff),
		       vfe + VFE_WM0_IMAGE_SIZE);
		writel(((words & 0x1fff) << 16) | (((height - 1) & 0xfff) << 4) | 2,
		       vfe + VFE_WM0_BUFFER_CFG);
	}
	writel(lower_32_bits(csi->capture_dma), vfe + VFE_WM0_PING_ADDR);
	writel(lower_32_bits(csi->capture_dma + csi->capture_slot), vfe + VFE_WM0_PONG_ADDR);
	writel(VFE_WM0_DONE, vfe + VFE_IRQ_MASK0);
	writel(VFE_WM0_OVERFLOW | VFE_AXI_ERROR, vfe + VFE_IRQ_MASK1);
	csi->dma_pending = true;
	writel(VFE_WM_FRAME_BASED | VFE_WM_ENABLE, vfe + VFE_WM0_CFG);
	writel(BIT(0), vfe + VFE_BUS_CMD);
	writel(VFE_RDI0_REG_UPDATE, vfe + VFE_REG_UPDATE);
	return 0;
}

static int lumia_vfe_stop(struct device *dev, struct lumia_csi *csi,
			  bool stream_valid)
{
	const size_t frame_size = csi->capture_size;
	void __iomem *vfe = csi->vfe;
	u32 status0, status1, ping_pong, halted;
	void *buffer;
	struct dentry *file;
	int ret, reset_ret;

	status0 = readl(vfe + VFE_IRQ_STATUS0);
	status1 = readl(vfe + VFE_IRQ_STATUS1);
	ping_pong = readl(vfe + VFE_PING_PONG_STATUS);
	writel(0, vfe + VFE_WM0_CFG);
	writel(VFE_RDI0_REG_UPDATE, vfe + VFE_REG_UPDATE);
	writel(1, vfe + VFE_AXI_CMD);
	ret = readl_poll_timeout(vfe + VFE_AXI_STATUS, halted, halted & BIT(0), 10, 100000);
	writel(0, vfe + VFE_AXI_CMD);
	reset_ret = lumia_vfe_reset(vfe);
	if (!ret || !reset_ret)
		csi->dma_pending = false;
	dev_info(dev, "VFE33 WM0: IRQ %#x/%#x, ping-pong %#x, AXI halt %#x, reset %d\n",
		 status0, status1, ping_pong, halted, reset_ret);
	if (ret || reset_ret)
		return dev_err_probe(dev, ret ? ret : reset_ret, "VFE33 did not shut down cleanly\n");
	if (!stream_valid)
		return -EIO;
	if (status1 & (VFE_WM0_OVERFLOW | VFE_AXI_ERROR))
		return -EIO;
	if (!(status0 & VFE_WM0_DONE))
		return -ENODATA;
	dma_rmb();
	{
		size_t s0, s1, written;
		const u8 *p0 = csi->capture;
		const u8 *p1 = csi->capture + csi->capture_slot;

		for (s0 = csi->capture_slot; s0 > 0 && p0[s0 - 1] == VFE_CAPTURE_FILL; s0--)
			;
		for (s1 = csi->capture_slot; s1 > 0 && p1[s1 - 1] == VFE_CAPTURE_FILL; s1--)
			;
		dev_info(dev, "VFE33 WM0 written spans: ping=%zu, pong=%zu (expected %zu, slot %zu)\n",
			 s0, s1, frame_size, csi->capture_slot);
		buffer = csi->capture + ((ping_pong & BIT(0)) ? 0 : csi->capture_slot);
		written = (ping_pong & BIT(0)) ? s0 : s1;
		if (allow_short && written > 0 && written < frame_size) {
			if (csi->capture_dir) {
				csi->frame.data = buffer;
				csi->frame.size = written;
				file = debugfs_create_blob("raw10", 0400, csi->capture_dir, &csi->frame);
				if (IS_ERR(file)) {
					csi->frame.data = NULL;
					return PTR_ERR(file);
				}
				dev_info(dev, "VFE33 RAW10 short DMA frame exposed, %zu bytes\n", written);
			}
			return 0;
		}
	}
	if (!memchr_inv(buffer, VFE_CAPTURE_FILL, frame_size) ||
	    !memchr_inv(buffer + frame_size - csi->capture_stride, VFE_CAPTURE_FILL,
			csi->capture_stride))
		return -ENODATA;
	if (memchr_inv(csi->capture + frame_size, VFE_CAPTURE_FILL, csi->capture_slot - frame_size) ||
	    memchr_inv(csi->capture + csi->capture_slot + frame_size, VFE_CAPTURE_FILL,
		       csi->capture_slot - frame_size))
		return dev_err_probe(dev, -EOVERFLOW, "VFE33 DMA wrote past the expected frame\n");
	if (!csi->capture_dir)
		return 0;
	csi->frame.data = buffer;
	csi->frame.size = frame_size;
	file = debugfs_create_blob("raw10", 0400, csi->capture_dir, &csi->frame);
	if (IS_ERR(file)) {
		csi->frame.data = NULL;
		return PTR_ERR(file);
	}
	dev_info(dev, "VFE33 RAW10 DMA frame ready, %zu bytes, stride %zu\n",
		 frame_size, csi->capture_stride);
	return 0;
}

static int lumia_csi_run_sensor(struct device *dev, struct lumia_csi *csi,
				unsigned int bpp, int (*stream)(void *), void *context)
{
	const u32 settle_count = 20;
	void __iomem *csid = csi->csid, *phy = csi->csiphy;
	u32 before, after, ecc, crc, status;
	int lane, ret, ispif_ret = 0, capture_ret = 0, reset_ret;

	if (readl(csid + CSID_HW_VERSION) != CSID_VERSION_2_0)
		return -EOPNOTSUPP;
	if (csi->vfe)
		dev_info(dev, "VFE hardware version %#010x\n", readl(csi->vfe + VFE_HW_VERSION));
	ret = lumia_csid_test_reset(dev, csid);
	if (ret)
		return ret;

	writel(1, phy + CSIPHY_GLOBAL_RESET);
	usleep_range(5000, 8000);
	writel(0, phy + CSIPHY_GLOBAL_RESET);
	writel(1, phy + CSIPHY_INIT_TIMER);
	writel(1, phy + CSIPHY_WAKE_TIMER);
	writel((0xf << 2) | 3, phy + CSIPHY_POWER_CFG);
	writel(0x10, phy + CSIPHY_CLOCK_CFG2);
	writel(settle_count, phy + CSIPHY_CLOCK_CFG3);
	for (lane = 0; lane < 4; lane++) {
		writel(0x10, phy + CSIPHY_DATA_CFG2(lane));
		writel(settle_count, phy + CSIPHY_DATA_CFG3(lane));
	}
	writel(CSID_CORE_FOUR_LANES, csid + CSID_CORE_CTRL);
	writel(bpp == 10 ? MIPI_CSI2_DT_RAW10 : MIPI_CSI2_DT_RAW8,
	       csid + CSID_CID_LUT_VC0);
	writel(bpp == 10 ? CSID_CID_CFG_RAW10 : CSID_CID_CFG_RAW8, csid + CSID_CID0_CFG);
	usleep_range(20000, 22000);
	before = readl(csid + CSID_PKT_COUNT);
	if (csi->ispif)
		ispif_ret = lumia_ispif_start(dev, csi->ispif);
	if (!ispif_ret && csi->capture)
		capture_ret = lumia_vfe_start(dev, csi);
	if (ispif_ret || capture_ret)
		ret = ispif_ret ? ispif_ret : capture_ret;
	else
		ret = stream(context);
	if (csi->ispif && !ispif_ret)
		ispif_ret = lumia_ispif_stop(dev, csi->ispif);
	after = readl(csid + CSID_PKT_COUNT);
	ecc = readl(csid + CSID_ECC_COUNT);
	crc = readl(csid + CSID_CRC_COUNT);
	status = readl(csid + CSID_IRQ_STATUS);
	dev_info(dev, "Galileo2 RAW%u via D-PHY: packets %u -> %u, hdr %#010x, ECC %#x, CRC %#x, status %#010x\n",
		 bpp, before, after, readl(csid + CSID_MAPPED_PKT_HDR), ecc, crc, status);
	if (csi->capture && csi->dma_pending)
		capture_ret = lumia_vfe_stop(dev, csi, !ret && !ispif_ret && after != before && !ecc && !crc);

	for (lane = 0; lane < 4; lane++)
		writel(0, phy + CSIPHY_DATA_CFG2(lane));
	writel(0, phy + CSIPHY_CLOCK_CFG2);
	writel(0, phy + CSIPHY_POWER_CFG);
	reset_ret = lumia_csid_test_reset(dev, csid);
	if (ret)
		return ret;
	if (reset_ret)
		return reset_ret;
	if (ispif_ret)
		return ispif_ret;
	if (capture_ret)
		return capture_ret;
	if (after == before)
		return -ENODATA;
	return ecc || crc ? -EIO : 0;
}

int lumia_csi_test_sensor_frame(unsigned int bpp, unsigned int width, unsigned int height,
			  int (*stream)(void *), void *context)
{
	struct device_node *node;
	struct platform_device *pdev;
	struct device *dev;
	struct lumia_csi *csi;
	int ret = -ENODEV;

	if (bpp != 8 && bpp != 10)
		return -EINVAL;
	node = of_find_compatible_node(NULL, NULL, "nokia,eos-csi-probe");
	if (!node)
		return ret;
	pdev = of_find_device_by_node(node);
	of_node_put(node);
	if (!pdev)
		return ret;
	dev = &pdev->dev;
	device_lock(dev);
	csi = dev_get_drvdata(dev);
	if (csi) {
		if (csi->dma_pending || csi->frame.data) {
			ret = -EBUSY;
			goto unlock;
		}
		if (capture_test) {
			ret = lumia_vfe_alloc_capture(dev, csi, bpp, width, height);
			if (ret)
				goto unlock;
		}
		ret = lumia_csi_enable(dev, csi);
		if (!ret) {
			int nclks = csi->ispif ? ARRAY_SIZE(csi->ispif_clocks) : 0;

			ret = clk_bulk_prepare_enable(nclks, csi->ispif_clocks);
			if (!ret) {
				ret = lumia_csi_run_sensor(dev, csi, bpp, stream, context);
				clk_bulk_disable_unprepare(nclks, csi->ispif_clocks);
			}
			lumia_csi_disable(csi);
		}
		if (!csi->frame.data && !csi->dma_pending)
			lumia_vfe_free_capture(dev, csi);
	}
unlock:
	device_unlock(dev);
	put_device(dev);
	return ret;
}
EXPORT_SYMBOL_GPL(lumia_csi_test_sensor_frame);

static int lumia_csi_probe(struct platform_device *pdev)
{
	static const char * const clock_names[] = { "iface", "core", "phy", "timer" };
	static const char * const ispif_clock_names[] = {
		"rdi0", "pix0", "pix1", "rdi1", "rdi2",
		"vfe-core", "vfe-ahb", "vfe-axi", "vfe-csi",
	};
	struct device *dev = &pdev->dev;
	struct lumia_csi *csi;
	void __iomem *csid, *csiphy;
	unsigned long core_rate, phy_rate, timer_rate;
	u32 csid_version, phy_version;
	int i, ret;

	if (capture_test && !ispif_test)
		return -EINVAL;
	csi = devm_kzalloc(dev, sizeof(*csi), GFP_KERNEL);
	if (!csi)
		return -ENOMEM;

	csid = devm_platform_ioremap_resource_byname(pdev, "csid");
	if (IS_ERR(csid))
		return PTR_ERR(csid);
	csiphy = devm_platform_ioremap_resource_byname(pdev, "csiphy");
	if (IS_ERR(csiphy))
		return PTR_ERR(csiphy);
	csi->csid = csid;
	csi->csiphy = csiphy;
	if (ispif_test) {
		ret = lumia_vfe_check_power(dev);
		if (ret)
			return ret;
		csi->ispif = devm_platform_ioremap_resource_byname(pdev, "ispif");
		if (IS_ERR(csi->ispif))
			return PTR_ERR(csi->ispif);
		csi->vfe = devm_platform_ioremap_resource_byname(pdev, "vfe");
		if (IS_ERR(csi->vfe))
			return PTR_ERR(csi->vfe);
		for (i = 0; i < ARRAY_SIZE(ispif_clock_names); i++)
			csi->ispif_clocks[i].id = ispif_clock_names[i];
		ret = devm_clk_bulk_get(dev, ARRAY_SIZE(csi->ispif_clocks), csi->ispif_clocks);
		if (ret)
			return dev_err_probe(dev, ret, "Cannot get ISPIF clocks\n");
	}

	csi->vdd = devm_regulator_get(dev, "vdd");
	if (IS_ERR(csi->vdd))
		return dev_err_probe(dev, PTR_ERR(csi->vdd), "Cannot get CSI supply\n");
	for (i = 0; i < ARRAY_SIZE(clock_names); i++)
		csi->clocks[i].id = clock_names[i];
	ret = devm_clk_bulk_get(dev, ARRAY_SIZE(csi->clocks), csi->clocks);
	if (ret)
		return dev_err_probe(dev, ret, "Cannot get CSI clocks\n");

	core_rate = clk_get_rate(csi->clocks[1].clk);
	phy_rate = clk_get_rate(csi->clocks[2].clk);
	timer_rate = clk_get_rate(csi->clocks[3].clk);
	if (!core_rate || !phy_rate || !timer_rate)
		return dev_err_probe(dev, -EINVAL, "CSI source rates missing\n");

	ret = lumia_csi_enable(dev, csi);
	if (ret)
		return ret;

	dev_info(dev, "CSI clocks: CSID %lu Hz, PHY %lu Hz, timer %lu Hz\n",
		 core_rate, phy_rate, timer_rate);
	csid_version = readl(csid + CSID_HW_VERSION);
	dev_info(dev, "CSID0 version %#010x\n", csid_version);
	phy_version = readl(csiphy + CSIPHY_HW_VERSION);
	dev_info(dev, "CSIPHY0 version %#010x\n", phy_version);

	/* The PHY version can be zero on MSM8960. A zero CSID ID is invalid. */
	if (!csid_version || csid_version == U32_MAX || phy_version == U32_MAX)
		ret = -ENODEV;
	if (!ret && (reset_test || pattern_test)) {
		if (csid_version != CSID_VERSION_2_0) {
			ret = dev_err_probe(dev, -EOPNOTSUPP,
					    "CSID reset test requires version 2.0\n");
		} else {
			writel(1, csiphy + CSIPHY_GLOBAL_RESET);
			usleep_range(5000, 8000);
			writel(0, csiphy + CSIPHY_GLOBAL_RESET);
			dev_info(dev, "CSIPHY0 version after reset %#010x\n",
				 readl(csiphy + CSIPHY_HW_VERSION));
			ret = lumia_csid_test_reset(dev, csid);
		}
	}
	if (!ret && pattern_test)
		ret = lumia_csid_test_pattern(dev, csid);
	lumia_csi_disable(csi);
	if (ret)
		return ret;
	if (capture_test) {
		ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
		if (ret)
			return ret;
		csi->capture_dir = debugfs_create_dir("lumia-vfe33", NULL);
		if (IS_ERR(csi->capture_dir))
			return PTR_ERR(csi->capture_dir);
	}
	platform_set_drvdata(pdev, csi);
	return 0;
}

static void lumia_csi_remove(struct platform_device *pdev)
{
	struct lumia_csi *csi = platform_get_drvdata(pdev);

	debugfs_remove_recursive(csi->capture_dir);
	if (csi->dma_pending)
		dev_warn(&pdev->dev, "VFE DMA stop unconfirmed, retaining buffers until reboot\n");
	else
		lumia_vfe_free_capture(&pdev->dev, csi);
}

static const struct of_device_id lumia_csi_of_match[] = {
	{ .compatible = "nokia,eos-csi-probe" },
	{ }
};
MODULE_DEVICE_TABLE(of, lumia_csi_of_match);

static struct platform_driver lumia_csi_driver = {
	.driver = {
		.name = "lumia-csi-probe",
		.of_match_table = lumia_csi_of_match,
	},
	.probe = lumia_csi_probe,
	.remove = lumia_csi_remove,
};
module_platform_driver(lumia_csi_driver);

MODULE_DESCRIPTION("Nokia Lumia 1020 rear camera CSI-2 receiver probe");
MODULE_LICENSE("GPL");
