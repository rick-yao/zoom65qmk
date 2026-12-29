// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Zero-dependency macOS IOKit Raw HID reader for Zoom65 V2 Blackbox (0xFB).
// Usage:
//   zoom65_blackbox_hid info
//   zoom65_blackbox_hid dump-ram <out.bin>
//   zoom65_blackbox_hid dump-flash <out.bin>
//   zoom65_blackbox_hid snapshot
//   zoom65_blackbox_hid clear-ram
//   zoom65_blackbox_hid clear-flash

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDManager.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZOOM65_VID       0x1EA7
#define ZOOM65_PID       0xCCBB
#define RAW_USAGE_PAGE   0xFF60
#define RAW_USAGE        0x61
#define REPORT_LEN       32
#define BB_CMD           0xFB
#define BB_STORE_SIZE    1024
#define BB_CHUNK_BYTES   28
#define BB_PAGE_COUNT    ((BB_STORE_SIZE + BB_CHUNK_BYTES - 1) / BB_CHUNK_BYTES)

static uint8_t g_rx_buf[REPORT_LEN];
static uint8_t g_in_report_buf[REPORT_LEN];
static int     g_got_reply = 0;

static void input_cb(void *ctx, IOReturn res, void *sender, IOHIDReportType type,
                     uint32_t report_id, uint8_t *report, CFIndex report_len) {
    (void)ctx; (void)res; (void)sender; (void)type; (void)report_id;
    if (report_len >= REPORT_LEN) {
        memcpy(g_rx_buf, report, REPORT_LEN);
        g_got_reply = 1;
        CFRunLoopStop(CFRunLoopGetCurrent());
    }
}

static int send_and_recv(IOHIDDeviceRef dev, const uint8_t tx[REPORT_LEN], uint8_t rx[REPORT_LEN]) {
    memset(rx, 0, REPORT_LEN);
    g_got_reply = 0;
    IOReturn r  = IOHIDDeviceSetReport(dev, kIOHIDReportTypeOutput, 0, tx, REPORT_LEN);
    if (r != kIOReturnSuccess) {
        fprintf(stderr, "ERROR: IOHIDDeviceSetReport failed: 0x%x\n", r);
        return -1;
    }
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0, false);
    if (!g_got_reply) {
        fprintf(stderr, "ERROR: Timed out waiting for Raw HID reply\n");
        return -1;
    }
    memcpy(rx, g_rx_buf, REPORT_LEN);
    return 0;
}

