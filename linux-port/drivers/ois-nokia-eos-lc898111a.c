// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nokia Lumia 1020 (RM-875 / eos) Ball-Bearing OIS Driver
 * ON Semiconductor LC898111A DSP (I2C 0x3E, 16-bit reg) +
 * Galileo2 Companion Actuator/OIS IC (I2C 0x0C, 8-bit reg)
 *
 * Reverse-engineered 100% from official RM-875 qccamsensor8960.sys & 0C21C708.dcc:
 *   - LC898111A RAM uploader (0x41196c & 0x411bbc):
 *       0x0580 bit 3  : paged-upload status-poll capability flag
 *       0x0583        : RAM page index (0..127, 64 bytes/page = 8192 bytes)
 *       0x0581        : upload control (0x03 = begin write, 0x04 = finish/boot)
 *       0x0584        : 64-byte burst RAM data register
 *       0x0582 bit 1  : page-write busy/ready status poll
 *   - NVM calibration patching (0x414be0 / 0x411cc0..0x411cd4):
 *       Per-unit Hall sensor offsets/gains read from Galileo2 NVM are patched
 *       into the RAM image at (nvm_page * 64) prior to uploading via 0x0584.
 *   - OIS runtime control (0x4103e8, 0x411d98, 0x4122ec, 0x412374):
 *       0x0520        : OIS power/mode control (0x00=off, 0x01=on, 0x02=active, 0x03=center)
 *       0x0524        : ready barrier (poll every 1 ms up to 100 ms until non-zero)
 *       Blocks 0x0014..0x0019 from 0C21C708.dcc configure Still/Video/Centering/Panning.
 *   - Galileo2 0x0C companion IC (0x40a878, 0x411e58, 0x4125a8, 0x412834):
 *       reg 0x01 = 0x02 (soft reset, poll bit 1 == 0)
 *       reg 0x06 bit 7  (busy flag, poll == 0 every 1 ms)
 *       init: reg 0x03=0x14, reg 0x02=0x16, reg 0x06=0xB1
 */

#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/slab.h>
#if IS_ENABLED(CONFIG_VIDEO_DEV)
#include <media/v4l2-ctrls.h>
#include <media/v4l2-subdev.h>
#endif

#include "nokia_eos_galileo2_dcc.h"

/* LC898111A 16-bit registers verified in qccamsensor8960.asm */
#define LC898111A_REG_MODE		0x0520
#define LC898111A_REG_READY		0x0524
#define LC898111A_REG_CAP		0x0580
#define LC898111A_REG_UPLOAD_CTRL	0x0581
#define LC898111A_REG_UPLOAD_STAT	0x0582
#define LC898111A_REG_UPLOAD_PAGE	0x0583
#define LC898111A_REG_UPLOAD_DATA	0x0584

#define LC898111A_PAGE_SIZE		64
#define LC898111A_UPLOAD_START		0x03
#define LC898111A_UPLOAD_END		0x04

/* Companion IC (7-bit 0x0C) 8-bit registers verified in qccamsensor8960.asm */
#define EOS_AUX0C_I2C_ADDR		0x0c
#define EOS_AUX0C_REG_RESET		0x01
#define EOS_AUX0C_REG_CFG2		0x02
#define EOS_AUX0C_REG_CFG3		0x03
#define EOS_AUX0C_REG_STATE		0x06
#define EOS_AUX0C_BUSY_BIT		BIT(7)

enum eos_ois_mode {
	EOS_OIS_MODE_OFF = 0,
	EOS_OIS_MODE_CENTER,	/* Block 0x0014: Servo on + lens centered */
	EOS_OIS_MODE_STILL,	/* Block 0x0015: High-precision still OIS */
	EOS_OIS_MODE_VIDEO,	/* Block 0x0016: Smooth panning video OIS */
	EOS_OIS_MODE_STILL_ALT,	/* Block 0x0017 */
	EOS_OIS_MODE_LOW_POWER,	/* Block 0x0019 */
};

struct eos_lc898111a {
	struct i2c_client *client;
#if IS_ENABLED(CONFIG_VIDEO_DEV)
	struct v4l2_subdev sd;
	struct v4l2_ctrl_handler ctrls;
#endif
	struct mutex lock;

