// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nokia Lumia 1020 (RM-875 / eos) Samsung "Tanya" (0x00FE00C2) AMOLED DSI Panel
 *
 * Reverse-engineered directly from official RM-875 Windows Phone 8.1 firmware
 * and live UEFI hardware register probing (MIPI DSI Command Mode, 4-lane, RGB888):
 *   - oempanel.sys: SUB_0x00411004 (TBB switch idx 18 -> 0x40d288),
 *                   SUB_0x0040d288 (Tanya 0xC2 init sequence),
 *                   SUB_0x0040b8c0 (TBH 0x40bf94 properties: 768x1280, 58x97mm,
 *                                   sleep_out=120ms, TE=1),
 *                   SUB_0x004114f4 (brightness WRDISBV 0x51 3x latch for 0xC2),
 *                   SUB_0x004112b4 (display off + sleep in 120ms)
 *   - PLAT panel-pcfg.xml: 768x1280@60Hz, 59.71 MHz, 4-lane MIPI DSI, 24bpp
 *   - Live RM-875 DSI0/MDP4 dump: CMD_MODE_EN=1, VIDEO_MODE_EN=0,
 *                                 STREAM0_CTRL=0x09010039, STREAM0_TOTAL=0x05000300
 *   - DSDT/PEP0 DISP & GPU0: SMPS4 (1.8V), LVS4 (1.8V), SMPS8 (2.2V),
 *                            LDO23 (1.8V), LDO2 (1.2V), PM8921 GPIO 43 reset,
 *                            TLMM GPIO 0 MDP_VSYNC_P (TE)
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <video/mipi_display.h>

#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

struct nokia_tanya {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct regulator_bulk_data supplies[3];
	struct gpio_desc *reset_gpio;
	u8 panel_rev;
	bool prepared;
	int last_ctrl;
};

static inline struct nokia_tanya *to_nokia_tanya(struct drm_panel *panel)
{
	return container_of(panel, struct nokia_tanya, panel);
}

static int nokia_tanya_set_brightness_hw(struct nokia_tanya *ctx, u8 brightness)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	u8 ctrl = brightness ? 0x20 : 0x00;
	int ret, i;

	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	if (ctx->last_ctrl != ctrl) {
		ret = mipi_dsi_dcs_write(dsi, MIPI_DCS_WRITE_CONTROL_DISPLAY, &ctrl, 1);
		if (ret < 0)
			return ret;
		ctx->last_ctrl = ctrl;
	}

	/*
	 * Samsung Tanya (0xC2) quirk from oempanel.sys SUB_0x004114f4 (0x41195c..0x411a12):
	 * Send WRDISBV (0x51) three times consecutively to guarantee brightness latch.
	 */
	for (i = 0; i < 3; i++) {
		ret = mipi_dsi_dcs_write(dsi, MIPI_DCS_SET_DISPLAY_BRIGHTNESS,
					 &brightness, 1);
		if (ret < 0)
			return ret;
	}

	return 0;
}

static int nokia_tanya_reset(struct nokia_tanya *ctx)
{
	if (!ctx->reset_gpio)
		return 0;

	/* Assert reset (active low), release, wait before Exit Sleep */
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(10000, 12000);
	return 0;
}

