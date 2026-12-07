// SPDX-License-Identifier: GPL-2.0-only
/* Read the Toshiba Galileo2 SMIA++ identification and capabilities. */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>

#include "lumia-csi-probe.h"
#include "nokia_eos_galileo2_dcc.h"

#define GALILEO2_XCLK		9600000
#define GALILEO2_MODEL_ID	0x21c7
#define GALILEO2_VENDOR_ID	0x0c
#define GALILEO2_FRAME_COUNT	0x0005
#define GALILEO2_MODE_SELECT	0x0100
#define GALILEO2_SW_RESET	0x0103
#define GALILEO2_GROUP_HOLD	0x0104
#define GALILEO2_CSI_FORMAT	0x0112
#define GALILEO2_VANA_VOLTAGE	0x0130
#define GALILEO2_VDIG_VOLTAGE	0x0132
#define GALILEO2_VIO_VOLTAGE	0x0134
#define GALILEO2_EXT_CLOCK	0x0136
#define GALILEO2_TEMP_CTRL	0x0138
#define GALILEO2_COARSE_EXPOSURE	0x0202
#define GALILEO2_ANALOG_GAIN	0x0204
#define GALILEO2_DIGITAL_GAIN	0x020e
#define GALILEO2_VT_PIX_CLK_DIV	0x0300
#define GALILEO2_OP_PIX_CLK_DIV	0x0308
#define GALILEO2_FRAME_LENGTH	0x0340
#define GALILEO2_LINE_LENGTH	0x0342
#define GALILEO2_CROP_START	0x0344
#define GALILEO2_OUTPUT_SIZE	0x034c
#define GALILEO2_SUBSAMPLE	0x0380
#define GALILEO2_SCALING_MODE	0x0400
#define GALILEO2_DIG_CROP	0x0408
#define GALILEO2_TEST_PATTERN	0x0600
#define GALILEO2_TEST_DATA_RED	0x0602
#define GALILEO2_BINNING_MODE	0x0900
#define GALILEO2_BINNING_TYPE	0x0901
#define GALILEO2_EXPOSURE_LIMITS	0x1004
#define GALILEO2_SHUTTER_CTRL	0x0d00
#define GALILEO2_TOSHIBA_STREAM	0x3009
#define GALILEO2_TOSHIBA_SCALE	0x3400
#define GALILEO2_ACTUATOR_I2C	0x0c
#define GALILEO2_ACTUATOR_CTRL	0x01
#define GALILEO2_ACTUATOR_STATE	0x06
#define GALILEO2_ACTUATOR_BUSY	BIT(7)
#define GALILEO2_TEST_WIDTH	320
#define GALILEO2_TEST_HEIGHT	240
#define GALILEO2_FULL_WIDTH	7728
#define GALILEO2_FULL_HEIGHT	5368

static bool read_timing;
module_param(read_timing, bool, 0444);
MODULE_PARM_DESC(read_timing, "Read the reset-state SMIA++ link and timing registers");

static unsigned int stream_bpp;
module_param(stream_bpp, uint, 0444);
MODULE_PARM_DESC(stream_bpp, "Test the sensor pattern stream at 8 or 10 bits per pixel");

static bool stream_crop;
module_param(stream_crop, bool, 0444);
MODULE_PARM_DESC(stream_crop, "Use a 320x240 crop for the pattern test");

static bool stream_full;
module_param(stream_full, bool, 0444);
MODULE_PARM_DESC(stream_full, "Capture full native 41.5MP (7728x5368) without binning");

static unsigned int stream_frames;
module_param(stream_frames, uint, 0444);
MODULE_PARM_DESC(stream_frames, "Minimum Galileo2 frame counter target before stopping (0=auto)");

static int focus_pos = -1;
module_param(focus_pos, int, 0444);
MODULE_PARM_DESC(focus_pos, "Set VCM focus lens DAC position (0..1023, -1=unchanged) via 0x3480..0x3487 bridge");

static unsigned int ois_mode;
module_param(ois_mode, uint, 0444);
MODULE_PARM_DESC(ois_mode, "Enable LC898111A OIS during capture (0=off, 1=center, 2=still, 3=video)");

static bool set_0310;
module_param(set_0310, bool, 0444);
MODULE_PARM_DESC(set_0310, "Set SMIA++ 0x0310 PLL_MODE=1 (dual PLL) before streaming");

static unsigned int set_0700;
module_param(set_0700, uint, 0444);
MODULE_PARM_DESC(set_0700, "If non-zero, write SMIA++ 0x0700 fifo_water_mark_pixels");

static bool skip_3400;
module_param(skip_3400, bool, 0444);
MODULE_PARM_DESC(skip_3400, "Do not overwrite Toshiba 0x3400 when configuring 41MP");

static unsigned int full_line_pck = 16384;
module_param(full_line_pck, uint, 0444);
MODULE_PARM_DESC(full_line_pck, "line_length_pck (0x0342) for full 41.5MP mode (default 16384)");

static unsigned int stream_pattern = 2;
module_param(stream_pattern, uint, 0444);
MODULE_PARM_DESC(stream_pattern, "Sensor input: scene (0), solid (1), bars (2), or PN9 (4)");

static unsigned int scene_exposure;
module_param(scene_exposure, uint, 0444);
MODULE_PARM_DESC(scene_exposure, "Set coarse integration time in lines for scene capture");

static unsigned int scene_gain;
module_param(scene_gain, uint, 0444);
MODULE_PARM_DESC(scene_gain, "Set SMIA++ global analog gain code (0x0204) and 1x digital gain");

static bool scene_vendor_init;
module_param(scene_vendor_init, bool, 0444);
MODULE_PARM_DESC(scene_vendor_init, "Apply factory sensor tuning before scene capture");

