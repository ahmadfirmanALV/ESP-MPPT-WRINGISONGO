#ifndef MPPT_DATA_H
#define MPPT_DATA_H

#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "config.h"

// Telemetry struct for EASUN 6048 MPPT
struct MPPTData_t {
    float vbat;               // Battery Voltage (V)
    float vpv;                // PV Solar Array Voltage (V)
    float current;            // Battery current (A)
    float power;              // Battery-side charging power estimate (W = vbat * battery current)
    float temp;               // Controller Temperature (°C)
    uint8_t status_raw[3];    // Status payload bytes 15..17; meanings are not verified
    
    // Telemetry diagnostics
    uint32_t packet_count;    // Total valid frames received
    uint32_t dropped_frames;  // Synchronized frames rejected by validation
    uint32_t last_updated_ms; // Millis timestamp of last valid frame
    bool is_valid;            // At least one valid status frame has been decoded
};

// Global telemetry instance & mutex
extern MPPTData_t g_mppt_data;
extern SemaphoreHandle_t g_mppt_mutex;

// Thread-safe helper functions
inline bool initMPPTData() {
    g_mppt_mutex = xSemaphoreCreateMutex();
    g_mppt_data = {};
    return g_mppt_mutex != nullptr;
}

// Returns true when a snapshot was copied. Check dest->is_valid and freshness separately.
inline bool getMPPTData(MPPTData_t *dest) {
    if (dest == nullptr) return false;
    *dest = {};
    if (g_mppt_mutex == NULL) return false;
    if (xSemaphoreTake(g_mppt_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        *dest = g_mppt_data;
        xSemaphoreGive(g_mppt_mutex);
        return true;
    }
    return false;
}

// Thread-safe writer: updates internal state
inline bool setMPPTData(const MPPTData_t *src) {
    if (src == nullptr || g_mppt_mutex == NULL) return false;
    if (xSemaphoreTake(g_mppt_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        g_mppt_data = *src;
        xSemaphoreGive(g_mppt_mutex);
        return true;
    }
    return false;
}

inline bool isMPPTDataFresh(const MPPTData_t &data, uint32_t now = millis()) {
    return data.is_valid &&
           static_cast<uint32_t>(now - data.last_updated_ms) <= MPPT_DATA_STALE_TIMEOUT_MS;
}

#endif // MPPT_DATA_H
