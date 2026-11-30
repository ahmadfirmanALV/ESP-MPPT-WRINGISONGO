#ifndef WIFI_MGR_H
#define WIFI_MGR_H

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include "config.h"

// Initialize WiFi Manager (Captive Portal on first boot or fallback)
void setupWiFi();

// FreeRTOS Task to monitor connection and handle auto-reconnect
void TaskWiFiManager(void *pvParameters);

// Thread-safe queries
bool isWiFiConnected();
int  getWiFiRSSI();
String getWiFiIP();

#endif // WIFI_MGR_H