	bool fw_loaded;
	enum eos_ois_mode mode;
};

static int lc898111a_read_u8(struct i2c_client *client, u16 reg, u8 *val)
{
	u8 addr_buf[2] = { reg >> 8, reg & 0xff };
	struct i2c_msg msgs[2] = {
		{
			.addr = client->addr,
			.flags = 0,
			.len = 2,
			.buf = addr_buf,
		},
		{
			.addr = client->addr,
			.flags = I2C_M_RD,
			.len = 1,
			.buf = val,
		},
	};
	int ret;

	ret = i2c_transfer(client->adapter, msgs, 2);
	return (ret == 2) ? 0 : (ret < 0 ? ret : -EIO);
}

static int lc898111a_write_u8(struct i2c_client *client, u16 reg, u8 val)
{
	u8 buf[3] = { reg >> 8, reg & 0xff, val };
	int ret;

	ret = i2c_master_send(client, buf, sizeof(buf));
	return (ret == sizeof(buf)) ? 0 : (ret < 0 ? ret : -EIO);
}

static int lc898111a_write_burst(struct i2c_client *client, u16 reg,
				 const u8 *data, size_t len)
{
	u8 buf[2 + LC898111A_PAGE_SIZE];
	int ret;

	if (len > LC898111A_PAGE_SIZE)
		return -EINVAL;

	buf[0] = reg >> 8;
	buf[1] = reg & 0xff;
	memcpy(&buf[2], data, len);

	ret = i2c_master_send(client, buf, 2 + len);
	return (ret == 2 + len) ? 0 : (ret < 0 ? ret : -EIO);
}

/* Poll 0x0524 until non-zero (qccamsensor8960.asm 0x4122ec: 1 ms x 100) */
static int lc898111a_wait_ready(struct i2c_client *client)
{
	u8 val = 0;
	int i, ret;

	for (i = 0; i < 100; i++) {
		ret = lc898111a_read_u8(client, LC898111A_REG_READY, &val);
		if (ret)
			return ret;
		if (val != 0)
			return 0;
		usleep_range(1000, 1500);
	}

	dev_err(&client->dev, "LC898111A ready timeout (reg 0x0524 == 0)\n");
	return -ETIMEDOUT;
}

/*
 * Exact paged RAM uploader matching qccamsensor8960.asm SUB_0x0041196c.
 * Optional nvm_cal buffer is patched at (nvm_page * 64) before transfer.
 */
