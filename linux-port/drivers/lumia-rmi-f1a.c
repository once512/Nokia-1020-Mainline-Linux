// SPDX-License-Identifier: GPL-2.0-only
/*
 * Synaptics RMI4 Function 1A (0D Capacitive Buttons) Driver
 * for Nokia Lumia 1020 (RM-875 / eos, Synaptics S3400 / PLG0150-02).
 *
 * Binds to rmi4-00.fn1a on the mainline rmi4 bus and exposes the three
 * front capacitive keys (Back, Home/Windows, Search) as a Linux input device.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/input.h>
#include <linux/of.h>
#include <linux/rmi.h>
#include "rmi_bus.h"

#define RMI_F1A_MAX_BUTTONS		8

/* Query 0 */
#define RMI_F1A_Q0_MAX_BTN_MASK		0x07

/* Query 1 */
#define RMI_F1A_Q1_HAS_GENERAL_CTRL	BIT(0)
#define RMI_F1A_Q1_HAS_INT_ENABLE	BIT(1)
#define RMI_F1A_Q1_HAS_MULTIBTN_SEL	BIT(2)
#define RMI_F1A_Q1_HAS_TX_RX_MAP	BIT(3)
#define RMI_F1A_Q1_HAS_PERBTN_THRESH	BIT(4)
#define RMI_F1A_Q1_HAS_RELEASE_THRESH	BIT(5)
#define RMI_F1A_Q1_HAS_HYSTERESIS	BIT(6)
#define RMI_F1A_Q1_HAS_FILTER_STRENGTH	BIT(7)

static unsigned int keycodes[RMI_F1A_MAX_BUTTONS] = {
	KEY_BACK,
	KEY_HOMEPAGE,
	KEY_SEARCH,
};
static int num_keycodes = 3;
module_param_array(keycodes, uint, &num_keycodes, 0444);
MODULE_PARM_DESC(keycodes, "Linux keycodes for F1A capacitive buttons (default: BACK, HOMEPAGE, SEARCH)");

static bool debug;
module_param(debug, bool, 0644);
MODULE_PARM_DESC(debug, "Log F1A button press/release events to dmesg");

struct f1a_data {
	struct rmi_function *fn;
	struct input_dev *input;
	u8 query[2];
	u8 button_count;
	u8 data_len;
	u16 int_en_addr;
	bool has_int_en;
	u8 last_state;
	u32 keymap[RMI_F1A_MAX_BUTTONS];
};

static struct rmi_function *f1a_late_bind_fn;

static ssize_t button_state_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct rmi_function *fn = to_rmi_function(dev);
	struct f1a_data *f1a = dev_get_drvdata(dev);
	u8 val = 0;
	int ret;

	ret = rmi_read(fn->rmi_dev, fn->fd.data_base_addr, &val);
	if (ret < 0)
		return ret;

	return sysfs_emit(buf, "0x%02x (count=%u last=0x%02x)\n",
			  val, f1a->button_count, f1a->last_state);
}
static DEVICE_ATTR_RO(button_state);

static int rmi_f1a_config(struct rmi_function *fn)
{
	struct f1a_data *f1a = dev_get_drvdata(&fn->dev);
	struct rmi_driver *drv = fn->rmi_dev->driver;
	int ret;

	if (!f1a)
		return 0;

	if (f1a->has_int_en) {
		u8 mask = 0;
		u8 cur = 0;
		int i;

		for (i = 0; i < f1a->button_count; i++) {
			if (f1a->keymap[i] != KEY_RESERVED)
				mask |= BIT(i);
		}

		ret = rmi_read(fn->rmi_dev, f1a->int_en_addr, &cur);
		if (ret == 0 && cur != mask) {
			ret = rmi_write(fn->rmi_dev, f1a->int_en_addr, mask);
			if (ret < 0)
				dev_warn(&fn->dev, "F1A: failed to set per-button IRQ mask 0x%02x: %d\n",
					 mask, ret);
			else
				dev_info(&fn->dev, "F1A: updated int_en @0x%04x: 0x%02x -> 0x%02x\n",
					 f1a->int_en_addr, cur, mask);
		}
	}

	if (drv && drv->set_irq_bits) {
		ret = drv->set_irq_bits(fn->rmi_dev, fn->irq_mask);
		if (ret < 0) {
			dev_err(&fn->dev, "F1A: set_irq_bits failed: %d\n", ret);
			return ret;
		}
	}

	return 0;
}

