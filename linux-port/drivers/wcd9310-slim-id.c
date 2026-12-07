// SPDX-License-Identifier: GPL-2.0-only
/* WCD9310 power-up and identification on the SLIMbus generic device. */

#include <linux/clk.h>
#include <linux/clk/clk-conf.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/slimbus.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#define WCD9310_CHIP_ID		0x804
#define WCD9310_CHIP_VERSION	0x808

static int wcd9310_power_on(struct slim_device *codec)
{
	static const char * const supplies[] = {
		"vdd-io", "vdd-analog", "vdd-digital",
	};
	struct device *dev = &codec->dev;
	struct gpio_desc *reset;
	struct clk *mclk;
	int ret;

	ret = devm_regulator_bulk_get_enable(dev, ARRAY_SIZE(supplies), supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to enable codec supplies\n");

	ret = of_clk_set_defaults(dev->of_node, false);
	if (ret)
		return dev_err_probe(dev, ret, "failed to set codec MCLK rate\n");

	mclk = devm_clk_get_enabled(dev, "mclk");
	if (IS_ERR(mclk))
		return dev_err_probe(dev, PTR_ERR(mclk), "failed to enable codec MCLK\n");

	reset = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(reset))
		return dev_err_probe(dev, PTR_ERR(reset), "failed to get codec reset\n");

	if (!slim_get_logical_addr(codec))
		return 0;

	ret = gpiod_direction_output(reset, 1);
	if (ret)
		return ret;
	msleep(20);
	gpiod_set_value_cansleep(reset, 0);

	ret = read_poll_timeout(slim_get_logical_addr, ret, !ret,
				5000, 200000, false, codec);
	if (ret)
		return dev_err_probe(dev, -EPROBE_DEFER, "codec has not reported present\n");

	return 0;
}

static int wcd9310_identify(struct slim_device *codec)
{
	u8 id[4];
	int version, ret;

	if (codec->dev.of_node) {
		ret = wcd9310_power_on(codec);
		if (ret)
			return ret;
	}

	ret = slim_read(codec, WCD9310_CHIP_ID, sizeof(id), id);
	if (ret)
		return dev_err_probe(&codec->dev, ret, "failed to read chip ID\n");

	version = slim_readb(codec, WCD9310_CHIP_VERSION);
	if (version < 0)
		return dev_err_probe(&codec->dev, version, "failed to read chip version\n");

	dev_info(&codec->dev, "WCD9310 ID %4ph, revision %u, logical address 0x%02x\n",
		 id, version & 0x1f, codec->laddr);

	return 0;
}

#if IS_REACHABLE(CONFIG_SND_SOC)

#define WCD9310_REG_BASE		0x800
#define WCD9310_CDC_CTL			0x080
#define WCD9310_LEAKAGE_CTL		0x088
#define WCD9310_BIAS_CENTRAL_BG_CTL	0x101
#define WCD9310_CLK_BUFF_EN1		0x108
#define WCD9310_CLK_BUFF_EN2		0x109
#define WCD9310_LDO_H_MODE_1		0x110
#define WCD9310_MICB_CFILT_1_CTL		0x128
#define WCD9310_MICB_CFILT_1_VAL		0x129
#define WCD9310_MICB_1_CTL		0x12b
#define WCD9310_CDC_TX1_VOL_CTL_CFG	0x222
#define WCD9310_CDC_TX1_MUX_CTL		0x223
#define WCD9310_CDC_TX1_CLK_FS_CTL	0x224
#define WCD9310_CDC_TX1_DMIC_CTL		0x225
#define WCD9310_CDC_CLK_TX_RESET_B1_CTL	0x302
#define WCD9310_CDC_CLK_DMIC_CTL		0x304
#define WCD9310_CDC_CLK_TX_CLK_EN_B1_CTL	0x308
#define WCD9310_CDC_CLK_MCLK_CTL		0x30f
#define WCD9310_CDC_CONN_TX_B1_CTL	0x393
#define WCD9310_CDC_CONN_TX_SB_B1_CTL	0x3a3

#define WCD9310_PGD_TX1_CFG		0x040
#define WCD9310_PGD_TX1_CHANNELS_LO	0x100
#define WCD9310_PGD_TX1_CHANNELS_HI	0x101

struct wcd9310_reg_setting {
	u16 reg;
	u8 mask;
	u8 value;
	u16 settle_us;
};

