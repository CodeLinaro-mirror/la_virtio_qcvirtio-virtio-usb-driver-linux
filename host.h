/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * virtio_usb: VirtIO USB device
 *
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#ifndef VIRTIO_USB_HOST_H
#define VIRTIO_USB_HOST_H

#include <linux/slab.h>
#include <linux/usb.h>
#include <linux/usb/hcd.h>
#include <linux/virtio.h>

#include <uapi/linux/usb/ch11.h>
#include <uapi/linux/usb/ch9.h>

#include "controller.h"

/**
 * struct virtio_usb_port_hs_status - High speed port wPortStatus
 * See USB 2.0 spec Table 11-21
 */
struct virtio_usb_port_hs_status {
	u16 connect : 1;
	u16 enable : 1;
	u16 suspend : 1;
	u16 over_current : 1;
	u16 reset : 1;
	u16 reserved0 : 3;
	u16 power : 1;
	u16 low_speed : 1;
	u16 high_speed : 1;
	u16 test_mode : 1;
	u16 indicator_control : 1;
	u16 reserved1 : 3;
};

/**
 * virtio_usb_port_hs_change - High speed port wPortChange
 * See USB 2.0 spec Table 11-22
 */
struct virtio_usb_port_hs_change {
	u16 connect : 1;
	u16 enable : 1;
	u16 suspend : 1;
	u16 over_current : 1;
	u16 reset : 1;
	u16 reserved : 11;
};

/**
 * struct virtio_usb_port_ss_status - Super speed port wPortStatus
 * See USB 3.1 spec Table 10-13.
 */
struct virtio_usb_port_ss_status {
	u16 connect : 1;
	u16 enable : 1;
	u16 reserved0 : 1;
	u16 over_current : 1;
	u16 reset : 1;
	u16 link_state : 4;
	u16 power : 1;
	u16 speed : 3;
	u16 reserved1 : 3;
};

/**
 * struct virtio_usb_port_ss_change - Super speed port wPortChange.
 * See USB 3.1 spec Table 10-14.
 */
struct virtio_usb_port_ss_change {
	u16 connect : 1;
	u16 reserved0 : 2;
	u16 over_current : 1;
	u16 reset : 1;
	u16 bh_reset : 1;
	u16 link_state : 1;
	u16 config_error : 1;
	u16 reserved1 : 8;
};

/**
 * struct virtio_usb_hc_port - VirtIO USB host controller port.
 * @vhcd: VirtIO USB host controller device
 * @pending_urb_list: Pending URB list to the port
 * @speed: Speed of current device connected to the port
 * @port_id: Id of the port
 * @lock: Spinlock that protects fields shared by interrupt handlers and
 *        hcd operation callback
 * @hs: High speed Port Status and Port Change structure
 * @ss: Super speed Port Status and Port Change structure
 */
struct virtio_usb_hc_port {
	struct virtio_usb_hc *vhcd;
	struct list_head pending_urb_list;
	enum usb_device_speed speed;
	u32 port_id;
	spinlock_t lock;
	struct {
		/* USB 2.0 port status bits */
		union {
			struct virtio_usb_port_hs_status bits;
			u16 value;
		} status;
		/* USB 2.0 port status change bits */
		union {
			struct virtio_usb_port_hs_change bits;
			u16 value;
		} change;
	} hs;
	struct {
		/* USB 3.0 port status bits */
		union {
			struct virtio_usb_port_ss_status bits;
			u16 value;
		} status;
		/* USB 3.0 port status change bits */
		union {
			struct virtio_usb_port_ss_change bits;
			u16 value;
		} change;
	} ss;
};

/**
 * struct virtio_usb_hc - VirtIO USB Host controller (USBHC) device.
 * @vusb: VirtIO usb device
 * @hs: High speed usb_hcd
 * @ss: Super speed usb_hcd
 * @ports: Device ports
 * @nports: Number of ports supported by the device
 * @hcqs: Pointer to host virtqueue wrappers
 * @data_rx_work: Kernel work to handle the data message completion.
 * @lock: Spinlock that protects host state
 */
struct virtio_usb_hc {
	struct virtio_usb *vusb;
	struct usb_hcd *hs;
	struct usb_hcd *ss;
	struct virtio_usb_hc_port *ports;
	unsigned int nports;
	struct virtio_usb_queue **hcqs;
	struct work_struct data_rx_work;
	spinlock_t lock;
};

extern struct virtio_usb_queue host_vqueues[VIRTIO_USB_VQ_HOST_MAX];

/**
 * vhcd_get() - Get pointer to VirtIO USB host controller device stored
 * as hcd_priv of usb_hcd.
 * @hcd: usb_hcd
 *
 * Context: Any context.
 * Return: Pointer to VirtIO USB host controller device
 */
static inline struct virtio_usb_hc *vhcd_get(struct usb_hcd *hcd)
{
	return ((void **)hcd->hcd_priv)[0];
}

/**
 * vhcd_set() - Set pointer to VirtIO USB host controller device in
 * hcd_priv of usb_hcd.
 * @hcd: usb_hcd
 * @vhcd: VirtIO usb host controller device
 *
 * Context: Any context.
 */
static inline void vhcd_set(struct usb_hcd *hcd, struct virtio_usb_hc *vhcd)
{
	((void **)hcd->hcd_priv)[0] = vhcd;
}

/**
 * port_vhcd_get() - Get usb_hcd corresponding to the port
 * @port: VirtIO usb host controller port
 *
 * Context: Any context.
 * Return: Pointer to usb_hcd
 */
static inline struct usb_hcd *port_vhcd_get(struct virtio_usb_hc_port *port)
{
	return port->speed == USB_SPEED_SUPER ? port->vhcd->ss : port->vhcd->hs;
}

int virtio_usb_hc_init(struct virtio_usb *vusb,
		       struct virtio_usb_queue **queues);
int virtio_usb_hc_deinit(struct virtio_usb *vusb);

#endif
