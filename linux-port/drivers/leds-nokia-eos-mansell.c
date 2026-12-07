// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nokia Lumia 1020 (RM-875 / eos) "Mansell" Xenon + LED Flash Driver (I2C 0x28)
 *
 * Reverse-engineered 100% from official RM-875 qccamflash8960.sys (L3951..L5595)
 * and qccamplatform8960.sys:
 *   - Bus        : GSBI4 QUP I2C (0x16380000), 400 kHz, 7-bit addr 0x28
 *   - Chip ID    : reg 0x00 & 0x0F == 0x02 (hw_design == 0x12 on EOS)
 *   - Control    : reg 0x04 (0x80=shutdown, 0x40=wake +4ms, 0x00=armed,
 *                            0x04=SW Xenon fire, bit3=TXMASK pin monitor)
 *   - Status/IRQ : reg 0x06 (read-to-clear: bit6=charge ready, bit3=TOF, 0x28=CAR)
 *   - Charger    : reg 0x07 (bit0=single charge, bit1=ready, bit3=CAR auto-refresh)
 *   - ChargeTime : reg 0x09 (units of 20 ms, 0xFF=timeout)
 *   - Video/AF   : reg 0x10 (current 0x05/0x07), reg 0x11 (0x08=ON, 0x00=OFF)
 *   - Trim WA    : if (reg 0x02 & 0x1C) == 0x0C: reg 0x13=0x55, reg 0x84=0x01
 *   - GPIOs      : TLMM GPIO 1 = TXMASK (inverted in Windows driver),
 *                  TLMM GPIO 2 = aux flash GPIO
 *   - Hardware sync: In camera capture, Mansell keeps the HV capacitor charged via
 *                    CAR (reg 0x07 = 0x08) while Galileo2's hardware STROBE pin
 *                    triggers the Xenon tube in exact sync with the mechanical shutter.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/leds.h>
#if IS_ENABLED(CONFIG_LEDS_CLASS_FLASH)
#include <linux/led-class-flash.h>
#endif
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regmap.h>
#if IS_ENABLED(CONFIG_V4L2_FLASH_LED_CLASS)
#include <media/v4l2-flash-led-class.h>
#endif

#define MANSELL_REG_HW_DESIGN		0x00
#define MANSELL_REG_HW_VERSION		0x01
#define MANSELL_REG_XENON_INFO1		0x02
#define MANSELL_REG_XENON_INFO2		0x03
#define MANSELL_REG_CONTROL		0x04
#define MANSELL_REG_INT_STATUS		0x06
#define MANSELL_REG_CHARGER		0x07
#define MANSELL_REG_CHARGE_TIME		0x09
#define MANSELL_REG_HW_INFO1		0x0b
#define MANSELL_REG_HW_INFO2		0x0c
#define MANSELL_REG_LED_CURRENT		0x10
#define MANSELL_REG_LED_ENABLE		0x11
#define MANSELL_REG_TRIM_UNLOCK		0x13
#define MANSELL_REG_XENON_ID1		0x14
#define MANSELL_REG_XENON_ID4		0x17
#define MANSELL_REG_TRIM_CFG		0x84

/* reg 0x00 */
#define MANSELL_DESIGN_MASK		0x0f
#define MANSELL_DESIGN_ID		0x02

/* reg 0x02 */
#define MANSELL_XENON_INFO1_MASK	0x1c
#define MANSELL_XENON_INFO1_TRIM_WA	0x0c

/* reg 0x04 */
#define MANSELL_CTRL_ARMED		0x00
#define MANSELL_CTRL_SW_FIRE		BIT(2)
#define MANSELL_CTRL_TXMASK_STAT	BIT(3)
#define MANSELL_CTRL_WAKE		BIT(6)
#define MANSELL_CTRL_SHUTDOWN		BIT(7)

/* reg 0x06 (read-to-clear) */
#define MANSELL_INT_TOF			BIT(3)
#define MANSELL_INT_CAR_REARM_MASK	0x28
#define MANSELL_INT_CHARGE_READY	BIT(6)