static int lc898111a_upload_ram(struct eos_lc898111a *ois,
				const u8 *fw_data, size_t fw_len,
				u8 start_page,
				const u8 *nvm_cal, size_t nvm_len, u8 nvm_page)
{
	struct i2c_client *client = ois->client;
	u8 *img, cap = 0, stat = 0;
	bool poll_status;
	size_t off = 0;
	u8 page = start_page;
	int ret;

	img = kmemdup(fw_data, fw_len, GFP_KERNEL);
	if (!img)
		return -ENOMEM;

	/* Patch per-unit Hall calibration from Galileo2 NVM (0x411cc0..0x411cd4) */
	if (nvm_cal && nvm_len && nvm_page >= start_page) {
		size_t patch_off = (size_t)(nvm_page - start_page) * LC898111A_PAGE_SIZE;

		if (patch_off + nvm_len <= fw_len)
			memcpy(img + patch_off, nvm_cal, nvm_len);
	}

	/* Check capability bit 3 of 0x0580 */
	ret = lc898111a_read_u8(client, LC898111A_REG_CAP, &cap);
	if (ret)
		goto out_free;
	poll_status = !!(cap & BIT(3));

	/* Program starting page (0x0583) and start write mode (0x0581 = 0x03) */
	ret = lc898111a_write_u8(client, LC898111A_REG_UPLOAD_PAGE, page);
	if (ret)
		goto out_free;
	ret = lc898111a_write_u8(client, LC898111A_REG_UPLOAD_CTRL, LC898111A_UPLOAD_START);
	if (ret)
		goto out_free;

	while (off < fw_len) {
		size_t chunk = min_t(size_t, LC898111A_PAGE_SIZE, fw_len - off);
		int tries;

		ret = lc898111a_write_burst(client, LC898111A_REG_UPLOAD_DATA,
					    img + off, chunk);
		if (ret)
			goto out_free;

		if (poll_status) {
			for (tries = 0; tries < 50; tries++) {
				ret = lc898111a_read_u8(client, LC898111A_REG_UPLOAD_STAT,
							&stat);
				if (ret)
					goto out_free;
				/* qccamsensor8960.asm 0x411a76: bit 1 == 1 means ready */
				if (stat & BIT(1))
					break;
				usleep_range(1000, 1500);
			}
			if (stat & 0x0c) {
				dev_err(&client->dev, "LC898111A page %u upload err stat=%#x\n",
					page, stat);
				ret = -EIO;
				goto out_free;
			}
			if (!(stat & BIT(1))) {
				dev_err(&client->dev, "LC898111A page %u upload timeout stat=%#x\n",
					page, stat);
				ret = -ETIMEDOUT;
				goto out_free;
			}
		}

		off += chunk;
		if (off < fw_len) {
			page++;
			ret = lc898111a_write_u8(client, LC898111A_REG_UPLOAD_PAGE, page);
			if (ret)
				goto out_free;
		}
	}

	/* qccamsensor8960.asm 0x411b14: if !poll_status, poll 0x0582 bit 1 once before commit */
	if (!poll_status) {
		int tries;

		for (tries = 0; tries < 50; tries++) {
			ret = lc898111a_read_u8(client, LC898111A_REG_UPLOAD_STAT, &stat);
			if (ret)
				goto out_free;
			if (stat & BIT(1))
				break;
			usleep_range(1000, 1500);
		}
		if ((stat & 0x0c) || !(stat & BIT(1))) {
			dev_err(&client->dev, "LC898111A final upload status err stat=%#x\n", stat);
			ret = -EIO;
			goto out_free;
		}
	}

	/* Commit upload & start DSP (0x0581 = 0x04) */
	ret = lc898111a_write_u8(client, LC898111A_REG_UPLOAD_CTRL, LC898111A_UPLOAD_END);

out_free:
	kfree(img);
	return ret;
}

/* Apply DCC OIS mode register list (0x411d98 / 0x412374: 0x0524 = wait barrier) */
static int lc898111a_apply_reg_list(struct i2c_client *client,
				    const struct eos_reg8 *regs, size_t count)
{
	size_t i;
	int ret;

	for (i = 0; i < count; i++) {
		if (regs[i].reg == LC898111A_REG_READY) {
			ret = lc898111a_wait_ready(client);
			if (ret)
				return ret;
			continue;
		}
		ret = lc898111a_write_u8(client, regs[i].reg, regs[i].val);
		if (ret)
			return ret;
	}

	return 0;
}

static int eos_ois_load_firmware(struct eos_lc898111a *ois)
{
	struct device *dev = &ois->client->dev;
	const struct firmware *fw;
	u8 r520 = 0, r524 = 0, r580 = 0, r582 = 0;
	int ret;

	if (ois->fw_loaded)
		return 0;

	lc898111a_read_u8(ois->client, LC898111A_REG_MODE, &r520);
	lc898111a_read_u8(ois->client, LC898111A_REG_READY, &r524);
	lc898111a_read_u8(ois->client, LC898111A_REG_CAP, &r580);
	lc898111a_read_u8(ois->client, LC898111A_REG_UPLOAD_STAT, &r582);
	dev_info(dev, "OIS pre-upload: 0520=%#x 0524=%#x 0580=%#x 0582=%#x\n",
		 r520, r524, r580, r582);

	ret = request_firmware(&fw, EOS_LC898111A_FW_NAME, dev);
	if (ret) {
		dev_err(dev, "Failed to load %s: %d\n", EOS_LC898111A_FW_NAME, ret);
		return ret;
	}

	if (fw->size != EOS_LC898111A_FW_SIZE) {
		dev_err(dev, "Invalid OIS fw size %zu (expected %u)\n",
			fw->size, EOS_LC898111A_FW_SIZE);
		release_firmware(fw);
		return -EINVAL;
	}

	/* Step 1: Upload 8192 B firmware via 0x0584, commit 0x0581 = 0x04 (0x4127c2) */
	ret = lc898111a_upload_ram(ois, fw->data, fw->size, 0, NULL, 0, 0);
	release_firmware(fw);
	if (ret)
		return ret;
	dev_info(dev, "OIS RAM upload (8192 B) committed cleanly\n");

	/* Step 2: Poll 0x0524 != 0 after DSP boot (qccamsensor8960.asm 0x4127c8) */
	ret = lc898111a_wait_ready(ois->client);
	if (ret) {
		dev_err(dev, "OIS ready timeout right after RAM boot\n");
		return ret;
	}
	dev_info(dev, "OIS DSP booted and ready (0x0524 != 0)\n");

	/* Step 3 & 4: Enable OIS servo (0x0520 = 0x01) + poll 0x0524 (0x4127ce..0x4127ea) */
	ret = lc898111a_write_u8(ois->client, LC898111A_REG_MODE, 0x01);
	if (ret)
		return ret;
	ret = lc898111a_wait_ready(ois->client);
	if (ret) {
		dev_err(dev, "OIS ready timeout after 0x0520=0x01\n");
		return ret;
	}
	dev_info(dev, "OIS servo enabled (0x0520=0x01 ready)\n");

	/* Step 5: Apply post-boot OIS ball-bearing init table (Block 0x0018, 0x4127f8) */
	ret = lc898111a_apply_reg_list(ois->client, eos_lc898111a_mode_0x0018,
				       ARRAY_SIZE(eos_lc898111a_mode_0x0018));
	if (ret) {
		dev_err(dev, "OIS mode_0x0018 init table failed: %d\n", ret);
		return ret;
	}

	ois->fw_loaded = true;
	dev_info(dev, "OIS firmware + ball-bearing init complete!\n");
	return 0;
}

