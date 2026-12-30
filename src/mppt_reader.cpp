#include "mppt_reader.h"
#include "mppt_settings.h"
#include "system_watchdog.h"
#include <freertos/queue.h>
#include <string.h>

static HardwareSerial SerialMPPT(MPPT_UART_NUM);

namespace {
constexpr uint8_t FRAME_START = 0x7D;
constexpr uint8_t FRAME_STOP = 0x0D;
constexpr uint8_t STATUS_FRAME_TYPE = 0x03;
constexpr size_t STATUS_PAYLOAD_LENGTH = 16;
constexpr size_t STATUS_FRAME_LENGTH = STATUS_PAYLOAD_LENGTH + 4;
constexpr size_t RX_BUFFER_SIZE = 64;

struct QueuedMPPTFrame {
    uint8_t length;
    uint32_t dropped_before;
    uint8_t bytes[RX_BUFFER_SIZE];
};

QueueHandle_t s_mppt_frame_queue = nullptr;
QueueHandle_t s_mppt_write_windows = nullptr;

bool validateTransportFrame(const uint8_t *frame, size_t length) {
    if (frame == nullptr || length < 5 || length > RX_BUFFER_SIZE) return false;
    if (frame[0] != FRAME_START) return false;
    if (length != static_cast<size_t>(frame[1]) + 4) return false;
    if (frame[length - 1] != FRAME_STOP) return false;

    // Checksum is the uint8 sum of the length byte and payload bytes.
    uint8_t checksum = 0;
    for (size_t i = 1; i < length - 2; ++i) {
        checksum = static_cast<uint8_t>(checksum + frame[i]);
    }
    return checksum == frame[length - 2];
}

void recoverAtNextHeader(uint8_t *buffer, size_t *bufferLength) {
    size_t next = 1;
    while (next < *bufferLength && buffer[next] != FRAME_START) ++next;

    if (next < *bufferLength) {
        const size_t remaining = *bufferLength - next;
        memmove(buffer, buffer + next, remaining);
        *bufferLength = remaining;
    } else if (*bufferLength > 0 && buffer[*bufferLength - 1] == FRAME_START) {
        buffer[0] = FRAME_START;
        *bufferLength = 1;
    } else {
        *bufferLength = 0;
    }
}

void discardBytes(uint8_t *buffer, size_t *bufferLength, size_t count) {
    if (count >= *bufferLength) {
        *bufferLength = 0;
        return;
    }
    const size_t remaining = *bufferLength - count;
    memmove(buffer, buffer + count, remaining);
    *bufferLength = remaining;
}

void logRawFrame(const uint8_t *frame, size_t length, uint32_t statusFrameCount) {
    #if ENABLE_SERIAL_DEBUG && MPPT_RAW_FRAME_LOG_EVERY > 0
    if (statusFrameCount % MPPT_RAW_FRAME_LOG_EVERY != 0) return;
    Serial.print("[MPPT RAW]");
    for (size_t i = 0; i < length; ++i) Serial.printf(" %02X", frame[i]);
    Serial.println();
    #else
    (void)frame;
    (void)length;
    (void)statusFrameCount;
    #endif
}
}  // namespace

bool setupMPPTSerial() {
    s_mppt_frame_queue = xQueueCreate(MPPT_FRAME_QUEUE_LENGTH, sizeof(QueuedMPPTFrame));
    s_mppt_write_windows = xQueueCreate(1, sizeof(uint32_t));
    if (s_mppt_frame_queue == nullptr || s_mppt_write_windows == nullptr) {
        #if ENABLE_SERIAL_DEBUG
        Serial.println("[MPPT ERROR] Could not allocate frame or write-window queue.");
        #endif
        return false;
    }

    SerialMPPT.begin(MPPT_BAUD_RATE, SERIAL_8N1, MPPT_RX_PIN, MPPT_TX_PIN);
    #if MPPT_TX_PIN >= 0
    // EASUN display TX and ESP TX share the controller RX line. Keep the ESP
    // output open-drain and add the 10K series resistor described by the
    // protocol reference. TX remains physically unused while MPPT_TX_PIN is -1.
    pinMode(MPPT_TX_PIN, OUTPUT_OPEN_DRAIN);
    digitalWrite(MPPT_TX_PIN, HIGH); // open-drain release / UART idle
    #endif

    #if ENABLE_SERIAL_DEBUG
    Serial.printf("[MPPT] UART%d RX GPIO%d TX GPIO%d at %d baud, 8N1\n",
                  MPPT_UART_NUM, MPPT_RX_PIN, MPPT_TX_PIN, MPPT_BAUD_RATE);
    #endif
    return true;
}

