/**
 * @file key_button.h
 * @brief Interrupt-assisted debounced button driver with press/release verification
 *        for KEY (GPIO18) and BOOT (GPIO0). Prevents release-bounce double triggers
 *        during slow SPI display redraws.
 */

#pragma once

#include <Arduino.h>

class KeyButton {
public:
    KeyButton(uint8_t pin = 18);
    ~KeyButton();

    /**
     * @brief Configures GPIO pin, registers interrupt, and binds click callback.
     * @param clickCallback Function pointer to invoke on valid debounced click.
     */
    void begin(void (*clickCallback)());

    /**
     * @brief Non-blocking tick. Must be polled inside main loop().
     * Verifies physical pin state and enforces clean release before accepting next click.
     */
    void tick();

    /**
     * @brief Discards any queued ISR bounce flags after a blocking UI redraw.
     */
    void clearPending();

    /**
     * @brief Direct ISR triggers for static pin instances.
     */
    static void IRAM_ATTR isrKeyPin();
    static void IRAM_ATTR isrBootPin();

private:
    uint8_t m_pin;
    void (*m_callback)() = nullptr;
    uint32_t m_lastFiredTime   = 0;
    uint32_t m_highSinceMs     = 0;
    bool     m_armedForPress   = true;

    static volatile bool s_keyPressed;
    static volatile bool s_bootPressed;
};
