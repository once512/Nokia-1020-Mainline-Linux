// SPDX-License-Identifier: GPL-2.0-only
/*
 * Qualcomm PM8921 Switch-Mode Battery Charger & Power Supply Driver
 *
 * Designed for mainline Linux on MSM8960 / PM8921 devices (Nokia Lumia 1020).
 * Uses the parent PM8921 SSBI regmap and PM8921-XOADC IIO channels for
 * calibrated voltage & temperature telemetry and JEITA safety gating.
 *
 * Hardware safety limits programmed by the bootloader (CHG_VDD_SAFE and
 * CHG_IBAT_SAFE) are treated as read-only upper bounds and never raised.
 */

#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/devm-helpers.h>
#include <linux/errno.h>
#include <linux/iio/consumer.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

/* PM8921 SSBI Charger Registers */
#define PBL_ACCESS1			0x004
#define PBL_ACCESS2			0x005
#define SYS_CONFIG_1			0x006
#define SYS_CONFIG_2			0x007

#define CHG_CNTRL			0x204
#define CHG_IBAT_MAX			0x205
#define CHG_TEST			0x206
#define CHG_IBAT_SAFE			0x210
#define CHG_CNTRL_2			0x212
#define CHG_VBAT_DET			0x213
#define CHG_ITERM			0x215
#define CHG_CNTRL_3			0x216
#define CHG_VIN_MIN			0x217
#define CHG_TWDOG			0x218
#define CHG_TCHG_MAX			0x21B
#define CHG_VDD_MAX			0x220
#define CHG_VDD_SAFE			0x221

/* Bit definitions */
#define ENUM_TIMER_STOP_BIT		BIT(1)
#define PM8921_CHG_IUSB_MASK		GENMASK(4, 2)
#define PM8921_CHG_IUSB_SHIFT		2

#define BOOT_DONE_BIT			BIT(6)

#define CHG_CHARGE_DIS_BIT		BIT(1)
#define VREF_BATT_THERM_FORCE_ON	BIT(7)

#define CHG_BAT_TEMP_DIS_BIT		BIT(2)

#define CHG_FAILED_CLEAR_BIT		BIT(0)
#define ATC_FAILED_CLEAR_BIT		BIT(1)
#define CHG_USB_SUSPEND_BIT		BIT(2)
#define CHG_EN_BIT			BIT(7)

#define PM8921_CHG_WD_MASK		GENMASK(4, 0)

/* CHG_TEST commands */
#define CAPTURE_FSM_STATE_CMD		0xC2
#define READ_BANK_4			0x40
#define READ_BANK_6			0x60
#define READ_BANK_7			0x70

/* Voltage / current scaling */
#define PM8921_CHG_V_MIN_MV		3240
#define PM8921_CHG_V_STEP_MV		20
#define PM8921_CHG_V_10MV_OFFSET	BIT(7)
#define PM8921_CHG_V_MASK		0x7F
#define PM8921_CHG_VDDMAX_MIN_MV	3400
#define PM8921_CHG_VDDMAX_HARD_CAP_MV	4350

#define PM8921_CHG_I_MIN_MA		225
#define PM8921_CHG_I_STEP_MA		50
#define PM8921_CHG_I_MASK		0x3F
#define PM8921_CHG_IBATMAX_MIN_MA	325
#define PM8921_CHG_IBATMAX_HARD_CAP_MA	1500

#define PM8921_CHG_VINMIN_BASE_MV	3800
#define PM8921_CHG_VINMIN_STEP_MV	100
#define PM8921_CHG_VINMIN_MIN_MV	4300
#define PM8921_CHG_VINMIN_MAX_MV	6500
#define PM8921_CHG_VINMIN_MASK		0x1F

/* USB presence & battery thresholds */
#define USB_PRESENT_MIN_UV		4200000
#define BATT_PRESENT_MIN_UV		2500000
#define BATT_OVERVOLTAGE_UV		4450000

/* Software JEITA temperature limits (millidegrees Celsius) */
#define JEITA_COLD_STOP_MC		0
#define JEITA_COLD_RESUME_MC		2000
#define JEITA_HOT_STOP_MC		45000
#define JEITA_HOT_RESUME_MC		42000
#define DIE_HOT_STOP_MC			85000
#define DIE_HOT_RESUME_MC		80000

#define MONITOR_INTERVAL_MS		15000

enum pm8921_chg_fsm_state {
	FSM_STATE_OFF_0			= 0,
	FSM_STATE_ON_CHG_HIGHI_1	= 1,
	FSM_STATE_ATC_2A		= 2,
	FSM_STATE_ON_BAT_3		= 3,
	FSM_STATE_ATC_FAIL_4		= 4,
	FSM_STATE_DELAY_5		= 5,
	FSM_STATE_ON_CHG_AND_BAT_6	= 6,
	FSM_STATE_FAST_CHG_7		= 7,
	FSM_STATE_TRKL_CHG_8		= 8,
	FSM_STATE_CHG_FAIL_9		= 9,
	FSM_STATE_EOC_10		= 10,
	FSM_STATE_ON_CHG_VREGOK_11	= 11,
	FSM_STATE_BATFETDET_START_12	= 12,
	FSM_STATE_ATC_PAUSE_13		= 13,
	FSM_STATE_FAST_CHG_PAUSE_14	= 14,
	FSM_STATE_TRKL_CHG_PAUSE_15	= 15,
	FSM_STATE_BATFETDET_END_16	= 16,
	FSM_STATE_ATC_2B		= 18,
	FSM_STATE_START_BOOT		= 20,
	FSM_STATE_FLCB_VREGOK		= 21,
	FSM_STATE_FLCB			= 22,
};

