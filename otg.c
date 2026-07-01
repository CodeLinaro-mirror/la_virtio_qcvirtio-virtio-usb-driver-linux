// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * virtio_usb: VirtIO USB device
 *
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <linux/mutex.h>
#include "controller.h"
#include "otg.h"
#include "vq_common.h"

// for usb_role enum from include/linux/usb/role.h
const char *role_switch_role_names[] = { "USB_ROLE_NONE", "USB_ROLE_HOST",
					 "USB_ROLE_DEVICE" };

static int vusb_set_role_cb(struct usb_role_switch *sw, enum usb_role role)
{
	struct virtio_usb_port *vport = usb_role_switch_get_drvdata(sw);

	pr_info("%s set_role to %s\n", __func__, role_switch_role_names[role]);
	mutex_lock(&vport->otg->lock);

	if (role == USB_ROLE_HOST && vport->role == VIRTIO_USB_ROLE_DEVICE) {
		pr_warn("%s we are in device role, switch to host\n", __func__);
		schedule_work(&vport->vusb->otg->set_role_work);
	}
	mutex_unlock(&vport->otg->lock);
	return 0;
}

static enum usb_role vusb_get_role_cb(struct usb_role_switch *sw)
{
	struct virtio_usb_port *vport = usb_role_switch_get_drvdata(sw);

	switch (vport->role) {
	case VIRTIO_USB_ROLE_HOST:
		return USB_ROLE_HOST;
	case VIRTIO_USB_ROLE_DEVICE:
		return USB_ROLE_DEVICE;
	default:
		return USB_ROLE_NONE;
	}
}

static void virtio_usb_otg_event_process(struct virtio_usb_event *event)
{
	struct virtio_usb *vusb = event->vusb;
	struct virtio_usb_otg_event *evt = virtio_usb_event_buf(event);
	int port_id = le32_to_cpu(evt->port);
	struct virtio_usb_port *vport = &vusb->vports[port_id];
	u32 status, role, supported_role;

	if (le32_to_cpu(evt->code) != VIRTIO_USB_EVT_OTG_CHANGE_ROLE) {
		pr_err("%s wrong event code %d\n", __func__,
		       le32_to_cpu(evt->code));
		return;
	}

	pr_info("%s VIRTIO_USB_EVT_OTG_CHANGE_ROLE curr_role %s\n", __func__,
		vport->role == VIRTIO_USB_ROLE_DEVICE ?
			"VIRTIO_USB_ROLE_DEVICE" :
			"VIRTIO_USB_ROLE_HOST");

	status = otg_get_role(vusb, port_id, &role, &supported_role);
	if (status != VIRTIO_USB_S_OK) {
		pr_err("%s otg_get_role status %d\n", __func__, status);
		return;
	}

	vport->role = role;
	vport->is_otg = supported_role & (1UL << VIRTIO_USB_F_SWITCH_ROLE);
	pr_info("%s The new role (%s) is set\n", __func__,
		role == VIRTIO_USB_ROLE_DEVICE ? "VIRTIO_USB_ROLE_DEVICE" :
						 "VIRTIO_USB_ROLE_HOST");
}

/**
 * virtio_usb_otg_event_work() - OTG event queue receive worker.
 * @work: Kernel work to handle event completion.
 *
 * Context: Process context.
 */
static void virtio_usb_otg_event_work(struct work_struct *work)
{
	struct virtio_usb_otg *otg =
		container_of(work, struct virtio_usb_otg, event_process_work);
	struct virtio_usb_queue *evtq =
		otg->vusb->vqueues[VIRTIO_USB_VQ_OTG_EVENT];
	u32 length;
	struct virtio_usb_event *event;

	pr_info("%s\n", __func__);
	spin_lock(&evtq->lock);
	do {
		while ((event = virtqueue_get_buf(evtq->vqueue, &length))) {
			spin_unlock(&evtq->lock);
			virtio_usb_otg_event_process(event);
			spin_lock(&evtq->lock);
			virtio_usb_event_send(event);
		}
		if (unlikely(virtqueue_is_broken(evtq->vqueue)))
			break;
	} while (!virtqueue_enable_cb(evtq->vqueue));
	spin_unlock(&evtq->lock);
}

/**
 * virtio_usb_otg_set_role_work() - OTG send command to device worker.
 *
 * Context: Process context.
 */
