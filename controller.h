/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * virtio-usb: Virtio usb device
 *
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#ifndef VIRTIO_USB_CONTROLLER_H
#define VIRTIO_USB_CONTROLLER_H

#include <linux/slab.h>
#include <linux/virtio.h>
#include <linux/virtio_config.h>

#include "include/uapi/linux/virtio_usb.h"

#define VIRTIO_USB_VQ_COMMAND_IDX 0
#define VIRTIO_USB_VQ_EVENT_IDX 1
#define VIRTIO_USB_VQ_DATA_IDX 2

#define VIRTIO_USB_VQ_HOST_MAX 3
#define VIRTIO_USB_VQ_DEV_MAX 3
#define VIRTIO_USB_VQ_OTG_MAX 2

struct virtio_usb_port {
	struct virtio_usb *vusb;
	bool is_otg;
	/*! Role (VIRTIO_USB_ROLE_[HOST|DEVICE]) */
	unsigned int role;

	/*! Device controller */
	struct virtio_usb_dc *vudc;
	struct virtio_usb_port_otg *otg;
};

/**
 * struct virtio_usb - VirtIO USB device.
 * @vdev: Underlying virtio device
 * @vqueues: Pointer to virtqueue wrappers.
 * @vhcd: Pointer to virtio usb host controller device
 * @vports: Pointer to the array of virtio_usb_port structures.
 * @nports: number of supported ports
 * @nvqs: number of virtqueues for the device
 * @host_role: flag indicating support for host role
 * @device_role: flag indicating support for device role
 * @switch_role: flag indicating support for dynamically switching roles
 */
struct virtio_usb {
	struct virtio_device *vdev;
	struct virtio_usb_queue **vqueues;
	struct virtio_usb_hc *vhcd;
	struct virtio_usb_port *vports;
	u32 nports;
	u32 nvqs;
	bool started;
	bool host_role;
	bool device_role;
	bool switch_role;
	struct work_struct vq_dev_data_rx_work;
	struct work_struct vq_dev_event_work;
	struct virtio_usb_otg *otg;
};

/**
 * struct virtio_usb_queue - Virtqueue wrapper structure.
 * @name: Name of the virtqueue.
 * @callback: Virtqueue notification callback function.
 * @vqueue: Underlying virtqueue.
 * @lock: Used to synchronize access to a virtqueue.
 * @process: queue process callback function
 * @stop: queue stop callback function
 */
struct virtio_usb_queue {
	const char *name;
	vq_callback_t *callback;
	struct virtqueue *vqueue;
	spinlock_t lock;
	void (*process)(struct virtio_usb *vusb, void *buf);
	void (*stop)(struct virtio_usb *vusb, struct virtio_usb_queue *vq);
};

/* Command completion timeout in milliseconds (module parameter). */
extern u32 virtio_usb_cmd_timeout_ms;

#endif /* VIRTIO_USB_CONTROLLER_H */
