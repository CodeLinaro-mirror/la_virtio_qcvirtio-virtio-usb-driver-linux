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

#define grp_name_prefix "port_otg_"

struct port_device_attribute {
	struct device_attribute dev_attr;
	int port_id;
};

static ssize_t state_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	char *next;
	unsigned int size, t;
	struct virtio_usb *vusb = dev_to_virtio(dev)->priv;
	struct virtio_usb_port *port;
	struct port_device_attribute *port_attr =
		container_of(attr, struct port_device_attribute, dev_attr);

	port = &vusb->vports[port_attr->port_id];
	next = buf;
	size = PAGE_SIZE;
	t = scnprintf(next, size, "%s\n",
		      (port->role == VIRTIO_USB_ROLE_HOST) ? "host" : "device");
	size -= t;
	next += t;

	return PAGE_SIZE - size;
}

static ssize_t bus_req_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	char *next;
	unsigned int size, t;
	struct virtio_usb *vusb = dev_to_virtio(dev)->priv;
	struct virtio_usb_port *port;
	struct port_device_attribute *port_attr =
		container_of(attr, struct port_device_attribute, dev_attr);

	pr_info("%s [%d]\n", __func__, port_attr->port_id);

	port = &vusb->vports[port_attr->port_id];
	next = buf;
	size = PAGE_SIZE;
	t = scnprintf(next, size, "%d\n", port->otg->bus_req);
	size -= t;
	next += t;

	return PAGE_SIZE - size;
}

static ssize_t bus_req_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct virtio_usb *vusb = dev_to_virtio(dev)->priv;
	struct virtio_usb_port *port;
	int port_id = 0;
	struct port_device_attribute *port_attr =
		container_of(attr, struct port_device_attribute, dev_attr);

	if (count > 2)
		return -EINVAL;

	port = &vusb->vports[port_attr->port_id];
	pr_info("%s set bus_req to %d for port %d\n", __func__,
		buf[0] == '0' ? 0 : 1, port_id);
	mutex_lock(&port->otg->lock);
	if (buf[0] == '0') {
		port->otg->bus_req = 0;
		pr_warn("%s we are in host mode, do nothing\n", __func__);
		if (port->otg->bus_drop) {
			pr_warn("%s bus_drop is TRUE, bus_req can't be set\n",
				__func__);
		}
	} else {
		port->otg->bus_req = 1;
		if (port->role == VIRTIO_USB_ROLE_DEVICE) {
			pr_warn("%s we are in peripheral mode, switch role\n",
				__func__);
			schedule_work(&vusb->otg->set_role_work);
		}
	}
	mutex_unlock(&port->otg->lock);
	return count;
}

static ssize_t bus_drop_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	char *next;
	unsigned int size, t;
	struct virtio_usb *vusb = dev_to_virtio(dev)->priv;
	struct virtio_usb_port *port;
	struct port_device_attribute *port_attr =
		container_of(attr, struct port_device_attribute, dev_attr);

	pr_info("%s [%d]\n", __func__, port_attr->port_id);

	port = &vusb->vports[port_attr->port_id];
	next = buf;
	size = PAGE_SIZE;
	t = scnprintf(next, size, "%d\n", port->otg->bus_drop);
	size -= t;
	next += t;

	return PAGE_SIZE - size;
}

static ssize_t bus_drop_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct virtio_usb *vusb = dev_to_virtio(dev)->priv;
	struct virtio_usb_port *port;
	struct port_device_attribute *port_attr =
		container_of(attr, struct port_device_attribute, dev_attr);

	if (count > 2)
		return -EINVAL;

	port = &vusb->vports[port_attr->port_id];
	mutex_lock(&port->otg->lock);
	if (buf[0] == '0') {
		port->otg->bus_drop = 0;
	} else if (buf[0] == '1') {
		port->otg->bus_drop = 1;
		port->otg->bus_req = 0;
	}

	schedule_work(&vusb->otg->set_role_work);
	mutex_unlock(&port->otg->lock);

	return count;
}

