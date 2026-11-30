#ifndef SYSTEM_WATCHDOG_H
#define SYSTEM_WATCHDOG_H

#include <Arduino.h>
#include "config.h"
#include "mppt_data.h"
#include "wifi_mgr.h"

// Configure the Task Watchdog Timer and status LED.
void setupSystemWatchdog();

// Each long-lived service task subscribes and resets itself.
bool subscribeTaskWatchdog(const char *task_name);
void feedTaskWatchdog(bool *is_subscribed);

// FreeRTOS task that subscribes itself to TWDT and reports system health.
void TaskSystemWatchdog(void *pvParameters);

#endif // SYSTEM_WATCHDOG_H
