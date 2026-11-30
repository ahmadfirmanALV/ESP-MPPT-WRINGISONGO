#include "wifi_mgr.h"
#include "system_watchdog.h"

static WiFiManager wm;
static volatile bool s_wifi_connected = false;
static volatile int  s_wifi_rssi      = -100;
static String        s_wifi_ip        = "0.0.0.0";

void setupWiFi() {
    #if ENABLE_SERIAL_DEBUG
    Serial.println("[WIFI] Initializing WiFiManager...");
    #endif

    // Disable WiFiManager verbose debug if not needed
    wm.setDebugOutput(false);

    // Timeout for captive portal so device doesn't hang forever in power plant
    wm.setConfigPortalTimeout(WIFI_CONFIG_TIMEOUT_SEC);
    wm.setConnectTimeout(30);

    // Automatically connect using stored credentials, or start captive portal AP
    bool connected = wm.autoConnect(WIFI_AP_NAME, WIFI_AP_PASSWORD);

    if (connected) {
        s_wifi_connected = true;
        s_wifi_rssi = WiFi.RSSI();
        s_wifi_ip = WiFi.localIP().toString();
        #if ENABLE_SERIAL_DEBUG
        Serial.printf("[WIFI] Connected successfully! IP: %s | RSSI: %d dBm\n",
                      s_wifi_ip.c_str(), s_wifi_rssi);
        #endif
    } else {
        s_wifi_connected = false;
        #if ENABLE_SERIAL_DEBUG
        Serial.println("[WIFI] Failed to connect or portal timed out. Will retry in background task...");
        #endif
    }
}

void TaskWiFiManager(void *pvParameters) {
    #if ENABLE_SERIAL_DEBUG
    Serial.println("[Task_WiFi] Started on Core " + String(xPortGetCoreID()));
    #endif

    // autoConnect() can remain in the captive portal for up to the configured
    // timeout. Keep that wait off setup() so the MPPT UART task is already live.
    setupWiFi();
    bool wdt_registered = subscribeTaskWatchdog("WiFi manager");

    for (;;) {
        feedTaskWatchdog(&wdt_registered);
        if (WiFi.status() == WL_CONNECTED) {
            s_wifi_connected = true;
            s_wifi_rssi = WiFi.RSSI();
            s_wifi_ip = WiFi.localIP().toString();
        } else {
            s_wifi_connected = false;
            s_wifi_rssi = -100;
            #if ENABLE_SERIAL_DEBUG
            Serial.println("[WIFI] Disconnected! Attempting background reconnection...");
            #endif
            WiFi.reconnect();
        }

        vTaskDelay(pdMS_TO_TICKS(WIFI_RECONNECT_INTERVAL));
    }
}

bool isWiFiConnected() {
    return s_wifi_connected && (WiFi.status() == WL_CONNECTED);
}

int getWiFiRSSI() {
    return s_wifi_rssi;
}

String getWiFiIP() {
    return s_wifi_ip;
}