static int nokia_tanya_on(struct nokia_tanya *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	u8 init_bl = 204;
	int ret;

	/*
	 * Step 1: Exit Sleep Mode in LP mode + 120 ms delay
	 * (oempanel.sys 0x40d30a, [panel+0x2e] = 120 ms from 0x40bfd2)
	 */
	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	ret = mipi_dsi_dcs_exit_sleep_mode(dsi);
	if (ret < 0) {
		dev_err(dev, "Failed to exit sleep mode: %d\n", ret);
		return ret;
	}
	msleep(120);

	/* Switch to HS for subsequent configuration commands */
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	/* Step 2: MADCTL = 0x00, RGB888 pixel format, 768x1280 GRAM window */
	ret = mipi_dsi_dcs_write(dsi, MIPI_DCS_SET_ADDRESS_MODE,
				 (u8[]){ 0x00 }, 1);
	if (ret < 0)
		return ret;

	ret = mipi_dsi_dcs_set_pixel_format(dsi, MIPI_DCS_PIXEL_FMT_24BIT);
	if (ret < 0)
		return ret;

	ret = mipi_dsi_dcs_set_column_address(dsi, 0, 767);
	if (ret < 0)
		return ret;

	ret = mipi_dsi_dcs_set_page_address(dsi, 0, 1279);
	if (ret < 0)
		return ret;

	/*
	 * Step 3: Samsung Tanya-specific register 0xE3 (oempanel.sys 0x40d634)
	 * Verified bytes at VA 0x0042068c: e3 00 10 9c 00
	 */
	ret = mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xe3, 0x00, 0x10, 0x9c, 0x00 }, 5);
	if (ret < 0)
		return ret;

	/*
	 * Step 4: Early Tanya revision <= 0x84 Samsung Level-2/3 patch
	 * (oempanel.sys 0x40d7da..0x40daf0)
	 */
	if (ctx->panel_rev && ctx->panel_rev <= 0x84) {
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xf0, 0x5a, 0x5a }, 3);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xf1, 0x5a, 0x5a }, 3);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xb0, 0x03 }, 2);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xbb, 0x02 }, 2);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xb0, 0x01 }, 2);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xc2, 0x00 }, 2);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xb0, 0x0d }, 2);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xbb, 0x10, 0x10 }, 3);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xf0, 0xa5, 0xa5 }, 3);
		mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0xf1, 0xa5, 0xa5 }, 3);
	}

	/* Step 5: Enable Tearing Effect output, V-blanking only (0x40dbb4) */
	ret = mipi_dsi_dcs_set_tear_on(dsi, MIPI_DSI_DCS_TEAR_MODE_VBLANK);
	if (ret < 0)
		return ret;

	/* Step 6: Enter Normal Display Mode (0x40dc30: DCS 0x13) */
	ret = mipi_dsi_dcs_write(dsi, MIPI_DCS_ENTER_NORMAL_MODE, NULL, 0);
	if (ret < 0)
		return ret;

	/*
	 * Step 7: Initial brightness & control display (SUB_0x004114f4)
	 * WRCABC (0x55) = 0x00 (ACL off), WRCTRLD (0x53) = 0x20, 3x WRDISBV (0x51)
	 */
	ret = mipi_dsi_dcs_write(dsi, MIPI_DCS_WRITE_POWER_SAVE, (u8[]){ 0x00 }, 1);
	if (ret < 0)
		return ret;

	if (ctx->panel.backlight)
		init_bl = ctx->panel.backlight->props.brightness;
	ret = nokia_tanya_set_brightness_hw(ctx, init_bl);
	if (ret < 0)
		return ret;

	/* Step 8: Display On (oempanel.sys 0x411258: DCS 0x29) */
	ret = mipi_dsi_dcs_set_display_on(dsi);
	if (ret < 0) {
		dev_err(dev, "Failed to set display on: %d\n", ret);
		return ret;
	}

	return 0;
}

static int nokia_tanya_off(struct nokia_tanya *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	int ret;

	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	/*
	 * Exact sleep-off sequence from oempanel.sys SUB_0x004112b4:
	 *   0x53 0x00 -> 0x51 0x00 -> 0x28 -> 0x38 -> 0x13 -> 0x10 (+120ms)
	 */
	mipi_dsi_dcs_write(dsi, MIPI_DCS_WRITE_CONTROL_DISPLAY, (u8[]){ 0x00 }, 1);
	mipi_dsi_dcs_write(dsi, MIPI_DCS_SET_DISPLAY_BRIGHTNESS, (u8[]){ 0x00 }, 1);

	ret = mipi_dsi_dcs_set_display_off(dsi);
	if (ret < 0)
		return ret;

	mipi_dsi_dcs_write(dsi, MIPI_DCS_EXIT_IDLE_MODE, NULL, 0);
	mipi_dsi_dcs_write(dsi, MIPI_DCS_ENTER_NORMAL_MODE, NULL, 0);

	ret = mipi_dsi_dcs_enter_sleep_mode(dsi);
	if (ret < 0)
		return ret;

	msleep(120);
	return 0;
}

static int nokia_tanya_prepare(struct drm_panel *panel)
{
	struct nokia_tanya *ctx = to_nokia_tanya(panel);
	int ret;

	if (ctx->prepared)
		return 0;

	ret = regulator_bulk_enable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	if (ret < 0)
		return ret;

	nokia_tanya_reset(ctx);

	ret = nokia_tanya_on(ctx);
	if (ret < 0) {
		regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
		return ret;
	}

	ctx->prepared = true;
	return 0;
}

static int nokia_tanya_unprepare(struct drm_panel *panel)
{
	struct nokia_tanya *ctx = to_nokia_tanya(panel);

	if (!ctx->prepared)
		return 0;

	ctx->prepared = false;
	ctx->last_ctrl = -1;

	nokia_tanya_off(ctx);

	if (ctx->reset_gpio)
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);

	regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	return 0;
}

