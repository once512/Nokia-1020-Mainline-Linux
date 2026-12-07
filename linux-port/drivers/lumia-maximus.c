// SPDX-License-Identifier: GPL-2.0-only
/* TFA9887 speaker amplifier with the Lumia 1020 Maximus profile. */

#include <linux/array_size.h>
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>
#include <sound/soc.h>
#include <sound/tlv.h>

#define MAXIMUS_FW "qcom/msm8960/nokia/eos/maximus/"

#define MAXIMUS_STATUS         0x00
#define MAXIMUS_REVISION       0x03
#define MAXIMUS_I2S            0x04
#define MAXIMUS_AUDIO          0x06
#define MAXIMUS_SYSTEM         0x09
#define MAXIMUS_CF_CONTROL     0x70
#define MAXIMUS_CF_ADDRESS     0x71
#define MAXIMUS_CF_MEMORY      0x72
#define MAXIMUS_CF_STATUS      0x73
#define MAXIMUS_MTP            0x80

#define STATUS_CLOCKS_READY    (BIT(15) | BIT(6) | BIT(1))
#define STATUS_WATCHDOG        BIT(13)
#define STATUS_ENGAGED         BIT(12)
#define STATUS_SPEAKER_FAULT   BIT(10)
#define STATUS_FAULT           (STATUS_WATCHDOG | STATUS_SPEAKER_FAULT)
#define AUDIO_VOLUME           GENMASK(15, 8)
#define AUDIO_SOFT_MUTE        BIT(5)
#define AUDIO_BOARD_CONFIG     0x1f
#define DEFAULT_ATTENUATION    70 /* 0.5 dB per step */
#define SYSTEM_POWERDOWN       BIT(0)
#define SYSTEM_I2C_RESET       BIT(1)
#define SYSTEM_DSP_ENABLE      BIT(2)
#define SYSTEM_AMP_ENABLE      BIT(3)
#define SYSTEM_DSP_CONFIGURED  BIT(5)
#define SYSTEM_DSP_OWNS_AMP    BIT(6)
#define SYSTEM_BOARD_CONFIG    BIT(9)
#define SYSTEM_STANDBY         (SYSTEM_BOARD_CONFIG | SYSTEM_DSP_OWNS_AMP | SYSTEM_DSP_ENABLE)
#define SYSTEM_CONFIGURED      (SYSTEM_STANDBY | SYSTEM_DSP_CONFIGURED)
#define CF_XMEM                BIT(1)
#define CF_EXECUTE             (CF_XMEM | BIT(4) | BIT(8))
#define CF_ACK                 BIT(8)
#define CF_CALIBRATION_DONE    231
#define MTP_CALIBRATION_VALID  GENMASK(1, 0)
#define CF_MAX_TRANSFER        252
#define EQ_BIQUADS             10
#define EQ_BIQUAD_SIZE         18

enum maximus_file {
	PATCH_COLDSTART,
	PATCH_DSP,
	SPEAKER_MODEL,
	SPEAKER_CONFIG,
	SPEAKER_PRESET,
	SPEAKER_EQ,
	MAXIMUS_FILES
};

static const struct {
	const char *name;
	size_t size;
} maximus_files[MAXIMUS_FILES] = {
	[PATCH_COLDSTART] = { MAXIMUS_FW "dsp1.patch", 16 },
	[PATCH_DSP] = { MAXIMUS_FW "dsp2.patch", 2386 },
	[SPEAKER_MODEL] = { MAXIMUS_FW "Model.speaker", 423 },
	[SPEAKER_CONFIG] = { MAXIMUS_FW "AudioDefault.config", 165 },
	[SPEAKER_PRESET] = { MAXIMUS_FW "AudioMax.preset", 87 },
	[SPEAKER_EQ] = { MAXIMUS_FW "AudioBiquads.bin", EQ_BIQUADS * EQ_BIQUAD_SIZE },
};

struct maximus {
	struct i2c_client *client;
	struct regmap *regmap;
	struct mutex lock;
	u8 attenuation;
	bool configured;
	bool playing;
};

static int maximus_write(struct maximus *amp, const u8 *data, size_t size)
{
	int ret = i2c_master_send(amp->client, data, size);

	if (ret < 0)
		return ret;
	return ret == size ? 0 : -EIO;
}

