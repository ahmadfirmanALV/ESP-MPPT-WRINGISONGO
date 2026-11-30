#include "mppt_reader.h"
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
    if (s_mppt_frame_queue == nullptr) {
        #if ENABLE_SERIAL_DEBUG
        Serial.println("[MPPT ERROR] Could not allocate frame queue.");
        #endif
        return false;
    }

    // Passive monitor: only RX is wired. Keep the ESP32 TX line disconnected.
    SerialMPPT.begin(MPPT_BAUD_RATE, SERIAL_8N1, MPPT_RX_PIN, MPPT_TX_PIN);

    #if ENABLE_SERIAL_DEBUG
    Serial.printf("[MPPT] Listening on UART%d RX GPIO%d at %d baud, 8N1 (TX unused)\n",
                  MPPT_UART_NUM, MPPT_RX_PIN, MPPT_BAUD_RATE);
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

        // This task owns protocol interpretation. Other frame types can be
        // added here without changing UART capture and frame assembly.
        if (queued.bytes[2] != STATUS_FRAME_TYPE) continue;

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