/*
 * Exact timing parameters from RM-875 PLAT panel-pcfg.xml ("Tanya"):
 *   Pixel clock : 59,710 kHz
 *   Horizontal  : 768 active, HFP=26, HSA=26, HBP=26 (total = 846)
 *   Vertical    : 1280 active, VFP=2, VSA=2, VBP=2 (total = 1286)
 *   Physical    : 58 mm x 97 mm (oempanel.sys 0x40bfa0/0x40bfb0)
 */
static const struct drm_display_mode nokia_tanya_mode = {
	.clock = 59710,
	.hdisplay = 768,
	.hsync_start = 768 + 26,
	.hsync_end = 768 + 26 + 26,
	.htotal = 768 + 26 + 26 + 26,
	.vdisplay = 1280,
	.vsync_start = 1280 + 2,
	.vsync_end = 1280 + 2 + 2,
	.vtotal = 1280 + 2 + 2 + 2,
	.width_mm = 58,
	.height_mm = 97,
};

static int nokia_tanya_get_modes(struct drm_panel *panel,
				 struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &nokia_tanya_mode);
	if (!mode)
		return -ENOMEM;

	drm_mode_set_name(mode);
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;
	drm_mode_probed_add(connector, mode);

	return 1;
}

static const struct drm_panel_funcs nokia_tanya_panel_funcs = {
	.prepare = nokia_tanya_prepare,
	.unprepare = nokia_tanya_unprepare,
	.get_modes = nokia_tanya_get_modes,
};

static int nokia_tanya_bl_update_status(struct backlight_device *bl)
{
	struct nokia_tanya *ctx = bl_get_data(bl);

	if (!ctx->prepared)
		return 0;

	return nokia_tanya_set_brightness_hw(ctx, backlight_get_brightness(bl));
}

static const struct backlight_ops nokia_tanya_bl_ops = {
	.update_status = nokia_tanya_bl_update_status,
};

static int nokia_tanya_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct nokia_tanya *ctx;
	struct backlight_properties bl_props = {
		.type = BACKLIGHT_RAW,
		.brightness = 204, /* 80% default per panel-pcfg.xml */
		.max_brightness = 255,
	};
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->supplies[0].supply = "vddio"; /* PM8921 SMPS4 / LVS4 (1.8V) */
	ctx->supplies[1].supply = "vci";   /* PM8921 SMPS8 (2.2V) */
	ctx->supplies[2].supply = "vdd";   /* PM8921 LDO23 (1.8V) */
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ctx->supplies), ctx->supplies);
	if (ret < 0)
		return dev_err_probe(dev, ret, "Failed to get regulators\n");

	/* Keep current state on probe so UEFI framebuffer remains lit until modeset */
	ctx->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "Failed to get reset-gpios\n");

	ctx->dsi = dsi;
	ctx->last_ctrl = -1;
	mipi_dsi_set_drvdata(dsi, ctx);

	/*
	 * Samsung Tanya on Nokia Lumia 1020 runs in MIPI DSI Command Mode
	 * (proven live on RM-875 silicon: DSI0 CTRL=0x1F5, CMD_MODE_EN=1, VIDEO_MODE_EN=0).
	 */
	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_NO_EOT_PACKET |
			  MIPI_DSI_CLOCK_NON_CONTINUOUS;

	drm_panel_init(&ctx->panel, dev, &nokia_tanya_panel_funcs,
		       DRM_MODE_CONNECTOR_DSI);
	ctx->panel.prepare_prev_first = true;

	ctx->panel.backlight = devm_backlight_device_register(
		dev, dev_name(dev), dev, ctx, &nokia_tanya_bl_ops, &bl_props);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "Failed to register backlight\n");

	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "Failed to attach DSI host\n");
	}

	return 0;
}

static void nokia_tanya_remove(struct mipi_dsi_device *dsi)
{
	struct nokia_tanya *ctx = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id nokia_tanya_of_match[] = {
	{ .compatible = "nokia,eos-tanya-panel" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, nokia_tanya_of_match);

static struct mipi_dsi_driver nokia_tanya_driver = {
	.probe = nokia_tanya_probe,
	.remove = nokia_tanya_remove,
	.driver = {
		.name = "panel-nokia-eos-tanya",
		.of_match_table = nokia_tanya_of_match,
	},
};
module_mipi_dsi_driver(nokia_tanya_driver);

MODULE_AUTHOR("Nokia Lumia 1020 Linux Porting Project");
MODULE_DESCRIPTION("DRM panel driver for Nokia Lumia 1020 Samsung Tanya AMOLED");
MODULE_LICENSE("GPL");
