#include "mqtt_mgr.h"
#include "system_watchdog.h"

static WiFiClient   s_mqtt_wifi_client;
static PubSubClient s_mqtt_client(s_mqtt_wifi_client);

void mqttCallback(char *topic, byte *payload, unsigned int length) {
    #if ENABLE_SERIAL_DEBUG
    char msg[128];
    size_t copy_len = (length < sizeof(msg) - 1) ? length : (sizeof(msg) - 1);
    memcpy(msg, payload, copy_len);
    msg[copy_len] = '\0';
    Serial.printf("[MQTT RX] Topic: %s | Payload: %s\n", topic, msg);
    #endif

    // Reserved compartment for future remote actions (e.g. restart, toggle load, calibrate)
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
    bool wdt_registered = subscribeTaskWatchdog("MQTT");

    for (;;) {
        feedTaskWatchdog(&wdt_registered);
        #if ENABLE_MQTT
        if (isWiFiConnected()) {
            if (!s_mqtt_client.connected()) {
                reconnectMQTT();
            } else {
                s_mqtt_client.loop();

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
        // MQTT is disabled in config.h ("disiapin aja")
        // Just yield and sleep longer
        vTaskDelay(pdMS_TO_TICKS(10000));
        continue;
        #endif

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
