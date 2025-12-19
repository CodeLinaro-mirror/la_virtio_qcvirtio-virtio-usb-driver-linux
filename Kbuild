# During development, to turn-off treating warning as error, pass
# `CFLAGS_MODULE=-Wno-error` to make as an argument or environment variable.
ccflags-y += -Werror -Wno-implicit-fallthrough

obj-m := virtio-usb.o

virtio-usb-y := \
	controller.o \
	vq_common.o \
	host.o \
	device.o \
	otg.o