static int maximus_xmem_select(struct maximus *amp, unsigned int address)
{
	int ret;

	ret = regmap_write(amp->regmap, MAXIMUS_CF_CONTROL, CF_XMEM);
	if (ret)
		return ret;
	return regmap_write(amp->regmap, MAXIMUS_CF_ADDRESS, address);
}

static int maximus_xmem_read(struct maximus *amp, unsigned int address)
{
	struct i2c_client *client = amp->client;
	u8 reg = MAXIMUS_CF_MEMORY, buf[3];
	struct i2c_msg msgs[] = {
		{ .addr = client->addr, .len = 1, .buf = &reg },
		{ .addr = client->addr, .flags = I2C_M_RD, .len = sizeof(buf), .buf = buf },
	};
	int ret;

	ret = maximus_xmem_select(amp, address);
	if (ret)
		return ret;
	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret < 0)
		return ret;
	if (ret != ARRAY_SIZE(msgs))
		return -EIO;
	return get_unaligned_be24(buf);
}

static int maximus_apply_patch(struct maximus *amp, const struct firmware *fw)
{
	const u8 *data = fw->data;
	const u8 *end = data + fw->size;
	unsigned int address, size;
	int ret;

	/* The header contains the ROM revision, XMEM address and expected word. */
	if (data[0] != 0xff && data[0] != 0x12)
		return -EINVAL;
	address = get_unaligned_be16(data + 1);
	if (address != 0xffff) {
		ret = maximus_xmem_read(amp, address);
		if (ret < 0)
			return ret;
		if (ret != get_unaligned_be24(data + 3))
			return -ENODEV;
	}

	for (data += 6; data < end; data += size) {
		if (end - data < 2)
			return -EINVAL;
		size = get_unaligned_le16(data);
		data += 2;
		if (size < 3 || size > end - data || size > CF_MAX_TRANSFER + 1)
			return -EINVAL;
		if (data[0] != MAXIMUS_CF_CONTROL && data[0] != MAXIMUS_CF_ADDRESS)
			return -EINVAL;
		ret = maximus_write(amp, data, size);
		if (ret)
			return ret;
	}
	return 0;
}

static int maximus_rpc(struct maximus *amp, u8 module, u8 command,
		       const u8 *data, size_t size)
{
	const u8 header[] = { MAXIMUS_CF_MEMORY, 0, 0x80 | module, command };
	u8 buf[1 + CF_MAX_TRANSFER] = { MAXIMUS_CF_MEMORY };
	unsigned int status;
	size_t chunk;
	int ret;

	ret = maximus_xmem_select(amp, 1);
	if (ret)
		return ret;
	ret = maximus_write(amp, header, sizeof(header));
	if (ret)
		return ret;
	for (; size; size -= chunk, data += chunk) {
		chunk = min_t(size_t, size, CF_MAX_TRANSFER);
		memcpy(buf + 1, data, chunk);
		ret = maximus_write(amp, buf, chunk + 1);
		if (ret)
			return ret;
	}
	ret = regmap_write(amp->regmap, MAXIMUS_CF_CONTROL, CF_EXECUTE);
	if (ret)
		return ret;
	ret = regmap_read_poll_timeout(amp->regmap, MAXIMUS_CF_STATUS, status,
				       status & CF_ACK, 5000, 500000);
	if (ret)
		return ret;
	ret = maximus_xmem_read(amp, 0);
	if (ret > 0) {
		dev_err(&amp->client->dev, "CoolFlux %02x:%02x returned %#x\n",
			module, command, ret);
		return -EREMOTEIO;
	}
	return ret;
}

static int maximus_audio_write(struct maximus *amp, unsigned int attenuation, bool mute)
{
	unsigned int value = FIELD_PREP(AUDIO_VOLUME, attenuation) | AUDIO_BOARD_CONFIG;

	if (mute)
		value |= AUDIO_SOFT_MUTE;
	return regmap_write(amp->regmap, MAXIMUS_AUDIO, value);
}

static int maximus_power_down(struct maximus *amp)
{
	int mute, ret;

	mute = maximus_audio_write(amp, amp->attenuation, true);
	ret = regmap_write(amp->regmap, MAXIMUS_SYSTEM, SYSTEM_STANDBY | SYSTEM_POWERDOWN);
	amp->configured = false;
	amp->playing = false;
	if (ret)
		dev_err(&amp->client->dev, "Failed to power down amplifier: %d\n", ret);
	else
		dev_dbg(&amp->client->dev, "Amplifier powered down\n");
	return ret ?: mute;
}