/* PM8921 coarse IUSB_MAX table (PBL_ACCESS2 bits 4:2 = 0..7) */
static const unsigned int pm8921_iusb_ma_table[8] = {
	100, 500, 700, 850, 900, 1100, 1300, 1500
};

struct ocv_soc_point {
	int uv;
	int soc;
};

/* Piecewise linear OCV -> SOC curve for single-cell HV Li-ion (BV-5XW) */
static const struct ocv_soc_point bv5xw_ocv_table[] = {
	{ 4240000, 100 },
	{ 4180000,  95 },
	{ 4120000,  88 },
	{ 4050000,  78 },
	{ 3970000,  66 },
	{ 3890000,  52 },
	{ 3820000,  38 },
	{ 3770000,  24 },
	{ 3710000,  14 },
	{ 3640000,   7 },
	{ 3550000,   3 },
	{ 3400000,   0 },
};

struct pm8921_charger {
	struct device *dev;
	struct regmap *regmap;
	struct mutex lock;

	struct iio_channel *chan_vbat;
	struct iio_channel *chan_vph_pwr;
	struct iio_channel *chan_usb_vbus;
	struct iio_channel *chan_batt_therm;
	struct iio_channel *chan_die_temp;

	struct power_supply *usb_psy;
	struct power_supply *batt_psy;
	struct delayed_work monitor_work;

	/* Hardware-enforced ceilings read from bootloader state */
	unsigned int hw_vdd_safe_mv;
	unsigned int hw_ibat_safe_ma;

	/* Active target configuration */
	unsigned int vdd_max_mv;
	unsigned int vbat_det_mv;
	unsigned int vin_min_mv;
	unsigned int ibat_max_ma;
	unsigned int iusb_max_ma;

	/* Cached telemetry */
	int vbat_uv;
	int vph_uv;
	int usbin_uv;
	int batt_temp_mc;
	int die_temp_mc;
	int fsm_state;
	int reg_loop;
	bool usb_online;
	bool thermal_paused;
	int health;
};

static const char *pm8921_fsm_name(int state)
{
	switch (state) {
	case FSM_STATE_OFF_0:			return "OFF_0";
	case FSM_STATE_ON_CHG_HIGHI_1:		return "ON_CHG_HIGHI_1";
	case FSM_STATE_ATC_2A:			return "ATC_2A";
	case FSM_STATE_ON_BAT_3:		return "ON_BAT_3";
	case FSM_STATE_ATC_FAIL_4:		return "ATC_FAIL_4";
	case FSM_STATE_DELAY_5:			return "DELAY_5";
	case FSM_STATE_ON_CHG_AND_BAT_6:	return "ON_CHG_AND_BAT_6";
	case FSM_STATE_FAST_CHG_7:		return "FAST_CHG_7";
	case FSM_STATE_TRKL_CHG_8:		return "TRKL_CHG_8";
	case FSM_STATE_CHG_FAIL_9:		return "CHG_FAIL_9";
	case FSM_STATE_EOC_10:			return "EOC_10";
	case FSM_STATE_ON_CHG_VREGOK_11:	return "ON_CHG_VREGOK_11";
	case FSM_STATE_BATFETDET_START_12:	return "BATFETDET_START_12";
	case FSM_STATE_ATC_PAUSE_13:		return "ATC_PAUSE_13";
	case FSM_STATE_FAST_CHG_PAUSE_14:	return "FAST_CHG_PAUSE_14";
	case FSM_STATE_TRKL_CHG_PAUSE_15:	return "TRKL_CHG_PAUSE_15";
	case FSM_STATE_BATFETDET_END_16:	return "BATFETDET_END_16";
	case FSM_STATE_ATC_2B:			return "ATC_2B";
	case FSM_STATE_START_BOOT:		return "START_BOOT";
	case FSM_STATE_FLCB_VREGOK:		return "FLCB_VREGOK";
	case FSM_STATE_FLCB:			return "FLCB";
	default:				return "UNKNOWN";
	}
}

static void pm8921_chg_force_19p2mhz_clk(struct pm8921_charger *chg)
{
	/* Qualcomm PM8921 errata sequence to force 19.2 MHz charger FSM clock */
	regmap_write(chg->regmap, CHG_TEST, 0xD1);
	regmap_write(chg->regmap, CHG_TEST, 0xD3);
	regmap_write(chg->regmap, CHG_TEST, 0xD1);
	regmap_write(chg->regmap, CHG_TEST, 0xD5);
	udelay(183);
	regmap_write(chg->regmap, CHG_TEST, 0xD1);
	regmap_write(chg->regmap, CHG_TEST, 0xD0);
	udelay(32);
	regmap_write(chg->regmap, CHG_TEST, 0xD1);
	regmap_write(chg->regmap, CHG_TEST, 0xD3);
}