/* reg 0x07 */
#define MANSELL_CHG_STOP		0x00
#define MANSELL_CHG_START_SINGLE	BIT(0)
#define MANSELL_CHG_READY		BIT(1)
#define MANSELL_CHG_CAR_ENABLE		BIT(3)

/* reg 0x10 / 0x11 */
#define MANSELL_LED_CURR_LOW		0x05
#define MANSELL_LED_CURR_NORM		0x07
#define MANSELL_LED_OFF			0x00
#define MANSELL_LED_ON			BIT(3)

/* Charge polling limits from qccamflash8960.asm (280 * 20 ms = 5.6 s) */
#define MANSELL_CHARGE_POLL_MS		20
#define MANSELL_CHARGE_POLL_MAX		280

struct mansell_flash {
	struct i2c_client *client;
	struct regmap *regmap;
	struct mutex lock;
	struct gpio_desc *txmask_gpio;
	struct gpio_desc *aux_gpio;

#if IS_ENABLED(CONFIG_LEDS_CLASS_FLASH)
	struct led_classdev_flash fled_cdev;
#else
	struct led_classdev led_cdev;
#endif
#if IS_ENABLED(CONFIG_V4L2_FLASH_LED_CLASS)
	struct v4l2_flash *v4l2_flash;
#endif

	u8 hw_design;
	u8 hw_version;
	u8 xenon_info1;
	u8 led_current_code;
	bool awake;
	bool car_enabled;
	u32 last_faults;
};

static const struct regmap_config mansell_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x84,
};

#if IS_ENABLED(CONFIG_LEDS_CLASS_FLASH)
static inline struct mansell_flash *flcdev_to_mansell(struct led_classdev_flash *fl)
{
	return container_of(fl, struct mansell_flash, fled_cdev);
}
static inline struct mansell_flash *lcdev_to_mansell(struct led_classdev *lc)
{
	return flcdev_to_mansell(lcdev_to_flcdev(lc));
}
#else
#ifndef LED_FAULT_TIMEOUT
#define LED_FAULT_TIMEOUT BIT(3)
#endif
static inline struct mansell_flash *lcdev_to_mansell(struct led_classdev *lc)
{
	return container_of(lc, struct mansell_flash, led_cdev);
}
#endif

static int mansell_wake(struct mansell_flash *mf)
{
	unsigned int val;
	int ret;

	if (mf->awake)
		return 0;

	/* qccamflash8960.asm: write 0x04 = 0x40, wait 4 ms, write 0x04 = 0x00 */
	ret = regmap_write(mf->regmap, MANSELL_REG_CONTROL, MANSELL_CTRL_WAKE);
	if (ret)
		return ret;
	usleep_range(4000, 5000);

	ret = regmap_write(mf->regmap, MANSELL_REG_CONTROL, MANSELL_CTRL_ARMED);
	if (ret)
		return ret;

	/* Clear any stale interrupt/fault bits */
	regmap_read(mf->regmap, MANSELL_REG_INT_STATUS, &val);

	/* Apply Nokia silicon trim workaround when (xenon_info1 & 0x1C) == 0x0C */
	if ((mf->xenon_info1 & MANSELL_XENON_INFO1_MASK) == MANSELL_XENON_INFO1_TRIM_WA) {
		regmap_write(mf->regmap, MANSELL_REG_TRIM_UNLOCK, 0x55);
		regmap_write(mf->regmap, MANSELL_REG_TRIM_CFG, 0x01);
	}

	mf->awake = true;
	return 0;
}

static int mansell_shutdown(struct mansell_flash *mf)
{
	int ret;

	if (!mf->awake)
		return 0;

	regmap_write(mf->regmap, MANSELL_REG_LED_ENABLE, MANSELL_LED_OFF);
	regmap_write(mf->regmap, MANSELL_REG_CHARGER, MANSELL_CHG_STOP);
	ret = regmap_write(mf->regmap, MANSELL_REG_CONTROL, MANSELL_CTRL_SHUTDOWN);
	mf->awake = false;
	mf->car_enabled = false;
	return ret;
}

