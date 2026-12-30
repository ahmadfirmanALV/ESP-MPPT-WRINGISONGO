#ifndef MPPT_SETTINGS_H
#define MPPT_SETTINGS_H

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "config.h"

constexpr size_t MPPT_CONFIG_FIELD_COUNT = 9;
constexpr size_t MPPT_SET_FRAME_LENGTH = 14;

struct MPPTWriteCommand {
    uint32_t command_id;
    uint8_t setting_id;       // EASUN Set1..Set9
    uint8_t wire_value;       // Encoded, provisional byte value
    char payload[24];
};

struct MPPTSettingsSnapshot {
    // Protocol order observed in the Set frame:
    // system voltage, battery type, EQU, BST, FLD, BST_R, LRV, LDV, load mode.
    uint8_t raw[MPPT_CONFIG_FIELD_COUNT];
    uint32_t revision;
    uint32_t updated_ms;
    bool valid;
};

struct MPPTWriteResult {
    uint32_t command_id;
    uint8_t setting_id;
    uint8_t wire_value;
    uint8_t tx_frame[MPPT_SET_FRAME_LENGTH];
    uint8_t tx_frame_length;
    char status[16];
    char detail[64];
    char payload[24];
};

bool setupMPPTSettings();

// Parses dashboard payloads such as "2A", "1E", "4=14.4", or "9=7".
bool enqueueMPPTWriteCommand(const char *payload, size_t length,
                             uint32_t *command_id, char *error, size_t error_size);
bool takeMPPTWriteCommand(MPPTWriteCommand *command, TickType_t wait_ticks);

bool updateMPPTSettingsFromConfigFrame(const uint8_t *frame, size_t length);
bool getMPPTSettingsSnapshot(MPPTSettingsSnapshot *snapshot);
uint8_t mpptSettingRawIndex(uint8_t setting_id);
bool buildMPPTSettingFrame(const MPPTSettingsSnapshot *current,
                           const MPPTWriteCommand *command,
                           uint8_t *frame, size_t frame_capacity,
                           char *error, size_t error_size);

void queueMPPTWriteResult(const MPPTWriteResult *result);
bool takeMPPTWriteResult(MPPTWriteResult *result, TickType_t wait_ticks);

#endif // MPPT_SETTINGS_H
