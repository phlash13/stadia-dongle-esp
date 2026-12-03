#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Starts the T-Dongle-S3 LCD and its status screen. A display failure is
// non-fatal: the controller bridge continues to run without the screen.
void display_status_init(void);

#ifdef __cplusplus
}
#endif
