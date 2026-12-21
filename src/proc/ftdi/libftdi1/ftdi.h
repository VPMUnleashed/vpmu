// license:BSD-3-Clause

// VPMU's stand-in for libftdi1's header, off Windows: only the calls libpinproc makes on Linux and macOS
// (its PRHardware.cpp), as it makes them, for VPMU's one device (ftdi_vpmu.cpp says what it is). The
// structures are VPMU's own: libpinproc only holds them and reads type, next and dev.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct libusb_device;

enum ftdi_chip_type { TYPE_AM = 0, TYPE_BM = 1, TYPE_2232C = 2, TYPE_R = 3 };

struct ftdi_context {
	enum ftdi_chip_type type;
	void *vpmu;                 // the link, while the device is open
};

struct ftdi_device_list {
	struct ftdi_device_list *next;
	struct libusb_device *dev;
};

int ftdi_init(struct ftdi_context *ftdi);
void ftdi_deinit(struct ftdi_context *ftdi);
int ftdi_usb_find_all(struct ftdi_context *ftdi, struct ftdi_device_list **devlist, int vendor, int product);
void ftdi_list_free(struct ftdi_device_list **devlist);
int ftdi_usb_get_strings(struct ftdi_context *ftdi, struct libusb_device *dev, char *manufacturer, int mnf_len,
	char *description, int desc_len, char *serial, int serial_len);
int ftdi_usb_open(struct ftdi_context *ftdi, int vendor, int product);
int ftdi_usb_close(struct ftdi_context *ftdi);
int ftdi_read_chipid(struct ftdi_context *ftdi, unsigned int *chipid);
int ftdi_read_data_set_chunksize(struct ftdi_context *ftdi, unsigned int chunksize);
int ftdi_set_latency_timer(struct ftdi_context *ftdi, unsigned char latency);
int ftdi_read_data(struct ftdi_context *ftdi, unsigned char *buf, int size);
int ftdi_write_data(struct ftdi_context *ftdi, const unsigned char *buf, int size);
const char *ftdi_get_error_string(struct ftdi_context *ftdi);

#ifdef __cplusplus
}
#endif