static irqreturn_t rmi_f1a_attention(int irq, void *ctx)
{
	struct rmi_function *fn = ctx;
	struct f1a_data *f1a = dev_get_drvdata(&fn->dev);
	struct rmi_driver_data *drvdata = dev_get_drvdata(&fn->rmi_dev->dev);
	u8 state = 0;
	int ret, i;
	bool changed = false;

	if (drvdata->attn_data.data) {
		if (drvdata->attn_data.size < f1a->data_len) {
			dev_warn(&fn->dev, "F1A: attention payload too short (%zu < %u)\n",
				 drvdata->attn_data.size, f1a->data_len);
			return IRQ_HANDLED;
		}
		state = *(const u8 *)drvdata->attn_data.data;
		drvdata->attn_data.data += f1a->data_len;
		drvdata->attn_data.size -= f1a->data_len;
	} else {
		ret = rmi_read(fn->rmi_dev, fn->fd.data_base_addr, &state);
		if (ret < 0) {
			dev_err(&fn->dev, "F1A: failed to read data @0x%04x: %d\n",
				fn->fd.data_base_addr, ret);
			return IRQ_HANDLED;
		}
	}

	for (i = 0; i < f1a->button_count; i++) {
		bool down = !!(state & BIT(i));
		bool prev = !!(f1a->last_state & BIT(i));

		if (down != prev) {
			changed = true;
			if (f1a->keymap[i] != KEY_RESERVED)
				input_report_key(f1a->input, f1a->keymap[i], down);
			if (debug)
				dev_info(&fn->dev, "F1A btn[%d] code=%u %s (raw=0x%02x)\n",
					 i, f1a->keymap[i],
					 down ? "DOWN" : "UP", state);
		}
	}

	if (changed) {
		input_sync(f1a->input);
		f1a->last_state = state;
	}

	return IRQ_HANDLED;
}

