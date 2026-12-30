#ifndef MPPT_READER_H
#define MPPT_READER_H

#include <Arduino.h>
#include "config.h"
#include "mppt_data.h"
#include "mppt_settings.h"

// Initialize the UART and frame queue. Returns false if the queue could not be allocated.
bool setupMPPTSerial();

// FreeRTOS task that assembles and validates incoming serial frames.
void TaskMPPTReader(void *pvParameters);

// FreeRTOS task that decodes status frames and updates shared telemetry.
void TaskMPPTDecoder(void *pvParameters);

// FreeRTOS task that prepares and, when explicitly enabled, sends setting frames.
void TaskMPPTWriter(void *pvParameters);

// Parser function for incoming stream (public for testability)
bool parseMPPTFrame(const uint8_t *frame, size_t length, MPPTData_t *output);

#endif // MPPT_READER_H