/* DMIC_D0 uses DEC1 and SLIM TX1. The 2.35 V LDO_H supplies a 1.8 V MICBIAS1. */
static const struct wcd9310_reg_setting wcd9310_dmic1_settings[] = {
	{ WCD9310_LEAKAGE_CTL, 0xff, 0x04 },
	{ WCD9310_CDC_CTL, 0xff, 0x00, 5000 },
	{ WCD9310_CDC_CTL, 0xff, 0x03 },
	{ WCD9310_LEAKAGE_CTL, 0xff, 0x03 },
	{ WCD9310_BIAS_CENTRAL_BG_CTL, 0x85, 0x85, 1000 },
	{ WCD9310_BIAS_CENTRAL_BG_CTL, 0x80, 0x00 },
	{ WCD9310_CLK_BUFF_EN1, 0x0d, 0x05 },
	{ WCD9310_CLK_BUFF_EN2, 0x06, 0x04 },
	{ WCD9310_CDC_CLK_MCLK_CTL, 0x01, 0x01 },
	{ WCD9310_LDO_H_MODE_1, 0x8c, 0x84, 1000 },
	{ WCD9310_MICB_CFILT_1_VAL, 0xfc, 0x80 },
	{ WCD9310_MICB_CFILT_1_CTL, 0xc0, 0x80 },
	{ WCD9310_MICB_1_CTL, 0xff, 0x9a, 20000 },
	{ WCD9310_CDC_CLK_DMIC_CTL, 0x2b, 0x2b },
	{ WCD9310_CDC_TX1_DMIC_CTL, 0x01, 0x01 },
	{ WCD9310_CDC_CONN_TX_B1_CTL, 0x03, 0x01 },
	{ WCD9310_CDC_CONN_TX_SB_B1_CTL, 0x3f, 0x28 },
	{ WCD9310_CDC_TX1_VOL_CTL_CFG, 0x01, 0x01 },
	{ WCD9310_CDC_CLK_TX_RESET_B1_CTL, 0x01, 0x01 },
	{ WCD9310_CDC_CLK_TX_RESET_B1_CTL, 0x01, 0x00 },
	{ WCD9310_CDC_TX1_CLK_FS_CTL, 0x07, 0x03 },
	{ WCD9310_CDC_TX1_MUX_CTL, 0x39, 0x11 }, /* Digital DEC1 input, 150 Hz HPF. */
	{ WCD9310_CDC_CLK_TX_CLK_EN_B1_CTL, 0x01, 0x01 },
	{ WCD9310_CDC_TX1_VOL_CTL_CFG, 0x01, 0x00 },
};

static const struct wcd9310_reg_setting wcd9310_tx1_settings[] = {
	{ WCD9310_PGD_TX1_CHANNELS_LO, 0xff, 0x01 },
	{ WCD9310_PGD_TX1_CHANNELS_HI, 0xff, 0x00 },
	{ WCD9310_PGD_TX1_CFG, 0xff, 0x05 },
};

struct wcd9310_capture {
	struct slim_device *codec;
	struct slim_device *interface;
	bool controller_active;
	u8 saved_codec[ARRAY_SIZE(wcd9310_dmic1_settings)];
	u8 saved_interface[ARRAY_SIZE(wcd9310_tx1_settings)];
	size_t codec_settings;
	size_t interface_settings;
};

static int wcd9310_apply_settings(struct slim_device *dev,
				 const struct wcd9310_reg_setting *settings,
				 size_t count, u8 *saved, size_t *applied)
{
	for (size_t i = 0; i < count; i++) {
		const struct wcd9310_reg_setting *setting = &settings[i];
		unsigned int reg = WCD9310_REG_BASE + setting->reg;
		int previous, ret;

		previous = slim_readb(dev, reg);
		if (previous < 0)
			return dev_err_probe(&dev->dev, previous, "read register %#x\n", reg);
		saved[i] = previous;
		(*applied)++;
		ret = slim_writeb(dev, reg, (previous & ~setting->mask) | setting->value);
		if (ret)
			return dev_err_probe(&dev->dev, ret, "write register %#x\n", reg);
		if (setting->settle_us)
			fsleep(setting->settle_us);
	}
	return 0;
}

static void wcd9310_restore_settings(struct slim_device *dev,
				     const struct wcd9310_reg_setting *settings,
				     const u8 *saved, size_t *applied)
{
	while (*applied) {
		size_t i = --(*applied);
		unsigned int reg = WCD9310_REG_BASE + settings[i].reg;
		int ret = slim_writeb(dev, reg, saved[i]);

		if (ret)
			dev_warn(&dev->dev, "restore register %#x failed: %d\n", reg, ret);
	}
}

static void wcd9310_stop_capture(struct wcd9310_capture *capture)
{
	struct device *controller = capture->codec->dev.parent;

	wcd9310_restore_settings(capture->interface, wcd9310_tx1_settings,
				 capture->saved_interface, &capture->interface_settings);
	wcd9310_restore_settings(capture->codec, wcd9310_dmic1_settings,
				 capture->saved_codec, &capture->codec_settings);
	if (capture->controller_active) {
		capture->controller_active = false;
		pm_runtime_mark_last_busy(controller);
		pm_runtime_put_autosuspend(controller);
	}
}

