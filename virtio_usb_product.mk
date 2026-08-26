ifeq ($(ENABLE_VENDOR_CUTTLEFISH), true)
# Build virtio-usb kernel driver

PRODUCT_PACKAGES += virtio-usb.ko
endif # ENABLE_VENDOR_CUTTLEFISH