static bool scene_bridge_init;
module_param(scene_bridge_init, bool, 0444);
MODULE_PARM_DESC(scene_bridge_init, "Include 0x3480..0x3487 VCM bridge writes during vendor init");

static bool scene_mode_patch;
module_param(scene_mode_patch, bool, 0444);
MODULE_PARM_DESC(scene_mode_patch, "Apply factory voltage regs and mode patch 0x0001 + 0x3220=0");

static bool scene_3009;
module_param(scene_3009, bool, 0444);
MODULE_PARM_DESC(scene_3009, "Write Toshiba Galileo2 0x3009=0x20 before streaming and 0x00 after");

static bool scene_vt_div;
module_param(scene_vt_div, bool, 0444);
MODULE_PARM_DESC(scene_vt_div, "Set vt_pix_clk_div (0x0300) to match stream_bpp for RAW10");

static bool scene_sw_reset;
module_param(scene_sw_reset, bool, 0444);
MODULE_PARM_DESC(scene_sw_reset, "Issue SMIA++ software reset (0x0103=1) before scene setup");

static bool scene_actuator_init;
module_param(scene_actuator_init, bool, 0444);
MODULE_PARM_DESC(scene_actuator_init, "Apply the factory Galileo2 shutter/actuator setup on I2C 0x0c");

static unsigned int shutter_cmd = 0xb4;
module_param(shutter_cmd, uint, 0444);
MODULE_PARM_DESC(shutter_cmd, "Command byte written to 0x0c reg 0x06 (0xb4=VF open, 0xb1=close/arm, 0xbf=MS)");

static unsigned int shutter_reg2 = 0x16;
module_param(shutter_reg2, uint, 0444);
MODULE_PARM_DESC(shutter_reg2, "Pulse/current byte written to 0x0c reg 0x02 (default 0x16)");

static bool shutter_reset;
module_param(shutter_reset, bool, 0444);
MODULE_PARM_DESC(shutter_reset, "Pulse 0x0c reg 0x01=0x02 and wait clear before shutter_cmd");

static unsigned int shutter_hold_ms;
module_param(shutter_hold_ms, uint, 0444);
MODULE_PARM_DESC(shutter_hold_ms, "Keep camera powered for N ms after shutter_cmd for visual check");

static const struct regmap_config galileo2_regmap_config = {
	.reg_bits = 16,
	.val_bits = 8,
	.reg_format_endian = REGMAP_ENDIAN_BIG,
};

static void galileo2_log_capabilities(struct device *dev, struct regmap *regmap)
{
	unsigned int smia, smiapp, format_model;
	unsigned int pixel_order, dphy_lanes;
	u8 formats[16];
	u8 limits[4];

	if (!regmap_read(regmap, 0x0004, &smia) &&
	    !regmap_read(regmap, 0x0011, &smiapp) &&
	    !regmap_read(regmap, 0x00c0, &format_model)) {
		dev_info(dev, "SMIA %#x, SMIA++ %#x, data format model %#x\n",
			 smia, smiapp, format_model);
		/* The normal SMIA model has eight 16-bit data format descriptors. */
		if (format_model == 1 &&
		    !regmap_bulk_read(regmap, 0x00c2, formats, sizeof(formats)))
			dev_info(dev, "Data format descriptors: %*ph\n",
				 (int)sizeof(formats), formats);
	}

	if (!regmap_read(regmap, 0x0006, &pixel_order))
		dev_info(dev, "Bayer pixel order %#x\n", pixel_order);
	if (!regmap_read(regmap, 0x1601, &dphy_lanes))
		dev_info(dev, "CSI-2 D-PHY lane capability mask %#x\n", dphy_lanes);

	if (!regmap_bulk_read(regmap, 0x1184, limits, sizeof(limits)))
		dev_info(dev, "Maximum pixel address x=%u y=%u\n",
			 (limits[0] << 8) | limits[1], (limits[2] << 8) | limits[3]);
}

static void galileo2_log_timing(struct device *dev, struct regmap *regmap)
{
	u8 link[5], pll[12], timing[16];
	u8 bitrate[4], pll_limits[32];
	unsigned int pattern;

	if (!regmap_bulk_read(regmap, 0x0110, link, sizeof(link)))
		dev_info(dev, "CSI reset defaults: VC %#x, signaling %#x, format %#06x, lane mode %#x\n",
			 link[0], link[1], (link[2] << 8) | link[3], link[4]);
	if (!regmap_bulk_read(regmap, 0x0300, pll, sizeof(pll)))
		dev_info(dev, "PLL reset defaults [0x0300..0x030b]: %*ph\n",
			 (int)sizeof(pll), pll);
	if (!regmap_bulk_read(regmap, 0x0340, timing, sizeof(timing)))
		dev_info(dev, "Timing reset defaults [0x0340..0x034f]: %*ph\n",
			 (int)sizeof(timing), timing);
	if (!regmap_bulk_read(regmap, 0x0820, bitrate, sizeof(bitrate)))
		dev_info(dev, "Requested link bit rate [0x0820..0x0823]: %*ph\n",
			 (int)sizeof(bitrate), bitrate);
	if (!regmap_bulk_read(regmap, 0x1100, pll_limits, sizeof(pll_limits)))
		dev_info(dev, "PLL limits [0x1100..0x111f]: %*ph\n",
			 (int)sizeof(pll_limits), pll_limits);
	if (!regmap_read(regmap, 0x1317, &pattern))
		dev_info(dev, "Test pattern capability %#x\n", pattern);
}

