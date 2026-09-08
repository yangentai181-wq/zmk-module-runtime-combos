#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zmk/combos/runtime_combo_engine.h>

#define ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE 32

bool zmk_runtime_combo_monitor_encode_event(uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE],
                                            uint16_t session, uint16_t sequence,
                                            const struct runtime_combo_config *combo, uint8_t phase,
                                            int32_t error, bool release_failure);

bool zmk_runtime_combo_monitor_encode_status(uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE],
                                             uint16_t session, uint16_t sequence,
                                             bool engine_initialized, bool queue_overflow,
                                             uint32_t dropped_reports,
                                             const struct runtime_combo_config *active_combo);

#ifndef RUNTIME_COMBO_MONITOR_HOST_TEST
void zmk_runtime_combo_monitor_enqueue(const struct runtime_combo_config *combo, uint8_t phase,
                                       int32_t error, bool release_failure);
void zmk_runtime_combo_monitor_set_engine_initialized(void);
#endif
