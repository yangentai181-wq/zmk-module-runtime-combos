/*
 * Copyright (c) 2026 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <limits.h>
#include <string.h>

#include <zmk/combos/runtime_combo_engine.h>

#ifndef RUNTIME_COMBO_ENGINE_HOST_TEST
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/virtual_key_position.h>

#if IS_ENABLED(CONFIG_ZMK_RUNTIME_COMBO_MONITOR)
#include <zmk/combos/runtime_combo_monitor.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);
#else
#define LOG_ERR(...)
#define LOG_WRN(...)
#endif

struct runtime_combo_engine_state {
    struct runtime_combo_config candidates[CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT];
    bool candidate_active[CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT];
    uint8_t candidate_count;
    struct runtime_combo_position_event captured[ZMK_RUNTIME_COMBOS_MAX_KEYS];
    uint8_t captured_count;
    int pending_exact;
    int64_t first_timestamp;

    bool active;
    bool behavior_pressed;
    struct runtime_combo_config active_combo;
    bool active_positions[ZMK_RUNTIME_COMBOS_MAX_KEYS];
    uint8_t active_position_count;
};

static struct runtime_combo_engine_state state = {.pending_exact = -1};
static const struct runtime_combo_engine_adapter *engine_adapter;

#ifndef RUNTIME_COMBO_ENGINE_HOST_TEST
K_MUTEX_DEFINE(engine_mutex);
static struct k_work_delayable engine_timeout_work;
static bool replaying;

static void engine_lock(void) { k_mutex_lock(&engine_mutex, K_FOREVER); }
static void engine_unlock(void) { k_mutex_unlock(&engine_mutex); }
#else
static void engine_lock(void) {}
static void engine_unlock(void) {}
#endif

static bool combo_contains(const struct runtime_combo_config *combo, uint32_t position) {
    for (uint8_t i = 0; i < combo->key_count; i++) {
        if (combo->key_positions[i] == position) {
            return true;
        }
    }
    return false;
}

static bool captured_contains(uint32_t position) {
    for (uint8_t i = 0; i < state.captured_count; i++) {
        if (state.captured[i].position == position) {
            return true;
        }
    }
    return false;
}

static bool combo_enabled_on_layer(const struct runtime_combo_config *combo, uint8_t layer) {
    return combo->layer_mask == 0 || (layer < 32 && (combo->layer_mask & (1U << layer)) != 0);
}

static void clear_pending(void) {
    state.candidate_count = 0;
    memset(state.candidate_active, 0, sizeof(state.candidate_active));
    state.captured_count = 0;
    state.pending_exact = -1;
    state.first_timestamp = 0;
    if (engine_adapter != NULL && engine_adapter->cancel_schedule != NULL) {
        engine_adapter->cancel_schedule();
    }
}

static void replay_captured(void) {
    struct runtime_combo_position_event captured[ZMK_RUNTIME_COMBOS_MAX_KEYS];
    uint8_t count = state.captured_count;
    memcpy(captured, state.captured, count * sizeof(captured[0]));
    clear_pending();
    if (engine_adapter == NULL || engine_adapter->replay == NULL) {
        return;
    }
    for (uint8_t i = 0; i < count; i++) {
        engine_adapter->replay(&captured[i]);
    }
}

static void notify_lifecycle(const struct runtime_combo_config *combo, uint8_t phase, int32_t error,
                             bool release_failure) {
    if (engine_adapter != NULL && engine_adapter->notify != NULL) {
        engine_adapter->notify(combo, phase, error, release_failure);
    }
}

static uint8_t recount_candidates(void) {
    uint8_t count = 0;
    for (uint8_t i = 0; i < state.candidate_count; i++) {
        if (state.candidate_active[i]) {
            count++;
        }
    }
    return count;
}

static uint8_t filter_expired(int64_t timestamp) {
    for (uint8_t i = 0; i < state.candidate_count; i++) {
        if (state.candidate_active[i] &&
            state.first_timestamp + state.candidates[i].timeout_ms <= timestamp) {
            state.candidate_active[i] = false;
        }
    }
    return recount_candidates();
}

static int64_t next_timeout(void) {
    int64_t next = INT64_MAX;
    for (uint8_t i = 0; i < state.candidate_count; i++) {
        if (state.candidate_active[i]) {
            int64_t timeout = state.first_timestamp + state.candidates[i].timeout_ms;
            if (timeout < next) {
                next = timeout;
            }
        }
    }
    return next;
}

static void schedule_next_timeout(void) {
    int64_t timeout = next_timeout();
    if (timeout == INT64_MAX) {
        if (engine_adapter != NULL && engine_adapter->cancel_schedule != NULL) {
            engine_adapter->cancel_schedule();
        }
    } else if (engine_adapter != NULL && engine_adapter->schedule_at != NULL) {
        engine_adapter->schedule_at(timeout);
    }
}

static int activate_combo(int candidate_index) {
    struct runtime_combo_position_event captured[ZMK_RUNTIME_COMBOS_MAX_KEYS];
    uint8_t captured_count = state.captured_count;
    struct runtime_combo_config combo = state.candidates[candidate_index];
    int rc;

    memcpy(captured, state.captured, captured_count * sizeof(captured[0]));
    if (engine_adapter == NULL || engine_adapter->invoke == NULL) {
        replay_captured();
        notify_lifecycle(&combo, RUNTIME_COMBO_LIFECYCLE_FAILED, -ENOSYS, false);
        return -ENOSYS;
    }
    rc = engine_adapter->invoke(&combo, true, state.first_timestamp);
    if (rc != 0) {
        LOG_ERR("Failed to press runtime combo behavior: %d", rc);
        replay_captured();
        notify_lifecycle(&combo, RUNTIME_COMBO_LIFECYCLE_FAILED, rc, false);
        return rc;
    }

    clear_pending();
    state.active = true;
    state.behavior_pressed = true;
    state.active_combo = combo;
    state.active_position_count = combo.key_count;
    for (uint8_t i = 0; i < combo.key_count; i++) {
        state.active_positions[i] = true;
    }
    notify_lifecycle(&state.active_combo, RUNTIME_COMBO_LIFECYCLE_ACTIVATED, 0, false);
    return 0;
}

static void finish_pending(void) {
    if (state.pending_exact >= 0) {
        activate_combo(state.pending_exact);
    } else {
        replay_captured();
    }
}

static int setup_candidates(const struct runtime_combo_position_event *event) {
    uint8_t count = 0;
    uint8_t layer;
    int rc;

    if (engine_adapter == NULL || engine_adapter->snapshot == NULL ||
        engine_adapter->highest_layer == NULL) {
        return -ENOSYS;
    }
    rc = engine_adapter->snapshot(state.candidates, CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT, &count);
    if (rc != 0) {
        return rc;
    }
    state.candidate_count = count;
    layer = engine_adapter->highest_layer();
    for (uint8_t i = 0; i < count; i++) {
        const struct runtime_combo_config *combo = &state.candidates[i];
        state.candidate_active[i] = combo->active && combo->key_count >= 2 &&
                                    combo->key_count <= ZMK_RUNTIME_COMBOS_MAX_KEYS &&
                                    combo_enabled_on_layer(combo, layer) &&
                                    combo_contains(combo, event->position);
    }
    return recount_candidates();
}

static int handle_press(const struct runtime_combo_position_event *event) {
    uint8_t remaining;
    int exact = -1;
    bool has_longer = false;

    if (state.active) {
        return combo_contains(&state.active_combo, event->position)
                   ? RUNTIME_COMBO_EVENT_HANDLED
                   : RUNTIME_COMBO_EVENT_BUBBLE;
    }
    if (captured_contains(event->position)) {
        return RUNTIME_COMBO_EVENT_CAPTURED;
    }

    if (state.captured_count == 0) {
        int rc = setup_candidates(event);
        if (rc <= 0) {
            clear_pending();
            return RUNTIME_COMBO_EVENT_BUBBLE;
        }
        state.first_timestamp = event->timestamp;
    } else {
        remaining = filter_expired(event->timestamp);
        if (remaining == 0) {
            finish_pending();
            return RUNTIME_COMBO_EVENT_BUBBLE;
        }
        for (uint8_t i = 0; i < state.candidate_count; i++) {
            if (state.candidate_active[i] &&
                !combo_contains(&state.candidates[i], event->position)) {
                state.candidate_active[i] = false;
            }
        }
        if (recount_candidates() == 0) {
            finish_pending();
            return RUNTIME_COMBO_EVENT_BUBBLE;
        }
    }

    if (state.captured_count >= ZMK_RUNTIME_COMBOS_MAX_KEYS) {
        finish_pending();
        return RUNTIME_COMBO_EVENT_BUBBLE;
    }
    state.captured[state.captured_count++] = *event;

    for (uint8_t i = 0; i < state.candidate_count; i++) {
        if (!state.candidate_active[i]) {
            continue;
        }
        if (state.candidates[i].key_count == state.captured_count && exact < 0) {
            exact = i;
        } else if (state.candidates[i].key_count > state.captured_count) {
            has_longer = true;
        }
    }
    if (exact >= 0) {
        state.pending_exact = exact;
        if (!has_longer) {
            activate_combo(exact);
            return RUNTIME_COMBO_EVENT_CAPTURED;
        }
    }
    schedule_next_timeout();
    return RUNTIME_COMBO_EVENT_CAPTURED;
}

static int handle_active_release(const struct runtime_combo_position_event *event) {
    struct runtime_combo_config notified_combo;
    uint8_t lifecycle_phase = 0;
    int32_t lifecycle_error = 0;
    bool release_failure = false;
    int found = -1;
    for (uint8_t i = 0; i < state.active_combo.key_count; i++) {
        if (state.active_combo.key_positions[i] == event->position) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        return RUNTIME_COMBO_EVENT_BUBBLE;
    }
    if (state.active_positions[found]) {
        state.active_positions[found] = false;
        state.active_position_count--;
    }
    if (state.behavior_pressed &&
        (!state.active_combo.slow_release || state.active_position_count == 0)) {
        int rc = engine_adapter == NULL || engine_adapter->invoke == NULL
                     ? -ENOSYS
                     : engine_adapter->invoke(&state.active_combo, false, event->timestamp);
        notified_combo = state.active_combo;
        lifecycle_phase = rc == 0 ? RUNTIME_COMBO_LIFECYCLE_RELEASED
                                  : RUNTIME_COMBO_LIFECYCLE_FAILED;
        lifecycle_error = rc;
        release_failure = rc != 0;
        if (rc != 0) {
            LOG_ERR("Failed to release runtime combo behavior: %d", rc);
        }
        state.behavior_pressed = false;
    }
    if (state.active_position_count == 0) {
        state.active = false;
        memset(&state.active_combo, 0, sizeof(state.active_combo));
    }
    if (lifecycle_phase != 0) {
        notify_lifecycle(&notified_combo, lifecycle_phase, lifecycle_error, release_failure);
    }
    return RUNTIME_COMBO_EVENT_HANDLED;
}

static int process_event(const struct runtime_combo_position_event *event) {
    int result;
    if (event == NULL) {
        return -EINVAL;
    }
    engine_lock();
    if (event->pressed) {
        result = handle_press(event);
    } else if (state.active) {
        result = handle_active_release(event);
    } else if (state.captured_count > 0 && captured_contains(event->position)) {
        replay_captured();
        result = RUNTIME_COMBO_EVENT_BUBBLE;
    } else {
        result = RUNTIME_COMBO_EVENT_BUBBLE;
    }
    engine_unlock();
    return result;
}

static void process_timeout(int64_t timestamp) {
    engine_lock();
    if (state.captured_count > 0) {
        if (filter_expired(timestamp) == 0) {
            finish_pending();
        } else {
            schedule_next_timeout();
        }
    }
    engine_unlock();
}

#ifdef RUNTIME_COMBO_ENGINE_HOST_TEST
void zmk_runtime_combo_engine_test_reset(const struct runtime_combo_engine_adapter *adapter) {
    memset(&state, 0, sizeof(state));
    state.pending_exact = -1;
    engine_adapter = adapter;
}

int zmk_runtime_combo_engine_test_event(const struct runtime_combo_position_event *event) {
    return process_event(event);
}

void zmk_runtime_combo_engine_test_timeout(int64_t timestamp) { process_timeout(timestamp); }
#else
static int production_snapshot(struct runtime_combo_config *out, uint8_t max_count,
                               uint8_t *actual_count) {
    return zmk_runtime_combos_snapshot(out, max_count, actual_count);
}

static uint8_t production_highest_layer(void) { return zmk_keymap_highest_layer_active(); }

static int production_invoke(const struct runtime_combo_config *combo, bool pressed,
                             int64_t timestamp) {
    const char *behavior_name =
        zmk_behavior_find_behavior_name_from_local_id(combo->behavior_local_id);
    if (behavior_name == NULL) {
        return -ENODEV;
    }
    struct zmk_behavior_binding binding = {
        .behavior_dev = behavior_name,
        .param1 = combo->param1,
        .param2 = combo->param2,
    };
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS_IN_BINDINGS)
    binding.local_id = combo->behavior_local_id;
#endif
    struct zmk_behavior_binding_event event = {
        .layer = zmk_keymap_highest_layer_active(),
        .position = ZMK_VIRTUAL_KEY_POSITION_COMBO(combo->combo_id),
        .timestamp = timestamp,
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
    };
    return zmk_behavior_invoke_binding(&binding, event, pressed);
}

static int production_replay(const struct runtime_combo_position_event *event) {
    struct zmk_position_state_changed replay = {
        .source = event->source,
        .position = event->position,
        .state = event->pressed,
        .timestamp = event->timestamp,
    };
    replaying = true;
    int rc = raise_zmk_position_state_changed(replay);
    replaying = false;
    return rc;
}

static void production_schedule(int64_t timestamp) {
    int64_t delay_ms = timestamp - k_uptime_get();
    k_work_reschedule(&engine_timeout_work, K_MSEC(delay_ms > 0 ? delay_ms : 0));
}

static void production_cancel(void) { k_work_cancel_delayable(&engine_timeout_work); }

#if IS_ENABLED(CONFIG_ZMK_RUNTIME_COMBO_MONITOR)
static void production_notify(const struct runtime_combo_config *combo, uint8_t phase, int32_t error,
                              bool release_failure) {
    zmk_runtime_combo_monitor_enqueue(combo, phase, error, release_failure);
}
#endif

static const struct runtime_combo_engine_adapter production_adapter = {
    .snapshot = production_snapshot,
    .highest_layer = production_highest_layer,
    .invoke = production_invoke,
    .replay = production_replay,
    .schedule_at = production_schedule,
    .cancel_schedule = production_cancel,
#if IS_ENABLED(CONFIG_ZMK_RUNTIME_COMBO_MONITOR)
    .notify = production_notify,
#endif
};

static void runtime_combo_timeout_handler(struct k_work *work) { process_timeout(k_uptime_get()); }

static int runtime_combo_listener(const zmk_event_t *event_header) {
    struct zmk_position_state_changed *event = as_zmk_position_state_changed(event_header);
    if (event == NULL || replaying) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    struct runtime_combo_position_event runtime_event = {
        .source = event->source,
        .position = event->position,
        .pressed = event->state,
        .timestamp = event->timestamp,
    };
    return process_event(&runtime_event);
}

ZMK_LISTENER(runtime_combo, runtime_combo_listener);
ZMK_SUBSCRIPTION(runtime_combo, zmk_position_state_changed);

static int runtime_combo_engine_init(void) {
    memset(&state, 0, sizeof(state));
    state.pending_exact = -1;
    engine_adapter = &production_adapter;
    k_work_init_delayable(&engine_timeout_work, runtime_combo_timeout_handler);
#if IS_ENABLED(CONFIG_ZMK_RUNTIME_COMBO_MONITOR)
    zmk_runtime_combo_monitor_set_engine_initialized();
#endif
    return 0;
}

SYS_INIT(runtime_combo_engine_init, APPLICATION, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);
#endif