static void galileo2_log_scene_regs(struct device *dev, struct regmap *regmap, const char *tag)
{
	u8 gain_caps[12], volts[8], exp_gain[20], pll[18], timing[16];
	u8 sub[8], scale[16], bin[4], t3400[2], fifo[2];
	unsigned int r3009 = 0xff, r3200 = 0xff, r3220 = 0xff, r0c00 = 0xff;

	if (!regmap_bulk_read(regmap, 0x0080, gain_caps, sizeof(gain_caps)))
		dev_info(dev, "[%s] Gain caps [0x0080..0x008b]: %*ph\n",
			 tag, (int)sizeof(gain_caps), gain_caps);
	if (!regmap_bulk_read(regmap, 0x0130, volts, sizeof(volts)))
		dev_info(dev, "[%s] Volts/Clk [0x0130..0x0137]: %*ph\n",
			 tag, (int)sizeof(volts), volts);
	if (!regmap_bulk_read(regmap, 0x0202, exp_gain, sizeof(exp_gain)))
		dev_info(dev, "[%s] Exp/Gain [0x0202..0x0215]: %*ph\n",
			 tag, (int)sizeof(exp_gain), exp_gain);
	if (!regmap_bulk_read(regmap, 0x0300, pll, sizeof(pll)))
		dev_info(dev, "[%s] PLL [0x0300..0x0311]: %*ph\n",
			 tag, (int)sizeof(pll), pll);
	if (!regmap_bulk_read(regmap, 0x0340, timing, sizeof(timing)))
		dev_info(dev, "[%s] Timing [0x0340..0x034f]: %*ph\n",
			 tag, (int)sizeof(timing), timing);
	if (!regmap_bulk_read(regmap, GALILEO2_SUBSAMPLE, sub, sizeof(sub)))
		dev_info(dev, "[%s] Subsample [0x0380..0x0387]: %*ph\n",
			 tag, (int)sizeof(sub), sub);
	if (!regmap_bulk_read(regmap, GALILEO2_SCALING_MODE, scale, sizeof(scale)))
		dev_info(dev, "[%s] Scaling [0x0400..0x040f]: %*ph\n",
			 tag, (int)sizeof(scale), scale);
	if (!regmap_bulk_read(regmap, GALILEO2_BINNING_MODE, bin, sizeof(bin)) &&
	    !regmap_bulk_read(regmap, GALILEO2_TOSHIBA_SCALE, t3400, sizeof(t3400)) &&
	    !regmap_bulk_read(regmap, 0x0700, fifo, sizeof(fifo)))
		dev_info(dev, "[%s] Bin [0x0900..0x0903]: %*ph, 0x3400: %*ph, 0x0700: %*ph\n",
			 tag, (int)sizeof(bin), bin, (int)sizeof(t3400), t3400, (int)sizeof(fifo), fifo);
	regmap_read(regmap, GALILEO2_TOSHIBA_STREAM, &r3009);
	regmap_read(regmap, 0x3200, &r3200);
	regmap_read(regmap, 0x3220, &r3220);
	regmap_read(regmap, 0x0c00, &r0c00);
	dev_info(dev, "[%s] 0x3009=%#04x 0x3200=%#04x 0x3220=%#04x 0x0c00=%#04x\n",
		 tag, r3009, r3200, r3220, r0c00);
}

static int galileo2_ois_rw(struct i2c_adapter *adap, u16 reg, u8 *buf, size_t len, bool is_read)
{
	u8 addr[2] = { reg >> 8, reg & 0xff };
	int ret;

	if (is_read) {
		struct i2c_msg msgs[2] = {
			{ .addr = EOS_LC898111A_I2C_ADDR, .len = 2, .buf = addr },
			{ .addr = EOS_LC898111A_I2C_ADDR, .flags = I2C_M_RD, .len = len, .buf = buf },
		};
		ret = i2c_transfer(adap, msgs, 2);
		return ret == 2 ? 0 : (ret < 0 ? ret : -EIO);
	} else {
		u8 tmp[66];
		struct i2c_msg msg = {
			.addr = EOS_LC898111A_I2C_ADDR,
			.len = 2 + len,
			.buf = tmp,
		};

		if (len > 64)
			return -EINVAL;
		tmp[0] = addr[0];
		tmp[1] = addr[1];
		memcpy(tmp + 2, buf, len);
		ret = i2c_transfer(adap, &msg, 1);
		return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
	}
}

static int galileo2_ois_wait_ready(struct i2c_adapter *adap)
{
	u8 val = 0;
	int i, ret;

	for (i = 0; i < 100; i++) {
		ret = galileo2_ois_rw(adap, 0x0524, &val, 1, true);
		if (ret)
			return ret;
		if (val)
			return 0;
		usleep_range(1000, 1500);
	}
	return -ETIMEDOUT;
}

static int galileo2_ois_apply_list(struct i2c_adapter *adap,
				   const struct eos_reg8 *list, size_t n)
{
	size_t i;
	int ret;

	for (i = 0; i < n; i++) {
		if (list[i].reg == 0x0524) {
			ret = galileo2_ois_wait_ready(adap);
		} else {
			u8 v = list[i].val;

			ret = galileo2_ois_rw(adap, list[i].reg, &v, 1, false);
		}
		if (ret)
			return ret;
	}
	return 0;
}

