#include "usb_guard.h"
#include "kernel.h"

/*
 * Default-deny USB descriptor parser & VID/PID/class allowlist guard (Track A).
 * Protects against BadUSB injection, bLength=0 infinite loops, wTotalLength
 * integer overflows, truncated descriptors, and deep hub recursion bombs.
 *
 * Mirrors tests/fuzz_usb_desc.py (10,000 mutated descriptor fuzz cases).
 */
static const usb_allow_entry_t g_allowlist[] = {
    /* Example approved GNSS CDC-ACM receiver (replace with exact production SKU) */
    { 0x1546u, 0x01A9u, 0x02u, 0x02u, 0x02u, 0x01u, "u-blox GNSS CDC-ACM" },
};

static bool class_allowed(uint16_t vid, uint16_t pid, uint8_t dev_cls,
                          uint8_t if_cls, uint8_t if_sub, uint8_t if_proto) {
    /* Explicitly block HID keyboard/mouse injection and unapproved MSC */
    for (size_t i = 0; i < ARRAY_LEN(g_allowlist); i++) {
        if (g_allowlist[i].vid == vid &&
            g_allowlist[i].pid == pid &&
            g_allowlist[i].bDeviceClass == dev_cls &&
            g_allowlist[i].bInterfaceClass == if_cls &&
            g_allowlist[i].bInterfaceSubClass == if_sub &&
            g_allowlist[i].bInterfaceProtocol == if_proto) {
            return true;
        }
    }
    return false;
}

status_t usb_guard_parse_and_check(
    const uint8_t *dev_desc, size_t dev_len,
    const uint8_t *cfg_desc, size_t cfg_len,
    uint8_t hub_depth,
    usb_parsed_dev_t *out) {
    if (!dev_desc || !cfg_desc || !out) return STATUS_ERR_INVALID;
    kmemset(out, 0, sizeof(*out));

    if (hub_depth > USB_MAX_HUB_DEPTH) return STATUS_ERR_DENIED;
    if (dev_len < 18u || dev_desc[0] != 18u || dev_desc[0] > dev_len) return STATUS_ERR_BOUNDS;
    if (dev_desc[1] != USB_DT_DEVICE) return STATUS_ERR_INVALID;

    out->dev_class   = dev_desc[4];
    out->vid         = read_le16(dev_desc + 8u);
    out->pid         = read_le16(dev_desc + 10u);
    out->num_configs = dev_desc[17];
    out->hub_depth   = hub_depth;

    if (out->num_configs == 0u) return STATUS_ERR_INVALID;
    if (cfg_len < 9u || cfg_len > USB_MAX_CONFIG_SIZE) return STATUS_ERR_BOUNDS;
    if (cfg_desc[0] < 9u || cfg_desc[1] != USB_DT_CONFIG) return STATUS_ERR_INVALID;

    uint16_t w_total = read_le16(cfg_desc + 2u);
    if (w_total < 9u || (size_t)w_total != cfg_len) return STATUS_ERR_BOUNDS;

    uint8_t if_subs[8];
    uint8_t if_protos[8];
    kmemset(if_subs, 0, sizeof(if_subs));
    kmemset(if_protos, 0, sizeof(if_protos));

    size_t pos = 0u;
    uint32_t seen = 0u;
    while (pos < (size_t)w_total) {
        if (seen++ >= USB_MAX_DESCRIPTORS) return STATUS_ERR_BOUNDS;
        uint8_t b_len = cfg_desc[pos];
        if (b_len < 2u || b_len > ((size_t)w_total - pos)) {
            return STATUS_ERR_BOUNDS; /* Stops bLength=0 infinite loops & OOB reads */
        }
        uint8_t b_type = cfg_desc[pos + 1u];
        if (b_type == USB_DT_INTERFACE) {
            if (b_len < 9u) return STATUS_ERR_BOUNDS;
            uint8_t if_cls = cfg_desc[pos + 5u];
            uint8_t if_sub = cfg_desc[pos + 6u];
            uint8_t if_pro = cfg_desc[pos + 7u];
            if (out->num_interfaces < 8u) {
                out->iface_classes[out->num_interfaces] = if_cls;
                if_subs[out->num_interfaces] = if_sub;
                if_protos[out->num_interfaces] = if_pro;
            } else {
                return STATUS_ERR_BOUNDS;
            }
            out->num_interfaces++;
            /* Block HID (BadUSB keyboard) immediately */
            if (if_cls == USB_CLASS_HID) return STATUS_ERR_DENIED;
        } else if (b_type == USB_DT_ENDPOINT) {
            if (b_len < 7u) return STATUS_ERR_BOUNDS;
            out->num_endpoints++;
        } else if (b_type == USB_DT_HUB) {
            if (hub_depth >= USB_MAX_HUB_DEPTH) return STATUS_ERR_DENIED;
        }
        pos += b_len;
    }

    if (out->num_interfaces == 0u) return STATUS_ERR_INVALID;

    /* Default-deny: EVERY interface tuple must match allowlist entry for this VID/PID */
    for (size_t i = 0; i < out->num_interfaces; i++) {
        if (!class_allowed(out->vid, out->pid, out->dev_class,
                           out->iface_classes[i], if_subs[i], if_protos[i])) {
            return STATUS_ERR_DENIED;
        }
    }
    return STATUS_OK;
}

status_t usb_guard_self_test(void) {
    uint8_t dev[18] = {18, 0x01, 0x00, 0x02, 0x02, 0, 0, 64, 0x46, 0x15, 0xA9, 0x01, 0, 1, 0, 0, 0, 1};
    uint8_t cfg_ok[25] = {
        9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
        9, 0x04, 0, 0, 1, 0x02, 0x02, 0x01, 0,
        7, 0x05, 0x81, 0x03, 16, 0, 10
    };
    usb_parsed_dev_t parsed;
    if (usb_guard_parse_and_check(dev, sizeof(dev), cfg_ok, sizeof(cfg_ok), 0, &parsed) != STATUS_OK) {
        return STATUS_ERR_INVALID;
    }
    /* BadUSB HID attempt must be denied */
    uint8_t cfg_hid[18] = {
        9, 0x02, 18, 0, 1, 1, 0, 0x80, 50,
        9, 0x04, 0, 0, 0, 0x03, 0x01, 0x01, 0
    };
    if (usb_guard_parse_and_check(dev, sizeof(dev), cfg_hid, sizeof(cfg_hid), 0, &parsed) != STATUS_ERR_DENIED) {
        return STATUS_ERR_INVALID;
    }
    /* Zero bLength loop bomb must fail bounds check */
    uint8_t cfg_loop[11] = {9, 0x02, 11, 0, 1, 1, 0, 0x80, 50, 0, 0x04};
    if (usb_guard_parse_and_check(dev, sizeof(dev), cfg_loop, sizeof(cfg_loop), 0, &parsed) != STATUS_ERR_BOUNDS) {
        return STATUS_ERR_INVALID;
    }
    /* Hub depth bomb must be denied */
    if (usb_guard_parse_and_check(dev, sizeof(dev), cfg_ok, sizeof(cfg_ok), USB_MAX_HUB_DEPTH + 1u, &parsed) != STATUS_ERR_DENIED) {
        return STATUS_ERR_INVALID;
    }
    return STATUS_OK;
}
