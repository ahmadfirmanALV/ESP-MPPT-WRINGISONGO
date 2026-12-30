#include "mqtt_mgr.h"
#include "mppt_settings.h"
#include "system_watchdog.h"
#include <stdio.h>
#include <string.h>

static WiFiClient   s_mqtt_wifi_client;
static PubSubClient s_mqtt_client(s_mqtt_wifi_client);

void mqttCallback(char *topic, byte *payload, unsigned int length) {
    if (topic == nullptr || strcmp(topic, MQTT_TOPIC_COMMAND) != 0) return;

    char commandText[24]{};
    const size_t copyLength = length < sizeof(commandText) - 1 ? length : sizeof(commandText) - 1;
    memcpy(commandText, payload, copyLength);
    commandText[copyLength] = '\0';

    #if ENABLE_SERIAL_DEBUG
    Serial.printf("[MQTT RX] Topic: %s | Payload: %s\n", topic, commandText);
    #endif

    uint32_t commandId = 0;
    char error[80]{};
    if (!enqueueMPPTWriteCommand(reinterpret_cast<const char *>(payload), length,
                                 &commandId, error, sizeof(error))) {
        MPPTWriteResult rejected{};
        strncpy(rejected.status, "rejected", sizeof(rejected.status) - 1);
        strncpy(rejected.detail, error, sizeof(rejected.detail) - 1);
        strncpy(rejected.payload, commandText, sizeof(rejected.payload) - 1);
        queueMPPTWriteResult(&rejected);
        #if ENABLE_SERIAL_DEBUG
        Serial.printf("[MQTT COMMAND] Rejected: %s\n", error);
        #endif
        return;
    }

    #if ENABLE_SERIAL_DEBUG
    Serial.printf("[MQTT COMMAND] Queued id=%lu payload=%s\n",
                  static_cast<unsigned long>(commandId), commandText);
    #endif
}

static void publishMPPTWriteResult(const MPPTWriteResult &result) {
    StaticJsonDocument<384> doc;
    doc["command_id"] = result.command_id;
    doc["payload"] = result.payload;
    doc["setting_id"] = result.setting_id;
    doc["wire_value"] = result.wire_value;
    doc["status"] = result.status;
    doc["detail"] = result.detail;
    if (result.tx_frame_length > 0) {
        char frameHex[MPPT_SET_FRAME_LENGTH * 3 + 1]{};
        size_t pos = 0;
        for (uint8_t i = 0; i < result.tx_frame_length && pos + 3 < sizeof(frameHex); ++i) {
            const int written = snprintf(frameHex + pos, sizeof(frameHex) - pos,
                                         i == 0 ? "%02X" : " %02X", result.tx_frame[i]);
            if (written <= 0) break;
            pos += static_cast<size_t>(written);
        }
        doc["frame_hex"] = frameHex;
    }
    char jsonBuffer[512];
    serializeJson(doc, jsonBuffer, sizeof(jsonBuffer));
    s_mqtt_client.publish(MQTT_TOPIC_COMMAND_RESULT, jsonBuffer, false);
}

static void publishMPPTSettings(const MPPTSettingsSnapshot &settings) {
    StaticJsonDocument<320> doc;
    doc["valid"] = settings.valid;
    doc["revision"] = settings.revision;
    doc["updated_ms"] = settings.updated_ms;
    doc["system_voltage_raw"] = settings.raw[0];
    doc["battery_type_raw"] = settings.raw[1];
    doc["equ_raw"] = settings.raw[2];
    doc["bst_raw"] = settings.raw[3];
    doc["fld_raw"] = settings.raw[4];
    doc["bst_r_raw"] = settings.raw[5];
    doc["lrv_raw"] = settings.raw[6];
    doc["ldv_raw"] = settings.raw[7];
    doc["load_mode_raw"] = settings.raw[8];
    JsonArray raw = doc.createNestedArray("raw");
    for (uint8_t value : settings.raw) raw.add(value);
    char jsonBuffer[384];
    serializeJson(doc, jsonBuffer, sizeof(jsonBuffer));
    s_mqtt_client.publish(MQTT_TOPIC_SETTINGS, jsonBuffer, true);
}

void setupMQTT() {
    s_mqtt_client.setServer(MQTT_BROKER, MQTT_PORT);
    s_mqtt_client.setCallback(mqttCallback);
    s_mqtt_client.setBufferSize(512); // Ensure ample room for JSON telemetry payload

    #if ENABLE_SERIAL_DEBUG
    Serial.printf("[MQTT] Compartment initialized. Target Broker: %s:%d\n", MQTT_BROKER, MQTT_PORT);
    #endif
}

