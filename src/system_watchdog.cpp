#include "system_watchdog.h"
#include <esp_err.h>
#include <esp_task_wdt.h>
#include <esp_idf_version.h>

static bool s_twdt_ready = false;

static void setStatusLed(bool on) {
    #if STATUS_LED_PIN >= 0
    const bool pin_high = on != STATUS_LED_INVERT;
    digitalWrite(STATUS_LED_PIN, pin_high ? HIGH : LOW);
    #else
    (void)on;
    #endif
}

void setupSystemWatchdog() {
    #if STATUS_LED_PIN >= 0
    pinMode(STATUS_LED_PIN, OUTPUT);
    setStatusLed(false);
    #endif

    #if ENABLE_WATCHDOG
    esp_err_t result;

    #if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    esp_task_wdt_config_t wdt_config{};
    wdt_config.timeout_ms = 30000;
    wdt_config.idle_core_mask = 0;
    wdt_config.trigger_panic = true;

    result = esp_task_wdt_reconfigure(&wdt_config);
    if (result == ESP_ERR_INVALID_STATE) {
        // reconfigure requires an initialized TWDT; initialize it if needed.
        result = esp_task_wdt_init(&wdt_config);
    }
    #else
    result = esp_task_wdt_init(30, true);
    if (result == ESP_ERR_INVALID_STATE) {
        // The framework already initialized TWDT. Keep its existing settings.
        result = ESP_OK;
        #if ENABLE_SERIAL_DEBUG
        Serial.println("[Watchdog] TWDT already initialized; keeping framework settings.");
        #endif
    }
    #endif

    s_twdt_ready = (result == ESP_OK);
    #if ENABLE_SERIAL_DEBUG
    if (s_twdt_ready) {
        Serial.println("[Watchdog] TWDT configured; monitor task will subscribe itself.");
    } else {
        Serial.printf("[Watchdog ERROR] TWDT initialization failed: %s (%d)\n",
                      esp_err_to_name(result), static_cast<int>(result));
    }
    #endif
    #endif
}

bool subscribeTaskWatchdog(const char *task_name) {
    #if ENABLE_WATCHDOG
    if (!s_twdt_ready) return false;

    const esp_err_t result = esp_task_wdt_add(nullptr);
    const bool subscribed = (result == ESP_OK);
    #if ENABLE_SERIAL_DEBUG
    if (!subscribed) {
        Serial.printf("[Watchdog ERROR] Could not subscribe %s task: %s (%d)\n",
                      task_name != nullptr ? task_name : "unnamed",
                      esp_err_to_name(result), static_cast<int>(result));
    }
    #else
    (void)task_name;
    #endif
    return subscribed;
    #else
    (void)task_name;
    return false;
    #endif
}

void feedTaskWatchdog(bool *is_subscribed) {
    #if ENABLE_WATCHDOG
    if (is_subscribed == nullptr || !*is_subscribed) return;

    const esp_err_t result = esp_task_wdt_reset();
    if (result != ESP_OK) {
        *is_subscribed = false;
        #if ENABLE_SERIAL_DEBUG
        Serial.printf("[Watchdog ERROR] Could not feed task: %s (%d)\n",
                      esp_err_to_name(result), static_cast<int>(result));
        #endif
    }
    #else
    (void)is_subscribed;
    #endif
}

void TaskSystemWatchdog(void *pvParameters) {
    (void)pvParameters;

    #if ENABLE_SERIAL_DEBUG
    Serial.println("[Task_Watchdog] Started on Core " + String(xPortGetCoreID()));
    #endif

    bool wdt_registered = subscribeTaskWatchdog("monitor");

    MPPTData_t data{};
    bool led_state = false;
    uint32_t last_log_ms = 0;

    for (;;) {
        feedTaskWatchdog(&wdt_registered);

        const bool have_snapshot = getMPPTData(&data);
        const bool data_is_stale = !have_snapshot || !isMPPTDataFresh(data);
        const bool alert = data_is_stale || !isWiFiConnected();

        led_state = !led_state;
        setStatusLed(led_state);

        const uint32_t now = millis();
        if (now - last_log_ms >= SYSTEM_STATUS_INTERVAL_MS) {
            last_log_ms = now;
            #if ENABLE_SERIAL_DEBUG
            Serial.printf("[SYS HEALTH] Free Heap: %u bytes (Min: %u) | Uptime: %lu s | WiFi: %s (%d dBm)\n",
                          ESP.getFreeHeap(), ESP.getMinFreeHeap(),
                          static_cast<unsigned long>(now / 1000),
                          isWiFiConnected() ? "Connected" : "Disconnected",
                          getWiFiRSSI());
            if (data_is_stale) {
                Serial.println("[WARNING] No fresh EASUN status frame received.");
            }
            #endif
        }

        // Healthy: 1 Hz heartbeat. Alert: faster blink for missing data or WiFi.
        vTaskDelay(pdMS_TO_TICKS(alert ? 250 : 1000));
    }
}