bool parseMPPTFrame(const uint8_t *frame, size_t length, MPPTData_t *output) {
    if (output == nullptr || length != STATUS_FRAME_LENGTH) return false;
    if (!validateTransportFrame(frame, length) || frame[2] != STATUS_FRAME_TYPE) return false;

    const uint16_t raw_vbat = (static_cast<uint16_t>(frame[8]) << 8) | frame[9];
    const uint16_t raw_vpv = (static_cast<uint16_t>(frame[10]) << 8) | frame[11];
    const uint16_t raw_battery_current = (static_cast<uint16_t>(frame[12]) << 8) | frame[13];
    const int8_t raw_temp = static_cast<int8_t>(frame[14]);

    const float vbat = static_cast<float>(raw_vbat) / 10.0f;
    const float vpv = static_cast<float>(raw_vpv) / 10.0f;
    const float battery_current = static_cast<float>(raw_battery_current) / 10.0f;
    const float temp = static_cast<float>(raw_temp);

    if (vbat < MIN_VALID_VBAT || vbat > MAX_VALID_VBAT ||
        vpv < MIN_VALID_VPV || vpv > MAX_VALID_VPV ||
        battery_current < MIN_VALID_CURRENT || battery_current > MAX_VALID_CURRENT ||
        temp < MIN_VALID_TEMP || temp > MAX_VALID_TEMP) {
        return false;
    }

    MPPTData_t decoded{};
    decoded.vbat = vbat;
    decoded.vpv = vpv;
    decoded.current = battery_current;
    decoded.power = vbat * battery_current;
    decoded.temp = temp;
    decoded.status_raw[0] = frame[15];
    decoded.status_raw[1] = frame[16];
    decoded.status_raw[2] = frame[17];
    decoded.last_updated_ms = millis();
    decoded.is_valid = true;
    *output = decoded;
    return true;
}

void TaskMPPTReader(void *pvParameters) {
    (void)pvParameters;

    #if ENABLE_SERIAL_DEBUG
    Serial.println("[Task_MPPTReader] Started on Core " + String(xPortGetCoreID()));
    #endif
    bool wdt_registered = subscribeTaskWatchdog("MPPT reader");

    uint8_t rx_buffer[RX_BUFFER_SIZE]{};
    size_t buffer_length = 0;
    uint32_t pending_drops = 0;

    for (;;) {
        while (SerialMPPT.available() > 0) {
            const int read_value = SerialMPPT.read();
            if (read_value < 0) break;
            const uint8_t byte_in = static_cast<uint8_t>(read_value);

            if (buffer_length == 0) {
                if (byte_in == FRAME_START) rx_buffer[buffer_length++] = byte_in;
                continue;
            }

            if (buffer_length >= RX_BUFFER_SIZE) {
                ++pending_drops;
                buffer_length = 0;
                if (byte_in == FRAME_START) rx_buffer[buffer_length++] = byte_in;
                continue;
            }

            rx_buffer[buffer_length++] = byte_in;

            // Assemble complete length-prefixed frames and recover from bad
            // candidates without letting decoding delay UART capture.
            while (buffer_length > 0) {
                if (rx_buffer[0] != FRAME_START) {
                    recoverAtNextHeader(rx_buffer, &buffer_length);
                    continue;
                }
                if (buffer_length < 2) break;

                const size_t payload_length = rx_buffer[1];
                const size_t frame_length = payload_length + 4;
                if (payload_length == 0 || frame_length > RX_BUFFER_SIZE) {
                    ++pending_drops;
                    recoverAtNextHeader(rx_buffer, &buffer_length);
                    continue;
                }
                if (buffer_length < frame_length) break;

                if (!validateTransportFrame(rx_buffer, frame_length)) {
                    ++pending_drops;
                    recoverAtNextHeader(rx_buffer, &buffer_length);
                    continue;
                }

                QueuedMPPTFrame queued{};
                queued.length = static_cast<uint8_t>(frame_length);
                queued.dropped_before = pending_drops;
                memcpy(queued.bytes, rx_buffer, frame_length);
                if (xQueueSend(s_mppt_frame_queue, &queued, 0) == pdPASS) {
                    pending_drops = 0;
                } else {
                    ++pending_drops;
                }

                discardBytes(rx_buffer, &buffer_length, frame_length);
            }
        }

        feedTaskWatchdog(&wdt_registered);
        vTaskDelay(pdMS_TO_TICKS(MPPT_READ_INTERVAL_MS));
    }
}