static int pm8921_chg_get_fsm_state_locked(struct pm8921_charger *chg)
{
	unsigned int low, high;
	int ret;

	ret = regmap_write(chg->regmap, CHG_TEST, CAPTURE_FSM_STATE_CMD);
	if (ret)
		return ret;
	ret = regmap_write(chg->regmap, CHG_TEST, READ_BANK_7);
	if (ret)
		return ret;
	ret = regmap_read(chg->regmap, CHG_TEST, &low);
	if (ret)
		return ret;

	ret = regmap_write(chg->regmap, CHG_TEST, READ_BANK_4);
	if (ret)
		return ret;
	ret = regmap_read(chg->regmap, CHG_TEST, &high);
	if (ret)
		return ret;

	return (low & 0x0F) | ((high & 0x01) << 4);
}

static int pm8921_chg_get_reg_loop_locked(struct pm8921_charger *chg)
{
	unsigned int val;
	int ret;

	ret = regmap_write(chg->regmap, CHG_TEST, READ_BANK_6);
	if (ret)
		return ret;
	ret = regmap_read(chg->regmap, CHG_TEST, &val);
	if (ret)
		return ret;

	return val & 0x0F;
}

static int pm8921_vddmax_get_locked(struct pm8921_charger *chg,
				    unsigned int *mv)
{
	unsigned int val;
	int ret;

	ret = regmap_read(chg->regmap, CHG_VDD_MAX, &val);
	if (ret)
		return ret;

	*mv = (val & PM8921_CHG_V_MASK) * PM8921_CHG_V_STEP_MV +
	      PM8921_CHG_V_MIN_MV;
	if (val & PM8921_CHG_V_10MV_OFFSET)
		*mv += 10;
	return 0;
}

static int __pm8921_vddmax_write_locked(struct pm8921_charger *chg,
					unsigned int mv)
{
	unsigned int reg;

	reg = (mv - PM8921_CHG_V_MIN_MV) / PM8921_CHG_V_STEP_MV;
	if ((mv % PM8921_CHG_V_STEP_MV) >= 10)
		reg |= PM8921_CHG_V_10MV_OFFSET;

	return regmap_write(chg->regmap, CHG_VDD_MAX, reg);
}

static int pm8921_vddmax_set_locked(struct pm8921_charger *chg,
				    unsigned int target_mv)
{
	unsigned int cur_mv;
	int ret;

	target_mv = clamp(target_mv, (unsigned int)PM8921_CHG_VDDMAX_MIN_MV,
			  chg->hw_vdd_safe_mv);

	ret = pm8921_vddmax_get_locked(chg, &cur_mv);
	if (ret)
		return ret;

	/* Step smoothly in 20 mV increments to avoid buck transients */
	while (cur_mv != target_mv) {
		if (cur_mv + PM8921_CHG_V_STEP_MV < target_mv)
			cur_mv += PM8921_CHG_V_STEP_MV;
		else if (cur_mv > target_mv + PM8921_CHG_V_STEP_MV)
			cur_mv -= PM8921_CHG_V_STEP_MV;
		else
			cur_mv = target_mv;

		ret = __pm8921_vddmax_write_locked(chg, cur_mv);
		if (ret)
			return ret;
		udelay(100);
	}

	chg->vdd_max_mv = target_mv;
	return 0;
}

static int pm8921_vbatdet_set_locked(struct pm8921_charger *chg,
				     unsigned int mv)
{
	unsigned int reg;

	mv = clamp(mv, (unsigned int)PM8921_CHG_V_MIN_MV, chg->vdd_max_mv);
	reg = (mv - PM8921_CHG_V_MIN_MV) / PM8921_CHG_V_STEP_MV;
	chg->vbat_det_mv = PM8921_CHG_V_MIN_MV + reg * PM8921_CHG_V_STEP_MV;

	return regmap_update_bits(chg->regmap, CHG_VBAT_DET,
				  PM8921_CHG_V_MASK, reg);
}

static int pm8921_vinmin_set_locked(struct pm8921_charger *chg,
				    unsigned int mv)
{
	unsigned int reg;

	mv = clamp(mv, (unsigned int)PM8921_CHG_VINMIN_MIN_MV,
		   (unsigned int)PM8921_CHG_VINMIN_MAX_MV);
	reg = (mv - PM8921_CHG_VINMIN_BASE_MV) / PM8921_CHG_VINMIN_STEP_MV;
	chg->vin_min_mv = PM8921_CHG_VINMIN_BASE_MV +
			  reg * PM8921_CHG_VINMIN_STEP_MV;

	return regmap_update_bits(chg->regmap, CHG_VIN_MIN,
				  PM8921_CHG_VINMIN_MASK, reg);
}

static int pm8921_ibatmax_set_locked(struct pm8921_charger *chg,
				     unsigned int ma)
{
	unsigned int reg;

	ma = clamp(ma, (unsigned int)PM8921_CHG_IBATMAX_MIN_MA,
		   chg->hw_ibat_safe_ma);
	reg = (ma - PM8921_CHG_I_MIN_MA) / PM8921_CHG_I_STEP_MA;
	chg->ibat_max_ma = PM8921_CHG_I_MIN_MA + reg * PM8921_CHG_I_STEP_MA;

	return regmap_update_bits(chg->regmap, CHG_IBAT_MAX,
				  PM8921_CHG_I_MASK, reg);
}

