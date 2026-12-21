#pragma once
#include "types.h"

#define USB_MAX_CONFIG_SIZE  4096u
#define USB_MAX_DESCRIPTORS  128u
#define USB_MAX_HUB_DEPTH    3u

#define USB_DT_DEVICE        0x01u
#define USB_DT_CONFIG        0x02u
#define USB_DT_INTERFACE     0x04u
#define USB_DT_ENDPOINT      0x05u
#define USB_DT_HUB           0x29u

#define USB_CLASS_CDC_COMM   0x02u
#define USB_CLASS_HID        0x03u
#define USB_CLASS_MSC        0x08u
#define USB_CLASS_HUB        0x09u
#define USB_CLASS_CDC_DATA   0x0Au

typedef struct {
    uint16_t vid;
    uint16_t pid;
    uint8_t  bDeviceClass;
    uint8_t  bInterfaceClass;
    uint8_t  bInterfaceSubClass;
    uint8_t  bInterfaceProtocol;
    const char *label;
} usb_allow_entry_t;

typedef struct {
    uint16_t vid;
    uint16_t pid;
    uint8_t  dev_class;
    uint8_t  num_configs;
    uint8_t  num_interfaces;
    uint8_t  num_endpoints;
    uint8_t  iface_classes[8];
    uint8_t  hub_depth;
} usb_parsed_dev_t;

status_t usb_guard_parse_and_check(
    const uint8_t *dev_desc, size_t dev_len,
    const uint8_t *cfg_desc, size_t cfg_len,
    uint8_t hub_depth,
    usb_parsed_dev_t *out);

status_t usb_guard_self_test(void);
