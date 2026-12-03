/*
 * Experimental dual Switch Pro USB bridge.
 * Each HID interface owns an independent Nintendo Switch Pro protocol engine.
 */
#include "switch_pro_usb.h"

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

#include "switch_pro.hpp"
#include "dongle_config.h"
#include "dongle_state.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "tusb.h"
#include "xbox_dev.h"

namespace {
constexpr size_t kMaxReport = 63;
struct TxReport {
    uint8_t instance;
    uint8_t report_id;
    uint8_t length;
    uint8_t data[kMaxReport];
};

class StadiaSwitchPro final : public espp::SwitchPro {
public:
    using espp::SwitchPro::SwitchPro;
    void assign_mac(uint8_t index) {
        uint8_t mac[6] = {};
        if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
            // Keep each emulated controller's identity distinct.
            mac[5] = static_cast<uint8_t>(mac[5] + index);
            std::copy(mac, mac + 6, mac_address_.begin());
        }
    }
};

std::array<std::unique_ptr<StadiaSwitchPro>, DONGLE_MAX_CONTROLLERS> s_controllers;
std::array<std::vector<uint8_t>, DONGLE_MAX_CONTROLLERS> s_report_descriptors;
QueueHandle_t s_tx_queue;

void enqueue(uint8_t instance, const espp::SwitchPro::ReportData &report) {
    if (!s_tx_queue || instance >= DONGLE_MAX_CONTROLLERS ||
        report.second.size() > kMaxReport) return;
    TxReport tx{};
    tx.instance = instance;
    tx.report_id = report.first;
    tx.length = static_cast<uint8_t>(report.second.size());
    std::copy(report.second.begin(), report.second.end(), tx.data);
    if (xQueueSendToBack(s_tx_queue, &tx, 0) != pdTRUE) {
        TxReport dropped{};
        xQueueReceive(s_tx_queue, &dropped, 0);
        xQueueSendToBack(s_tx_queue, &tx, 0);
    }
}

void update_controller(uint8_t index, const dongle_controller_status_t &c) {
    auto &controller = *s_controllers[index];
    const auto &s = c.stadia;
    controller.update_input_report([&](espp::SwitchPro::InputReport &r) {
        r.reset();
        if (!c.connected || c.mouse_mode) return;
        r.set_button_a(s.a);
        r.set_button_b(s.b);
        r.set_button_x(s.x);
        r.set_button_y(s.y);
        r.set_button_l(s.lb);
        r.set_button_r(s.rb);
        r.set_button_zl(s.lt >= 128);
        r.set_button_zr(s.rt >= 128);
        r.set_button_thumb_l(s.ls);
        r.set_button_thumb_r(s.rs);
        r.set_button_home(s.stadia);
        r.set_button_capture(s.capture || s.assistant);
        r.set_button_plus(s.menu);
        r.set_button_minus(s.options);
        r.set_dpad(s.dpad_up, s.dpad_down, s.dpad_left, s.dpad_right);
        r.set_left_joystick(static_cast<float>(s.lx) / 32767.0f,
                            static_cast<float>(s.ly) / 32767.0f);
        r.set_right_joystick(static_cast<float>(s.rx) / 32767.0f,
                             static_cast<float>(s.ry) / 32767.0f);
    });
}
} // namespace

extern "C" void switch_pro_usb_init(void) {
    s_tx_queue = xQueueCreate(16, sizeof(TxReport));
    configASSERT(s_tx_queue != nullptr);
    for (uint8_t i = 0; i < DONGLE_MAX_CONTROLLERS; ++i) {
        s_controllers[i] = std::make_unique<StadiaSwitchPro>(espp::SwitchPro::Config{});
        s_controllers[i]->assign_mac(i);
        s_report_descriptors[i] = s_controllers[i]->get_report_descriptor();
    }
}

extern "C" void switch_pro_usb_on_attach(void) {
    if (s_tx_queue) xQueueReset(s_tx_queue);
    for (uint8_t i = 0; i < DONGLE_MAX_CONTROLLERS; ++i) {
        if (auto init = s_controllers[i]->on_attach()) enqueue(i, *init);
    }
}

extern "C" void switch_pro_usb_task(void *arg) {
    (void)arg;
    TxReport tx{};
    while (true) {
        if (tud_ready() && !tud_suspended()) {
            while (s_tx_queue && xQueueReceive(s_tx_queue, &tx, 0) == pdTRUE) {
                if (tx.instance < DONGLE_MAX_CONTROLLERS) {
                    uint8_t packet[kMaxReport + 1];
                    packet[0] = tx.report_id;
                    std::copy(tx.data, tx.data + tx.length, packet + 1);
                    xbox_send_report(tx.instance, packet, tx.length + 1);
                }
            }
        }

        dongle_status_t status{};
        dongle_state_get_status(&status);
        for (uint8_t i = 0; i < DONGLE_MAX_CONTROLLERS; ++i) {
            update_controller(i, status.controllers[i]);
            if (s_controllers[i]->is_ready() && tud_ready() && !tud_suspended()) {
                auto report = s_controllers[i]->get_input_report();
                if (!report.empty()) {
                    uint8_t packet[kMaxReport + 1];
                    packet[0] = s_controllers[i]->input_report_id();
                    std::copy(report.begin(), report.end(), packet + 1);
                    xbox_send_report(i, packet, report.size() + 1);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}


extern "C" void switch_pro_usb_receive(uint8_t instance, const uint8_t *data, size_t len) {
    if (instance >= DONGLE_MAX_CONTROLLERS || !data || !len || !s_controllers[instance]) return;
    if (auto reply = s_controllers[instance]->on_hid_report(data[0], data, len)) {
        enqueue(instance, *reply);
    }
}

extern "C" const uint8_t *switch_pro_usb_report_descriptor(uint8_t instance, uint16_t *length) {
    if (length) *length = 0;
    if (instance >= DONGLE_MAX_CONTROLLERS || s_report_descriptors[instance].empty()) return nullptr;
    if (length) *length = static_cast<uint16_t>(s_report_descriptors[instance].size());
    return s_report_descriptors[instance].data();
}