static int pm8921_iusbmax_set_locked(struct pm8921_charger *chg,
				     unsigned int ma)
{
	unsigned int idx = 0;
	int i, ret;

	for (i = ARRAY_SIZE(pm8921_iusb_ma_table) - 1; i >= 0; i--) {
		if (pm8921_iusb_ma_table[i] <= ma) {
			idx = i;
			break;
		}
	}

	ret = regmap_update_bits(chg->regmap, PBL_ACCESS2,
				 PM8921_CHG_IUSB_MASK | ENUM_TIMER_STOP_BIT,
				 (idx << PM8921_CHG_IUSB_SHIFT) |
				 ENUM_TIMER_STOP_BIT);
	if (ret)
		return ret;

	chg->iusb_max_ma = pm8921_iusb_ma_table[idx];
	return 0;
}

static int pm8921_iusbmax_get_locked(struct pm8921_charger *chg,
				     unsigned int *ma)
{
	unsigned int val;
	int ret;

	ret = regmap_read(chg->regmap, PBL_ACCESS2, &val);
	if (ret)
		return ret;

	val = (val & PM8921_CHG_IUSB_MASK) >> PM8921_CHG_IUSB_SHIFT;
	*ma = pm8921_iusb_ma_table[val & 0x7];
	return 0;
}

static int pm8921_set_charging_enable_locked(struct pm8921_charger *chg,
					     bool enable)
{
	int ret;

	ret = regmap_update_bits(chg->regmap, CHG_CNTRL,
				 CHG_CHARGE_DIS_BIT,
				 enable ? 0 : CHG_CHARGE_DIS_BIT);
	if (ret)
		return ret;

	return regmap_update_bits(chg->regmap, CHG_CNTRL_3,
				  CHG_EN_BIT | CHG_USB_SUSPEND_BIT,
				  enable ? CHG_EN_BIT : 0);
}

static int pm8921_read_adc_channels(struct pm8921_charger *chg)
{
	int val, ret;

	ret = iio_read_channel_processed(chg->chan_vbat, &val);
	if (ret >= 0)
		chg->vbat_uv = val;

	ret = iio_read_channel_processed(chg->chan_vph_pwr, &val);
	if (ret >= 0)
		chg->vph_uv = val;

	ret = iio_read_channel_processed(chg->chan_usb_vbus, &val);
	if (ret >= 0)
		chg->usbin_uv = val;

	ret = iio_read_channel_processed(chg->chan_batt_therm, &val);
	if (ret >= 0)
		chg->batt_temp_mc = val;

	if (chg->chan_die_temp) {
		ret = iio_read_channel_processed(chg->chan_die_temp, &val);
		if (ret >= 0)
			chg->die_temp_mc = val;
	}

	return 0;
}

static int pm8921_estimate_soc(const struct pm8921_charger *chg)
{
	int v = chg->vbat_uv;
	int i;

	/* Slight IR-drop compensation when actively fast-charging */
	if (chg->fsm_state == FSM_STATE_FAST_CHG_7 && v > 3600000)
		v -= 50000;

	if (v >= bv5xw_ocv_table[0].uv)
		return 100;

	for (i = 0; i < ARRAY_SIZE(bv5xw_ocv_table) - 1; i++) {
		const struct ocv_soc_point *hi = &bv5xw_ocv_table[i];
		const struct ocv_soc_point *lo = &bv5xw_ocv_table[i + 1];

		if (v >= lo->uv) {
			return lo->soc +
			       ((v - lo->uv) * (hi->soc - lo->soc)) /
			       (hi->uv - lo->uv);
		}
	}

	return 0;
}

static int pm8921_fsm_to_status(const struct pm8921_charger *chg)
{
	if (!chg->usb_online)
		return POWER_SUPPLY_STATUS_DISCHARGING;

	if (chg->thermal_paused)
		return POWER_SUPPLY_STATUS_NOT_CHARGING;

	switch (chg->fsm_state) {
	case FSM_STATE_FAST_CHG_7:
	case FSM_STATE_TRKL_CHG_8:
	case FSM_STATE_ATC_2A:
	case FSM_STATE_ATC_2B:
	case FSM_STATE_ON_CHG_AND_BAT_6:
		return POWER_SUPPLY_STATUS_CHARGING;
	case FSM_STATE_EOC_10:
	case FSM_STATE_ON_CHG_HIGHI_1:
		return POWER_SUPPLY_STATUS_FULL;
	case FSM_STATE_ON_BAT_3:
	case FSM_STATE_ATC_FAIL_4:
	case FSM_STATE_CHG_FAIL_9:
		return POWER_SUPPLY_STATUS_DISCHARGING;
	case FSM_STATE_ON_CHG_VREGOK_11:
	case FSM_STATE_ATC_PAUSE_13:
	case FSM_STATE_FAST_CHG_PAUSE_14:
	case FSM_STATE_TRKL_CHG_PAUSE_15:
	case FSM_STATE_START_BOOT:
	case FSM_STATE_FLCB_VREGOK:
	case FSM_STATE_FLCB:
		return POWER_SUPPLY_STATUS_NOT_CHARGING;
	default:
		return POWER_SUPPLY_STATUS_UNKNOWN;
	}
}

