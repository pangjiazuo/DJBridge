#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { MINI_OTHER, MINI_NAME_ONLY, MINI_MODEL } mini_match_t;
uint8_t power_model(const uint8_t *adv, size_t len);
mini_match_t mini_adv(const uint8_t *adv, size_t len);
bool mini_valid_address(const char *text);

/* The telemetry sequence is display-only. Only 0x0D rows identify controls. */
typedef struct {
    uint8_t type, seq, sw;
    uint16_t output_w, input_w;
    uint8_t accessory, inputs;
    struct {
        uint8_t form;
        uint16_t out_w, in_w;
        uint32_t out_cv, in_cv;
    } readings[3];
} usb_meter;

/* Input is the complete validated DUML 0x5A/0x61 payload,
 * including its 16-byte report header. No BLE framing is accepted here. */
typedef struct {
    bool has_battery, has_power;
    uint16_t soc_x100, minutes, output_w, input_w;
    uint8_t time_type, usb_count;
    int16_t temp;
    uint8_t temp_status, primary, meter_count;
    uint16_t runtime;
    usb_meter meters[16];
} mini_report_t;
bool mini_report61(const uint8_t *p, size_t n, mini_report_t *result);
