// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * virtio_usb: VirtIO USB device
 *
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include "controller.h"

extern int otg_init(struct virtio_usb *vusb);
extern void otg_deinit(struct virtio_usb *vusb);
extern int otg_get_role(struct virtio_usb *vusb, uint32_t port_id);

struct virtio_usb_port_otg {
	struct virtio_usb *vusb;
	struct mutex lock;
	int bus_req;
	int bus_drop;
};

struct virtio_usb_otg {
	struct virtio_usb *vusb;
	struct mutex lock;
	struct completion completion;
	struct work_struct set_role_work;
	struct work_struct event_process_work;
	struct attribute_group *sysfs_ports;
};

extern struct virtio_usb_queue otg_vqueues[VIRTIO_USB_VQ_OTG_MAX];
