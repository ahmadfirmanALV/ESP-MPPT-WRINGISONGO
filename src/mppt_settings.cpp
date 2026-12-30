#include "mppt_settings.h"
#include <freertos/semphr.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {
constexpr uint8_t FRAME_START = 0x7D;
constexpr uint8_t FRAME_STOP = 0x0D;
constexpr uint8_t FRAME_TYPE_CONFIG = 0x02;
constexpr uint8_t FRAME_TYPE_SET = 0x01;
constexpr uint8_t CONFIG_FRAME_PAYLOAD_LENGTH = 10; // type byte + nine config bytes
constexpr uint8_t CONFIG_DATA_OFFSET = 3;

QueueHandle_t s_command_queue = nullptr;
QueueHandle_t s_result_queue = nullptr;
SemaphoreHandle_t s_settings_mutex = nullptr;
MPPTSettingsSnapshot s_settings{};
uint32_t s_next_command_id = 1;

void setError(char *out, size_t size, const char *message) {
    if (out == nullptr || size == 0) return;
    strncpy(out, message, size - 1);
    out[size - 1] = '\0';
}

bool validateFrame(const uint8_t *frame, size_t length) {
    if (frame == nullptr || length < 5 || length > MPPT_SET_FRAME_LENGTH) return false;
    if (frame[0] != FRAME_START || frame[length - 1] != FRAME_STOP) return false;
    if (length != static_cast<size_t>(frame[1]) + 4) return false;

    uint8_t checksum = 0;
    for (size_t i = 1; i < length - 2; ++i) {
        checksum = static_cast<uint8_t>(checksum + frame[i]);
    }
    return checksum == frame[length - 2];
}

bool decodeEnumCommand(char first, char second, uint8_t *settingId, uint8_t *wireValue) {
    if (settingId == nullptr || wireValue == nullptr) return false;
    if (second >= 'a' && second <= 'z') second = static_cast<char>(second - 'a' + 'A');

    if (first == '1') {
        *settingId = 1;
        // Provisional wire enumeration follows the display cycle LI, USE,
        // FLD, GEL, SEL. The first hardware capture will confirm this mapping.
        switch (second) {
            case 'A': *wireValue = 4; return true; // SEL
            case 'B': *wireValue = 3; return true; // GEL
            case 'C': *wireValue = 2; return true; // FLD
            case 'D': *wireValue = 1; return true; // USE
            case 'E': *wireValue = 0; return true; // LI
            default: return false;
        }
    }

    if (first == '2') {
        *settingId = 2;
        switch (second) {
            case 'A': *wireValue = 12; return true;
            case 'B': *wireValue = 24; return true;
            case 'C': *wireValue = 36; return true;
            case 'D': *wireValue = 48; return true;
            case 'E': *wireValue = 0; return true; // AUTO, provisional raw code
            default: return false;
        }
    }
    return false;
}