static void pm8921_chg_monitor_work(struct work_struct *work)
{
	struct pm8921_charger *chg = container_of(work, struct pm8921_charger,
						  monitor_work.work);
	bool prev_usb, new_usb, prev_paused;
	int prev_fsm, new_fsm, new_health;

	mutex_lock(&chg->lock);

	prev_usb = chg->usb_online;
	prev_fsm = chg->fsm_state;
	prev_paused = chg->thermal_paused;

	pm8921_read_adc_channels(chg);
	new_usb = (chg->usbin_uv >= USB_PRESENT_MIN_UV);
	chg->usb_online = new_usb;

	/* Evaluate JEITA thermal safety with hysteresis */
	new_health = POWER_SUPPLY_HEALTH_GOOD;
	if (chg->vbat_uv > BATT_OVERVOLTAGE_UV) {
		new_health = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
	} else if (chg->batt_temp_mc < JEITA_COLD_STOP_MC) {
		new_health = POWER_SUPPLY_HEALTH_COLD;
		chg->thermal_paused = true;
	} else if (chg->batt_temp_mc > JEITA_HOT_STOP_MC ||
		   chg->die_temp_mc > DIE_HOT_STOP_MC) {
		new_health = POWER_SUPPLY_HEALTH_OVERHEAT;
		chg->thermal_paused = true;
	} else if (chg->thermal_paused &&
		   chg->batt_temp_mc >= JEITA_COLD_RESUME_MC &&
		   chg->batt_temp_mc <= JEITA_HOT_RESUME_MC &&
		   chg->die_temp_mc <= DIE_HOT_RESUME_MC) {
		chg->thermal_paused = false;
	} else if (chg->thermal_paused) {
		new_health = (chg->batt_temp_mc < JEITA_COLD_RESUME_MC) ?
			     POWER_SUPPLY_HEALTH_COLD :
			     POWER_SUPPLY_HEALTH_OVERHEAT;
	}
	chg->health = new_health;

	if (chg->thermal_paused != prev_paused) {
		dev_warn(chg->dev,
			 "JEITA %s charging (batt=%d.%dC die=%d.%dC)\n",
			 chg->thermal_paused ? "pausing" : "resuming",
			 chg->batt_temp_mc / 1000,
			 abs(chg->batt_temp_mc % 1000) / 100,
			 chg->die_temp_mc / 1000,
			 abs(chg->die_temp_mc % 1000) / 100);
		pm8921_set_charging_enable_locked(chg, !chg->thermal_paused);
	} else if (new_usb && !prev_usb && !chg->thermal_paused) {
		/* Re-apply USB current limit & ensure auto-charge enabled */
		pm8921_iusbmax_set_locked(chg, chg->iusb_max_ma);
		pm8921_set_charging_enable_locked(chg, true);
	}

	new_fsm = pm8921_chg_get_fsm_state_locked(chg);
	if (new_fsm >= 0)
		chg->fsm_state = new_fsm;
	chg->reg_loop = pm8921_chg_get_reg_loop_locked(chg);

	mutex_unlock(&chg->lock);

	if (new_usb != prev_usb || chg->fsm_state != prev_fsm ||
	    chg->thermal_paused != prev_paused) {
		dev_info(chg->dev,
			 "usb=%d vbus=%dmV vbat=%dmV vph=%dmV temp=%d.%dC fsm=%s(%d) loop=0x%x\n",
			 chg->usb_online, chg->usbin_uv / 1000,
			 chg->vbat_uv / 1000, chg->vph_uv / 1000,
			 chg->batt_temp_mc / 1000,
			 abs(chg->batt_temp_mc % 1000) / 100,
			 pm8921_fsm_name(chg->fsm_state), chg->fsm_state,
			 chg->reg_loop);
		power_supply_changed(chg->usb_psy);
		power_supply_changed(chg->batt_psy);
	}

	schedule_delayed_work(&chg->monitor_work,
			      msecs_to_jiffies(MONITOR_INTERVAL_MS));
}

/* ---------------- USB power_supply ---------------- */

static enum power_supply_property pm8921_usb_props[] = {
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

static int pm8921_usb_get_prop(struct power_supply *psy,
			       enum power_supply_property psp,
			       union power_supply_propval *val)
{
	struct pm8921_charger *chg = power_supply_get_drvdata(psy);
	unsigned int ma;
	int ret = 0;

	mutex_lock(&chg->lock);
	switch (psp) {
	case POWER_SUPPLY_PROP_ONLINE:
	case POWER_SUPPLY_PROP_PRESENT:
		if (iio_read_channel_processed(chg->chan_usb_vbus, &chg->usbin_uv) >= 0)
			chg->usb_online = (chg->usbin_uv >= USB_PRESENT_MIN_UV);
		val->intval = chg->usb_online ? 1 : 0;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		iio_read_channel_processed(chg->chan_usb_vbus, &chg->usbin_uv);
		val->intval = chg->usbin_uv;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN:
		val->intval = chg->vin_min_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		ret = pm8921_iusbmax_get_locked(chg, &ma);
		if (!ret)
			val->intval = ma * 1000;
		break;
	default:
		ret = -EINVAL;
		break;
	}
	mutex_unlock(&chg->lock);