static int mansell_charge_xenon(struct mansell_flash *mf, bool enable_car)
{
	unsigned int chg = 0, st = 0, t_units = 0;
	int ret, i;

	ret = mansell_wake(mf);
	if (ret)
		return ret;

	/* Start single HV charge cycle (reg 0x07 = 0x01) */
	ret = regmap_write(mf->regmap, MANSELL_REG_CHARGER, MANSELL_CHG_START_SINGLE);
	if (ret)
		return ret;

	for (i = 0; i < MANSELL_CHARGE_POLL_MAX; i++) {
		msleep(MANSELL_CHARGE_POLL_MS);
		ret = regmap_read(mf->regmap, MANSELL_REG_CHARGER, &chg);
		if (ret)
			return ret;
		if (!(chg & MANSELL_CHG_START_SINGLE))
			break;
	}

	regmap_read(mf->regmap, MANSELL_REG_INT_STATUS, &st);
	regmap_read(mf->regmap, MANSELL_REG_CHARGE_TIME, &t_units);

	if ((st & MANSELL_INT_TOF) || t_units == 0xff || !(chg & MANSELL_CHG_READY)) {
		mf->last_faults |= LED_FAULT_TIMEOUT;
		dev_err(&mf->client->dev,
			"Xenon charge timeout/fault (chg=0x%02x st=0x%02x time=%ums)\n",
			chg, st, t_units * 20);
		return -ETIMEDOUT;
	}

	mf->last_faults = 0;
	dev_info(&mf->client->dev, "Xenon HV capacitor charged in %u ms (chg=%#x st=%#x)\n",
		 t_units * 20, chg, st);

	if (enable_car) {
		ret = regmap_write(mf->regmap, MANSELL_REG_CHARGER,
				   MANSELL_CHG_CAR_ENABLE);
		if (ret)
			return ret;
		mf->car_enabled = true;
	}

	return 0;
}

/* Torch / Video / AF-Assist LED callback */
static int mansell_led_brightness_set(struct led_classdev *led_cdev,
				      enum led_brightness brightness)
{
	struct mansell_flash *mf = lcdev_to_mansell(led_cdev);
	int ret;

	mutex_lock(&mf->lock);
	if (brightness == LED_OFF) {
		ret = regmap_write(mf->regmap, MANSELL_REG_LED_ENABLE, MANSELL_LED_OFF);
		if (!mf->car_enabled)
			mansell_shutdown(mf);
	} else {
		ret = mansell_wake(mf);
		if (!ret)
			ret = regmap_write(mf->regmap, MANSELL_REG_LED_CURRENT,
					   mf->led_current_code);
		if (!ret)
			ret = regmap_write(mf->regmap, MANSELL_REG_LED_ENABLE,
					   MANSELL_LED_ON);
	}
	mutex_unlock(&mf->lock);
	return ret;
}

/* Software Xenon Strobe Trigger (for testing / non-HW-strobe capture) */
static int mansell_do_strobe(struct mansell_flash *mf, bool state)
{
	unsigned int val;
	int ret = 0;

	mutex_lock(&mf->lock);
	if (!state) {
		ret = regmap_write(mf->regmap, MANSELL_REG_CHARGER, MANSELL_CHG_STOP);
		mf->car_enabled = false;
		goto out;
	}

	/* Ensure HV capacitor is charged before firing */
	ret = mansell_charge_xenon(mf, false);
	if (ret)
		goto out;

	/*
	 * Trigger Xenon discharge via reg 0x04 = 0x04 (Mansell_SelftestCameraFlash_Flash
	 * 0x4043ec). Hardware discharges the Xenon tube immediately and then recharges
	 * while bit 2 remains set (up to ~7 s). Wait briefly for discharge, then halt
	 * the automatic recharge unless CAR is requested.
	 */
	ret = regmap_write(mf->regmap, MANSELL_REG_CONTROL, MANSELL_CTRL_SW_FIRE);
	if (ret)
		goto out;

	msleep(50);
	regmap_read(mf->regmap, MANSELL_REG_CONTROL, &val);
	dev_info(&mf->client->dev, "Xenon strobe triggered (ctrl=%#x)\n", val);
	mansell_shutdown(mf);

out:
	mutex_unlock(&mf->lock);
	return ret;
}

#if IS_ENABLED(CONFIG_LEDS_CLASS_FLASH)
static int mansell_strobe_set(struct led_classdev_flash *fled_cdev, bool state)
{
	return mansell_do_strobe(flcdev_to_mansell(fled_cdev), state);
}

