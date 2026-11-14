#ifndef ECHOSPHERE_CONFIG_H
#define ECHOSPHERE_CONFIG_H

#include <functional>
#if __has_include(<Arduino.h>) && !defined(__clang__)
#include <Arduino.h>
#endif

// ============================================================================
// EchoSphere ESP32 Smart Speaker & Live Notice Display Node Configuration
// Hardware: Classic 38-Pin ESP32 NodeMCU DevKit (ESP-WROOM-32)
// Audio:    MAX98357A I2S 3W Class-D Amplifier + 8Ω Speaker
// Display:  1.3" OLED 128x64 I2C (SH1106, monochrome)
// ============================================================================

// ----------------------------------------------------------------------------
// 1. Wi-Fi Configuration
// ----------------------------------------------------------------------------
// Wi-Fi SSIDs/passwords live in git-ignored wifi_secrets.h (template: wifi_secrets.h.example)
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#else
#error "Copy wifi_secrets.h.example to wifi_secrets.h and fill in your Wi-Fi details"
#endif
#ifndef SPEAKER_DEVICE_KEYS
#error "Add SPEAKER_DEVICE_KEYS (this speaker's device key) to wifi_secrets.h; see wifi_secrets.h.example"
#endif
#define WIFI_TIMEOUT_MS 6000                    // Wi-Fi connection timeout in ms per SSID attempt

// ----------------------------------------------------------------------------
// 2. EchoSphere Backend Server URL
// ----------------------------------------------------------------------------
// Default: Live cloud deployment on Render (matches frontend app directly)
// Local testing: "http://192.168.1.xxx:8000" (replace with PC LAN IP)
#define SERVER_URL "https://echosphere-backend-9lv8.onrender.com"

// ----------------------------------------------------------------------------
// 3. Node Profile Selector
// ----------------------------------------------------------------------------
// 1 = Node 1: "Hardware Speaker Client 1" (Auditorium / Campus, MAC:
// D4:F3:2D:22:2A:CB) 2 = Node 2: "Hardware Speaker Client 2" (Block B - AI Lab,
// MAC: D4:F3:2D:22:2A:CC) 0 = Auto-detect: Uses real ESP32 Hardware Wi-Fi MAC
// address
#define SELECTED_NODE_PROFILE 0

#if SELECTED_NODE_PROFILE == 1
#define NODE_NAME "Hardware Speaker Client 1"
#define NODE_MAC "D4:F3:2D:22:2A:CB"
#define NODE_ZONE "Auditorium / Campus"
#define NODE_DEPARTMENT "College-Wide"
#define NODE_DEFAULT_VOL 100
#elif SELECTED_NODE_PROFILE == 2
#define NODE_NAME "Hardware Speaker Client 2"
#define NODE_MAC "D4:F3:2D:22:2A:CC"
#define NODE_ZONE "Block B - AI Lab"
#define NODE_DEPARTMENT "AIML"
#define NODE_DEFAULT_VOL 100
#else
#define NODE_NAME "ESP32 Smart Speaker & Live Display"
#define NODE_MAC "D4:F3:2D:22:2A:CD"
#define NODE_ZONE "Campus Corridor"
#define NODE_DEPARTMENT "College-Wide"
#define NODE_DEFAULT_VOL 100
#endif

// The first board keeps the fixed backend identity above. Any OTHER board uses its own hardware MAC as its
// identity (so two boards never claim to be the same speaker) and must first be added in the app with that MAC.
#define ORIGINAL_BOARD_MAC "8C:AA:B5:37:30:B4"
#define OTHER_BOARD_NAME "ESP32 Speaker 2"
#define OTHER_BOARD_ZONE "Campus Block 2"

// ----------------------------------------------------------------------------
// 4. Strict Hardware Pinout for Classic 38-Pin ESP32 NodeMCU
// ----------------------------------------------------------------------------
// CRITICAL PINOUT CONSTRAINT:
// GPIOs 32, 33, 34, 35, 36 (VP), and 39 (VN) must NEVER be assigned as outputs.
// (34, 35, 36, 39 are input-only GPI pins lacking output drivers).
// All peripheral outputs are strictly assigned to safe general-purpose GPIOs
// < 32.

