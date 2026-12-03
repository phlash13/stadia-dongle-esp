#include "display_status.h"

#include "dongle_state.h"

#include "t-dongle-s3.hpp"
#include "lvgl.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "DISPLAY";

static void style_label(lv_obj_t *label, lv_coord_t y)
{
    lv_obj_set_width(label, 154);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 3, y);
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
}

static void format_controller(char *out, size_t out_size, unsigned index,
                              const dongle_controller_status_t *controller)
{
    const char *name = controller->controller_name[0]
                           ? controller->controller_name
                           : "Stadia";

    if (!controller->used && !controller->bonded) {
        snprintf(out, out_size, "%u: -- waiting --", index + 1);
    } else if (!controller->connected) {
        snprintf(out, out_size, "%u: %-10.10s OFF", index + 1, name);
    } else if (!controller->ready) {
        snprintf(out, out_size, "%u: %-10.10s LINK", index + 1, name);
    } else if (controller->battery_percent >= 0) {
        snprintf(out, out_size, "%u: %-10.10s %d%%", index + 1, name,
                 controller->battery_percent);
    } else {
        snprintf(out, out_size, "%u: %-10.10s READY", index + 1, name);
    }
}

static void display_task(void *arg)
{
    (void)arg;
    espp::TDongleS3 &board = espp::TDongleS3::get();
    board.set_log_level(espp::Logger::Verbosity::ERROR);

    // Reuse the board-support package from esp-usb-ble-hid. It owns the
    // T-Dongle-S3 LCD controller, SPI bus, backlight and LVGL display buffers.
    if (!board.initialize_lcd()) {
        ESP_LOGE(TAG, "T-Dongle-S3 LCD initialization failed; continuing headless");
        vTaskDelete(NULL);
        return;
    }

    constexpr size_t pixel_buffer_size =
        espp::TDongleS3::lcd_width() * espp::TDongleS3::lcd_height();
    if (!board.initialize_display(pixel_buffer_size)) {
        ESP_LOGE(TAG, "LVGL display initialization failed; continuing headless");
        vTaskDelete(NULL);
        return;
    }
    board.brightness(70.0f);

    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "STADIA  >  SWITCH PRO");
    style_label(title, 2);

    lv_obj_t *controller1 = lv_label_create(screen);
    style_label(controller1, 21);

    lv_obj_t *controller2 = lv_label_create(screen);
    style_label(controller2, 40);

    lv_obj_t *footer = lv_label_create(screen);
    style_label(footer, 60);

    ESP_LOGI(TAG, "T-Dongle-S3 160x80 status display initialized");

    TickType_t last_refresh = 0;
    while (true) {
        TickType_t now = xTaskGetTickCount();
        if ((now - last_refresh) >= pdMS_TO_TICKS(500)) {
            dongle_status_t status;
            dongle_state_get_status(&status);

            char line1[40];
            char line2[40];
            char line3[40];

            format_controller(line1, sizeof(line1), 0, &status.controllers[0]);
            format_controller(line2, sizeof(line2), 1, &status.controllers[1]);

            if (status.last_error[0]) {
                snprintf(line3, sizeof(line3), "ERROR: %.24s", status.last_error);
            } else if (status.pairing_mode) {
                snprintf(line3, sizeof(line3), "USB %s  /  PAIRING",
                         status.usb_configured ? "OK" : "WAIT");
            } else {
                snprintf(line3, sizeof(line3), "USB %s  /  BLE %d/2",
                         status.usb_configured ? "OK" : "WAIT",
                         status.connected_count);
            }

            lv_label_set_text(controller1, line1);
            lv_label_set_text(controller2, line2);
            lv_label_set_text(footer, line3);
            last_refresh = now;
        }

        // All LVGL calls stay on this task; no cross-task LVGL locking needed.
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(16));
    }
}

void display_status_init(void)
{
    BaseType_t result = xTaskCreatePinnedToCore(
        display_task, "display_status", 6144, NULL, 1, NULL, 1);
    if (result != pdPASS) {
        ESP_LOGE(TAG, "Could not create display task; continuing headless");
    }
}
