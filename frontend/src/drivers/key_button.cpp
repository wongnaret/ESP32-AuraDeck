/**
 * @file key_button.cpp
 * @brief Interrupt-assisted debounced button driver with release verification
 *        for KEY (GPIO18) and BOOT (GPIO0).
 */

#include "key_button.h"
#include "config.h"

// Define static class members
volatile bool KeyButton::s_keyPressed = false;
volatile bool KeyButton::s_bootPressed = false;

static constexpr uint32_t CLICK_COOLDOWN_MS   = 250; // Minimum ms between confirmed clicks
static constexpr uint32_t RELEASE_STABLE_MS   = 60;  // Pin must stay HIGH this long before re-arming

KeyButton::KeyButton(uint8_t pin) : m_pin(pin) {}

KeyButton::~KeyButton() {
    detachInterrupt(digitalPinToInterrupt(m_pin));
}

void IRAM_ATTR KeyButton::isrKeyPin() {
    s_keyPressed = true;
}

void IRAM_ATTR KeyButton::isrBootPin() {
    s_bootPressed = true;
}

void KeyButton::begin(void (*clickCallback)()) {
    m_callback = clickCallback;

    // Configure pin with input pullup as active low button
    pinMode(m_pin, INPUT_PULLUP);
    m_armedForPress = (digitalRead(m_pin) == HIGH);
    m_highSinceMs   = millis();
    m_lastFiredTime = 0;

    // Attach interrupt to trigger on FALLING edge (when button is pressed to GND)
    if (m_pin == PIN_BOOT_BUTTON) {
        s_bootPressed = false;
        attachInterrupt(digitalPinToInterrupt(m_pin), isrBootPin, FALLING);
        Serial.printf("✅ Side Action Button (GPIO%d) configured with hardware interrupt.\n", m_pin);
    } else {
        s_keyPressed = false;
        attachInterrupt(digitalPinToInterrupt(m_pin), isrKeyPin, FALLING);
        Serial.printf("✅ Side Navigation Button (GPIO%d) configured with hardware interrupt.\n", m_pin);
    }
}

void KeyButton::clearPending() {
    if (m_pin == PIN_BOOT_BUTTON) {
        s_bootPressed = false;
    } else {
        s_keyPressed = false;
    }
    m_lastFiredTime = millis();
    // Require clean release before next click
    if (digitalRead(m_pin) == LOW) {
        m_armedForPress = false;
        m_highSinceMs   = 0;
    }
}

void KeyButton::tick() {
    uint32_t now = millis();
    bool isLow = (digitalRead(m_pin) == LOW);

    // Consume ISR flag
    bool isrTriggered = false;
    if (m_pin == PIN_BOOT_BUTTON) {
        if (s_bootPressed) {
            s_bootPressed = false;
            isrTriggered = true;
        }
    } else {
        if (s_keyPressed) {
            s_keyPressed = false;
            isrTriggered = true;
        }
    }

    // Track clean release (HIGH stability) before re-arming for the next click.
    // This completely suppresses mechanical release bounces that arrive after a slow screen flush.
    if (!m_armedForPress) {
        if (!isLow) {
            if (m_highSinceMs == 0) {
                m_highSinceMs = now;
            } else if (now - m_highSinceMs >= RELEASE_STABLE_MS) {
                m_armedForPress = true;
            }
        } else {
            m_highSinceMs = 0;
        }
        return;
    }

    // Armed: accept press only when physical pin is genuinely LOW (or short pulse caught by ISR)
    if (isLow || isrTriggered) {
        // Confirm physical LOW after a tiny settle to reject EMI spikes & release-bounce glitches
        if (!isLow) {
            delayMicroseconds(1500);
            if (digitalRead(m_pin) != LOW) {
                return;
            }
        }
        if (now - m_lastFiredTime >= CLICK_COOLDOWN_MS) {
            m_lastFiredTime = now;
            m_armedForPress = false;
            m_highSinceMs   = 0;
            Serial.printf("🔘 Button click detected on GPIO%d (Debounced).\n", m_pin);
            if (m_callback) {
                m_callback();
            }
        }
    }
}