static int galileo2_ois_start(struct device *dev, unsigned int mode)
{
	struct i2c_client *sensor = to_i2c_client(dev);
	struct i2c_adapter *adap = sensor->adapter;
	const struct firmware *fw;
	u8 cap = 0, stat = 0, v;
	bool poll_status;
	size_t off;
	u8 page = 0;
	int ret, tries;

	if (!mode || mode > 3)
		return mode ? -EINVAL : 0;

	ret = request_firmware(&fw, EOS_LC898111A_FW_NAME, dev);
	if (ret)
		return dev_err_probe(dev, ret, "OIS firmware %s missing\n", EOS_LC898111A_FW_NAME);
	if (fw->size != EOS_LC898111A_FW_SIZE) {
		release_firmware(fw);
		return -EINVAL;
	}

	ret = galileo2_ois_rw(adap, 0x0580, &cap, 1, true);
	if (ret)
		goto out_fw;
	poll_status = !!(cap & BIT(3));

	v = 0;
	ret = galileo2_ois_rw(adap, 0x0583, &v, 1, false);
	if (ret)
		goto out_fw;
	v = 0x03;
	ret = galileo2_ois_rw(adap, 0x0581, &v, 1, false);
	if (ret)
		goto out_fw;

	for (off = 0; off < fw->size; off += 64) {
		size_t chunk = min_t(size_t, 64, fw->size - off);

		ret = galileo2_ois_rw(adap, 0x0584, (u8 *)(fw->data + off), chunk, false);
		if (ret)
			goto out_fw;
		if (poll_status) {
			for (tries = 0; tries < 50; tries++) {
				ret = galileo2_ois_rw(adap, 0x0582, &stat, 1, true);
				if (ret)
					goto out_fw;
				if (stat & BIT(1))
					break;
				usleep_range(1000, 1500);
			}
			if ((stat & 0x0c) || !(stat & BIT(1))) {
				ret = -EIO;
				goto out_fw;
			}
		}
		if (off + chunk < fw->size) {
			page++;
			ret = galileo2_ois_rw(adap, 0x0583, &page, 1, false);
			if (ret)
				goto out_fw;
		}
	}
	v = 0x04;
	ret = galileo2_ois_rw(adap, 0x0581, &v, 1, false);
out_fw:
	release_firmware(fw);
	if (ret)
		return dev_err_probe(dev, ret, "OIS RAM upload failed\n");

	/* Exact 5-step LC898111A boot from qccamsensor8960.asm 0x4127c8..0x4127f8 */
	ret = galileo2_ois_wait_ready(adap);
	if (ret)
		return ret;
	v = 0x01;
	ret = galileo2_ois_rw(adap, 0x0520, &v, 1, false);
	if (ret)
		return ret;
	ret = galileo2_ois_wait_ready(adap);
	if (ret)
		return ret;
	ret = galileo2_ois_apply_list(adap, eos_lc898111a_mode_0x0018,
				      ARRAY_SIZE(eos_lc898111a_mode_0x0018));
	if (ret)
		return ret;

	if (mode == 1)
		ret = galileo2_ois_apply_list(adap, eos_lc898111a_mode_0x0014,
					      ARRAY_SIZE(eos_lc898111a_mode_0x0014));
	else if (mode == 2)
		ret = galileo2_ois_apply_list(adap, eos_lc898111a_mode_0x0015,
					      ARRAY_SIZE(eos_lc898111a_mode_0x0015));
	else
		ret = galileo2_ois_apply_list(adap, eos_lc898111a_mode_0x0016,
					      ARRAY_SIZE(eos_lc898111a_mode_0x0016));
	if (ret)
		return ret;
	dev_info(dev, "Galileo2 LC898111A OIS active (mode=%u)\n", mode);
	return 0;
}

static void galileo2_ois_stop(struct device *dev)
{
	struct i2c_client *sensor = to_i2c_client(dev);
	u8 v = 0x00;

	galileo2_ois_rw(sensor->adapter, 0x0520, &v, 1, false);
}

static int galileo2_set_vcm_focus(struct regmap *regmap, int pos)
{
	struct device *dev = regmap_get_device(regmap);
	const struct eos_reg8 seq[] = {
		{ 0x3484, 0x1c },
		{ 0x3480, 0x14 },
		{ 0x3485, 0x03 },
		{ 0x3486, (pos >> 8) & 0xff },
		{ 0x3487, 0x01 },
		{ 0x3485, 0x04 },
		{ 0x3486, pos & 0xff },
		{ 0x3487, 0x01 },
		{ 0x3485, 0x00 },
		{ 0x3480, 0x00 },
	};
	int i, ret;

	if (pos < 0 || pos > 0x3ff)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(seq); i++) {
		ret = regmap_write(regmap, seq[i].reg, seq[i].val);
		if (ret)
			return dev_err_probe(dev, ret, "VCM bridge write %#x=%#x failed\n",
					     seq[i].reg, seq[i].val);
	}
	msleep(40);
	dev_info(dev, "Galileo2 VCM focus set to %d (%#04x)\n", pos, pos);
	return 0;
}

