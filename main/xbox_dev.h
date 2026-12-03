#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
void xbox_dev_init(void);
int xbox_send_report(uint8_t gamepad_index, const uint8_t *report, size_t len);
void xbox_recover_after_resume(void);

#ifdef __cplusplus
}
#endif
