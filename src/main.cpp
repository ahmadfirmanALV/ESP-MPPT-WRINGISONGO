#include <Arduino.h>
#include "config.h"
#include "mppt_data.h"
#include "mppt_reader.h"
#include "wifi_mgr.h"
#include "thingspeak_mgr.h"
#include "mqtt_mgr.h"
#include "system_watchdog.h"

MPPTData_t g_mppt_data{};
SemaphoreHandle_t g_mppt_mutex = nullptr;

TaskHandle_t hTaskMPPT       = nullptr;
TaskHandle_t hTaskMPPTDecoder = nullptr;
TaskHandle_t hTaskMPPTWriter  = nullptr;
TaskHandle_t hTaskWiFi       = nullptr;
TaskHandle_t hTaskThingSpeak = nullptr;
TaskHandle_t hTaskMQTT       = nullptr;
TaskHandle_t hTaskWatchdog   = nullptr;

static bool createPinnedTask(TaskFunction_t task, const char *name,
                             uint32_t stackBytes, UBaseType_t priority,
                             TaskHandle_t *handle, BaseType_t core) {
    const BaseType_t result = xTaskCreatePinnedToCore(
        task, name, stackBytes, nullptr, priority, handle, core);
    if (result == pdPASS) return true;

    #if ENABLE_SERIAL_DEBUG
    Serial.printf("[SYSTEM ERROR] Could not create task %s (stack=%lu bytes, core=%d)\n",
                  name, static_cast<unsigned long>(stackBytes), static_cast<int>(core));
    #endif
    return false;
}

void setup() {
    #if ENABLE_SERIAL_DEBUG
    Serial.begin(115200);
    #endif

    // Start listening as early as possible so startup work cannot miss display frames.
    if (!initMPPTData()) {
        #if ENABLE_SERIAL_DEBUG
        Serial.println("[SYSTEM FATAL] Could not allocate MPPT data mutex.");
        #endif
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (!setupMPPTSettings()) {
        #if ENABLE_SERIAL_DEBUG
        Serial.println("[SYSTEM FATAL] Could not allocate MPPT settings queues/mutex.");
        #endif
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (!setupMPPTSerial()) {
        #if ENABLE_SERIAL_DEBUG
        Serial.println("[SYSTEM FATAL] MPPT UART frame queue could not be initialized.");
        #endif
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    #if ENABLE_SERIAL_DEBUG
    Serial.println("\n[EASUN] ESP32-S3 display-bus MQTT gateway");
    #endif

    setupSystemWatchdog();
    setupThingSpeak();
    setupMQTT();

    #if ENABLE_SERIAL_DEBUG
    Serial.println("[SYSTEM] Starting reader and service tasks...");
    #endif

    const bool decoderStarted = createPinnedTask(
        TaskMPPTDecoder, "Task_MPPTDecoder", STACK_MPPT_DECODER,
        PRIORITY_MPPT_DECODER, &hTaskMPPTDecoder, CORE_SENSORS);

    const bool mpptStarted = decoderStarted && createPinnedTask(
        TaskMPPTReader, "Task_MPPTReader", STACK_MPPT_READER,
        PRIORITY_MPPT_READER, &hTaskMPPT, CORE_SENSORS);

    if (mpptStarted) {
        createPinnedTask(
            TaskMPPTWriter, "Task_MPPTWriter", STACK_MPPT_WRITER,
            PRIORITY_MPPT_WRITER, &hTaskMPPTWriter, CORE_SENSORS);
    }

    createPinnedTask(
        TaskSystemWatchdog, "Task_Watchdog", STACK_WATCHDOG,
        PRIORITY_WATCHDOG, &hTaskWatchdog, CORE_SENSORS);

    // WiFiManager may wait for its captive portal timeout. It now runs only in
    // its own task, after the UART reader has started.
    createPinnedTask(
        TaskWiFiManager, "Task_WiFi", STACK_WIFI_MGR,
        PRIORITY_WIFI_MGR, &hTaskWiFi, CORE_NETWORK);

    #if ENABLE_THINGSPEAK
    createPinnedTask(
        TaskThingSpeak, "Task_ThingSpeak", STACK_THINGSPEAK,
        PRIORITY_THINGSPEAK, &hTaskThingSpeak, CORE_NETWORK);
    #endif

    createPinnedTask(
        TaskMQTT, "Task_MQTT", STACK_MQTT,
        PRIORITY_MQTT, &hTaskMQTT, CORE_NETWORK);

    #if ENABLE_SERIAL_DEBUG
    if (mpptStarted) {
        Serial.println("[SYSTEM] UART reader, MPPT decoder, and setting writer started; Wi-Fi setup runs independently.");
    } else {
        Serial.println("[SYSTEM ERROR] MPPT reader/decoder task startup failed; telemetry will be unavailable.");
    }
    #endif
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
