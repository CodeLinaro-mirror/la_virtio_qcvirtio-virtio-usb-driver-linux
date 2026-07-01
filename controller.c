// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * virtio_usb: VirtIO USB device
 *
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/version.h>

#include "controller.h"
#include "device.h"
#include "host.h"
#include "otg.h"
#include "vq_common.h"

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 9, 0)
/* missing e598960ff5e5 (virtio_config: LE config space accessors) */
#include "virtio_le_accessors.h"
#endif

u32 virtio_usb_cmd_timeout_ms = MSEC_PER_SEC;
module_param_named(cmd_timeout_ms, virtio_usb_cmd_timeout_ms, uint, 0644);
MODULE_PARM_DESC(cmd_timeout_ms, "Command completion timeout in milliseconds");

/**
 * virtio_usb_find_vqs() - Enumerate and initialize all virtqueues.
 * @vusb: VirtIO usb device.
 *
 * Context: Any context.
 * Return: 0 on success, -errno on failure.
 */
static int virtio_usb_find_vqs(struct virtio_usb *vusb)
{
	unsigned int nvqs = vusb->nvqs, i;
	struct virtqueue **vqs = NULL;
#if KERNEL_VERSION(6, 10, 0) > LINUX_VERSION_CODE
	const char **names = NULL;
	vq_callback_t **callbacks = NULL;
#endif
	int rc = -ENOMEM;

	vqs = kcalloc(nvqs, sizeof(void *), GFP_KERNEL);
	if (!vqs)
		return -ENOMEM;

	/* virtio_find_vqs() signature has changed since v6.10 */
#if KERNEL_VERSION(6, 10, 0) > LINUX_VERSION_CODE
	callbacks = kcalloc(nvqs, sizeof(*callbacks), GFP_KERNEL);
	names = kcalloc(nvqs, sizeof(*names), GFP_KERNEL);
	if (!callbacks || !names) {
		rc = -ENOMEM;
		kfree(callbacks);
		kfree(names);
		goto on_exit;
	}
	for (i = 0; i < nvqs; i++) {
		if (!vusb->vqueues[i])
			continue;
		callbacks[i] = vusb->vqueues[i]->callback;
		names[i] = vusb->vqueues[i]->name;
	}
	rc = virtio_find_vqs(vusb->vdev, nvqs, vqs, callbacks, names, NULL);

	kfree(callbacks);
	kfree(names);

#else
	struct virtqueue_info *vqs_info =
		kcalloc(nvqs, sizeof(*vqs_info), GFP_KERNEL);
	if (!vqs_info) {
		rc = -ENOMEM;
		goto on_exit;
	}
	for (i = 0; i < nvqs; i++) {
		if (!vusb->vqueues[i])
			continue;
		vqs_info[i].name = vusb->vqueues[i]->name;
		vqs_info[i].callback = vusb->vqueues[i]->callback;
	}
	rc = virtio_find_vqs(vusb->vdev, nvqs, vqs, vqs_info, NULL);

	kfree(vqs_info);
#endif

	for (i = 0; i < nvqs; i++) {
		if (!vusb->vqueues[i])
			continue;
		vusb->vqueues[i]->vqueue = vqs[i];
		spin_lock_init(&vusb->vqueues[i]->lock);
	}
on_exit:
	kfree(vqs);
	return rc;
}

/**
 * virtio_usb_validate() - Validate if the device can be started.
 * @vdev: VirtIO parent device.
 *
 * Context: Any context.
 * Return: 0 on success, -EINVAL on failure.
 */
static int virtio_usb_validate(struct virtio_device *vdev)
{
	if (!vdev->config->get) {
		dev_err(&vdev->dev, "configuration access disabled\n");
		return -EINVAL;
	}

	if (!virtio_has_feature(vdev, VIRTIO_F_VERSION_1)) {
		dev_err(&vdev->dev,
			"device does not comply with spec version 1.x\n");
		return -EINVAL;
	}

	if ((!(virtio_has_feature(vdev, VIRTIO_USB_F_HOST)) &&
	     !(virtio_has_feature(vdev, VIRTIO_USB_F_DEVICE)))) {
		dev_err(&vdev->dev,
			"device should at least support one role\n");
		return -EINVAL;
	}

	if ((!(virtio_has_feature(vdev, VIRTIO_USB_F_HOST)) ||
	     !(virtio_has_feature(vdev, VIRTIO_USB_F_DEVICE))) &&
	    virtio_has_feature(vdev, VIRTIO_USB_F_SWITCH_ROLE)) {
		dev_err(&vdev->dev,
			"OTG requires both (host and device) roles support\n");
		return -EINVAL;
	}

	if (!virtio_usb_cmd_timeout_ms) {
		dev_err(&vdev->dev, "msg_timeout_ms value cannot be zero\n");
		return -EINVAL;
	}

	return 0;
}