	return ret;
}

static int pm8921_usb_set_prop(struct power_supply *psy,
			       enum power_supply_property psp,
			       const union power_supply_propval *val)
{
	struct pm8921_charger *chg = power_supply_get_drvdata(psy);
	int ret = 0;

	mutex_lock(&chg->lock);
	switch (psp) {
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		if (val->intval < 100000 || val->intval > 1500000) {
			ret = -EINVAL;
			break;
		}
		ret = pm8921_iusbmax_set_locked(chg, val->intval / 1000);
		if (!ret)
			dev_info(chg->dev, "USB input current limit set to %u mA\n",
				 chg->iusb_max_ma);
		break;
	default:
		ret = -EINVAL;
		break;
	}
	mutex_unlock(&chg->lock);

	if (!ret)
		power_supply_changed(psy);
	return ret;
}

static int pm8921_usb_prop_is_writeable(struct power_supply *psy,
					enum power_supply_property psp)
{
	return psp == POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT;
}

static char *pm8921_usb_supplied_to[] = {
	"pm8921-battery",
};

static const struct power_supply_desc pm8921_usb_desc = {
	.name			= "pm8921-usb",
	.type			= POWER_SUPPLY_TYPE_USB,
	.properties		= pm8921_usb_props,
	.num_properties		= ARRAY_SIZE(pm8921_usb_props),
	.get_property		= pm8921_usb_get_prop,
	.set_property		= pm8921_usb_set_prop,
	.property_is_writeable	= pm8921_usb_prop_is_writeable,
};

/* ---------------- Battery power_supply ---------------- */

static enum power_supply_property pm8921_batt_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN,
	POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_CAPACITY_LEVEL,
};

static int pm8921_batt_get_prop(struct power_supply *psy,
				enum power_supply_property psp,
				union power_supply_propval *val)
{
	struct pm8921_charger *chg = power_supply_get_drvdata(psy);
	unsigned int mv;
	int fsm, soc, ret = 0;

	mutex_lock(&chg->lock);
	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		if (iio_read_channel_processed(chg->chan_usb_vbus, &chg->usbin_uv) >= 0)
			chg->usb_online = (chg->usbin_uv >= USB_PRESENT_MIN_UV);
		fsm = pm8921_chg_get_fsm_state_locked(chg);
		if (fsm >= 0)
			chg->fsm_state = fsm;
		val->intval = pm8921_fsm_to_status(chg);
		break;
	case POWER_SUPPLY_PROP_PRESENT:
		iio_read_channel_processed(chg->chan_vbat, &chg->vbat_uv);
		val->intval = (chg->vbat_uv >= BATT_PRESENT_MIN_UV) ? 1 : 0;
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		val->intval = chg->health;
		break;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		val->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		iio_read_channel_processed(chg->chan_vbat, &chg->vbat_uv);
		val->intval = chg->vbat_uv;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN:
		val->intval = chg->hw_vdd_safe_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN:
		val->intval = 3400000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX:
		ret = pm8921_vddmax_get_locked(chg, &mv);
		if (!ret)
			val->intval = mv * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX:
		val->intval = chg->ibat_max_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		iio_read_channel_processed(chg->chan_batt_therm,
					   &chg->batt_temp_mc);
		val->intval = chg->batt_temp_mc / 100;
		break;
	case POWER_SUPPLY_PROP_CAPACITY:
		iio_read_channel_processed(chg->chan_vbat, &chg->vbat_uv);
		val->intval = pm8921_estimate_soc(chg);
		break;
	case POWER_SUPPLY_PROP_CAPACITY_LEVEL:
		iio_read_channel_processed(chg->chan_vbat, &chg->vbat_uv);
		soc = pm8921_estimate_soc(chg);
		if (soc >= 98)
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_FULL;
		else if (soc >= 70)
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_HIGH;
		else if (soc >= 20)
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_NORMAL;
		else if (soc >= 5)
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_LOW;
		else
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_CRITICAL;
		break;
	default:
		ret = -EINVAL;
		break;
	}
	mutex_unlock(&chg->lock);

	return ret;
}

static int pm8921_batt_set_prop(struct power_supply *psy,
				enum power_supply_property psp,
				const union power_supply_propval *val)
{
	struct pm8921_charger *chg = power_supply_get_drvdata(psy);
	int ret = 0;

	mutex_lock(&chg->lock);
	switch (psp) {
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX:
		if (val->intval < 3600000 ||
		    val->intval > (int)(chg->hw_vdd_safe_mv * 1000)) {
			ret = -EINVAL;
			break;
		}
		ret = pm8921_vddmax_set_locked(chg, val->intval / 1000);
		if (!ret)
			ret = pm8921_vbatdet_set_locked(chg,
							chg->vdd_max_mv - 100);
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX:
		if (val->intval < PM8921_CHG_IBATMAX_MIN_MA * 1000 ||
		    val->intval > (int)(chg->hw_ibat_safe_ma * 1000)) {
			ret = -EINVAL;
			break;
		}
		ret = pm8921_ibatmax_set_locked(chg, val->intval / 1000);
		break;
	default:
		ret = -EINVAL;
		break;
	}
	mutex_unlock(&chg->lock);

	if (!ret)
		power_supply_changed(psy);
	return ret;
}

static int pm8921_batt_prop_is_writeable(struct power_supply *psy,
					 enum power_supply_property psp)
{
	return psp == POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX ||
	       psp == POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX;
}

static const struct power_supply_desc pm8921_batt_desc = {
	.name			= "pm8921-battery",
	.type			= POWER_SUPPLY_TYPE_BATTERY,
	.properties		= pm8921_batt_props,
	.num_properties		= ARRAY_SIZE(pm8921_batt_props),
	.get_property		= pm8921_batt_get_prop,
	.set_property		= pm8921_batt_set_prop,
	.property_is_writeable	= pm8921_batt_prop_is_writeable,
};

