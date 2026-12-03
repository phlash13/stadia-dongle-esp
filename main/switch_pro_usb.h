#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void switch_pro_usb_init(void);
void switch_pro_usb_on_attach(void);
void switch_pro_usb_task(void *arg);
void switch_pro_usb_receive(uint8_t instance, const uint8_t *data, size_t len);
const uint8_t *switch_pro_usb_report_descriptor(uint8_t instance, uint16_t *length);
#ifdef __cplusplus
}
#endif
