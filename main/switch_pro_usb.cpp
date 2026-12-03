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

namespace {
constexpr size_t kMaxReport = 64;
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
    for (uint8_t i = 0; i < DONGLE_MAX_CONTROLLERS; ++i) {
        if (auto init = s_controllers[i]->on_attach()) enqueue(i, *init);
    }
}

extern "C" void switch_pro_usb_task(void *arg) {
    (void)arg;
    TxReport tx{};
    while (true) {
        while (s_tx_queue && xQueueReceive(s_tx_queue, &tx, 0) == pdTRUE) {
            if (tud_ready() && !tud_suspended() && tx.instance < DONGLE_MAX_CONTROLLERS) {
                tud_hid_n_report(tx.instance, tx.report_id, tx.data, tx.length);
            }
        }

        dongle_status_t status{};
        dongle_state_get_status(&status);
        for (uint8_t i = 0; i < DONGLE_MAX_CONTROLLERS; ++i) {
            update_controller(i, status.controllers[i]);
            if (s_controllers[i]->is_ready() && tud_ready() && !tud_suspended()) {
                auto report = s_controllers[i]->get_input_report();
                if (!report.empty()) {
                    tud_hid_n_report(i, s_controllers[i]->input_report_id(),
                                     report.data(), static_cast<uint16_t>(report.size()));
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}

extern "C" uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
    if (instance >= DONGLE_MAX_CONTROLLERS || s_report_descriptors[instance].empty()) return nullptr;
    return s_report_descriptors[instance].data();
}

extern "C" void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                                       hid_report_type_t report_type,
                                       uint8_t const *buffer, uint16_t bufsize) {
    if (instance >= DONGLE_MAX_CONTROLLERS || report_type != HID_REPORT_TYPE_OUTPUT ||
        !buffer || !s_controllers[instance]) return;

    std::array<uint8_t, kMaxReport + 1> packet{};
    size_t packet_len = 0;
    if (report_id == 0) {
        packet_len = std::min<size_t>(bufsize, kMaxReport + 1);
        std::copy(buffer, buffer + packet_len, packet.begin());
    } else {
        packet[0] = report_id;
        packet_len = 1 + std::min<size_t>(bufsize, kMaxReport);
        std::copy(buffer, buffer + packet_len - 1, packet.begin() + 1);
    }
    if (auto reply = s_controllers[instance]->on_hid_report(
            report_id, packet.data(), packet_len)) {
        enqueue(instance, *reply);
    }
}