bool parseNumericCommand(const char *text, size_t length,
                         uint8_t *settingId, uint8_t *wireValue,
                         char *error, size_t errorSize) {
    if (length < 3 || text[1] != '=') {
        setError(error, errorSize, "numeric command format is ID=value");
        return false;
    }
    if (text[0] < '3' || text[0] > '9') {
        setError(error, errorSize, "ID must be 3..9 for numeric values");
        return false;
    }

    char valueText[20]{};
    const size_t valueLength = length - 2;
    if (valueLength == 0 || valueLength >= sizeof(valueText)) {
        setError(error, errorSize, "value is empty or too long");
        return false;
    }
    memcpy(valueText, text + 2, valueLength);
    valueText[valueLength] = '\0';

    char *end = nullptr;
    const float value = strtof(valueText, &end);
    if (end == valueText || *end != '\0' || !isfinite(value)) {
        setError(error, errorSize, "value must be a finite number");
        return false;
    }

    *settingId = static_cast<uint8_t>(text[0] - '0');
    if (*settingId >= 3 && *settingId <= 8) {
        // Reference examples and the observed frame use tenths of a 12 V
        // reference voltage (139 means 13.9 V). The controller multiplies
        // voltage-dependent settings for 24/36/48 V banks.
        if (value < 8.0f || value > 16.0f) {
            setError(error, errorSize, "voltage must be 8.0..16.0 V per 12 V reference");
            return false;
        }
        const long tenths = lroundf(value * 10.0f);
        if (fabsf(value * 10.0f - static_cast<float>(tenths)) > 0.01f ||
            tenths < 80 || tenths > 160) {
            setError(error, errorSize, "voltage must use 0.1 V steps");
            return false;
        }
        *wireValue = static_cast<uint8_t>(tenths);
        return true;
    }

    // The manual shows hourly load-mode values such as 7H and 24. The exact
    // endpoint semantics remain variant-dependent and will be checked on the unit.
    if (value < 0.0f || value > 24.0f || fabsf(value - roundf(value)) > 0.01f) {
        setError(error, errorSize, "load mode must be an integer from 0 to 24 hours");
        return false;
    }
    *wireValue = static_cast<uint8_t>(lroundf(value));
    return true;
}
} // namespace

bool setupMPPTSettings() {
    s_command_queue = xQueueCreate(MPPT_COMMAND_QUEUE_LENGTH, sizeof(MPPTWriteCommand));
    s_result_queue = xQueueCreate(MPPT_WRITE_RESULT_QUEUE_LENGTH, sizeof(MPPTWriteResult));
    s_settings_mutex = xSemaphoreCreateMutex();
    s_settings = {};
    return s_command_queue != nullptr && s_result_queue != nullptr && s_settings_mutex != nullptr;
}

bool enqueueMPPTWriteCommand(const char *payload, size_t length,
                             uint32_t *command_id, char *error, size_t error_size) {
    MPPTWriteCommand command{};
    if (payload == nullptr || length == 0 || length >= sizeof(command.payload)) {
        setError(error, error_size, "payload length is invalid");
        return false;
    }
    if (s_command_queue == nullptr) {
        setError(error, error_size, "setting queue is not initialized");
        return false;
    }

    char commandText[24]{};
    memcpy(commandText, payload, length);
    commandText[length] = '\0';
    size_t start = 0;
    while (commandText[start] == ' ' || commandText[start] == '\t' || commandText[start] == '\r' || commandText[start] == '\n') ++start;
    size_t end = strlen(commandText);
    while (end > start && (commandText[end - 1] == ' ' || commandText[end - 1] == '\t' || commandText[end - 1] == '\r' || commandText[end - 1] == '\n')) --end;
    if (start > 0) memmove(commandText, commandText + start, end - start);
    commandText[end - start] = '\0';
    const size_t normalizedLength = end - start;

    bool decoded = false;
    if (normalizedLength == 2 && commandText[0] >= '1' && commandText[0] <= '2') {
        decoded = decodeEnumCommand(commandText[0], commandText[1],
                                    &command.setting_id, &command.wire_value);
        if (!decoded) setError(error, error_size, "unknown enum code; valid codes are 1A..1E and 2A..2E");
    } else {
        decoded = parseNumericCommand(commandText, normalizedLength,
                                      &command.setting_id, &command.wire_value,
                                      error, error_size);
    }
    if (!decoded) return false;

    command.command_id = s_next_command_id++;
    strncpy(command.payload, commandText, sizeof(command.payload) - 1);
    if (xQueueSend(s_command_queue, &command, 0) != pdPASS) {
        setError(error, error_size, "setting queue is full");
        return false;
    }
    if (command_id != nullptr) *command_id = command.command_id;
    return true;
}

bool takeMPPTWriteCommand(MPPTWriteCommand *command, TickType_t wait_ticks) {
    if (command == nullptr || s_command_queue == nullptr) return false;
    return xQueueReceive(s_command_queue, command, wait_ticks) == pdTRUE;
}

