// SPDX-License-Identifier: GPL-2.0-only
/* Read-only APR core state query for ADSP bring-up. */

#include <linux/completion.h>
#include <linux/module.h>
#include <linux/rpmsg.h>
#include <linux/slab.h>
#include <linux/soc/qcom/apr.h>
#include <linux/unaligned.h>

#define ADSP_GET_LOW_POWER_SEGMENTS	0x00012903
#define ADSP_LOW_POWER_RESPONSE		0x00012904
#define ADSP_GET_STATE		0x0001290c
#define ADSP_STATE_RESPONSE	0x0001290d
#define ADSP_GET_VERSIONS	0x00012905
#define ADSP_VERSION_RESPONSE	0x00012906

struct adsp_apr_probe {
	struct completion complete;
	u32 token;
	u32 opcode;
	u32 value;
};

static int adsp_apr_response(struct rpmsg_device *rpdev, void *data, int len,
			     void *priv, u32 src)
{
	struct adsp_apr_probe *probe = dev_get_drvdata(&rpdev->dev);
	const struct apr_hdr *header = data;
	const u8 *payload;
	unsigned int header_size, payload_size;

	if (!probe || len < sizeof(*header) || header->pkt_size != len ||
	    header->token != READ_ONCE(probe->token) ||
	    header->src_domain != APR_DOMAIN_ADSP)
		return 0;

	header_size = APR_HDR_FIELD_SIZE_BYTES(header->hdr_field);
	if (header_size < sizeof(*header) || header_size > len)
		return 0;
	payload = data + header_size;
	payload_size = len - header_size;
	if (payload_size < sizeof(u32))
		return 0;

	if (header->opcode == ADSP_LOW_POWER_RESPONSE ||
	    header->opcode == ADSP_STATE_RESPONSE ||
	    header->opcode == ADSP_VERSION_RESPONSE) {
		probe->value = get_unaligned_le32(payload);
	} else if (header->opcode == APR_BASIC_RSP_RESULT &&
		   payload_size >= 2 * sizeof(u32) &&
		   (get_unaligned_le32(payload) == ADSP_GET_LOW_POWER_SEGMENTS ||
		    get_unaligned_le32(payload) == ADSP_GET_STATE ||
		    get_unaligned_le32(payload) == ADSP_GET_VERSIONS)) {
		probe->value = get_unaligned_le32(payload + sizeof(u32));
	} else {
		return 0;
	}

	probe->opcode = header->opcode;
	complete(&probe->complete);
	return 0;
}

static int adsp_apr_probe(struct rpmsg_device *rpdev)
{
	struct apr_hdr request = {
		.hdr_field = APR_SEQ_CMD_HDR_FIELD,
		.pkt_size = sizeof(request),
		.src_svc = APR_SVC_ADSP_CORE,
		.src_domain = APR_DOMAIN_APPS,
		.dest_svc = APR_SVC_ADSP_CORE,
		.dest_domain = APR_DOMAIN_ADSP,
	};
	struct adsp_apr_probe *probe;
	int ret;
	static const u32 queries[] = {
		ADSP_GET_LOW_POWER_SEGMENTS, ADSP_GET_STATE, ADSP_GET_VERSIONS,
	};

	probe = devm_kzalloc(&rpdev->dev, sizeof(*probe), GFP_KERNEL);
	if (!probe)
		return -ENOMEM;

	init_completion(&probe->complete);
	dev_set_drvdata(&rpdev->dev, probe);
	for (unsigned int i = 0; i < ARRAY_SIZE(queries); i++) {
		request.token = i + 1;
		request.opcode = queries[i];
		WRITE_ONCE(probe->token, request.token);
		ret = rpmsg_send(rpdev->ept, &request, sizeof(request));
		if (ret)
			return dev_err_probe(&rpdev->dev, ret, "failed to send APR query\n");

		if (wait_for_completion_timeout(&probe->complete, msecs_to_jiffies(2000))) {
			dev_info(&rpdev->dev, "ADSP APR query %#x: response %#x, value %#x\n",
				 request.opcode, probe->opcode, probe->value);
			return 0;
		}
	}

	return dev_err_probe(&rpdev->dev, -ETIMEDOUT, "no APR response\n");
}

static const struct rpmsg_device_id adsp_apr_channels[] = {
	{ .name = "apr_audio_svc" },
	{ .name = "apr_apps2" },
	{ }
};
MODULE_DEVICE_TABLE(rpmsg, adsp_apr_channels);

static struct rpmsg_driver adsp_apr_driver = {
	.drv.name = "lumia-adsp-apr-probe",
	.id_table = adsp_apr_channels,
	.probe = adsp_apr_probe,
	.callback = adsp_apr_response,
};
module_rpmsg_driver(adsp_apr_driver);

MODULE_DESCRIPTION("Lumia audio DSP APR state probe");
MODULE_LICENSE("GPL");
