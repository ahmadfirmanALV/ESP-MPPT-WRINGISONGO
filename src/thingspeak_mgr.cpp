#include "thingspeak_mgr.h"
#include "system_watchdog.h"

static WiFiClient s_ts_client;

void setupThingSpeak() {
    ThingSpeak.begin(s_ts_client);
    #if ENABLE_SERIAL_DEBUG
    Serial.println("[ThingSpeak] Initialized.");
    #endif
}

void TaskThingSpeak(void *pvParameters) {
    #if ENABLE_SERIAL_DEBUG
    Serial.println("[Task_ThingSpeak] Started on Core " + String(xPortGetCoreID()));
    #endif

    MPPTData_t data{};
    bool wdt_registered = subscribeTaskWatchdog("ThingSpeak");

    for (;;) {
        feedTaskWatchdog(&wdt_registered);
        const bool have_snapshot = getMPPTData(&data);
        const bool fresh_data = have_snapshot && isMPPTDataFresh(data);

        // Only attempt transmission if WiFi is connected and valid telemetry is ready
        if (isWiFiConnected() && fresh_data) {
            #if THINGSPEAK_CHANNEL_ID > 0
            ThingSpeak.setField(1, data.vbat);
            ThingSpeak.setField(2, data.vpv);
            ThingSpeak.setField(3, data.current);
            ThingSpeak.setField(4, data.power); // Battery-side charging power estimate, not PV input power
            ThingSpeak.setField(5, data.temp);
            ThingSpeak.setField(6, (float)data.packet_count);
            ThingSpeak.setField(7, (float)ESP.getFreeHeap() / 1024.0f); // Free Heap in KB
            ThingSpeak.setField(8, (float)getWiFiRSSI());

            int httpCode = ThingSpeak.writeFields(THINGSPEAK_CHANNEL_ID, THINGSPEAK_WRITE_APIKEY);

            #if ENABLE_SERIAL_DEBUG
            if (httpCode == 200) {
                Serial.printf("[ThingSpeak] Success! Telemetry uploaded (Vbat: %.1fV, Pwr: %.1fW)\n",
                              data.vbat, data.power);
            } else {
                Serial.printf("[ThingSpeak] HTTP Error: %d\n", httpCode);
            }
            #endif
            #else
            #if ENABLE_SERIAL_DEBUG
            // Reminder to configure Channel ID
            static bool s_warned = false;
            if (!s_warned) {
                Serial.println("[ThingSpeak] Note: THINGSPEAK_CHANNEL_ID is 0. Please update config.h with your Channel ID & API Key.");
                s_warned = true;
            }
            #endif
            #endif
        } else {
            #if ENABLE_SERIAL_DEBUG
            if (!isWiFiConnected()) {
                Serial.println("[ThingSpeak] Waiting for WiFi connection...");
            } else if (!fresh_data) {
                Serial.println("[ThingSpeak] Waiting for a fresh MPPT status frame...");
            }
            #endif
        }

        // ThingSpeak strict update interval delay
        vTaskDelay(pdMS_TO_TICKS(THINGSPEAK_INTERVAL_MS));
    }
}
