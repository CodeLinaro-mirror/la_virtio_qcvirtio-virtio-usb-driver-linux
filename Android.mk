# Build virtio-usb.ko

LOCAL_PATH := $(call my-dir)

ifeq ($(ENABLE_VENDOR_CUTTLEFISH), true)

LOCAL_MODULE_DDK_BUILD := true
LOCAL_MODULE_DDK_ALLOW_UNSAFE_HEADERS := true
LOCAL_MODULE_KO_DIRS := virtio-usb.ko

KBUILD_OPTIONS := MODNAME=virtio-usb
KBUILD_OPTIONS += BOARD_PLATFORM=$(TARGET_BOARD_PLATFORM)

DLKM_DIR := device/qcom/common/dlkm

include $(CLEAR_VARS)
# For incremental compilation
LOCAL_SRC_FILES := \
    $(LOCAL_PATH)/controller.c \
    $(LOCAL_PATH)/controller.h \
    $(LOCAL_PATH)/device.c \
    $(LOCAL_PATH)/device.h \
    $(LOCAL_PATH)/host.c \
    $(LOCAL_PATH)/host.h \
    $(LOCAL_PATH)/otg.c \
    $(LOCAL_PATH)/otg.h \
    $(LOCAL_PATH)/vq_common.c \
    $(LOCAL_PATH)/vq_common.h \
    $(LOCAL_PATH)/include/uapi/linux/virtio_usb.h \
    $(LOCAL_PATH)/virtio_le_accessors.h \
    $(LOCAL_PATH)/Android.mk \
    $(LOCAL_PATH)/Kbuild
LOCAL_MODULE := virtio-usb.ko
LOCAL_MODULE_KBUILD_NAME := virtio-usb.ko
LOCAL_MODULE_TAGS := optional
LOCAL_MODULE_PATH := $(KERNEL_MODULES_OUT)

include $(DLKM_DIR)/Build_external_kernelmodule.mk

endif # ENABLE_VENDOR_CUTTLEFISH
