#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zmk/combos/runtime_combos.h>

enum runtime_combo_event_result {
    RUNTIME_COMBO_EVENT_BUBBLE = 0,
    RUNTIME_COMBO_EVENT_HANDLED = 1,
    RUNTIME_COMBO_EVENT_CAPTURED = 2,
};

enum runtime_combo_lifecycle_phase {
    RUNTIME_COMBO_LIFECYCLE_ACTIVATED = 1,
    RUNTIME_COMBO_LIFECYCLE_RELEASED = 2,
    RUNTIME_COMBO_LIFECYCLE_FAILED = 3,
};

struct runtime_combo_position_event {
    uint8_t source;
    uint32_t position;
    bool pressed;
    int64_t timestamp;
};

struct runtime_combo_engine_adapter {
    int (*snapshot)(struct runtime_combo_config *out, uint8_t max_count, uint8_t *actual_count);
    uint8_t (*highest_layer)(void);
    int (*invoke)(const struct runtime_combo_config *combo, bool pressed, int64_t timestamp);
    int (*replay)(const struct runtime_combo_position_event *event);
    void (*schedule_at)(int64_t timestamp);
    void (*cancel_schedule)(void);
    void (*notify)(const struct runtime_combo_config *combo, uint8_t phase, int32_t error,
                   bool release_failure);
};

#ifdef RUNTIME_COMBO_ENGINE_HOST_TEST
void zmk_runtime_combo_engine_test_reset(const struct runtime_combo_engine_adapter *adapter);
int zmk_runtime_combo_engine_test_event(const struct runtime_combo_position_event *event);
void zmk_runtime_combo_engine_test_timeout(int64_t timestamp);
#endif
