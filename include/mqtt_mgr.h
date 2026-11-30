#ifndef MQTT_MGR_H
#define MQTT_MGR_H

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "config.h"
#include "mppt_data.h"
#include "wifi_mgr.h"

// Initialize MQTT client compartment
void setupMQTT();

// FreeRTOS Task for handling MQTT connection and telemetry publishing
void TaskMQTT(void *pvParameters);

// MQTT Message callback handler (for remote commands/inbox)
void mqttCallback(char *topic, byte *payload, unsigned int length);

#endif // MQTT_MGR_H