static int maximus_program(struct maximus *amp, const struct firmware **fw)
{
	static const struct reg_sequence settings[] = {
		{ MAXIMUS_SYSTEM, SYSTEM_STANDBY | SYSTEM_POWERDOWN },
		{ MAXIMUS_I2S, 0x888b }, /* 48 kHz I2S, amplifier input from CoolFlux */
		{ 0x05, 0x13aa },
		{ 0x08, 0x3c4e },
		{ 0x0a, 0x3ec3 },
		{ 0x40, 0x5a6b },
		{ 0x41, 0x0308 },
		{ 0x48, 0x0180 },
		{ 0x49, 0x0e82 },
		{ 0x52, 0 },
		{ 0x40, 0 },
	};
	static const u8 speaker_commands[] = { 0x06, 0x0e, 0x0d };
	unsigned int status;
	int i, ret;

	ret = regmap_write(amp->regmap, MAXIMUS_SYSTEM, SYSTEM_POWERDOWN | SYSTEM_I2C_RESET);
	if (ret)
		return ret;
	usleep_range(2000, 2500);

	ret = maximus_audio_write(amp, amp->attenuation, true);
	if (ret)
		return ret;
	ret = regmap_multi_reg_write(amp->regmap, settings, ARRAY_SIZE(settings));
	if (ret)
		return ret;
	ret = regmap_write(amp->regmap, MAXIMUS_SYSTEM, SYSTEM_STANDBY);
	if (ret)
		return ret;
	ret = regmap_read_poll_timeout(amp->regmap, MAXIMUS_STATUS, status,
				       (status & STATUS_CLOCKS_READY) == STATUS_CLOCKS_READY,
				       5000, 1000000);
	if (ret)
		return ret;

	ret = maximus_apply_patch(amp, fw[PATCH_COLDSTART]);
	if (ret)
		return ret;
	ret = maximus_apply_patch(amp, fw[PATCH_DSP]);
	if (ret)
		return ret;
	ret = regmap_write(amp->regmap, MAXIMUS_CF_CONTROL, CF_XMEM);
	if (ret)
		return ret;
	usleep_range(20000, 22000);

	for (i = 0; i < ARRAY_SIZE(speaker_commands); i++) {
		const struct firmware *param = fw[SPEAKER_MODEL + i];

		ret = maximus_rpc(amp, 1, speaker_commands[i], param->data, param->size);
		if (ret)
			return ret;
	}
	for (i = 0; i < EQ_BIQUADS; i++) {
		ret = maximus_rpc(amp, 2, i + 1, fw[SPEAKER_EQ]->data + i * EQ_BIQUAD_SIZE,
				  EQ_BIQUAD_SIZE);
		if (ret)
			return ret;
	}
	return 0;
}

static int maximus_restore_calibration(struct maximus *amp)
{
	unsigned int mtp;
	int done, ret;

	ret = regmap_read(amp->regmap, MAXIMUS_MTP, &mtp);
	if (ret)
		return ret;
	if ((mtp & MTP_CALIBRATION_VALID) != MTP_CALIBRATION_VALID)
		return -ENODATA;

	ret = regmap_write(amp->regmap, MAXIMUS_SYSTEM, SYSTEM_CONFIGURED);
	if (ret)
		return ret;

	ret = read_poll_timeout(maximus_xmem_read, done, done != 0,
				10000, 750000, false, amp, CF_CALIBRATION_DONE);
	if (ret)
		return ret;
	if (done != 1)
		return done < 0 ? done : -ENODATA;

	ret = maximus_rpc(amp, 1, 0x85, NULL, 0);
	if (ret)
		return ret;
	ret = maximus_xmem_read(amp, 2);
	if (ret < 0)
		return ret;
	/* Validate the stored voice coil resistance returned in Q14 ohms. */
	if (ret < (2 << 14) || ret > (12 << 14))
		return -ERANGE;
	dev_dbg(&amp->client->dev, "CoolFlux protection ready, Re0 %d mOhm\n",
		ret * 1000 >> 14);
	return 0;
}