static int wcd9310_capture_params(struct snd_pcm_substream *substream,
				  struct snd_pcm_hw_params *params, struct snd_soc_dai *dai)
{
	struct wcd9310_capture *capture = dev_get_drvdata(dai->dev);
	struct slim_device *codec = capture->codec;
	struct device *controller = codec->dev.parent;
	int ret;

	if (params_rate(params) != 48000 || params_width(params) != 16 ||
	    params_channels(params) != 1)
		return -EINVAL;
	if (capture->controller_active)
		return -EBUSY;

	ret = pm_runtime_resume_and_get(controller);
	if (ret < 0)
		return ret;
	capture->controller_active = true;
	ret = slim_get_logical_addr(capture->interface);
	if (ret)
		goto err;
	ret = wcd9310_apply_settings(codec, wcd9310_dmic1_settings,
				     ARRAY_SIZE(wcd9310_dmic1_settings), capture->saved_codec,
				     &capture->codec_settings);
	if (ret)
		goto err;
	ret = wcd9310_apply_settings(capture->interface, wcd9310_tx1_settings,
				     ARRAY_SIZE(wcd9310_tx1_settings), capture->saved_interface,
				     &capture->interface_settings);
	if (ret)
		goto err;
	/* LPASS requests the source, sink and data channel from the manager. */
	return 0;

err:
	wcd9310_stop_capture(capture);
	return dev_err_probe(dai->dev, ret, "could not start WCD9310 capture\n");
}

static int wcd9310_capture_free(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	wcd9310_stop_capture(dev_get_drvdata(dai->dev));
	return 0;
}

static const struct snd_soc_dai_ops wcd9310_capture_ops = {
	.hw_params = wcd9310_capture_params,
	.hw_free = wcd9310_capture_free,
};

static struct snd_soc_dai_driver wcd9310_capture_dai = {
	.name = "wcd9310-tx1",
	.capture = {
		.stream_name = "Tabla Capture",
		.channels_min = 1,
		.channels_max = 1,
		.rates = SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
	},
	.ops = &wcd9310_capture_ops,
};

static const struct snd_soc_component_driver wcd9310_component = {
	.name = "wcd9310",
};

static void wcd9310_put_interface(void *data)
{
	put_device(data);
}

static int wcd9310_match_interface(struct device *dev, void *data)
{
	const struct slim_eaddr *addr = data;
	struct slim_device *candidate = to_slim_device(dev);

	return dev->bus == &slimbus_bus && candidate->e_addr.manf_id == addr->manf_id &&
	       candidate->e_addr.prod_code == addr->prod_code &&
	       candidate->e_addr.instance == addr->instance && !candidate->e_addr.dev_index;
}

static int wcd9310_register_capture(struct slim_device *codec)
{
	struct device *dev = &codec->dev;
	struct wcd9310_capture *capture;
	struct device *interface;
	int ret;

	if (!of_property_present(dev->of_node, "#sound-dai-cells"))
		return 0;
	capture = devm_kzalloc(dev, sizeof(*capture), GFP_KERNEL);
	if (!capture)
		return -ENOMEM;
	interface = device_find_child(dev->parent, &codec->e_addr, wcd9310_match_interface);
	if (!interface)
		return dev_err_probe(dev, -EPROBE_DEFER, "codec interface has not reported present\n");
	capture->codec = codec;
	capture->interface = to_slim_device(interface);
	ret = devm_add_action_or_reset(dev, wcd9310_put_interface, interface);
	if (ret)
		return ret;
	if (slim_get_logical_addr(capture->interface))
		return dev_err_probe(dev, -EPROBE_DEFER, "codec interface has not reported present\n");
	slim_set_devicedata(codec, capture);
	return devm_snd_soc_register_component(dev, &wcd9310_component, &wcd9310_capture_dai, 1);
}

#else
static int wcd9310_register_capture(struct slim_device *codec)
{
	return 0;
}
#endif

static int wcd9310_id_probe(struct slim_device *codec)
{
	struct device *controller = codec->dev.parent;
	int ret;

	ret = pm_runtime_resume_and_get(controller);
	if (ret)
		return ret;

	ret = wcd9310_identify(codec);
	if (!ret)
		ret = wcd9310_register_capture(codec);
	pm_runtime_mark_last_busy(controller);
	pm_runtime_put_autosuspend(controller);

	return ret;
}

static const struct slim_device_id wcd9310_id_table[] = {
	{ .manf_id = 0x217, .prod_code = 0x10, .dev_index = 1 },
	{ .manf_id = 0x217, .prod_code = 0x60, .dev_index = 1 },
	{ }
};
MODULE_DEVICE_TABLE(slim, wcd9310_id_table);

static struct slim_driver wcd9310_id_driver = {
	.driver.name = "wcd9310-slim-id",
	.probe = wcd9310_id_probe,
	.id_table = wcd9310_id_table,
};
module_slim_driver(wcd9310_id_driver);

MODULE_DESCRIPTION("Qualcomm WCD9310 SLIMbus identification");
MODULE_LICENSE("GPL");