/**
 * virtio_usb_probe() - Probe VirtIO usb controller.
 * @vdev: VirtIO parent device.
 *
 * Context: Any context that permits to sleep.
 * Return: 0 on success, -errno on failure.
 */
static int virtio_usb_probe(struct virtio_device *vdev)
{
	struct virtio_usb *vusb;
	unsigned int nvqs = VIRTIO_USB_VQ_MAX;
	int rc = 0, i = 0, j = 0;

	vusb = devm_kzalloc(&vdev->dev, sizeof(*vusb), GFP_KERNEL);
	if (!vusb)
		return -ENOMEM;

	vusb->vdev = vdev;
	vdev->priv = vusb;

	virtio_cread_le(vdev, struct virtio_usb_config, ports, &vusb->nports);

	if (virtio_has_feature(vdev, VIRTIO_USB_F_HOST))
		vusb->host_role = 1;

	if (virtio_has_feature(vdev, VIRTIO_USB_F_DEVICE))
		vusb->device_role = 1;

	if (!vusb->host_role || !vusb->device_role)
		vusb->nvqs -= 2; // We do not need OTG queues

	if (virtio_has_feature(vdev, VIRTIO_USB_F_SWITCH_ROLE))
		vusb->switch_role = 1;

	dev_info(&vdev->dev, "%s nports %d (h_role %d dev_role %d)\n", __func__,
		 vusb->nports, vusb->host_role, vusb->device_role);

	vusb->vqueues = devm_kcalloc(&vdev->dev, nvqs, sizeof(*vusb->vqueues),
				     GFP_KERNEL);
	if (!vusb->vqueues)
		return -ENOMEM;

	vusb->nvqs = nvqs;

	for (i = VIRTIO_USB_VQ_HOST_COMMAND; i <= VIRTIO_USB_VQ_HOST_DATA; i++)
		vusb->vqueues[i] = &host_vqueues[i];

	for (i = VIRTIO_USB_VQ_DEV_COMMAND, j = 0; i <= VIRTIO_USB_VQ_DEV_DATA;
	     i++, j++)
		vusb->vqueues[i] = &dev_vqueues[j];

	if (vusb->host_role && vusb->device_role) {
		for (i = VIRTIO_USB_VQ_OTG_COMMAND, j = 0;
		     i <= VIRTIO_USB_VQ_OTG_EVENT; i++, j++)
			vusb->vqueues[i] = &otg_vqueues[j];
	}

	rc = virtio_usb_find_vqs(vusb);
	if (rc) {
		dev_err(&vdev->dev, "%s virtio_usb_find_vqs() error(%d)\n",
			__func__, rc);
		goto on_error;
	}

	if (vusb->host_role && vusb->device_role) {
		rc = otg_init(vusb);
		if (rc) {
			dev_err(&vdev->dev, "%s otg_init() error(%d)\n",
				__func__, rc);
			goto on_error;
		}
	}

	vusb->vports = devm_kcalloc(&vdev->dev, vusb->nports,
				    sizeof(*vusb->vports), GFP_KERNEL);

	if (vusb->device_role) {
		INIT_WORK((struct work_struct *)&vusb->vq_dev_event_work,
			  virtio_usb_dc_event_work);
		INIT_WORK((struct work_struct *)&vusb->vq_dev_data_rx_work,
			  virtio_usb_dc_data_work);

		rc = virtio_usb_dc_event_populate(vusb);
		if (rc) {
			dev_err(&vdev->dev,
				"%s virtio_usb_dc_event_populate() error(%d)\n",
				__func__, rc);
			goto on_error;
		}
	}

	virtio_device_ready(vdev);

	for (i = 0; i < vusb->nports; i++) {
		vusb->vports[i].vusb = vusb;

		if (vusb->host_role && !vusb->device_role) {
			// All vports are host virtualization support only.
			vusb->vports[i].role = VIRTIO_USB_ROLE_HOST;
		} else if (vusb->device_role && !vusb->host_role) {
			// All vports are UDC virtualization support only.
			vusb->vports[i].role = VIRTIO_USB_ROLE_DEVICE;
		} else {
			/*
			 * Both roles are supported, so need to ask each vport
			 * about supported and current roles;
			 */
			u32 status, role, supported_role;

			status = otg_get_role(vusb, i, &role, &supported_role);
			if (status != VIRTIO_USB_S_OK) {
				dev_err(&vdev->dev, "%s status(%d)\n", __func__,
					status);
				goto on_error;
			}
			vusb->vports[i].role = role;
			vusb->vports[i].is_otg =
				supported_role &
				(1UL << VIRTIO_USB_F_SWITCH_ROLE);

			if (vusb->vports[i].is_otg && !vusb->switch_role) {
				dev_err(&vdev->dev,
					"%s port%d switch_role not supported\n",
					__func__, i);
				goto on_error;
			}
			if ((vusb->vports[i].role != VIRTIO_USB_ROLE_HOST) &&
			    (vusb->vports[i].role != VIRTIO_USB_ROLE_DEVICE)) {
				dev_err(&vdev->dev, "%s port%d wrong role %d\n",
					__func__, i, vusb->vports[i].role);
				goto on_error;
			}
		}
	}

	for (i = 0; i < vusb->nports; i++)
		dev_info(&vdev->dev, "%s port[%d] VIRTIO_USB_F_%s is_otg %s\n",
			 __func__, i, vusb->vports[i].role ? "DEVICE" : "HOST",
			 vusb->vports[i].is_otg ? "TRUE" : "FALSE");

	if (vusb->host_role) {
		rc = virtio_usb_hc_init(vusb, vusb->vqueues);
		if (rc) {
			dev_err(&vdev->dev,
				"%s virtio_usb_hc_init() error(%d)\n", __func__,
				rc);
			goto on_error;
		}
	}

	for (i = 0; i < vusb->nports; i++) {
		if (vusb->vports[i].is_otg ||
		    vusb->vports[i].role == VIRTIO_USB_ROLE_DEVICE) {
			rc = virtio_usb_dc_init(
				vusb, &vusb->vqueues[VIRTIO_USB_VQ_DEV_COMMAND],
				i);
			if (rc) {
				dev_err(&vdev->dev,
					"%s virtio_usb_dc_init() error(%d)\n",
					__func__, rc);
				goto on_error;
			}
		}
	}

	if (vusb->host_role && vusb->device_role)
		if (otg_sysfs_init(vusb))
			goto on_error;

	WRITE_ONCE(vusb->started, true);
	if (vusb->device_role)
		schedule_work(&vusb->vq_dev_event_work);

	dev_info(&vdev->dev, "%s returns %d\n", __func__, rc);
	return rc;

on_error:
	dev_err(&vdev->dev, "%s failed(%d)\n", __func__, rc);
	return rc;
}