/* ---------------- Hardware Initialization ---------------- */

static int pm8921_chg_hw_init(struct pm8921_charger *chg)
{
	unsigned int vdd_safe_reg, ibat_safe_reg;
	int ret;

	/* Ensure 19.2 MHz charger FSM clock before modifying registers */
	pm8921_chg_force_19p2mhz_clk(chg);

	/* Read factory hardware safety ceilings (never raised by software) */
	ret = regmap_read(chg->regmap, CHG_VDD_SAFE, &vdd_safe_reg);
	if (ret)
		return ret;
	chg->hw_vdd_safe_mv = (vdd_safe_reg & PM8921_CHG_V_MASK) *
			      PM8921_CHG_V_STEP_MV + PM8921_CHG_V_MIN_MV;
	if (chg->hw_vdd_safe_mv < PM8921_CHG_VDDMAX_MIN_MV ||
	    chg->hw_vdd_safe_mv > PM8921_CHG_VDDMAX_HARD_CAP_MV)
		chg->hw_vdd_safe_mv = 4200;

	ret = regmap_read(chg->regmap, CHG_IBAT_SAFE, &ibat_safe_reg);
	if (ret)
		return ret;
	chg->hw_ibat_safe_ma = (ibat_safe_reg & PM8921_CHG_I_MASK) *
			       PM8921_CHG_I_STEP_MA + PM8921_CHG_I_MIN_MA;
	if (chg->hw_ibat_safe_ma < PM8921_CHG_IBATMAX_MIN_MA ||
	    chg->hw_ibat_safe_ma > PM8921_CHG_IBATMAX_HARD_CAP_MA)
		chg->hw_ibat_safe_ma = 1000;

	/* Signal OS boot complete so PM8921 exits bootloader trickle state */
	ret = regmap_update_bits(chg->regmap, SYS_CONFIG_2,
				 BOOT_DONE_BIT, BOOT_DONE_BIT);
	if (ret)
		return ret;

	/* Disable charger watchdog timer so charging continues unattended */
	ret = regmap_update_bits(chg->regmap, CHG_TWDOG,
				 PM8921_CHG_WD_MASK, 0);
	if (ret)
		return ret;

	/* Keep hardware battery temperature comparator active */
	ret = regmap_update_bits(chg->regmap, CHG_CNTRL_2,
				 CHG_BAT_TEMP_DIS_BIT, 0);
	if (ret)
		return ret;

	/* Keep thermistor VREF active */
	ret = regmap_update_bits(chg->regmap, CHG_CNTRL,
				 VREF_BATT_THERM_FORCE_ON,
				 VREF_BATT_THERM_FORCE_ON);
	if (ret)
		return ret;

	/* Program voltage/current regulation limits within hardware caps */
	ret = pm8921_vinmin_set_locked(chg, chg->vin_min_mv);
	if (ret)
		return ret;

	ret = pm8921_vddmax_set_locked(chg, chg->vdd_max_mv);
	if (ret)
		return ret;

	ret = pm8921_vbatdet_set_locked(chg, chg->vbat_det_mv);
	if (ret)
		return ret;

	ret = pm8921_ibatmax_set_locked(chg, chg->ibat_max_ma);
	if (ret)
		return ret;

	/* Stop USB enum timer & raise IUSB_MAX from bootloader 100 mA */
	ret = pm8921_iusbmax_set_locked(chg, chg->iusb_max_ma);
	if (ret)
		return ret;

	/* Clear any stale ATC/CHG fail latches and enable automatic charging */
	regmap_update_bits(chg->regmap, CHG_CNTRL_3,
			   ATC_FAILED_CLEAR_BIT | CHG_FAILED_CLEAR_BIT,
			   ATC_FAILED_CLEAR_BIT | CHG_FAILED_CLEAR_BIT);
	udelay(100);
	regmap_update_bits(chg->regmap, CHG_CNTRL_3,
			   ATC_FAILED_CLEAR_BIT | CHG_FAILED_CLEAR_BIT, 0);

	return pm8921_set_charging_enable_locked(chg, true);
}