static IOHIDDeviceRef open_zoom65_raw_hid(IOHIDManagerRef *out_mgr) {
    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!mgr) {
        return NULL;
    }
    CFMutableDictionaryRef match = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    int vid = ZOOM65_VID, pid = ZOOM65_PID, up = RAW_USAGE_PAGE, u = RAW_USAGE;
    CFNumberRef cf_vid = CFNumberCreate(NULL, kCFNumberIntType, &vid);
    CFNumberRef cf_pid = CFNumberCreate(NULL, kCFNumberIntType, &pid);
    CFNumberRef cf_up  = CFNumberCreate(NULL, kCFNumberIntType, &up);
    CFNumberRef cf_u   = CFNumberCreate(NULL, kCFNumberIntType, &u);
    CFDictionarySetValue(match, CFSTR(kIOHIDVendorIDKey), cf_vid);
    CFDictionarySetValue(match, CFSTR(kIOHIDProductIDKey), cf_pid);
    CFDictionarySetValue(match, CFSTR(kIOHIDPrimaryUsagePageKey), cf_up);
    CFDictionarySetValue(match, CFSTR(kIOHIDPrimaryUsageKey), cf_u);
    CFRelease(cf_vid); CFRelease(cf_pid); CFRelease(cf_up); CFRelease(cf_u);

    IOHIDManagerSetDeviceMatching(mgr, match);
    CFRelease(match);
    if (IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
        CFRelease(mgr);
        return NULL;
    }

    CFSetRef devs = IOHIDManagerCopyDevices(mgr);
    if (!devs || CFSetGetCount(devs) == 0) {
        if (devs) CFRelease(devs);
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
        return NULL;
    }

    CFIndex count = CFSetGetCount(devs);
    IOHIDDeviceRef *arr = calloc((size_t)count, sizeof(IOHIDDeviceRef));
    if (!arr) {
        CFRelease(devs);
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
        return NULL;
    }
    CFSetGetValues(devs, (const void **)arr);
    IOHIDDeviceRef dev = arr[0];
    CFRetain(dev);
    free(arr);
    CFRelease(devs);

    if (IOHIDDeviceOpen(dev, kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
        CFRelease(dev);
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
        return NULL;
    }

    IOHIDDeviceScheduleWithRunLoop(dev, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    IOHIDDeviceRegisterInputReportCallback(dev, g_in_report_buf, REPORT_LEN, input_cb, NULL);
    *out_mgr = mgr;
    return dev;
}

static uint16_t get_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <info|dump-ram <out.bin>|dump-flash <out.bin>|snapshot|clear-ram|clear-flash|raw-batch>\n", argv[0]);
        return 1;
    }

    IOHIDManagerRef mgr = NULL;
    IOHIDDeviceRef  dev = open_zoom65_raw_hid(&mgr);
    if (!dev) {
        fprintf(stderr, "ERROR: Zoom65 V2 Raw HID (1EA7:CCBB FF60:61) not found.\n");
        return 1;
    }

    uint8_t tx[REPORT_LEN], rx[REPORT_LEN];
    int     rc = 0;

    if (strcmp(argv[1], "info") == 0) {
        memset(tx, 0, sizeof(tx));
        tx[0] = BB_CMD; tx[1] = 0x01;
        if (send_and_recv(dev, tx, rx) != 0 || rx[0] != BB_CMD) {
            fprintf(stderr, "ERROR: Keyboard did not recognize Blackbox command 0xFB (stock firmware?).\n");
            rc = 1;
        } else {
            printf("Blackbox v%u | boots=%u | ram_entries=%u | total_events=%u | ram_flags=0x%02X | flash_flags=0x%02X\n",
                   rx[3], get_le32(rx + 4), get_le16(rx + 8), get_le32(rx + 10), rx[14], rx[15]);
            printf("Live telemetry: uptime=%u ms | battery=%u mV | bt_state=%u | bt_ch=%u | usb_state=%u | flash_fault=%u\n",
                   get_le32(rx + 16), get_le16(rx + 20), rx[22], rx[23], rx[24], get_le32(rx + 28));
        }
    } else if ((strcmp(argv[1], "dump-ram") == 0 || strcmp(argv[1], "dump-flash") == 0) && argc >= 3) {
        uint8_t sub = (strcmp(argv[1], "dump-ram") == 0) ? 0x02 : 0x03;
        uint8_t store[BB_STORE_SIZE];
        memset(store, 0, sizeof(store));
        for (uint8_t p = 0; p < BB_PAGE_COUNT; p++) {
            memset(tx, 0, sizeof(tx));
            tx[0] = BB_CMD; tx[1] = sub; tx[2] = p;
            if (send_and_recv(dev, tx, rx) != 0 || rx[0] != BB_CMD ||
                rx[1] != sub || rx[2] != p || rx[3] == 0xFF || rx[3] == 0 || rx[3] > BB_CHUNK_BYTES) {
                fprintf(stderr, "ERROR: Failed reading page %u (hdr=%02X %02X %02X len=%u)\n",
                        p, rx[0], rx[1], rx[2], rx[3]);
                rc = 1;
                break;
            }
            uint8_t chunk = rx[3];
            if ((size_t)p * BB_CHUNK_BYTES + chunk <= BB_STORE_SIZE) {
                memcpy(store + (size_t)p * BB_CHUNK_BYTES, rx + 4, chunk);
            }
        }
        if (rc == 0) {
            FILE *fp = fopen(argv[2], "wb");
            if (!fp || fwrite(store, 1, BB_STORE_SIZE, fp) != BB_STORE_SIZE) {
                fprintf(stderr, "ERROR: Failed writing %s\n", argv[2]);
                rc = 1;
            } else {
                printf("Dumped %u bytes to %s\n", BB_STORE_SIZE, argv[2]);
            }
            if (fp) fclose(fp);
        }
    } else if (strcmp(argv[1], "snapshot") == 0 || strcmp(argv[1], "clear-ram") == 0 || strcmp(argv[1], "clear-flash") == 0) {
        memset(tx, 0, sizeof(tx));
        tx[0] = BB_CMD;
        tx[1] = (strcmp(argv[1], "snapshot") == 0) ? 0x04 : (strcmp(argv[1], "clear-ram") == 0 ? 0x05 : 0x06);
        if (send_and_recv(dev, tx, rx) != 0) {
            fprintf(stderr, "ERROR: Command %s transport failed\n", argv[1]);
            rc = 1;
        } else if (rx[0] != BB_CMD || rx[1] != tx[1] || rx[2] != 0x00) {
            fprintf(stderr, "ERROR: Command %s failed (cmd=0x%02X sub=0x%02X status=0x%02X)\n",
                    argv[1], rx[0], rx[1], rx[2]);
            rc = 1;
        } else {
            printf("OK: %s completed.\n", argv[1]);
        }
    } else if (strcmp(argv[1], "raw-batch") == 0) {
        char line[256];
        while (fgets(line, sizeof(line), stdin) != NULL) {
            size_t len = strlen(line);
            if (len == sizeof(line) - 1 && line[len - 1] != '\n') {
                fprintf(stderr, "ERROR: Input line exceeds %zu characters\n", sizeof(line) - 1);
                rc = 1;
                break;
            }
            while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                               line[len - 1] == ' ' || line[len - 1] == '\t')) {
                line[--len] = '\0';
            }
            if (len == 0) {
                continue;
            }
            if (len > REPORT_LEN * 2 || (len % 2) != 0) {
                fprintf(stderr, "ERROR: Invalid hex line length %zu\n", len);
                rc = 1;
                break;
            }
            memset(tx, 0, sizeof(tx));
            for (size_t i = 0; i < len / 2; i++) {
                int hi = hex_nibble(line[i * 2]);
                int lo = hex_nibble(line[i * 2 + 1]);
                if (hi < 0 || lo < 0) {
                    fprintf(stderr, "ERROR: Non-hex character in input\n");
                    rc = 1;
                    break;
                }
                tx[i] = (uint8_t)((hi << 4) | lo);
            }
            if (rc != 0) {
                break;
            }
            if (send_and_recv(dev, tx, rx) != 0) {
                rc = 1;
                break;
            }
            for (size_t i = 0; i < REPORT_LEN; i++) {
                printf("%02X", rx[i]);
            }
            printf("\n");
            fflush(stdout);
        }
    } else {
        fprintf(stderr, "Invalid arguments.\n");
        rc = 1;
    }

    IOHIDDeviceClose(dev, kIOHIDOptionsTypeNone);
    CFRelease(dev);
    IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
    CFRelease(mgr);
    return rc;
}