/**
 * virtio_usb_remove() - Remove VirtIO usb device.
 * @vdev: VirtIO parent device.
 *
 * Context: Any context that permits to sleep.
 */
static void virtio_usb_remove(struct virtio_device *vdev)
{
	struct virtio_usb *vusb = vdev->priv;
	int i;

	for (i = 0; i < vusb->nvqs; i++)
		vusb->vqueues[i]->stop(vusb, vusb->vqueues[i]);

	if (vusb->host_role)
		virtio_usb_hc_deinit(vusb);
	if (vusb->device_role)
		virtio_usb_dc_deinit(vusb);

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 17, 0)
	/* missing d9679d0013a6 (virtio: wrap config->reset calls) */
	vdev->config->reset(vdev);
#else
	virtio_reset_device(vdev);
#endif

	vdev->config->del_vqs(vdev);

	otg_deinit(vusb);
}

static const unsigned int virtio_usb_features[] = {
	VIRTIO_USB_F_HOST,
	VIRTIO_USB_F_DEVICE,
	VIRTIO_USB_F_SWITCH_ROLE,
};

// TODO: Fix dummy ID when and ID is allocated
#define VIRTIO_ID_USB 49

static const struct virtio_device_id id_table[] = {
	{ VIRTIO_ID_USB, VIRTIO_DEV_ANY_ID },
	{ 0 },
};

static struct virtio_driver virtio_usb_driver = {
	.driver.name = KBUILD_MODNAME,
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 9, 0)
	/*
	 * missing ffe6176b7f53
	 * (virtio: store owner from modules with register_virtio_driver())
	 */
	.driver.owner = THIS_MODULE,
#endif
	.feature_table = virtio_usb_features,
	.feature_table_size = ARRAY_SIZE(virtio_usb_features),
	.id_table = id_table,
	.validate = virtio_usb_validate,
	.probe = virtio_usb_probe,
	.remove = virtio_usb_remove,
};

module_virtio_driver(virtio_usb_driver);

MODULE_DEVICE_TABLE(virtio, id_table);
MODULE_DESCRIPTION("Dual-role virtio-usb controller driver");
MODULE_LICENSE("GPL");