static int galileo2_configure_full_41mp(struct regmap *regmap)
{
	struct device *dev = regmap_get_device(regmap);
	u16 frame_lines = GALILEO2_FULL_HEIGHT + 32; /* 5400 lines (>= 5368 + 24 min vblank) */
	u16 line_pck = full_line_pck ? full_line_pck : 16384;
	u8 scaling_off[2] = { 0x00, 0x00 };
	u8 t3400[2];
	u8 sub[8] = { 0, 1, 0, 1, 0, 1, 0, 1 };
	u8 dig_crop[8];
	u8 timing[16];
	u8 readback[4];
	int ret;

	if (scene_exposure && scene_exposure + 32 > frame_lines)
		frame_lines = min_t(u32, scene_exposure + 32, 0xfffe);

	put_unaligned_be16(GALILEO2_FULL_WIDTH, t3400);
	put_unaligned_be16(0, dig_crop + 0);
	put_unaligned_be16(0, dig_crop + 2);
	put_unaligned_be16(GALILEO2_FULL_WIDTH, dig_crop + 4);
	put_unaligned_be16(GALILEO2_FULL_HEIGHT, dig_crop + 6);

	put_unaligned_be16(frame_lines, timing + 0);
	put_unaligned_be16(line_pck, timing + 2);
	put_unaligned_be16(0, timing + 4);
	put_unaligned_be16(0, timing + 6);
	put_unaligned_be16(GALILEO2_FULL_WIDTH - 1, timing + 8);
	put_unaligned_be16(GALILEO2_FULL_HEIGHT - 1, timing + 10);
	put_unaligned_be16(GALILEO2_FULL_WIDTH, timing + 12);
	put_unaligned_be16(GALILEO2_FULL_HEIGHT, timing + 14);

	ret = regmap_bulk_write(regmap, GALILEO2_SCALING_MODE, scaling_off, sizeof(scaling_off));
	if (ret)
		return ret;
	if (!skip_3400) {
		ret = regmap_bulk_write(regmap, GALILEO2_TOSHIBA_SCALE, t3400, sizeof(t3400));
		if (ret)
			return ret;
	}
	if (set_0700) {
		u8 f[2];

		put_unaligned_be16(set_0700, f);
		ret = regmap_bulk_write(regmap, 0x0700, f, sizeof(f));
		if (ret)
			return ret;
	}
	if (set_0310) {
		ret = regmap_write(regmap, 0x0310, 0x01);
		if (ret)
			return ret;
	}
	ret = regmap_bulk_write(regmap, GALILEO2_SUBSAMPLE, sub, sizeof(sub));
	if (ret)
		return ret;
	ret = regmap_write(regmap, GALILEO2_BINNING_MODE, 0x00);
	if (ret)
		return ret;
	ret = regmap_write(regmap, GALILEO2_BINNING_TYPE, 0x11);
	if (ret)
		return ret;
	ret = regmap_bulk_write(regmap, GALILEO2_DIG_CROP, dig_crop, sizeof(dig_crop));
	if (ret)
		return ret;
	ret = regmap_bulk_write(regmap, GALILEO2_FRAME_LENGTH, timing, sizeof(timing));
	if (ret)
		return ret;
	ret = regmap_bulk_read(regmap, GALILEO2_OUTPUT_SIZE, readback, sizeof(readback));
	if (ret)
		return ret;
	if (get_unaligned_be16(readback) != GALILEO2_FULL_WIDTH ||
	    get_unaligned_be16(readback + 2) != GALILEO2_FULL_HEIGHT)
		return dev_err_probe(dev, -EIO, "41MP output size readback mismatch: %*ph\n",
				     4, readback);
	dev_info(dev, "Galileo2 configured for full native 41.5MP %ux%u (frame_lines=%u, line_pck=%u)\n",
		 GALILEO2_FULL_WIDTH, GALILEO2_FULL_HEIGHT, frame_lines, line_pck);
	return 0;
}

static int galileo2_set_scene_exposure(struct regmap *regmap)
{
	struct device *dev = regmap_get_device(regmap);
	u8 exposure[2], frame_length[2], limits[4], gain_be[2];
	u8 dig_gain[] = { 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00 };
	u16 previous, minimum, margin, lines;
	int ret;

	ret = regmap_bulk_read(regmap, GALILEO2_COARSE_EXPOSURE, exposure, sizeof(exposure));
	if (ret)
		return ret;
	previous = get_unaligned_be16(exposure);
	if (scene_exposure || scene_gain) {
		ret = regmap_write(regmap, GALILEO2_GROUP_HOLD, 1);
		if (ret)
			return ret;
	}
	if (scene_exposure) {
		ret = regmap_bulk_read(regmap, GALILEO2_FRAME_LENGTH, frame_length, sizeof(frame_length));
		if (ret)
			goto release_hold;
		ret = regmap_bulk_read(regmap, GALILEO2_EXPOSURE_LIMITS, limits, sizeof(limits));
		if (ret)
			goto release_hold;
		lines = get_unaligned_be16(frame_length);
		minimum = get_unaligned_be16(limits);
		margin = get_unaligned_be16(limits + 2);
		if (margin >= lines || scene_exposure < minimum || scene_exposure > lines - margin) {
			ret = -ERANGE;
			goto release_hold;
		}
		put_unaligned_be16(scene_exposure, exposure);
		ret = regmap_bulk_write(regmap, GALILEO2_COARSE_EXPOSURE, exposure, sizeof(exposure));
		if (ret)
			goto release_hold;
	}
	if (scene_gain) {
		put_unaligned_be16(scene_gain, gain_be);
		ret = regmap_bulk_write(regmap, GALILEO2_ANALOG_GAIN, gain_be, sizeof(gain_be));
		if (ret)
			goto release_hold;
		ret = regmap_bulk_write(regmap, GALILEO2_DIGITAL_GAIN, dig_gain, sizeof(dig_gain));
		if (ret)
			goto release_hold;
	}
release_hold:
	if (scene_exposure || scene_gain) {
		int hold_ret = regmap_write(regmap, GALILEO2_GROUP_HOLD, 0);

		if (!ret)
			ret = hold_ret;
	}
	if (ret)
		return ret;
	ret = regmap_bulk_read(regmap, GALILEO2_COARSE_EXPOSURE, exposure, sizeof(exposure));
	if (ret)
		return ret;
	if (scene_exposure && get_unaligned_be16(exposure) != scene_exposure)
		return -EIO;
	dev_info(dev, "Galileo2 scene exposure %u lines (reset %u), gain_code=%u\n",
		 get_unaligned_be16(exposure), previous, scene_gain);
	return 0;
}