static int pm8921_charger_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pm8921_charger *chg;
	struct power_supply_config psy_cfg = {};
	u32 prop;
	int ret;

	chg = devm_kzalloc(dev, sizeof(*chg), GFP_KERNEL);
	if (!chg)
		return -ENOMEM;

	chg->dev = dev;
	chg->health = POWER_SUPPLY_HEALTH_GOOD;
	mutex_init(&chg->lock);

	chg->regmap = dev_get_regmap(dev->parent, NULL);
	if (!chg->regmap)
		return dev_err_probe(dev, -ENODEV, "Failed to get PM8921 regmap\n");

	/* Acquire calibrated PM8921-XOADC IIO channels (may defer until XOADC probes) */
	chg->chan_vbat = devm_iio_channel_get(dev, "vbat");
	if (IS_ERR(chg->chan_vbat))
		return dev_err_probe(dev, PTR_ERR(chg->chan_vbat),
				     "Failed to get vbat IIO channel\n");

	chg->chan_vph_pwr = devm_iio_channel_get(dev, "vph_pwr");
	if (IS_ERR(chg->chan_vph_pwr))
		return dev_err_probe(dev, PTR_ERR(chg->chan_vph_pwr),
				     "Failed to get vph_pwr IIO channel\n");

	chg->chan_usb_vbus = devm_iio_channel_get(dev, "usb_vbus");
	if (IS_ERR(chg->chan_usb_vbus))
		return dev_err_probe(dev, PTR_ERR(chg->chan_usb_vbus),
				     "Failed to get usb_vbus IIO channel\n");

	chg->chan_batt_therm = devm_iio_channel_get(dev, "batt_therm");
	if (IS_ERR(chg->chan_batt_therm))
		return dev_err_probe(dev, PTR_ERR(chg->chan_batt_therm),
				     "Failed to get batt_therm IIO channel\n");

	chg->chan_die_temp = devm_iio_channel_get(dev, "die_temp");
	if (IS_ERR(chg->chan_die_temp)) {
		if (PTR_ERR(chg->chan_die_temp) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		chg->chan_die_temp = NULL;
	}

	/* Conservative safe defaults (overridable via Device Tree) */
	chg->vdd_max_mv = 4240;
	chg->vbat_det_mv = 4140;
	chg->vin_min_mv = 4400;
	chg->ibat_max_ma = 525;
	chg->iusb_max_ma = 500;

	if (!device_property_read_u32(dev, "qcom,vdd-max-microvolt", &prop))
		chg->vdd_max_mv = prop / 1000;
	if (!device_property_read_u32(dev, "qcom,vbat-det-microvolt", &prop))
		chg->vbat_det_mv = prop / 1000;
	if (!device_property_read_u32(dev, "qcom,vin-min-microvolt", &prop))
		chg->vin_min_mv = prop / 1000;
	if (!device_property_read_u32(dev, "qcom,ibat-max-microamp", &prop))
		chg->ibat_max_ma = prop / 1000;
	if (!device_property_read_u32(dev, "qcom,iusb-max-microamp", &prop))
		chg->iusb_max_ma = prop / 1000;

	mutex_lock(&chg->lock);
	ret = pm8921_chg_hw_init(chg);
	if (ret) {
		mutex_unlock(&chg->lock);
		return dev_err_probe(dev, ret, "PM8921 charger HW init failed\n");
	}

	pm8921_read_adc_channels(chg);
	chg->usb_online = (chg->usbin_uv >= USB_PRESENT_MIN_UV);
	chg->fsm_state = pm8921_chg_get_fsm_state_locked(chg);
	chg->reg_loop = pm8921_chg_get_reg_loop_locked(chg);
	mutex_unlock(&chg->lock);

	/* Register USB power supply */
	psy_cfg.drv_data = chg;
	psy_cfg.fwnode = dev_fwnode(dev);
	psy_cfg.supplied_to = pm8921_usb_supplied_to;
	psy_cfg.num_supplicants = ARRAY_SIZE(pm8921_usb_supplied_to);
	chg->usb_psy = devm_power_supply_register(dev, &pm8921_usb_desc, &psy_cfg);
	if (IS_ERR(chg->usb_psy))
		return dev_err_probe(dev, PTR_ERR(chg->usb_psy),
				     "Failed to register pm8921-usb supply\n");

	/* Register Battery power supply */
	memset(&psy_cfg, 0, sizeof(psy_cfg));
	psy_cfg.drv_data = chg;
	psy_cfg.fwnode = dev_fwnode(dev);
	chg->batt_psy = devm_power_supply_register(dev, &pm8921_batt_desc, &psy_cfg);
	if (IS_ERR(chg->batt_psy))
		return dev_err_probe(dev, PTR_ERR(chg->batt_psy),
				     "Failed to register pm8921-battery supply\n");

	ret = devm_delayed_work_autocancel(dev, &chg->monitor_work,
					   pm8921_chg_monitor_work);
	if (ret)
		return ret;

	platform_set_drvdata(pdev, chg);

	dev_info(dev,
		 "PM8921 charger ready: vdd_max=%umV (hw_safe=%umV) ibat_max=%umA (hw_safe=%umA) iusb=%umA vin_min=%umV | usb=%d vbus=%dmV vbat=%dmV vph=%dmV temp=%d.%dC fsm=%s(%d)\n",
		 chg->vdd_max_mv, chg->hw_vdd_safe_mv,
		 chg->ibat_max_ma, chg->hw_ibat_safe_ma,
		 chg->iusb_max_ma, chg->vin_min_mv,
		 chg->usb_online, chg->usbin_uv / 1000,
		 chg->vbat_uv / 1000, chg->vph_uv / 1000,
		 chg->batt_temp_mc / 1000, abs(chg->batt_temp_mc % 1000) / 100,
		 pm8921_fsm_name(chg->fsm_state), chg->fsm_state);

	schedule_delayed_work(&chg->monitor_work, msecs_to_jiffies(2000));
	return 0;
}

static const struct of_device_id pm8921_charger_of_match[] = {
	{ .compatible = "qcom,pm8921-charger" },
	{ }
};
MODULE_DEVICE_TABLE(of, pm8921_charger_of_match);

static struct platform_driver pm8921_charger_driver = {
	.driver = {
		.name = "qcom-pm8921-charger",
		.of_match_table = pm8921_charger_of_match,
	},
	.probe = pm8921_charger_probe,
};
module_platform_driver(pm8921_charger_driver);

MODULE_DESCRIPTION("Qualcomm PM8921 Switch-Mode Battery Charger Driver");
MODULE_LICENSE("GPL");