static void virtio_usb_otg_event_process(struct virtio_usb_event *event)
{
	struct virtio_usb *vusb = event->vusb;
	struct virtio_usb_otg_event *evt = virtio_usb_event_buf(event);
	int port_id = le32_to_cpu(evt->port), new_role;

	switch (le32_to_cpu(evt->code)) {
	case VIRTIO_USB_EVT_OTG_CHANGE_ROLE:
		pr_info("%s VIRTIO_USB_EVT_OTG_CHANGE_ROLE\n", __func__);
		break;
	default:
		pr_err("%s wrong event code %d\n", __func__,
		       le32_to_cpu(evt->code));
		return;
	}

	pr_info("%s old_role %d\n", __func__, vusb->vports[port_id].role);
	new_role = otg_get_role(vusb, le32_to_cpu(evt->port));
	if (new_role < 0)
		pr_err("OTG current device role getting failed\n");
	vusb->vports[port_id].role = new_role;
	pr_info("%s new_role %d\n", __func__, new_role);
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

static void vports_otg_deinit(struct virtio_usb *vusb)
{
	struct attribute_group *sysfs_port;
	struct device *dev = &vusb->vdev->dev;

	for (int i = 0, j = 0; i < vusb->nports; ++i) {
		if (!vusb->vports[i].is_otg)
			continue;

		sysfs_port = &vusb->otg->sysfs_ports[j++];
		sysfs_remove_group(&dev->kobj, sysfs_port);
		kfree(sysfs_port->name);
		for (int j = 0; sysfs_port->attrs[j]; j++) {
			struct port_device_attribute *port_attr = container_of(
				(struct device_attribute *)sysfs_port->attrs[j],
				struct port_device_attribute, dev_attr);

			kfree(port_attr->dev_attr.attr.name);
			kfree(port_attr);
		}
	}
}

static int port_otg_init(struct virtio_usb *vusb, int port_id, int grp_idx)
{
	struct device *dev = &vusb->vdev->dev;
	struct virtio_usb_port *port = &vusb->vports[port_id];
	struct port_device_attribute *a_state = NULL, *a_bus_req = NULL,
				     *a_bus_drop = NULL;
	struct attribute **attrs = NULL;
	int rc = 0;

	port->otg = devm_kzalloc(dev, sizeof(*port->otg), GFP_KERNEL);
	if (!port->otg)
		return -ENOMEM;

	port->otg->vusb = vusb;

	mutex_init(&port->otg->lock);

	a_state = kzalloc(sizeof(*a_state), GFP_KERNEL);
	a_bus_req = kzalloc(sizeof(*a_bus_req), GFP_KERNEL);
	a_bus_drop = kzalloc(sizeof(*a_bus_drop), GFP_KERNEL);
	attrs = kcalloc(4, sizeof(*attrs), GFP_KERNEL);
	if (!a_state || !a_bus_req || !a_bus_drop || !attrs) {
		pr_err("%s ENOMEM %d\n", __func__, __LINE__);
		rc = -ENOMEM;
		goto error;
	}
	a_state->port_id = a_bus_req->port_id = a_bus_drop->port_id = port_id;
	a_state->dev_attr.attr.name = kstrdup("state", GFP_KERNEL);
	a_state->dev_attr.attr.mode = 0444;
	a_state->dev_attr.show = state_show;
	a_state->dev_attr.store = NULL;

	a_bus_req->dev_attr.attr.name = kstrdup("bus_req", GFP_KERNEL);
	a_bus_req->dev_attr.attr.mode = 0644;
	a_bus_req->dev_attr.show = bus_req_show;
	a_bus_req->dev_attr.store = bus_req_store;

	a_bus_drop->dev_attr.attr.name = kstrdup("bus_drop", GFP_KERNEL);
	a_bus_drop->dev_attr.attr.mode = 0644;
	a_bus_drop->dev_attr.show = bus_drop_show;
	a_bus_drop->dev_attr.store = bus_drop_store;

	attrs[0] = (struct attribute *)&a_state->dev_attr;
	attrs[1] = (struct attribute *)&a_bus_req->dev_attr;
	attrs[2] = (struct attribute *)&a_bus_drop->dev_attr;
	attrs[3] = NULL;

	vusb->otg->sysfs_ports[grp_idx].name =
		kasprintf(GFP_KERNEL, "%s%d", grp_name_prefix, port_id);
	vusb->otg->sysfs_ports[grp_idx].attrs = attrs;

	rc = sysfs_create_group(&dev->kobj, &vusb->otg->sysfs_ports[grp_idx]);
	if (rc) {
		dev_err(dev, "Can't register sysfs entry: %d\n", rc);
		goto error;
	}
	return 0;
error:
	kfree(vusb->otg->sysfs_ports[grp_idx].name);
	kfree(a_state);
	kfree(a_bus_req);
	kfree(a_bus_drop);
	kfree(attrs);
	return rc;
}

int otg_init(struct virtio_usb *vusb)
{
	int rc, i, j, otg_port_count = 0;
	struct device *dev = &vusb->vdev->dev;
	struct virtio_usb_otg *otg =
		devm_kzalloc(dev, sizeof(*otg), GFP_KERNEL);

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

	for (i = 0; i < vusb->nports; i++)
		if (vusb->vports[i].is_otg)
			otg_port_count++;
	pr_info("%s otg_port_count %d\n", __func__, otg_port_count);

	if (!otg_port_count)
		return 0;

	otg->sysfs_ports =
		kcalloc(otg_port_count, sizeof(*otg->sysfs_ports), GFP_KERNEL);
	if (!otg->sysfs_ports)
		return -ENOMEM;

	for (i = 0, j = 0; i < vusb->nports; i++)
		if (vusb->vports[i].is_otg) {
			if (port_otg_init(vusb, i, j++)) {
				pr_info("%s ENOMEM %d\n", __func__, __LINE__);
				kfree(otg->sysfs_ports);
				return -ENOMEM;
			}
		}
	return 0;
}

void otg_deinit(struct virtio_usb *vusb)
{
	struct virtio_usb_otg *otg = vusb->otg;

	vports_otg_deinit(vusb);
	kfree(otg->sysfs_ports);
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
void virtio_usb_otg_evt_notify_cb(struct virtqueue *vqueue)
{
	struct virtio_usb *vusb = vqueue->vdev->priv;

	schedule_work(&vusb->otg->event_process_work);
}

/* Send an OTG command and get a response.
 *
 * The function is implemented as synchronous. Design pattern is
 * virtio_can.c/virtio_can_send_ctrl_msg()
 */
int otg_get_role(struct virtio_usb *vusb, uint32_t port_id)
{
	struct scatterlist sg_out, sg_in, *sgs[2] = { &sg_out, &sg_in };
	struct virtqueue *vq = vusb->vqueues[VIRTIO_USB_VQ_OTG_COMMAND]->vqueue;
	unsigned int len;
	int role = -1;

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

	role = le32_to_cpu(msg->cmd_role.role);

	if ((role != VIRTIO_USB_ROLE_HOST) && (role != VIRTIO_USB_ROLE_DEVICE))
		pr_err("%s - wrong role (%d)\n", __func__, role);
	else
		pr_info("%s otg_role %s\n", __func__,
			role == VIRTIO_USB_ROLE_HOST ?
				"VIRTIO_USB_ROLE_HOST" :
				"VIRTIO_USB_ROLE_DEVICE");

exit:
	kfree(msg);
	mutex_unlock(&vusb->otg->lock);
	return role;
}

void virtio_usb_otg_cmd_notify_cb(struct virtqueue *vqueue)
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