static int galileo2_apply_scene_tuning(struct regmap *regmap)
{
	struct device *dev = regmap_get_device(regmap);
	const u8 volts[] = { 0x02, 0xcd, 0x01, 0x33, 0x01, 0xcd }; /* 2.8V, 1.2V, 1.8V Q8.8 */
	u8 shutter[4];
	int i, ret;

	galileo2_log_scene_regs(dev, regmap, "pre-init");
	if (scene_sw_reset) {
		ret = regmap_write(regmap, GALILEO2_SW_RESET, 1);
		if (ret)
			return ret;
		usleep_range(2000, 3000);
		dev_info(dev, "Galileo2 SMIA++ software reset (0x0103=1) issued\n");
	}
	if (!regmap_bulk_read(regmap, GALILEO2_SHUTTER_CTRL, shutter, sizeof(shutter)))
		dev_info(dev, "Galileo2 shutter and actuator registers: %*ph\n", (int)sizeof(shutter), shutter);
	if (scene_mode_patch) {
		ret = regmap_bulk_write(regmap, GALILEO2_VANA_VOLTAGE, volts, sizeof(volts));
		if (ret)
			return dev_err_probe(dev, ret, "Galileo2 voltage regs write failed\n");
	}
	if (scene_vendor_init) {
		for (i = 0; i < ARRAY_SIZE(eos_galileo2_init_regs); i++) {
			const struct eos_reg8 *entry = &eos_galileo2_init_regs[i];

			if (!scene_bridge_init && entry->reg >= 0x3480 && entry->reg <= 0x3487)
				continue;
			ret = regmap_write(regmap, entry->reg, entry->val);
			if (ret)
				return dev_err_probe(dev, ret, "Galileo2 factory write at %#x failed\n", entry->reg);
		}
		dev_info(dev, "Galileo2 factory sensor tuning applied (bridge=%u)\n", scene_bridge_init);
	}
	if (scene_mode_patch) {
		for (i = 0; i < ARRAY_SIZE(eos_galileo2_mode_patch_0x0001); i++) {
			const struct eos_reg8 *entry = &eos_galileo2_mode_patch_0x0001[i];

			ret = regmap_write(regmap, entry->reg, entry->val);
			if (ret)
				return dev_err_probe(dev, ret, "Galileo2 mode patch write at %#x failed\n", entry->reg);
		}
		ret = regmap_write(regmap, 0x3220, 0x00);
		if (ret)
			return ret;
		dev_info(dev, "Galileo2 factory mode patch 0x0001 + 0x3220=0 + volts applied\n");
	}
	if (!regmap_bulk_read(regmap, GALILEO2_SHUTTER_CTRL, shutter, sizeof(shutter)))
		dev_info(dev, "Galileo2 shutter and actuator after tuning: %*ph\n", (int)sizeof(shutter), shutter);
	return 0;
}

static int galileo2_init_scene_actuator(struct device *dev)
{
	struct i2c_client *sensor = to_i2c_client(dev);
	struct i2c_client *actuator;
	u8 regs_before[8], regs_after[8];
	int i, state, ret = 0;

	actuator = i2c_new_dummy_device(sensor->adapter, GALILEO2_ACTUATOR_I2C);
	if (IS_ERR(actuator))
		return PTR_ERR(actuator);
	for (i = 0; i < 8; i++) {
		int v = i2c_smbus_read_byte_data(actuator, i);

		regs_before[i] = v < 0 ? 0xff : (u8)v;
	}
	dev_info(dev, "Galileo2 0x0c shutter regs BEFORE [0..7]: %*ph\n", 8, regs_before);

	if (shutter_reset) {
		ret = i2c_smbus_write_byte_data(actuator, GALILEO2_ACTUATOR_CTRL, 0x02);
		if (!ret) {
			ret = read_poll_timeout(i2c_smbus_read_byte_data, state,
						state < 0 || !(state & 0x02),
						1000, 100000, false, actuator, GALILEO2_ACTUATOR_CTRL);
			if (!ret)
				ret = state < 0 ? state : 0;
		}
		dev_info(dev, "Galileo2 0x0c reg 0x01=0x02 reset done, ret=%d state=%#x\n", ret, state);
	}
	if (!ret) {
		ret = read_poll_timeout(i2c_smbus_read_byte_data, state,
					state < 0 || !(state & GALILEO2_ACTUATOR_BUSY),
					1000, 100000, false, actuator, GALILEO2_ACTUATOR_STATE);
		if (!ret)
			ret = state < 0 ? state : 0;
	}
	if (!ret)
		ret = i2c_smbus_write_byte_data(actuator, 0x03, 0x14);
	if (!ret)
		ret = i2c_smbus_write_byte_data(actuator, 0x02, shutter_reg2);
	if (!ret)
		ret = i2c_smbus_write_byte_data(actuator, GALILEO2_ACTUATOR_STATE, shutter_cmd);
	if (!ret) {
		ret = read_poll_timeout(i2c_smbus_read_byte_data, state,
					state < 0 || !(state & GALILEO2_ACTUATOR_BUSY),
					1000, 100000, false, actuator, GALILEO2_ACTUATOR_STATE);
		if (!ret)
			ret = state < 0 ? state : 0;
	}
	for (i = 0; i < 8; i++) {
		int v = i2c_smbus_read_byte_data(actuator, i);

		regs_after[i] = v < 0 ? 0xff : (u8)v;
	}
	dev_info(dev, "Galileo2 0x0c shutter cmd %#x (reg2=%#x) ret=%d, AFTER [0..7]: %*ph\n",
		 shutter_cmd, shutter_reg2, ret, 8, regs_after);
	if (!ret && shutter_hold_ms)
		msleep(shutter_hold_ms);
	i2c_unregister_device(actuator);
	return ret;
}