static int mansell_strobe_get(struct led_classdev_flash *fled_cdev, bool *state)
{
	struct mansell_flash *mf = flcdev_to_mansell(fled_cdev);
	unsigned int val = 0;
	int ret;

	mutex_lock(&mf->lock);
	ret = regmap_read(mf->regmap, MANSELL_REG_CONTROL, &val);
	mutex_unlock(&mf->lock);

	*state = !!(val & MANSELL_CTRL_SW_FIRE);
	return ret;
}

static int mansell_fault_get(struct led_classdev_flash *fled_cdev, u32 *fault)
{
	struct mansell_flash *mf = flcdev_to_mansell(fled_cdev);
	unsigned int st = 0;

	mutex_lock(&mf->lock);
	if (mf->awake && regmap_read(mf->regmap, MANSELL_REG_INT_STATUS, &st) == 0) {
		if (st & MANSELL_INT_TOF)
			mf->last_faults |= LED_FAULT_TIMEOUT;
	}
	*fault = mf->last_faults;
	mf->last_faults = 0;
	mutex_unlock(&mf->lock);
	return 0;
}

static const struct led_flash_ops mansell_flash_ops = {
	.strobe_set = mansell_strobe_set,
	.strobe_get = mansell_strobe_get,
	.fault_get = mansell_fault_get,
};
#endif

static ssize_t xenon_strobe_store(struct device *dev, struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct mansell_flash *mf = dev_get_drvdata(dev);
	bool fire;
	int ret;

	ret = kstrtobool(buf, &fire);
	if (ret)
		return ret;
	ret = mansell_do_strobe(mf, fire);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(xenon_strobe);

static ssize_t regs_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mansell_flash *mf = dev_get_drvdata(dev);
	unsigned int r[24] = { 0 };
	int i;

	mutex_lock(&mf->lock);
	for (i = 0; i < 24; i++)
		regmap_read(mf->regmap, i, &r[i]);
	mutex_unlock(&mf->lock);

	return sysfs_emit(buf,
			  "design=%#02x ver=%#02x info1=%#02x info2=%#02x ctrl=%#02x int=%#02x chg=%#02x chg_time=%u led_curr=%#02x led_en=%#02x id=%02x%02x%02x%02x\n",
			  r[0], r[1], r[2], r[3], r[4], r[6], r[7], r[9] * 20,
			  r[0x10], r[0x11], r[0x14], r[0x15], r[0x16], r[0x17]);
}
static DEVICE_ATTR_RO(regs);

/* Sysfs helper to arm CAR (Charge Auto-Refresh) for HW-STROBE camera captures */
static ssize_t car_arm_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct mansell_flash *mf = dev_get_drvdata(dev);
	bool enable;
	int ret;

	ret = kstrtobool(buf, &enable);
	if (ret)
		return ret;

	mutex_lock(&mf->lock);
	if (enable)
		ret = mansell_charge_xenon(mf, true);
	else
		ret = mansell_shutdown(mf);
	mutex_unlock(&mf->lock);

	return ret ? ret : count;
}

static ssize_t car_arm_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	struct mansell_flash *mf = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", mf->car_enabled);
}
static DEVICE_ATTR_RW(car_arm);