void TaskMPPTDecoder(void *pvParameters) {
    (void)pvParameters;

    #if ENABLE_SERIAL_DEBUG
    Serial.println("[Task_MPPTDecoder] Started on Core " + String(xPortGetCoreID()));
    #endif
    bool wdt_registered = subscribeTaskWatchdog("MPPT decoder");

    MPPTData_t local_data{};
    getMPPTData(&local_data);
    uint32_t status_frames_seen = 0;
    QueuedMPPTFrame queued{};

    for (;;) {
        feedTaskWatchdog(&wdt_registered);
        if (xQueueReceive(s_mppt_frame_queue, &queued, pdMS_TO_TICKS(1000)) != pdTRUE) {
            continue;
        }

        local_data.dropped_frames += queued.dropped_before;
        if (queued.dropped_before > 0) setMPPTData(&local_data);

        if (!validateTransportFrame(queued.bytes, queued.length)) {
            ++local_data.dropped_frames;
            setMPPTData(&local_data);
            continue;
        }

        // Configuration response frames carry the latest nine-setting block.
        // Log them intact so a later hardware capture can confirm field offsets
        // and enum bytes before TX is enabled.
        if (queued.bytes[2] == 0x02) {
            if (updateMPPTSettingsFromConfigFrame(queued.bytes, queued.length)) {
                const uint32_t received_ms = millis();
                if (s_mppt_write_windows != nullptr) {
                    xQueueOverwrite(s_mppt_write_windows, &received_ms);
                }
                #if ENABLE_SERIAL_DEBUG
                Serial.print("[MPPT CONFIG RAW]");
                for (uint8_t i = 0; i < queued.length; ++i) Serial.printf(" %02X", queued.bytes[i]);
                Serial.println();
                #endif
            } else {
                #if ENABLE_SERIAL_DEBUG
                Serial.print("[MPPT CONFIG UNMAPPED]");
                for (uint8_t i = 0; i < queued.length; ++i) Serial.printf(" %02X", queued.bytes[i]);
                Serial.println();
                #endif
            }
            continue;
        }

        // This task owns protocol interpretation. Other frame types are logged
        // as raw data but do not affect telemetry or the setting cache.
        if (queued.bytes[2] != STATUS_FRAME_TYPE) {
            #if ENABLE_SERIAL_DEBUG
            Serial.print("[MPPT FRAME RAW]");
            for (uint8_t i = 0; i < queued.length; ++i) Serial.printf(" %02X", queued.bytes[i]);
            Serial.println();
            #endif
            continue;
        }

        ++status_frames_seen;
        logRawFrame(queued.bytes, queued.length, status_frames_seen);

        MPPTData_t decoded{};
        if (!parseMPPTFrame(queued.bytes, queued.length, &decoded)) {
            ++local_data.dropped_frames;
            setMPPTData(&local_data);
            #if ENABLE_SERIAL_DEBUG
            Serial.println("[MPPT WARNING] Status frame failed field plausibility checks.");
            #endif
            continue;
        }

        decoded.packet_count = local_data.packet_count + 1;
        decoded.dropped_frames = local_data.dropped_frames;
        local_data = decoded;
        setMPPTData(&local_data);

        #if ENABLE_SERIAL_DEBUG
        if (local_data.packet_count % 50 == 1) {
            Serial.printf("[MPPT DATA] Vbat: %.1f V | PV: %.1f V | Battery current: %.1f A | Battery power estimate: %.1f W | Temp: %.0f C | Packets: %lu | Invalid frames: %lu\n",
                          local_data.vbat, local_data.vpv,
                          local_data.current, local_data.power,
                          local_data.temp,
                          static_cast<unsigned long>(local_data.packet_count),
                          static_cast<unsigned long>(local_data.dropped_frames));
        }
        #endif
    }
}