static void virtio_usb_otg_set_role_work(struct work_struct *work)
{
	struct virtio_usb_otg *otg =
		container_of(work, struct virtio_usb_otg, set_role_work);

	struct scatterlist sg_out, *sgs[] = { &sg_out };
	struct virtqueue *vq =
		otg->vusb->vqueues[VIRTIO_USB_VQ_OTG_COMMAND]->vqueue;
	unsigned int len;

	mutex_lock(&otg->lock);

	struct virtio_usb_otg_cmd_hdr *msg =
		kzalloc(sizeof(struct virtio_usb_otg_cmd_hdr), GFP_KERNEL);

	msg->code = cpu_to_le32(VIRTIO_USB_CMD_OTG_SWITCH_ROLE);
	sg_init_one(&sg_out, msg, sizeof(*msg));

	if (virtqueue_add_sgs(vq, sgs, 1u, 0u, msg, GFP_ATOMIC)) {
		pr_err("%s virtqueue_add_sgs error\n", __func__);
		goto end;
	}

	if (!virtqueue_kick(vq)) {
		pr_err("%s virtqueue_kick error\n", __func__);
		goto end;
	}

	while (!virtqueue_get_buf(vq, &len) && !virtqueue_is_broken(vq))
		wait_for_completion(&otg->completion);
	pr_info("%s success\n", __func__);

end:
	kfree(msg);
	mutex_unlock(&otg->lock);
}

/**
 * virtio_usb_otg_event_populate() - Add events to the otg event queue.
 * @vusb: VirtIO USB device.
 *
 * Context: Any context.
 * Return: 0 on success -errno on failure.
 */
static int virtio_usb_otg_event_populate(struct virtio_usb *vusb)
{
	struct virtio_usb_queue *otg_evt_queue =
		vusb->vqueues[VIRTIO_USB_VQ_OTG_EVENT];
	struct virtio_usb_event *events;

	events = virtio_usb_events_alloc(vusb, otg_evt_queue,
					 sizeof(struct virtio_usb_otg_event));

	return virtio_usb_events_populate(events);
}

static void otg_vports_deinit(struct virtio_usb *vusb)
{
	for (int i = 0; i < vusb->nports; ++i) {
		struct virtio_usb_port *vport = &vusb->vports[i];
		if (!vport->is_otg)
			continue;

		usb_role_switch_unregister(vport->otg->sw);
		vport->otg->sw = NULL;
		kfree(vport->otg->sysfs_name);
		vport->otg->sysfs_name = NULL;
	}
}

static int otg_vport_init(struct virtio_usb *vusb, int port_id)
{
	struct device *dev = &vusb->vdev->dev;
	struct virtio_usb_port *vport = &vusb->vports[port_id];
	struct virtio_usb_port_otg *vport_otg;
	struct usb_role_switch_desc desc = { 0 };

	vport_otg = devm_kzalloc(dev, sizeof(*vport_otg), GFP_KERNEL);
	if (!vport_otg)
		return -ENOMEM;

	vport_otg->vusb = vusb;
	vport_otg->sysfs_name = kasprintf(GFP_KERNEL, "port%u", port_id);

	mutex_init(&vport_otg->lock);

	desc.name = vport_otg->sysfs_name;
	desc.set = vusb_set_role_cb;
	desc.get = vusb_get_role_cb;
	desc.driver_data = vport;
	desc.fwnode = NULL;
	desc.allow_userspace_control = true;

	vport_otg->sw = usb_role_switch_register(dev, &desc);
	if (IS_ERR(vport_otg->sw)) {
		int rc = PTR_ERR(vport_otg->sw);
		dev_err(dev, "port%u: usb_role_switch_register() failed: %d\n",
			port_id, rc);
		vport_otg->sw = NULL;
		kfree(vport_otg->sysfs_name);
		vport_otg->sysfs_name = NULL;
		return rc;
	}

	vport->otg = vport_otg;
	return 0;
}

int otg_init(struct virtio_usb *vusb)
{
	int rc;
	struct virtio_usb_otg *otg =
		devm_kzalloc(&vusb->vdev->dev, sizeof(*otg), GFP_KERNEL);

	if (!otg)
		return -ENOMEM;

	otg->vusb = vusb;
	vusb->otg = otg;

	INIT_WORK((struct work_struct *)&otg->event_process_work,
		  virtio_usb_otg_event_work);
	INIT_WORK((struct work_struct *)&otg->set_role_work,
		  virtio_usb_otg_set_role_work);

	mutex_init(&otg->lock);

	rc = virtio_usb_otg_event_populate(vusb);
	if (rc)
		return rc;

	init_completion(&otg->completion);

	return 0;
}