static int mansell_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct mansell_flash *mf;
	struct led_classdev *led_cdev;
	unsigned int val = 0;
	int ret;

	mf = devm_kzalloc(dev, sizeof(*mf), GFP_KERNEL);
	if (!mf)
		return -ENOMEM;

	mf->client = client;
	mutex_init(&mf->lock);
	i2c_set_clientdata(client, mf);

	mf->regmap = devm_regmap_init_i2c(client, &mansell_regmap_config);
	if (IS_ERR(mf->regmap))
		return PTR_ERR(mf->regmap);

	mf->txmask_gpio = devm_gpiod_get_optional(dev, "txmask", GPIOD_OUT_LOW);
	if (IS_ERR(mf->txmask_gpio))
		return dev_err_probe(dev, PTR_ERR(mf->txmask_gpio),
				     "Failed to get txmask GPIO\n");

	mf->aux_gpio = devm_gpiod_get_optional(dev, "aux", GPIOD_OUT_LOW);
	if (IS_ERR(mf->aux_gpio))
		return dev_err_probe(dev, PTR_ERR(mf->aux_gpio),
				     "Failed to get aux GPIO\n");

	/* Verify Nokia Mansell HW design ID (reg 0x00 & 0x0F == 0x02) */
	ret = regmap_read(mf->regmap, MANSELL_REG_HW_DESIGN, &val);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to read Mansell ID\n");

	if ((val & MANSELL_DESIGN_MASK) != MANSELL_DESIGN_ID) {
		dev_err(dev, "Unexpected Mansell hw_design=0x%02x\n", val);
		return -ENODEV;
	}
	mf->hw_design = val;

	regmap_read(mf->regmap, MANSELL_REG_HW_VERSION, &val);
	mf->hw_version = val;
	regmap_read(mf->regmap, MANSELL_REG_XENON_INFO1, &val);
	mf->xenon_info1 = val;

	/* LED current code per qccamflash8960.asm */
	mf->led_current_code =
		((mf->xenon_info1 & MANSELL_XENON_INFO1_MASK) == MANSELL_XENON_INFO1_TRIM_WA)
		? MANSELL_LED_CURR_LOW : MANSELL_LED_CURR_NORM;

	/* Keep controller in safe shutdown state until needed */
	regmap_write(mf->regmap, MANSELL_REG_CONTROL, MANSELL_CTRL_SHUTDOWN);

#if IS_ENABLED(CONFIG_LEDS_CLASS_FLASH)
	mf->fled_cdev.ops = &mansell_flash_ops;
	led_cdev = &mf->fled_cdev.led_cdev;
	led_cdev->name = "nokia-eos:flash";
	led_cdev->max_brightness = 1;
	led_cdev->brightness_set_blocking = mansell_led_brightness_set;
	led_cdev->flags = LED_DEV_CAP_FLASH;

	ret = devm_led_classdev_flash_register(dev, &mf->fled_cdev);
#else
	led_cdev = &mf->led_cdev;
	led_cdev->name = "nokia-eos:flash";
	led_cdev->max_brightness = 1;
	led_cdev->brightness_set_blocking = mansell_led_brightness_set;

	ret = devm_led_classdev_register(dev, led_cdev);
#endif
	if (ret)
		return dev_err_probe(dev, ret, "Failed to register flash LED\n");

	device_create_file(dev, &dev_attr_car_arm);
	device_create_file(dev, &dev_attr_xenon_strobe);
	device_create_file(dev, &dev_attr_regs);

	dev_info(dev, "Nokia Mansell Xenon+LED flash (design=0x%02x rev=0x%02x info1=0x%02x)\n",
		 mf->hw_design, mf->hw_version, mf->xenon_info1);
	return 0;
}

static void mansell_remove(struct i2c_client *client)
{
	struct mansell_flash *mf = i2c_get_clientdata(client);

	device_remove_file(&client->dev, &dev_attr_regs);
	device_remove_file(&client->dev, &dev_attr_xenon_strobe);
	device_remove_file(&client->dev, &dev_attr_car_arm);
	mutex_lock(&mf->lock);
	mansell_shutdown(mf);
	mutex_unlock(&mf->lock);
}

static const struct i2c_device_id mansell_i2c_id[] = {
	{ "nokia-eos-mansell" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, mansell_i2c_id);

static const struct of_device_id mansell_of_match[] = {
	{ .compatible = "nokia,eos-mansell-flash" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mansell_of_match);

static struct i2c_driver mansell_i2c_driver = {
	.driver = {
		.name = "leds-nokia-eos-mansell",
		.of_match_table = mansell_of_match,
	},
	.probe = mansell_probe,
	.remove = mansell_remove,
	.id_table = mansell_i2c_id,
};
module_i2c_driver(mansell_i2c_driver);

MODULE_AUTHOR("Nokia Lumia 1020 Linux Porting Project");
MODULE_DESCRIPTION("Nokia Lumia 1020 Mansell Xenon & AF-Assist LED Flash Driver");
MODULE_LICENSE("GPL");