void TaskMPPTWriter(void *pvParameters) {
    (void)pvParameters;
    #if ENABLE_SERIAL_DEBUG
    Serial.println("[Task_MPPTWriter] Started on Core " + String(xPortGetCoreID()));
    #endif
    bool wdt_registered = subscribeTaskWatchdog("MPPT writer");

    MPPTWriteCommand command{};
    MPPTSettingsSnapshot settings{};
    for (;;) {
        feedTaskWatchdog(&wdt_registered);
        if (!takeMPPTWriteCommand(&command, pdMS_TO_TICKS(250))) continue;

        MPPTWriteResult result{};
        result.command_id = command.command_id;
        result.setting_id = command.setting_id;
        result.wire_value = command.wire_value;
        strncpy(result.payload, command.payload, sizeof(result.payload) - 1);

        bool haveSettings = getMPPTSettingsSnapshot(&settings) && settings.valid;
        const uint32_t configWaitStarted = millis();
        while (!haveSettings &&
               static_cast<uint32_t>(millis() - configWaitStarted) < MPPT_WRITE_WINDOW_TIMEOUT_MS) {
            feedTaskWatchdog(&wdt_registered);
            vTaskDelay(pdMS_TO_TICKS(50));
            haveSettings = getMPPTSettingsSnapshot(&settings) && settings.valid;
        }
        if (!haveSettings) {
            strncpy(result.status, "rejected", sizeof(result.status) - 1);
            strncpy(result.detail, "no config response seen; cannot preserve other settings", sizeof(result.detail) - 1);
            queueMPPTWriteResult(&result);
            continue;
        }

        uint8_t frame[MPPT_SET_FRAME_LENGTH]{};
        char build_error[64]{};
        if (!buildMPPTSettingFrame(&settings, &command, frame, sizeof(frame), build_error, sizeof(build_error))) {
            strncpy(result.status, "rejected", sizeof(result.status) - 1);
            strncpy(result.detail, build_error, sizeof(result.detail) - 1);
            queueMPPTWriteResult(&result);
            continue;
        }
        memcpy(result.tx_frame, frame, sizeof(frame));
        result.tx_frame_length = sizeof(frame);

        #if MPPT_WRITE_DRY_RUN || !ENABLE_MPPT_WRITE || MPPT_TX_PIN < 0
        strncpy(result.status, "dry_run", sizeof(result.status) - 1);
        #if MPPT_TX_PIN < 0
        strncpy(result.detail, "frame prepared; TX GPIO is not configured", sizeof(result.detail) - 1);
        #elif !ENABLE_MPPT_WRITE
        strncpy(result.detail, "frame prepared; ENABLE_MPPT_WRITE is false", sizeof(result.detail) - 1);
        #else
        strncpy(result.detail, "frame prepared; MPPT_WRITE_DRY_RUN is true", sizeof(result.detail) - 1);
        #endif
        queueMPPTWriteResult(&result);
        #else
        uint32_t window_ms = 0;
        bool fresh_window = false;
        const uint32_t wait_started = millis();
        while (static_cast<uint32_t>(millis() - wait_started) < MPPT_WRITE_WINDOW_TIMEOUT_MS) {
            if (xQueueReceive(s_mppt_write_windows, &window_ms, pdMS_TO_TICKS(100)) == pdTRUE &&
                static_cast<uint32_t>(millis() - window_ms) <= MPPT_WRITE_WINDOW_MAX_AGE_MS) {
                fresh_window = true;
                break;
            }
            feedTaskWatchdog(&wdt_registered);
        }
        if (!fresh_window) {
            strncpy(result.status, "rejected", sizeof(result.status) - 1);
            strncpy(result.detail, "no fresh config response window; nothing transmitted", sizeof(result.detail) - 1);
            queueMPPTWriteResult(&result);
            continue;
        }

        // Use the just-observed configuration block so changing one parameter
        // leaves every other field exactly as the MPPT reported it.
        if (!getMPPTSettingsSnapshot(&settings) || !settings.valid ||
            !buildMPPTSettingFrame(&settings, &command, frame, sizeof(frame), build_error, sizeof(build_error))) {
            strncpy(result.status, "rejected", sizeof(result.status) - 1);
            strncpy(result.detail, "could not build frame from fresh config", sizeof(result.detail) - 1);
            queueMPPTWriteResult(&result);
            continue;
        }
        const uint32_t base_revision = settings.revision;
        memcpy(result.tx_frame, frame, sizeof(frame));
        SerialMPPT.write(frame, sizeof(frame));
        SerialMPPT.flush();
        strncpy(result.status, "sent", sizeof(result.status) - 1);
        strncpy(result.detail, "frame sent; checking config readback", sizeof(result.detail) - 1);

        const uint32_t sent_ms = millis();
        bool confirmed = false;
        const uint8_t raw_index = mpptSettingRawIndex(command.setting_id);
        while (static_cast<uint32_t>(millis() - sent_ms) < MPPT_WRITE_CONFIRM_TIMEOUT_MS) {
            MPPTSettingsSnapshot readback{};
            if (getMPPTSettingsSnapshot(&readback) && readback.valid && readback.revision > base_revision &&
                raw_index < MPPT_CONFIG_FIELD_COUNT && readback.raw[raw_index] == command.wire_value) {
                confirmed = true;
                break;
            }
            feedTaskWatchdog(&wdt_registered);
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        if (confirmed) {
            strncpy(result.status, "confirmed", sizeof(result.status) - 1);
            strncpy(result.detail, "matching setting observed in config readback", sizeof(result.detail) - 1);
        } else {
            strncpy(result.status, "timeout", sizeof(result.status) - 1);
            strncpy(result.detail, "frame sent but matching config readback was not observed", sizeof(result.detail) - 1);
        }
        queueMPPTWriteResult(&result);
        #endif
    }
}