// --- A. MAX98357A I2S Audio Amplifier Pins (Outputs < 32) ---
#define PIN_I2S_BCLK 26 // I2S Bit Clock (BCLK)
#define PIN_I2S_LRC 25  // I2S Left/Right Clock / Word Select (LRC / WS)
#define PIN_I2S_DIN 27  // I2S Serial Data In (DIN)
#define PIN_I2S_SD                                                             \
  19 // Optional SD_MODE (Shutdown): Driven HIGH to enable amp (or wire SD
     // to 3.3V)

// --- B. 1.3" OLED 128x64 I2C (SH1106) Pins (Outputs < 32) ---
// Module power: VCC -> ESP32 3V3 (3.3 V, not 5 V), GND -> GND
#define PIN_OLED_SDA 23 // I2C Data (OLED SDA)
#define PIN_OLED_SCL 18 // I2C Clock (OLED SCK / SCL)

// --- C. Discrete Status LEDs (Outputs < 32) ---
#define PIN_LED_BROADCAST                                                      \
  21 // Notice Broadcasting LED (Lights up during playback, flashes in
     // emergency)
#define PIN_LED_ONLINE                                                         \
  22 // Server Heartbeat & Status LED (Pulses on 3s heartbeats)
#define PIN_LED_ONBOARD 2 // ESP32 DevKit Onboard Blue LED

// --- D. Optional Test Pushbutton (Safe Input-Only Pin - disabled by default to
// avoid floating pin beeps) --- #define PIN_BUTTON_TEST 34

// Compile-Time Safety Guard: Ensure ZERO outputs are assigned to pins 32 - 39
static_assert(PIN_I2S_BCLK < 32,
              "CRITICAL: PIN_I2S_BCLK cannot be in pins 32-39!");
static_assert(PIN_I2S_LRC < 32,
              "CRITICAL: PIN_I2S_LRC cannot be in pins 32-39!");
static_assert(PIN_I2S_DIN < 32,
              "CRITICAL: PIN_I2S_DIN cannot be in pins 32-39!");
static_assert(PIN_I2S_SD < 32, "CRITICAL: PIN_I2S_SD cannot be in pins 32-39!");
static_assert(PIN_OLED_SDA < 32,
              "CRITICAL: PIN_OLED_SDA cannot be in pins 32-39!");
static_assert(PIN_OLED_SCL < 32,
              "CRITICAL: PIN_OLED_SCL cannot be in pins 32-39!");
static_assert(PIN_LED_BROADCAST < 32,
              "CRITICAL: PIN_LED_BROADCAST cannot be in pins 32-39!");
static_assert(PIN_LED_ONLINE < 32,
              "CRITICAL: PIN_LED_ONLINE cannot be in pins 32-39!");
static_assert(PIN_LED_ONBOARD < 32,
              "CRITICAL: PIN_LED_ONBOARD cannot be in pins 32-39!");

// ----------------------------------------------------------------------------
// 5. Display Configuration (1.3" OLED 128x64 I2C SH1106)
// ----------------------------------------------------------------------------
#define OLED_WIDTH 128         // Width in pixels
#define OLED_HEIGHT 64         // Height in pixels
#define OLED_I2C_ADDR 0x3C     // 7-bit I2C address of the OLED module
#define OLED_COLUMN_OFFSET 2   // RAM column offset: SH1106 = 2, SSD1306 = 0
#define OLED_ROTATION 0        // 0 = text top towards the pin header, 2 = upside down
#define OLED_I2C_HZ 400000     // I2C bus clock in Hz

#define DAILY_NOTICE_ROTATE_INTERVAL_MS                                        \
  5000 // Rotate through daily notices every 5 seconds when idle
#define TICKER_SCROLL_SPEED_MS 50 // Horizontal scrolling step interval in ms

// ----------------------------------------------------------------------------
// 6. Timing & Polling Settings
// ----------------------------------------------------------------------------
#define HEARTBEAT_INTERVAL_MS                                                  \
  800 // Periodic heartbeat interval to backend in ms (rapid 0.8s broadcast detection)
#define QUEUE_POLL_INTERVAL_MS 800 // Queue check interval in ms
#define PUSH_HEARTBEAT_INTERVAL_MS 2500 // Heartbeat interval while the push channel is connected
#define LED_PULSE_DURATION_MS 60   // Heartbeat LED flash duration in ms

#endif // ECHOSPHERE_CONFIG_H