static int rmi_f1a_probe(struct rmi_function *fn)
{
	struct f1a_data *f1a;
	struct input_dev *input;
	u8 ctrl_dump[4] = { 0 };
	u8 init_data = 0;
	u32 of_keys[RMI_F1A_MAX_BUTTONS];
	int ret, i, of_count = 0;

	f1a = devm_kzalloc(&fn->dev, sizeof(*f1a), GFP_KERNEL);
	if (!f1a)
		return -ENOMEM;

	f1a->fn = fn;
	dev_set_drvdata(&fn->dev, f1a);

	ret = rmi_read_block(fn->rmi_dev, fn->fd.query_base_addr,
			     f1a->query, sizeof(f1a->query));
	if (ret < 0) {
		dev_err(&fn->dev, "F1A: failed to read query regs @0x%04x: %d\n",
			fn->fd.query_base_addr, ret);
		return ret;
	}

	f1a->button_count = (f1a->query[0] & RMI_F1A_Q0_MAX_BTN_MASK) + 1;
	if (f1a->button_count > RMI_F1A_MAX_BUTTONS)
		f1a->button_count = RMI_F1A_MAX_BUTTONS;
	f1a->data_len = DIV_ROUND_UP(f1a->button_count, 8);

	f1a->has_int_en = !!(f1a->query[1] & RMI_F1A_Q1_HAS_INT_ENABLE);
	f1a->int_en_addr = fn->fd.control_base_addr +
			   ((f1a->query[1] & RMI_F1A_Q1_HAS_GENERAL_CTRL) ? 1 : 0);

	rmi_read_block(fn->rmi_dev, fn->fd.control_base_addr, ctrl_dump, sizeof(ctrl_dump));
	rmi_read(fn->rmi_dev, fn->fd.data_base_addr, &init_data);

	dev_info(&fn->dev,
		 "F1A 0D buttons: count=%u q=[0x%02x 0x%02x] ctrl@0x%04x=[%02x %02x %02x %02x] data@0x%04x=0x%02x irq_pos=%u num_irqs=%u\n",
		 f1a->button_count, f1a->query[0], f1a->query[1],
		 fn->fd.control_base_addr,
		 ctrl_dump[0], ctrl_dump[1], ctrl_dump[2], ctrl_dump[3],
		 fn->fd.data_base_addr, init_data,
		 fn->irq_pos, fn->num_of_irqs);

	if (fn->dev.of_node) {
		of_count = of_property_count_u32_elems(fn->dev.of_node, "linux,keycodes");
		if (of_count > 0) {
			if (of_count > RMI_F1A_MAX_BUTTONS)
				of_count = RMI_F1A_MAX_BUTTONS;
			if (of_property_read_u32_array(fn->dev.of_node, "linux,keycodes",
						       of_keys, of_count))
				of_count = 0;
		}
	}

	input = devm_input_allocate_device(&fn->dev);
	if (!input)
		return -ENOMEM;

	input->name = "Nokia Lumia 1020 Capacitive Buttons";
	input->phys = "rmi4-00.fn1a/input0";
	input->id.bustype = BUS_I2C;
	input->id.vendor = 0x06cb;
	input->dev.parent = &fn->dev;

	__set_bit(EV_KEY, input->evbit);
	for (i = 0; i < f1a->button_count; i++) {
		u32 code = KEY_RESERVED;

		if (i < of_count)
			code = of_keys[i];
		else if (i < num_keycodes)
			code = keycodes[i];

		f1a->keymap[i] = code;
		if (code != KEY_RESERVED)
			__set_bit(code, input->keybit);
	}

	input->keycode = f1a->keymap;
	input->keycodesize = sizeof(f1a->keymap[0]);
	input->keycodemax = f1a->button_count;

	ret = input_register_device(input);
	if (ret) {
		dev_err(&fn->dev, "F1A: failed to register input device: %d\n", ret);
		return ret;
	}
	f1a->input = input;

	ret = device_create_file(&fn->dev, &dev_attr_button_state);
	if (ret)
		dev_warn(&fn->dev, "F1A: failed to create sysfs button_state: %d\n", ret);

	f1a_late_bind_fn = fn;
	return 0;
}

static void rmi_f1a_remove(struct rmi_function *fn)
{
	struct rmi_driver *drv = fn->rmi_dev->driver;

	if (f1a_late_bind_fn == fn)
		f1a_late_bind_fn = NULL;

	if (drv && drv->clear_irq_bits)
		drv->clear_irq_bits(fn->rmi_dev, fn->irq_mask);

	device_remove_file(&fn->dev, &dev_attr_button_state);
}

static struct rmi_function_handler rmi_f1a_handler = {
	.driver = {
		.name = "rmi4_f1a",
	},
	.func = 0x1a,
	.probe = rmi_f1a_probe,
	.remove = rmi_f1a_remove,
	.config = rmi_f1a_config,
	.attention = rmi_f1a_attention,
};

static int __init lumia_rmi_f1a_init(void)
{
	int ret;

	f1a_late_bind_fn = NULL;
	ret = rmi_register_function_handler(&rmi_f1a_handler);
	if (ret)
		return ret;

	/*
	 * When loaded as a module after rmi_driver_probe() already completed,
	 * rmi_function_probe() creates the function IRQ mapping right after
	 * probe() returns, but does not invoke ->config(). Call it now to arm
	 * the F01 interrupt enable mask and fn_irq_bits.
	 */
	if (f1a_late_bind_fn)
		rmi_f1a_config(f1a_late_bind_fn);

	return 0;
}

static void __exit lumia_rmi_f1a_exit(void)
{
	rmi_unregister_function_handler(&rmi_f1a_handler);
}

module_init(lumia_rmi_f1a_init);
module_exit(lumia_rmi_f1a_exit);

MODULE_DESCRIPTION("Synaptics RMI4 F1A 0D Capacitive Buttons driver for Nokia Lumia 1020");
MODULE_LICENSE("GPL");