static int eos_ois_set_mode(struct eos_lc898111a *ois, enum eos_ois_mode mode)
{
	int ret;

	if (mode != EOS_OIS_MODE_OFF) {
		ret = eos_ois_load_firmware(ois);
		if (ret)
			return ret;
	}

	switch (mode) {
	case EOS_OIS_MODE_OFF:
		ret = lc898111a_write_u8(ois->client, LC898111A_REG_MODE, 0x00);
		break;
	case EOS_OIS_MODE_CENTER:
		ret = lc898111a_apply_reg_list(ois->client, eos_lc898111a_mode_0x0014,
					       ARRAY_SIZE(eos_lc898111a_mode_0x0014));
		break;
	case EOS_OIS_MODE_STILL:
		ret = lc898111a_apply_reg_list(ois->client, eos_lc898111a_mode_0x0015,
					       ARRAY_SIZE(eos_lc898111a_mode_0x0015));
		break;
	case EOS_OIS_MODE_VIDEO:
		ret = lc898111a_apply_reg_list(ois->client, eos_lc898111a_mode_0x0016,
					       ARRAY_SIZE(eos_lc898111a_mode_0x0016));
		break;
	case EOS_OIS_MODE_STILL_ALT:
		ret = lc898111a_apply_reg_list(ois->client, eos_lc898111a_mode_0x0017,
					       ARRAY_SIZE(eos_lc898111a_mode_0x0017));
		break;
	case EOS_OIS_MODE_LOW_POWER:
		ret = lc898111a_apply_reg_list(ois->client, eos_lc898111a_mode_0x0019,
					       ARRAY_SIZE(eos_lc898111a_mode_0x0019));
		break;
	default:
		return -EINVAL;
	}

	if (!ret)
		ois->mode = mode;
	return ret;
}

static ssize_t ois_mode_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct eos_lc898111a *ois = dev_get_drvdata(dev);
	u8 mode = 0, ready = 0, cap = 0, stat = 0;

	mutex_lock(&ois->lock);
	lc898111a_read_u8(ois->client, LC898111A_REG_MODE, &mode);
	lc898111a_read_u8(ois->client, LC898111A_REG_READY, &ready);
	lc898111a_read_u8(ois->client, LC898111A_REG_CAP, &cap);
	lc898111a_read_u8(ois->client, LC898111A_REG_UPLOAD_STAT, &stat);
	mutex_unlock(&ois->lock);

	return sysfs_emit(buf, "mode=%u fw_loaded=%u reg0520=%#x reg0524=%#x reg0580=%#x reg0582=%#x\n",
			  ois->mode, ois->fw_loaded, mode, ready, cap, stat);
}