static int galileo2_stream_pattern(void *context)
{
	struct regmap *regmap = context;
	const u8 ext_clock[] = { 0x09, 0x99 }; /* 9.6 MHz in Q8.8. */
	const u8 pattern[] = { 0, stream_pattern };
	const u8 solid_levels[] = { 0x01, 0x40, 0x02, 0x80, 0x03, 0xc0, 0x00, 0xa0 };
	/* The reset mode bins the array 2x2. Crop 640x480 before binning. */
	u8 crop[] = { 0, 0, 0, 0, 0x02, 0x7f, 0x01, 0xdf, 0x01, 0x40, 0, 0xf0 };
	const u8 format[] = { stream_bpp, stream_bpp };
	const u8 op_pix_div[] = { 0, stream_bpp };
	u8 link[5], size[4];
	unsigned int first, last, target_frames;
	int ret, stop_ret;

	if (!stream_pattern) {
		ret = galileo2_apply_scene_tuning(regmap);
		if (ret)
			return ret;
		if (focus_pos >= 0) {
			ret = galileo2_set_vcm_focus(regmap, focus_pos);
			if (ret)
				return ret;
		}
		if (scene_actuator_init) {
			ret = galileo2_init_scene_actuator(regmap_get_device(regmap));
			if (ret)
				return ret;
		}
		if (ois_mode) {
			ret = galileo2_ois_start(regmap_get_device(regmap), ois_mode);
			if (ret)
				return ret;
		}
	}
	ret = regmap_bulk_read(regmap, 0x0110, link, sizeof(link));
	if (ret)
		return ret;
	/* Confirm the four-lane VC0 RAW8 baseline before changing the format. */
	if (link[0] || link[1] != 2 || link[2] != 8 || link[3] != 8 || link[4] != 3)
		return -EINVAL;
	ret = regmap_bulk_write(regmap, GALILEO2_EXT_CLOCK, ext_clock, sizeof(ext_clock));
	if (ret)
		return ret;
	if (stream_bpp == 10) {
		if (scene_vt_div) {
			ret = regmap_bulk_write(regmap, GALILEO2_VT_PIX_CLK_DIV, op_pix_div,
						sizeof(op_pix_div));
			if (ret)
				return ret;
		}
		/* Keep the output system clock and match the pixel divider to RAW10. */
		ret = regmap_bulk_write(regmap, GALILEO2_OP_PIX_CLK_DIV, op_pix_div,
					 sizeof(op_pix_div));
		if (ret)
			return ret;
		ret = regmap_bulk_write(regmap, GALILEO2_CSI_FORMAT, format, sizeof(format));
		if (ret)
			return ret;
		ret = regmap_bulk_read(regmap, 0x0110, link, sizeof(link));
		if (ret)
			return ret;
		if (link[2] != stream_bpp || link[3] != stream_bpp)
			return -EIO;
	}
	if (stream_crop) {
		if (!stream_pattern) {
			/* Keep the scene crop within the center of the lens's image circle. */
			put_unaligned_be16(3544, crop);
			put_unaligned_be16(2444, crop + 2);
			put_unaligned_be16(4183, crop + 4);
			put_unaligned_be16(2923, crop + 6);
		}
		ret = regmap_bulk_write(regmap, GALILEO2_CROP_START, crop, sizeof(crop));
		if (ret)
			return ret;
		ret = regmap_bulk_read(regmap, GALILEO2_OUTPUT_SIZE, size, sizeof(size));
		if (ret)
			return ret;
		if (memcmp(size, crop + sizeof(crop) - sizeof(size), sizeof(size)))
			return -EIO;
		dev_info(regmap_get_device(regmap), "Galileo2 crop readback %ux%u\n",
			 GALILEO2_TEST_WIDTH, GALILEO2_TEST_HEIGHT);
	} else if (stream_full) {
		ret = galileo2_configure_full_41mp(regmap);
		if (ret)
			return ret;
	}
	if (stream_pattern != 0 && stream_pattern != 1 && stream_pattern != 2 && stream_pattern != 4)
		return -EINVAL;
	if (stream_pattern == 1) {
		ret = regmap_bulk_write(regmap, GALILEO2_TEST_DATA_RED,
					 solid_levels, sizeof(solid_levels));
		if (ret)
			return ret;
	}
	ret = regmap_bulk_write(regmap, GALILEO2_TEST_PATTERN, pattern, sizeof(pattern));
	if (ret)
		return ret;
	ret = regmap_bulk_read(regmap, GALILEO2_TEST_PATTERN, size, sizeof(pattern));
	if (ret)
		return ret;
	if (memcmp(size, pattern, sizeof(pattern)))
		return -EIO;
	dev_info(regmap_get_device(regmap), "Galileo2 test pattern %u\n", stream_pattern);
	if (!stream_pattern) {
		ret = galileo2_set_scene_exposure(regmap);
		if (ret)
			return ret;
		if (scene_3009) {
			ret = regmap_write(regmap, GALILEO2_TOSHIBA_STREAM, 0x20);
			if (ret)
				return ret;
		}
		galileo2_log_scene_regs(regmap_get_device(regmap), regmap, "pre-stream");
	}

	target_frames = stream_frames ? stream_frames : (stream_full ? 4 : 8);
	ret = regmap_write(regmap, GALILEO2_MODE_SELECT, 1);
	if (!ret && !stream_pattern && scene_3009)
		ret = regmap_write(regmap, GALILEO2_TEMP_CTRL, 1);
	if (!ret) {
		ret = regmap_read_poll_timeout(regmap, GALILEO2_FRAME_COUNT, first,
					      first != 0xff, 2000, 1000000);
		if (!ret)
			ret = regmap_read_poll_timeout(regmap, GALILEO2_FRAME_COUNT, last,
						      last != 0xff && last != first &&
						      (stream_pattern || last >= target_frames),
						      2000, 4000000);
		if (!ret)
			dev_info(regmap_get_device(regmap), "Galileo2 frame counter %#x -> %#x\n",
				 first, last);
	}
	stop_ret = regmap_write(regmap, GALILEO2_MODE_SELECT, 0);
	if (!stream_pattern && ois_mode)
		galileo2_ois_stop(regmap_get_device(regmap));
	if (!stream_pattern && scene_3009) {
		int r3009_ret = regmap_write(regmap, GALILEO2_TOSHIBA_STREAM, 0x00);

		if (!stop_ret)
			stop_ret = r3009_ret;
	}
	return ret ? ret : stop_ret;
}

