#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>

#if defined(__has_include)
    #if __has_include("secrets.h")
        #include "secrets.h"
    #else
        #include "secrets.example.h"
    #endif
#else
    #include "secrets.example.h"
#endif

// =============================================================================
// 1. HARDWARE CONFIGURATION (ESP32-S3)
// =============================================================================
// UART interface for MPPT Communication (Hardware Serial)
// ESP32-S3 allows remapping UART to almost any GPIO pin.
#define MPPT_UART_NUM           1             // Hardware UART1
#define MPPT_RX_PIN             18            // Connect to EASUN Display Bus TX
#define MPPT_TX_PIN             -1            // Set only after wiring the shared display-TX -> MPPT-RX line
#define MPPT_BAUD_RATE          9600          // EASUN 6048 Display Bus Baudrate

// LED status indicator (Optional, adjust to your ESP32-S3 board, e.g. GPIO 2 or 48 for RGB)
#define STATUS_LED_PIN          2             // Set to -1 if not using
#define STATUS_LED_INVERT       false

// =============================================================================
// 2. FEATURE TOGGLES & INTERVALS
// =============================================================================
#define ENABLE_THINGSPEAK       1             // Enable ThingSpeak Push Task
#define ENABLE_MQTT             1             // MQTT telemetry and setting-command inbox
#define ENABLE_MPPT_WRITE       0             // Enable only after verifying TX pin and bus wiring
#define MPPT_WRITE_DRY_RUN      1             // Publish prepared frame without transmitting it
#define ENABLE_WATCHDOG         1             // Hardware Task Watchdog Timer (TWDT)
#define ENABLE_SERIAL_DEBUG     1             // Output diagnostic logs to USB-Serial

// Update Intervals (in milliseconds)
#define THINGSPEAK_INTERVAL_MS  20000         // Min 15000 for ThingSpeak Free Tier
#define MQTT_PUBLISH_INTERVAL_MS 5000         // 5 seconds telemetry interval
#define SYSTEM_STATUS_INTERVAL_MS 10000       // System health log interval
#define MPPT_READ_INTERVAL_MS   10            // UART service cadence; RX is buffered by the driver
#define MPPT_DATA_STALE_TIMEOUT_MS 30000      // Data older than this is not published as current
#define MPPT_RAW_FRAME_LOG_EVERY 0            // 0 disables; otherwise log every N checksum-valid status frames
#define MPPT_FRAME_QUEUE_LENGTH 8             // Buffer complete UART frames between reader and decoder tasks
#define MPPT_COMMAND_QUEUE_LENGTH 8           // Buffer MQTT setting writes for the UART writer task
#define MPPT_WRITE_RESULT_QUEUE_LENGTH 8      // Buffer writer results for the MQTT task
#define MPPT_WRITE_WINDOW_TIMEOUT_MS 5000      // Wait for a config response before considering a write
#define MPPT_WRITE_WINDOW_MAX_AGE_MS 250       // Transmit shortly after a config response
#define MPPT_WRITE_CONFIRM_TIMEOUT_MS 8000     // Wait for matching config readback after a real write

// =============================================================================
// 3. WIFI MANAGER CONFIGURATION
// =============================================================================
#define WIFI_AP_NAME            "ESP32S3-EASUN-CONFIG"
#define WIFI_CONFIG_TIMEOUT_SEC 180           // Fallback if no WiFi configured (3 min)
#define WIFI_RECONNECT_INTERVAL 10000         // Recheck WiFi every 10 seconds

// =============================================================================
// 4. THINGSPEAK CONFIGURATION
// =============================================================================
#define THINGSPEAK_CHANNEL_ID   0             // Ganti dengan Channel ID Anda

// ThingSpeak Field Mapping:
// Field 1: Battery Voltage (V)
// Field 2: PV Voltage (V)
// Field 3: Battery Current (A)
// Field 4: Battery-side Charging Power Estimate (W = Vbat * Battery Current)
// Field 5: Controller Temperature (°C)
// Field 6: Valid Packet Count
// Field 7: ESP32 Free Heap (KB)
// Field 8: WiFi RSSI (dBm)

// =============================================================================
// 5. MQTT CONFIGURATION (Compartment Siap Pakai)
// =============================================================================
#define MQTT_BROKER             "192.168.1.100" // IP Broker MQTT lokal atau cloud
#define MQTT_PORT               1883
#define MQTT_CLIENT_ID          "ESP32S3_EASUN6048"

// MQTT Topics
#define MQTT_TOPIC_TELEMETRY    "easun6048/telemetry"
#define MQTT_TOPIC_STATUS       "easun6048/status"
#define MQTT_TOPIC_COMMAND      "easun6048/cmd"
#define MQTT_TOPIC_COMMAND_RESULT "easun6048/cmd/result"
#define MQTT_TOPIC_SETTINGS     "easun6048/settings/raw"

// =============================================================================
// 6. FREERTOS TASK CONFIGURATION (Multi-Core Architecture)
// =============================================================================
// Dual-core allocation:
// Core 0: Network & IoT Tasks (WiFi, ThingSpeak, MQTT)
// Core 1: UART capture, MPPT decoder/writer, and health-monitor tasks
#define CORE_NETWORK            0
#define CORE_SENSORS            1

// Task Priorities (0 is lowest, configMAX_PRIORITIES - 1 is highest)
#define PRIORITY_MPPT_READER    3             // High priority for serial stream timing
#define PRIORITY_MPPT_DECODER   2             // Decode complete frames without delaying UART capture
#define PRIORITY_MPPT_WRITER    2             // Serialized setting-frame writer
#define PRIORITY_WIFI_MGR       2
#define PRIORITY_MQTT           2
#define PRIORITY_THINGSPEAK     1
#define PRIORITY_WATCHDOG       1

// ESP-IDF FreeRTOS task stack sizes are specified in bytes.
#define STACK_MPPT_READER       4096
#define STACK_MPPT_DECODER      4096
#define STACK_MPPT_WRITER       4096
#define STACK_WIFI_MGR          8192          // WiFiManager portal and network calls
#define STACK_THINGSPEAK        8192          // HTTP client and ThingSpeak library
#define STACK_MQTT              6144          // JSON serialization and MQTT client
#define STACK_WATCHDOG          4096

// =============================================================================
// 7. HARSH ENVIRONMENT & EMI FILTER THRESHOLDS
// =============================================================================
// Plausibility boundaries for EASUN 6048 (48V / 60A MPPT)
// Discards noise/garbage packets caused by inverter switching or ESD spikes
#define MIN_VALID_VBAT          10.0f         // Minimum sensible battery voltage
#define MAX_VALID_VBAT          70.0f         // Maximum 48V bank overvoltage limit
#define MIN_VALID_VPV           0.0f
#define MAX_VALID_VPV           200.0f        // Max Voc for 6048 is typically ~150V-190V
#define MIN_VALID_CURRENT       0.0f
#define MAX_VALID_CURRENT       75.0f         // 60A nominal + 25% surge limit
#define MIN_VALID_TEMP          -20.0f
#define MAX_VALID_TEMP          110.0f

#endif // CONFIG_H