bool updateMPPTSettingsFromConfigFrame(const uint8_t *frame, size_t length) {
    if (length != MPPT_SET_FRAME_LENGTH || !validateFrame(frame, length)) return false;
    if (frame[1] != CONFIG_FRAME_PAYLOAD_LENGTH || frame[2] != FRAME_TYPE_CONFIG) return false;
    if (s_settings_mutex == nullptr || xSemaphoreTake(s_settings_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;

    memcpy(s_settings.raw, frame + CONFIG_DATA_OFFSET, MPPT_CONFIG_FIELD_COUNT);
    ++s_settings.revision;
    s_settings.updated_ms = millis();
    s_settings.valid = true;
    xSemaphoreGive(s_settings_mutex);
    return true;
}

bool getMPPTSettingsSnapshot(MPPTSettingsSnapshot *snapshot) {
    if (snapshot == nullptr || s_settings_mutex == nullptr) return false;
    if (xSemaphoreTake(s_settings_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;
    *snapshot = s_settings;
    xSemaphoreGive(s_settings_mutex);
    return true;
}

uint8_t mpptSettingRawIndex(uint8_t setting_id) {
    switch (setting_id) {
        case 1: return 1; // Battery type
        case 2: return 0; // System voltage
        case 3: return 2; // EQU
        case 4: return 3; // BST
        case 5: return 4; // FLD
        case 6: return 5; // BST_R
        case 7: return 7; // LDV; wire block orders LRV before LDV
        case 8: return 6; // LRV
        case 9: return 8; // Load mode
        default: return 0xFF;
    }
}

bool buildMPPTSettingFrame(const MPPTSettingsSnapshot *current,
                           const MPPTWriteCommand *command,
                           uint8_t *frame, size_t frame_capacity,
                           char *error, size_t error_size) {
    if (current == nullptr || command == nullptr || frame == nullptr || frame_capacity < MPPT_SET_FRAME_LENGTH) {
        setError(error, error_size, "frame builder arguments are invalid");
        return false;
    }
    if (!current->valid) {
        setError(error, error_size, "no decoded configuration frame yet");
        return false;
    }

    const uint8_t index = mpptSettingRawIndex(command->setting_id);
    if (index >= MPPT_CONFIG_FIELD_COUNT) {
        setError(error, error_size, "setting ID is outside Set1..Set9");
        return false;
    }

    uint8_t rawConfig[MPPT_CONFIG_FIELD_COUNT];
    memcpy(rawConfig, current->raw, sizeof(rawConfig));
    rawConfig[index] = command->wire_value;

    frame[0] = FRAME_START;
    frame[1] = CONFIG_FRAME_PAYLOAD_LENGTH;
    frame[2] = FRAME_TYPE_SET;
    memcpy(frame + CONFIG_DATA_OFFSET, rawConfig, sizeof(rawConfig));

    uint8_t checksum = 0;
    for (size_t i = 1; i < MPPT_SET_FRAME_LENGTH - 2; ++i) {
        checksum = static_cast<uint8_t>(checksum + frame[i]);
    }
    frame[MPPT_SET_FRAME_LENGTH - 2] = checksum;
    frame[MPPT_SET_FRAME_LENGTH - 1] = FRAME_STOP;
    return true;
}

void queueMPPTWriteResult(const MPPTWriteResult *result) {
    if (result == nullptr || s_result_queue == nullptr) return;
    if (xQueueSend(s_result_queue, result, 0) != pdPASS) {
        MPPTWriteResult discarded{};
        xQueueReceive(s_result_queue, &discarded, 0);
        xQueueSend(s_result_queue, result, 0);
    }
}

bool takeMPPTWriteResult(MPPTWriteResult *result, TickType_t wait_ticks) {
    if (result == nullptr || s_result_queue == nullptr) return false;
    return xQueueReceive(s_result_queue, result, wait_ticks) == pdTRUE;
}
