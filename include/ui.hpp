#pragma once

#include <cstdint>

extern "C" {
#include "FreeRTOS.h"
#include "task.h"
}

#include "edr_controller.hpp"
#include "ethernet.hpp"
#include "mqtt_client.hpp"
#include "stm32f407/keyboard.hpp"
#include "stm32f407/wh1602.hpp"

class Ui : public stm32f407::IButtonListener,
           public network::ILinkStateClient,
           public network::IBrokerConnectionListener {
public:
    Ui(stm32f407::Wh1602& display, EdrController& edr);

    // Starts the 10 Hz display + LED refresh task. Call before vTaskStartScheduler().
    bool start();

    // Called from Keyboard task when SW1..SW5 are pressed/released.
    void on_button_event(const stm32f407::ButtonEvent& event) override;

    // Called from Ethernet task when RMII/PHY link goes UP or DOWN.
    void on_link_state_changed(network::LinkState state) override {
        eth_up_ = (state == network::LinkState::UP);
    }

    // Called from coreMQTT-Agent task when broker connects or disconnects.
    void on_broker_connection_changed(bool connected) override {
        mqtt_up_ = connected;
    }

private:
    static constexpr std::uint8_t kScreenCount = 3U;

    static void task_entry(void* arg);
    void run();

    void update_leds();
    void render_screen();
    void write_line(std::uint8_t row, const char* text);

    stm32f407::Wh1602& display_;
    EdrController&     edr_;
    TaskHandle_t       task_handle_ = nullptr;

    // Shared across tasks (single-byte aligned reads/writes on single-core Cortex-M4)
    volatile std::uint8_t screen_  = 0U;
    volatile bool         eth_up_  = false;
    volatile bool         mqtt_up_ = false;

    // Shadow buffer so we only write to the 16x2 display when a line changes
    char last_lines_[stm32f407::Wh1602::rows][stm32f407::Wh1602::columns]{};
};