static int maximus_configure(struct maximus *amp)
{
	const struct firmware *fw[MAXIMUS_FILES] = {};
	struct device *dev = &amp->client->dev;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(fw); i++) {
		ret = request_firmware_direct(&fw[i], maximus_files[i].name, dev);
		if (ret)
			goto out;
		if (fw[i]->size != maximus_files[i].size) {
			ret = -EINVAL;
			goto out;
		}
	}

	ret = maximus_program(amp, fw);
	if (!ret)
		ret = maximus_restore_calibration(amp);
	if (ret)
		maximus_power_down(amp);
	else
		amp->configured = true;
out:
	for (i = 0; i < ARRAY_SIZE(fw); i++)
		release_firmware(fw[i]);
	if (ret)
		dev_err(dev, "Failed to configure protected speaker playback: %d\n", ret);
	return ret;
}

static int maximus_start(struct maximus *amp)
{
	unsigned int status;
	int ret;

	if (amp->playing)
		return 0;
	if (!amp->configured) {
		ret = maximus_configure(amp);
		if (ret)
			return ret;
	}
	ret = regmap_write(amp->regmap, MAXIMUS_SYSTEM, SYSTEM_CONFIGURED | SYSTEM_AMP_ENABLE);
	if (ret)
		goto fail;
	ret = regmap_read_poll_timeout(amp->regmap, MAXIMUS_STATUS, status,
				       status & (STATUS_ENGAGED | STATUS_FAULT), 5000, 250000);
	if (ret)
		goto fail;
	if ((status & STATUS_FAULT) ||
	    (status & STATUS_CLOCKS_READY) != STATUS_CLOCKS_READY) {
		ret = -EIO;
		goto fail;
	}
	ret = maximus_audio_write(amp, amp->attenuation, false);
	if (ret)
		goto fail;
	amp->playing = true;
	dev_dbg(&amp->client->dev, "Amplifier engaged, status %#x\n", status);
	return 0;

fail:
	maximus_power_down(amp);
	return ret;
}

static int maximus_prepare(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	struct maximus *amp = snd_soc_dai_get_drvdata(dai);
	int ret = 0;

	mutex_lock(&amp->lock);
	if (!amp->configured)
		ret = maximus_configure(amp);
	mutex_unlock(&amp->lock);
	return ret;
}

static int maximus_trigger(struct snd_pcm_substream *substream, int cmd, struct snd_soc_dai *dai)
{
	struct maximus *amp = snd_soc_dai_get_drvdata(dai);
	int ret;

	mutex_lock(&amp->lock);
	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		ret = maximus_start(amp);
		break;
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_STOP:
		ret = maximus_power_down(amp);
		break;
	default:
		ret = -EINVAL;
	}
	mutex_unlock(&amp->lock);
	return ret;
}

static int maximus_hw_free(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	struct maximus *amp = snd_soc_dai_get_drvdata(dai);
	int ret;

	mutex_lock(&amp->lock);
	ret = maximus_power_down(amp);
	mutex_unlock(&amp->lock);
	return ret;
}

static const struct snd_soc_dai_ops maximus_dai_ops = {
	.prepare = maximus_prepare,
	.trigger = maximus_trigger,
	.hw_free = maximus_hw_free,
};

static struct snd_soc_dai_driver maximus_dai = {
	.name = "maximus-i2s",
	.playback = {
		.stream_name = "Maximus Playback",
		.channels_min = 2,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
	},
	.ops = &maximus_dai_ops,
};

static int maximus_volume_get(struct snd_kcontrol *control, struct snd_ctl_elem_value *value)
{
	struct maximus *amp = snd_soc_component_get_drvdata(snd_kcontrol_chip(control));

	value->value.integer.value[0] = 255 - READ_ONCE(amp->attenuation);
	return 0;
}

static int maximus_volume_put(struct snd_kcontrol *control, struct snd_ctl_elem_value *value)
{
	struct maximus *amp = snd_soc_component_get_drvdata(snd_kcontrol_chip(control));
	long volume = value->value.integer.value[0];
	unsigned int attenuation;
	int ret = 0;

	if (volume < 0 || volume > 255)
		return -EINVAL;
	attenuation = 255 - volume;

	mutex_lock(&amp->lock);
	if (amp->attenuation == attenuation)
		goto out;
	if (amp->playing) {
		ret = maximus_audio_write(amp, attenuation, false);
		if (ret)
			goto out;
	}
	WRITE_ONCE(amp->attenuation, attenuation);
	ret = 1;
out:
	mutex_unlock(&amp->lock);
	return ret;
}

