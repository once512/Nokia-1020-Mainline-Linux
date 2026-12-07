// SPDX-License-Identifier: GPL-2.0-only
/* Nokia Lumia 1020 audio machine driver. */

#include <dt-bindings/sound/qcom,q6asm.h>
#include <dt-bindings/sound/qcom,q6dsp-lpass-ports.h>
#include <linux/clk.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <sound/control.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>

#include "common.h"

struct eos_audio {
	struct clk_bulk_data clocks[2];
	bool protected_speaker;
};

static int eos_capture_link_init(struct snd_soc_pcm_runtime *rtd)
{
	const unsigned int tx_channel = 128;

	return snd_soc_dai_set_channel_map(snd_soc_rtd_to_cpu(rtd, 0), 1,
					   &tx_channel, 0, NULL);
}

static int eos_playback_link_init(struct snd_soc_pcm_runtime *rtd)
{
	return snd_soc_dai_set_fmt(snd_soc_rtd_to_cpu(rtd, 0),
				   SND_SOC_DAIFMT_I2S | SND_SOC_DAIFMT_NB_NF |
				   SND_SOC_DAIFMT_BP_FP);
}

static int eos_playback_startup(struct snd_pcm_substream *substream)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct eos_audio *audio = snd_soc_card_get_drvdata(rtd->card);

	return clk_bulk_prepare_enable(ARRAY_SIZE(audio->clocks), audio->clocks);
}

static void eos_playback_shutdown(struct snd_pcm_substream *substream)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct eos_audio *audio = snd_soc_card_get_drvdata(rtd->card);

	clk_bulk_disable_unprepare(ARRAY_SIZE(audio->clocks), audio->clocks);
}

static const struct snd_soc_ops eos_playback_ops = {
	.startup = eos_playback_startup,
	.shutdown = eos_playback_shutdown,
};

static int eos_audio_late_probe(struct snd_soc_card *card)
{
	struct eos_audio *audio = snd_soc_card_get_drvdata(card);
	struct snd_ctl_elem_value *value;
	struct snd_kcontrol *mixer;
	int ret;

	if (!audio->protected_speaker)
		return 0;

	/* Register the DAPM mixer before selecting the board's playback route. */
	ret = snd_soc_dapm_new_widgets(card);
	if (ret)
		return ret;
	mixer = snd_soc_card_get_kcontrol(card, "PRI_MI2S_RX Audio Mixer MultiMedia2");
	if (!mixer)
		return -ENODEV;

	value = kzalloc(sizeof(*value), GFP_KERNEL);
	if (!value)
		return -ENOMEM;
	value->value.integer.value[0] = 1;
	ret = mixer->put(mixer, value);
	kfree(value);
	return ret < 0 ? ret : 0;
}

static int eos_audio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct eos_audio *audio;
	struct snd_soc_dai_link *link;
	struct snd_soc_card *card;
	int i, ret;

	card = devm_kzalloc(dev, sizeof(*card), GFP_KERNEL);
	if (!card)
		return -ENOMEM;
	card->dev = dev;
	card->owner = THIS_MODULE;
	card->late_probe = eos_audio_late_probe;
	ret = qcom_snd_parse_of(card);
	if (ret)
		return ret;
	audio = devm_kzalloc(dev, sizeof(*audio), GFP_KERNEL);
	if (!audio)
		return -ENOMEM;
	audio->clocks[0].id = "mi2s-osr";
	audio->clocks[1].id = "mi2s-bit";
	ret = devm_clk_bulk_get_optional(dev, ARRAY_SIZE(audio->clocks), audio->clocks);
	if (ret)
		return ret;
	snd_soc_card_set_drvdata(card, audio);

	for_each_card_prelinks(card, i, link) {
		if (link->id == PRIMARY_MI2S_RX) {
			if (!audio->clocks[0].clk || !audio->clocks[1].clk)
				return -EINVAL;
			link->playback_only = 1;
			link->no_pcm = 1;
			link->dynamic = 0;
			audio->protected_speaker = !!link->codecs[0].of_node;
			link->nonatomic = audio->protected_speaker;
			link->init = eos_playback_link_init;
			link->ops = &eos_playback_ops;
			continue;
		}
		if (link->id == MSM_FRONTEND_DAI_MULTIMEDIA2)
			link->playback_only = 1;
		else
			link->capture_only = 1;
		if (link->no_pcm) {
			if (link->id != SLIMBUS_0_TX)
				return -EINVAL;
			link->init = eos_capture_link_init;
		} else {
			link->dynamic = 1;
			link->dpcm_merged_chan = 1;
			link->dpcm_merged_rate = 1;
			link->dpcm_merged_format = 1;
		}
	}
	if (audio->protected_speaker)
		for_each_card_prelinks(card, i, link)
			if (!link->no_pcm && link->id == MSM_FRONTEND_DAI_MULTIMEDIA2)
				link->nonatomic = 1;

	return devm_snd_soc_register_card(dev, card);
}

static const struct of_device_id eos_audio_match[] = {
	{ .compatible = "nokia,eos-audio" },
	{ }
};
MODULE_DEVICE_TABLE(of, eos_audio_match);

static struct platform_driver eos_audio_driver = {
	.probe = eos_audio_probe,
	.driver = {
		.name = "lumia-eos-audio",
		.of_match_table = eos_audio_match,
		.pm = &snd_soc_pm_ops,
	},
};
module_platform_driver(eos_audio_driver);

MODULE_DESCRIPTION("Nokia Lumia 1020 audio machine driver");
MODULE_LICENSE("GPL");