int otg_sysfs_init(struct virtio_usb *vusb)
{
	int i, rc;

	for (i = 0; i < vusb->nports; i++)
		if (vusb->vports[i].is_otg) {
			rc = otg_vport_init(vusb, i);
			if (rc)
				return rc;
		}
	return 0;
}

void otg_deinit(struct virtio_usb *vusb)
{
	struct virtio_usb_otg *otg = vusb->otg;

	otg_vports_deinit(vusb);
	kfree(otg);
}

/**
 * virtio_usb_otg_evt_notify_cb() - OTG Event virtqueue notification callback
 * @vqueue: Underlying event virtqueue.
 *
 * This callback function is called upon a vring interrupt request from the
 * device.
 *
 * Context: Interrupt context.
 */
static void virtio_usb_otg_evt_notify_cb(struct virtqueue *vqueue)
{
	struct virtio_usb *vusb = vqueue->vdev->priv;

	schedule_work(&vusb->otg->event_process_work);
}

/* Send an OTG command and get a response.
 *
 * The function is implemented as synchronous. Design pattern is
 * virtio_can.c/virtio_can_send_ctrl_msg()
 */
u32 otg_get_role(struct virtio_usb *vusb, int port_id, u32 *role,
		 u32 *supported_role)
{
	struct scatterlist sg_out, sg_in, *sgs[2] = { &sg_out, &sg_in };
	struct virtqueue *vq = vusb->vqueues[VIRTIO_USB_VQ_OTG_COMMAND]->vqueue;
	unsigned int len;
	u32 status = VIRTIO_USB_S_ERR_INTERNAL;

	struct otg_get_role {
		struct virtio_usb_otg_cmd_hdr cmd_hdr;
		struct virtio_usb_otg_cmd_role cmd_role;
	} *msg = kzalloc(sizeof(struct otg_get_role), GFP_KERNEL);

	msg->cmd_hdr.code = cpu_to_le32(VIRTIO_USB_CMD_OTG_GET_ROLE);
	msg->cmd_hdr.port = cpu_to_le32(port_id);
	sg_init_one(&sg_out, &msg->cmd_hdr, sizeof(msg->cmd_hdr));
	sg_init_one(&sg_in, &msg->cmd_role, sizeof(msg->cmd_role));

	mutex_lock(&vusb->otg->lock);

	if (virtqueue_add_sgs(vq, sgs, 1u, 1u, msg, GFP_ATOMIC)) {
		pr_err("%s virtqueue_add_sgs error\n", __func__);
		goto exit;
	}

	if (!virtqueue_kick(vq)) {
		pr_err("%s virtqueue_kick error\n", __func__);
		goto exit;
	}

	while (!virtqueue_get_buf(vq, &len) && !virtqueue_is_broken(vq))
		wait_for_completion(&vusb->otg->completion);

	status = le32_to_cpu(msg->cmd_role.status.code);
	*role = le32_to_cpu(msg->cmd_role.role);
	*supported_role = le32_to_cpu(msg->cmd_role.supported_role);

	if (*role != VIRTIO_USB_ROLE_HOST && *role != VIRTIO_USB_ROLE_DEVICE)
		pr_err("%s - wrong role (%d)\n", __func__, *role);
	else {
		pr_info("%s otg_role %s\n", __func__,
			*role == VIRTIO_USB_ROLE_HOST ?
				"VIRTIO_USB_ROLE_HOST" :
				"VIRTIO_USB_ROLE_DEVICE");
	}

exit:
	kfree(msg);
	mutex_unlock(&vusb->otg->lock);
	return status;
}

static void virtio_usb_otg_cmd_notify_cb(struct virtqueue *vqueue)
{
	struct virtio_usb *vusb = vqueue->vdev->priv;

	complete(&vusb->otg->completion);
}

struct virtio_usb_queue otg_vqueues[VIRTIO_USB_VQ_OTG_MAX] = {
	[VIRTIO_USB_VQ_COMMAND_IDX] = {
		.callback = virtio_usb_otg_cmd_notify_cb,
		.name = "virtusb-otg-cmd",
		.process = NULL,
		.stop = NULL,
	},
	[VIRTIO_USB_VQ_EVENT_IDX] = {
		.callback = virtio_usb_otg_evt_notify_cb,
		.name = "virtusb-host-evt",
		.process = NULL,
		.stop = NULL,
	},
};