static const DECLARE_TLV_DB_SCALE(maximus_volume_tlv, -12750, 50, 0);
static const struct snd_kcontrol_new maximus_controls[] = {
	SOC_SINGLE_EXT_TLV("Speaker Playback Volume", SND_SOC_NOPM, 0, 255, 0,
			   maximus_volume_get, maximus_volume_put, maximus_volume_tlv),
};

static const struct snd_soc_dapm_widget maximus_widgets[] = {
	SND_SOC_DAPM_OUTPUT("Speaker Out"),
};

static const struct snd_soc_dapm_route maximus_routes[] = {
	{ "Speaker Out", NULL, "Maximus Playback" },
};

static const struct snd_soc_component_driver maximus_component = {
	.controls = maximus_controls,
	.num_controls = ARRAY_SIZE(maximus_controls),
	.dapm_widgets = maximus_widgets,
	.num_dapm_widgets = ARRAY_SIZE(maximus_widgets),
	.dapm_routes = maximus_routes,
	.num_dapm_routes = ARRAY_SIZE(maximus_routes),
};

static bool maximus_precious_reg(struct device *dev, unsigned int reg)
{
	/* Reading this data port advances the active CoolFlux memory address. */
	return reg == MAXIMUS_CF_MEMORY;
}

static const struct regmap_config maximus_regmap = {
	.reg_bits = 8,
	.val_bits = 16,
	.val_format_endian = REGMAP_ENDIAN_BIG,
	.max_register = MAXIMUS_MTP,
	.precious_reg = maximus_precious_reg,
};

static void maximus_i2c_shutdown(struct i2c_client *client)
{
	struct maximus *amp = i2c_get_clientdata(client);

	mutex_lock(&amp->lock);
	maximus_power_down(amp);
	mutex_unlock(&amp->lock);
}

static int maximus_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct maximus *amp;
	unsigned int revision;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;
	amp = devm_kzalloc(dev, sizeof(*amp), GFP_KERNEL);
	if (!amp)
		return -ENOMEM;
	amp->client = client;
	amp->regmap = devm_regmap_init_i2c(client, &maximus_regmap);
	if (IS_ERR(amp->regmap))
		return PTR_ERR(amp->regmap);
	ret = devm_regulator_get_enable(dev, "vddd");
	if (ret)
		return dev_err_probe(dev, ret, "Cannot enable vddd\n");
	ret = regmap_read(amp->regmap, MAXIMUS_REVISION, &revision);
	if (ret)
		return ret;
	if (revision != 0x0012)
		return dev_err_probe(dev, -ENODEV, "Unexpected amplifier revision %#x\n", revision);

	mutex_init(&amp->lock);
	i2c_set_clientdata(client, amp);
	amp->attenuation = DEFAULT_ATTENUATION;
	ret = maximus_power_down(amp);
	if (ret)
		return ret;

	return devm_snd_soc_register_component(dev, &maximus_component, &maximus_dai, 1);
}

static const struct of_device_id maximus_of_match[] = {
	{ .compatible = "nokia,eos-maximus" },
	{ }
};
MODULE_DEVICE_TABLE(of, maximus_of_match);

static struct i2c_driver maximus_driver = {
	.driver = {
		.name = "lumia-maximus",
		.of_match_table = maximus_of_match,
	},
	.probe = maximus_probe,
	.remove = maximus_i2c_shutdown,
	.shutdown = maximus_i2c_shutdown,
};
module_i2c_driver(maximus_driver);

MODULE_FIRMWARE(MAXIMUS_FW "dsp1.patch");
MODULE_FIRMWARE(MAXIMUS_FW "dsp2.patch");
MODULE_FIRMWARE(MAXIMUS_FW "Model.speaker");
MODULE_FIRMWARE(MAXIMUS_FW "AudioDefault.config");
MODULE_FIRMWARE(MAXIMUS_FW "AudioMax.preset");
MODULE_FIRMWARE(MAXIMUS_FW "AudioBiquads.bin");
MODULE_DESCRIPTION("Nokia Lumia 1020 TFA9887 speaker amplifier");
MODULE_LICENSE("GPL");