static int galileo2_test_csi(struct device *dev, struct regmap *regmap)
{
	typeof(lumia_csi_test_sensor_frame) *test;
	unsigned int width = GALILEO2_TEST_WIDTH, height = GALILEO2_TEST_HEIGHT;
	u8 size[4];
	int ret;

	if (!stream_crop) {
		if (stream_full) {
			width = GALILEO2_FULL_WIDTH;
			height = GALILEO2_FULL_HEIGHT;
		} else {
			ret = regmap_bulk_read(regmap, GALILEO2_OUTPUT_SIZE, size, sizeof(size));
			if (ret)
				return ret;
			width = (size[0] << 8) | size[1];
			height = (size[2] << 8) | size[3];
		}
	}
	test = symbol_get(lumia_csi_test_sensor_frame);
	if (!test)
		return dev_err_probe(dev, -ENODEV, "Load the CSI probe before the stream test\n");
	ret = test(stream_bpp, width, height, galileo2_stream_pattern, regmap);
	symbol_put(lumia_csi_test_sensor_frame);
	if (ret)
		return dev_err_probe(dev, ret, "Galileo2 pattern stream test failed\n");
	return 0;
}

static int galileo2_identify(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	static const struct regulator_bulk_data supply_names[] = {
		{ .supply = "vio" },
		{ .supply = "vcore" },
		{ .supply = "vana" },
	};
	struct regulator_bulk_data *supplies;
	struct gpio_desc *front_reset, *reset;
	struct regmap *regmap;
	struct clk *xclk;
	unsigned int vendor;
	u8 id[3];
	int ret;

	reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(reset))
		return dev_err_probe(dev, PTR_ERR(reset), "Cannot hold rear reset\n");

	/* Both camera modules use I2C address 0x10. */
	front_reset = devm_gpiod_get(dev, "front-reset", GPIOD_OUT_HIGH);
	if (IS_ERR(front_reset))
		return dev_err_probe(dev, PTR_ERR(front_reset), "Cannot hold front reset\n");

	ret = devm_regulator_bulk_get_const(dev, ARRAY_SIZE(supply_names), supply_names, &supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Cannot get sensor supplies\n");
	xclk = devm_clk_get(dev, NULL);
	if (IS_ERR(xclk))
		return dev_err_probe(dev, PTR_ERR(xclk), "Cannot get sensor clock\n");
	regmap = devm_regmap_init_i2c(client, &galileo2_regmap_config);
	if (IS_ERR(regmap))
		return PTR_ERR(regmap);

	ret = clk_set_rate(xclk, GALILEO2_XCLK);
	if (ret)
		return dev_err_probe(dev, ret, "Cannot set the factory sensor clock\n");
	if (clk_get_rate(xclk) != GALILEO2_XCLK)
		return dev_err_probe(dev, -EINVAL, "Sensor requires a 9.6 MHz clock\n");

	ret = regulator_bulk_enable(ARRAY_SIZE(supply_names), supplies);
	if (ret)
		return ret;
	usleep_range(2000, 2500);
	ret = clk_prepare_enable(xclk);
	if (ret)
		goto disable_supplies;

	gpiod_set_value_cansleep(reset, 0);
	/* Allow the SMIA++ interface to leave startup reset before reading CCI. */
	usleep_range(12000, 14000);
	ret = regmap_bulk_read(regmap, 0x0000, id, sizeof(id));
	if (!ret)
		ret = regmap_read(regmap, 0x0003, &vendor);
	if (!ret) {
		unsigned int model = (id[0] << 8) | id[1];

		if (model == GALILEO2_MODEL_ID && vendor == GALILEO2_VENDOR_ID) {
			dev_info(dev, "Galileo2 model %#04x, manufacturer %#02x, revision %#02x\n",
				 model, vendor, id[2]);
			galileo2_log_capabilities(dev, regmap);
			if (read_timing) {
				galileo2_log_timing(dev, regmap);
				galileo2_log_scene_regs(dev, regmap, "reset");
			}
			if (stream_bpp)
				ret = galileo2_test_csi(dev, regmap);
			else if (scene_actuator_init)
				ret = galileo2_init_scene_actuator(dev);
		} else {
			ret = dev_err_probe(dev, -ENODEV,
					    "Unexpected camera model %#04x manufacturer %#02x\n",
					    model, vendor);
		}
	}

	gpiod_set_value_cansleep(reset, 1);
	clk_disable_unprepare(xclk);
disable_supplies:
	regulator_bulk_disable(ARRAY_SIZE(supply_names), supplies);
	return ret;
}

static const struct of_device_id galileo2_of_match[] = {
	{ .compatible = "nokia,eos-galileo2" },
	{ }
};
MODULE_DEVICE_TABLE(of, galileo2_of_match);

static struct i2c_driver galileo2_driver = {
	.driver = {
		.name = "lumia-galileo2-probe",
		.of_match_table = galileo2_of_match,
	},
	.probe = galileo2_identify,
};
module_i2c_driver(galileo2_driver);

MODULE_DESCRIPTION("Nokia Lumia 1020 rear camera identification");
MODULE_LICENSE("GPL");