static bool reconnectMQTT() {
    if (s_mqtt_client.connected()) return true;

    #if ENABLE_SERIAL_DEBUG
    Serial.print("[MQTT] Connecting to broker...");
    #endif

    // Last Will and Testament (LWT) configuration
    const char *willTopic = MQTT_TOPIC_STATUS;
    const char *willMessage = "{\"status\":\"offline\"}";
    int willQos = 1;
    bool willRetain = true;

    bool connected = false;
    if (strlen(MQTT_USER) > 0) {
        connected = s_mqtt_client.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASSWORD,
                                          willTopic, willQos, willRetain, willMessage);
    } else {
        connected = s_mqtt_client.connect(MQTT_CLIENT_ID,
                                          willTopic, willQos, willRetain, willMessage);
    }

    if (connected) {
        #if ENABLE_SERIAL_DEBUG
        Serial.println(" Connected!");
        #endif
        // Announce online status
        s_mqtt_client.publish(MQTT_TOPIC_STATUS, "{\"status\":\"online\",\"device\":\"ESP32S3_EASUN\"}", true);
        // Subscribe to command topic
        s_mqtt_client.subscribe(MQTT_TOPIC_COMMAND);
        return true;
    } else {
        #if ENABLE_SERIAL_DEBUG
        Serial.printf(" Failed, rc=%d\n", s_mqtt_client.state());
        #endif
        return false;
    }
}

void TaskMQTT(void *pvParameters) {
    #if ENABLE_SERIAL_DEBUG
    Serial.println("[Task_MQTT] Started on Core " + String(xPortGetCoreID()));
    #endif

    MPPTData_t data{};
    uint32_t last_publish_ms = 0;
    uint32_t last_settings_revision = 0;
    bool wdt_registered = subscribeTaskWatchdog("MQTT");

    for (;;) {
        feedTaskWatchdog(&wdt_registered);
        #if ENABLE_MQTT
        if (isWiFiConnected()) {
            if (!s_mqtt_client.connected()) {
                reconnectMQTT();
            } else {
                s_mqtt_client.loop();

                MPPTWriteResult writeResult{};
                while (takeMPPTWriteResult(&writeResult, 0)) {
                    publishMPPTWriteResult(writeResult);
                    #if ENABLE_SERIAL_DEBUG
                    Serial.printf("[MQTT TX] Command %lu: %s (%s)\n",
                                  static_cast<unsigned long>(writeResult.command_id),
                                  writeResult.status, writeResult.detail);
                    #endif
                }

                MPPTSettingsSnapshot settings{};
                if (getMPPTSettingsSnapshot(&settings) && settings.valid &&
                    settings.revision != last_settings_revision) {
                    last_settings_revision = settings.revision;
                    publishMPPTSettings(settings);
                }

                uint32_t now = millis();
                if (now - last_publish_ms >= MQTT_PUBLISH_INTERVAL_MS) {
                    last_publish_ms = now;

                    if (getMPPTData(&data) && isMPPTDataFresh(data)) {
                        // Create structured JSON telemetry
                        StaticJsonDocument<384> doc;
                        doc["vbat"]       = data.vbat;
                        doc["vpv"]        = data.vpv;
                        doc["battery_current"] = data.current;
                        doc["battery_power_estimate"] = data.power;
                        doc["temp"]       = data.temp;
                        doc["pkts"]       = data.packet_count;
                        doc["drops"]      = data.dropped_frames;
                        doc["rssi"]       = getWiFiRSSI();
                        doc["free_heap"]  = ESP.getFreeHeap();
                        doc["uptime_sec"] = millis() / 1000;
                        JsonArray raw_status = doc.createNestedArray("status_raw");
                        for (uint8_t value : data.status_raw) raw_status.add(value);

                        char jsonBuffer[384];
                        serializeJson(doc, jsonBuffer);

                        bool pubOk = s_mqtt_client.publish(MQTT_TOPIC_TELEMETRY, jsonBuffer);
                        #if ENABLE_SERIAL_DEBUG
                        if (pubOk) {
                            Serial.printf("[MQTT TX] Telemetry published to %s\n", MQTT_TOPIC_TELEMETRY);
                        } else {
                            Serial.println("[MQTT WARNING] Failed to publish telemetry buffer");
                        }
                        #endif
                    }
                }
            }
        }
        #else
        // MQTT is disabled in config.h.
        // Just yield and sleep longer
        vTaskDelay(pdMS_TO_TICKS(10000));
        continue;
        #endif

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
