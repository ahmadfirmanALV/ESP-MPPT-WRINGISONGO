#ifndef THINGSPEAK_MGR_H
#define THINGSPEAK_MGR_H

#include <Arduino.h>
#include <WiFi.h>
#include <ThingSpeak.h>
#include "config.h"
#include "mppt_data.h"
#include "wifi_mgr.h"

// Initialize ThingSpeak client
void setupThingSpeak();

// FreeRTOS Task for posting telemetry to ThingSpeak
void TaskThingSpeak(void *pvParameters);

#endif // THINGSPEAK_MGR_H
