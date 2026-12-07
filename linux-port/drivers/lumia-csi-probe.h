/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LUMIA_CSI_PROBE_H
#define LUMIA_CSI_PROBE_H

int lumia_csi_test_sensor_frame(unsigned int bpp, unsigned int width, unsigned int height,
			  int (*stream)(void *), void *context);

#endif