static ssize_t ois_mode_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct eos_lc898111a *ois = dev_get_drvdata(dev);
	unsigned int val;
	int ret;

	ret = kstrtouint(buf, 0, &val);
	if (ret || val > EOS_OIS_MODE_LOW_POWER)
		return -EINVAL;

	mutex_lock(&ois->lock);
	ret = eos_ois_set_mode(ois, val);
	mutex_unlock(&ois->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(ois_mode);

#if IS_ENABLED(CONFIG_VIDEO_DEV)
static int eos_ois_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct eos_lc898111a *ois = container_of(ctrl->handler,
						 struct eos_lc898111a, ctrls);
	int ret;

	mutex_lock(&ois->lock);
	switch (ctrl->id) {
	case V4L2_CID_IMAGE_STABILIZATION:
		ret = eos_ois_set_mode(ois, ctrl->val ? EOS_OIS_MODE_STILL
						      : EOS_OIS_MODE_CENTER);
		break;
	default:
		ret = -EINVAL;
	}
	mutex_unlock(&ois->lock);
	return ret;
}

static const struct v4l2_ctrl_ops eos_ois_ctrl_ops = {
	.s_ctrl = eos_ois_s_ctrl,
};

static const struct v4l2_subdev_ops eos_ois_subdev_ops = {};
#endif

static int eos_lc898111a_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct eos_lc898111a *ois;
	int ret;

	ois = devm_kzalloc(dev, sizeof(*ois), GFP_KERNEL);
	if (!ois)
		return -ENOMEM;

	ois->client = client;
	mutex_init(&ois->lock);
	dev_set_drvdata(dev, ois);

#if IS_ENABLED(CONFIG_VIDEO_DEV)
	v4l2_i2c_subdev_init(&ois->sd, client, &eos_ois_subdev_ops);
	v4l2_ctrl_handler_init(&ois->ctrls, 1);
	v4l2_ctrl_new_std(&ois->ctrls, &eos_ois_ctrl_ops,
			  V4L2_CID_IMAGE_STABILIZATION, 0, 1, 1, 0);
	ois->sd.ctrl_handler = &ois->ctrls;
	if (ois->ctrls.error) {
		ret = ois->ctrls.error;
		v4l2_ctrl_handler_free(&ois->ctrls);
		return ret;
	}

	ois->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	ois->sd.entity.function = MEDIA_ENT_F_LENS;
	ret = v4l2_async_register_subdev(&ois->sd);
	if (ret) {
		v4l2_ctrl_handler_free(&ois->ctrls);
		return ret;
	}
#endif

	ret = device_create_file(dev, &dev_attr_ois_mode);
	if (ret)
		return ret;

	dev_info(dev, "Nokia Lumia 1020 LC898111A Ball-Bearing OIS ready\n");
	return 0;
}

static void eos_lc898111a_remove(struct i2c_client *client)
{
	struct eos_lc898111a *ois = dev_get_drvdata(&client->dev);

	device_remove_file(&client->dev, &dev_attr_ois_mode);
#if IS_ENABLED(CONFIG_VIDEO_DEV)
	v4l2_async_unregister_subdev(&ois->sd);
	v4l2_ctrl_handler_free(&ois->ctrls);
#endif
	(void)ois;
}

static const struct i2c_device_id eos_lc898111a_id[] = {
	{ "lc898111a-nokia-eos" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, eos_lc898111a_id);

static const struct of_device_id eos_lc898111a_of_match[] = {
	{ .compatible = "onnn,lc898111a-nokia-eos" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, eos_lc898111a_of_match);

static struct i2c_driver eos_lc898111a_i2c_driver = {
	.driver = {
		.name = "ois-nokia-eos-lc898111a",
		.of_match_table = eos_lc898111a_of_match,
	},
	.probe = eos_lc898111a_probe,
	.remove = eos_lc898111a_remove,
	.id_table = eos_lc898111a_id,
};
module_i2c_driver(eos_lc898111a_i2c_driver);

MODULE_AUTHOR("Nokia Lumia 1020 Linux Porting Project");
MODULE_DESCRIPTION("ON Semi LC898111A Ball-Bearing OIS driver for Nokia Lumia 1020");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(EOS_LC898111A_FW_NAME);
