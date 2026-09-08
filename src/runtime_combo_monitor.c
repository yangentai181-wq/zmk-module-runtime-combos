/*
 * Copyright (c) 2026 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 */

#include <limits.h>
#include <string.h>

#include <zmk/combos/runtime_combo_monitor.h>

#define RUNTIME_COMBO_MONITOR_MARKER_EVENT 0xf5
#define RUNTIME_COMBO_MONITOR_MARKER_STATUS 0xf6
#define RUNTIME_COMBO_MONITOR_VERSION 1

#define RUNTIME_COMBO_MONITOR_EVENT_FLAG_POSITIONS_UNREPRESENTABLE (1U << 0)
#define RUNTIME_COMBO_MONITOR_EVENT_FLAG_RELEASE_FAILURE (1U << 1)

#define RUNTIME_COMBO_MONITOR_STATUS_FLAG_SUPPORTED (1U << 0)
#define RUNTIME_COMBO_MONITOR_STATUS_FLAG_ENGINE_INITIALIZED (1U << 1)
#define RUNTIME_COMBO_MONITOR_STATUS_FLAG_ACTIVE (1U << 2)
#define RUNTIME_COMBO_MONITOR_STATUS_FLAG_QUEUE_OVERFLOW (1U << 3)
#define RUNTIME_COMBO_MONITOR_STATUS_FLAG_POSITIONS_UNREPRESENTABLE (1U << 4)

static void write_u16_le(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void write_u32_le(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
    out[3] = (uint8_t)(value >> 24);
}

static bool valid_combo(const struct runtime_combo_config *combo) {
    return combo != NULL && combo->key_count >= 2 && combo->key_count <= ZMK_RUNTIME_COMBOS_MAX_KEYS;
}

static bool valid_phase(uint8_t phase) {
    return phase == RUNTIME_COMBO_LIFECYCLE_ACTIVATED ||
           phase == RUNTIME_COMBO_LIFECYCLE_RELEASED || phase == RUNTIME_COMBO_LIFECYCLE_FAILED;
}

static bool positions_unrepresentable(const struct runtime_combo_config *combo) {
    for (uint8_t index = 0; index < combo->key_count; index++) {
        if (combo->key_positions[index] > UINT8_MAX) {
            return true;
        }
    }
    return false;
}

static void encode_common(uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE], uint16_t session,
                          uint16_t sequence, const struct runtime_combo_config *combo,
                          bool behavior_pressed, bool positions_available) {
    write_u16_le(&report[4], session);
    write_u16_le(&report[6], sequence);
    write_u32_le(&report[8], combo->combo_id);
    write_u16_le(&report[12], combo->behavior_local_id);
    report[14] = combo->key_count;
    report[15] = behavior_pressed ? (uint8_t)((1U << combo->key_count) - 1U) : 0;
    write_u32_le(&report[16], combo->param1);
    write_u32_le(&report[20], combo->param2);
    if (positions_available) {
        for (uint8_t index = 0; index < combo->key_count; index++) {
            report[24 + index] = (uint8_t)combo->key_positions[index];
        }
    }
}

bool zmk_runtime_combo_monitor_encode_event(uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE],
                                            uint16_t session, uint16_t sequence,
                                            const struct runtime_combo_config *combo, uint8_t phase,
                                            int32_t error, bool release_failure) {
    bool positions_available;

    if (report == NULL || session == 0 || !valid_combo(combo) || !valid_phase(phase)) {
        return false;
    }

    memset(report, 0, ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE);
    positions_available = !positions_unrepresentable(combo);
    report[0] = RUNTIME_COMBO_MONITOR_MARKER_EVENT;
    report[1] = RUNTIME_COMBO_MONITOR_VERSION;
    report[2] = phase;
    report[3] = (!positions_available ? RUNTIME_COMBO_MONITOR_EVENT_FLAG_POSITIONS_UNREPRESENTABLE : 0) |
                (release_failure ? RUNTIME_COMBO_MONITOR_EVENT_FLAG_RELEASE_FAILURE : 0);
    encode_common(report, session, sequence, combo, phase == RUNTIME_COMBO_LIFECYCLE_ACTIVATED,
                  positions_available);
    write_u32_le(&report[28], (uint32_t)error);
    return true;
}

bool zmk_runtime_combo_monitor_encode_status(uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE],
                                             uint16_t session, uint16_t sequence,
                                             bool engine_initialized, bool queue_overflow,
                                             uint32_t dropped_reports,
                                             const struct runtime_combo_config *active_combo) {
    bool active;
    bool positions_available = true;

    if (report == NULL || session == 0) {
        return false;
    }
    active = active_combo != NULL;
    if (active && !valid_combo(active_combo)) {
        return false;
    }
    if (active) {
        positions_available = !positions_unrepresentable(active_combo);
    }

    memset(report, 0, ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE);
    report[0] = RUNTIME_COMBO_MONITOR_MARKER_STATUS;
    report[1] = RUNTIME_COMBO_MONITOR_VERSION;
    report[2] = RUNTIME_COMBO_MONITOR_STATUS_FLAG_SUPPORTED |
                (engine_initialized ? RUNTIME_COMBO_MONITOR_STATUS_FLAG_ENGINE_INITIALIZED : 0) |
                (active ? RUNTIME_COMBO_MONITOR_STATUS_FLAG_ACTIVE : 0) |
                (queue_overflow ? RUNTIME_COMBO_MONITOR_STATUS_FLAG_QUEUE_OVERFLOW : 0) |
                (active && !positions_available
                     ? RUNTIME_COMBO_MONITOR_STATUS_FLAG_POSITIONS_UNREPRESENTABLE
                     : 0);
    write_u16_le(&report[4], session);
    write_u16_le(&report[6], sequence);
    if (active) {
        encode_common(report, session, sequence, active_combo, true, positions_available);
    }
    write_u32_le(&report[28], dropped_reports);
    return true;
}

#ifndef RUNTIME_COMBO_MONITOR_HOST_TEST

#include <raw_hid/events.h>
#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#define RUNTIME_COMBO_MONITOR_QUEUE_DEPTH 16
#define RUNTIME_COMBO_MONITOR_INITIAL_STATUS_DELAY_MS 1000
#define RUNTIME_COMBO_MONITOR_STATUS_INTERVAL_MS 5000

struct runtime_combo_monitor_queue_item {
    struct runtime_combo_config combo;
    uint8_t phase;
    int32_t error;
    bool release_failure;
};

K_MSGQ_DEFINE(runtime_combo_monitor_queue, sizeof(struct runtime_combo_monitor_queue_item),
              RUNTIME_COMBO_MONITOR_QUEUE_DEPTH, 4);

BUILD_ASSERT(CONFIG_RAW_HID_REPORT_SIZE == ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE,
             "runtime combo monitor needs exactly a 32-byte Raw HID report");

static struct k_spinlock runtime_combo_monitor_queue_lock;
static atomic_t runtime_combo_monitor_dropped_reports = ATOMIC_INIT(0);
static uint16_t runtime_combo_monitor_session;
static uint16_t runtime_combo_monitor_sequence;
static bool runtime_combo_monitor_engine_initialized;
static bool runtime_combo_monitor_active;
static struct runtime_combo_config runtime_combo_monitor_active_combo;

static uint16_t next_sequence(void) {
    runtime_combo_monitor_sequence++;
    return runtime_combo_monitor_sequence;
}

static void send_report(const uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE]) {
    raise_raw_hid_sent_event((struct raw_hid_sent_event){
        .data = (uint8_t *)report,
        .length = ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE,
    });
}

static void emit_event(const struct runtime_combo_monitor_queue_item *item) {
    uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE];
    uint16_t sequence = next_sequence();

    if (zmk_runtime_combo_monitor_encode_event(report, runtime_combo_monitor_session, sequence,
                                               &item->combo, item->phase, item->error,
                                               item->release_failure)) {
        send_report(report);
    }

}

static bool emit_status_after_drain(void) {
    struct runtime_combo_config active_combo;
    bool active;
    bool overflow;
    uint32_t dropped_reports;
    uint16_t sequence;
    uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE];
    k_spinlock_key_t key = k_spin_lock(&runtime_combo_monitor_queue_lock);

    if (k_msgq_num_used_get(&runtime_combo_monitor_queue) != 0) {
        k_spin_unlock(&runtime_combo_monitor_queue_lock, key);
        return false;
    }
    active = runtime_combo_monitor_active;
    if (active) {
        active_combo = runtime_combo_monitor_active_combo;
    }
    overflow = atomic_get(&runtime_combo_monitor_dropped_reports) != 0;
    dropped_reports = (uint32_t)atomic_get(&runtime_combo_monitor_dropped_reports);
    sequence = next_sequence();
    bool engine_initialized = runtime_combo_monitor_engine_initialized;
    k_spin_unlock(&runtime_combo_monitor_queue_lock, key);

    if (zmk_runtime_combo_monitor_encode_status(report, runtime_combo_monitor_session, sequence,
                                                engine_initialized, overflow, dropped_reports,
                                                active ? &active_combo : NULL)) {
        send_report(report);
    }
    return true;
}

static void runtime_combo_monitor_thread(void *p1, void *p2, void *p3) {
    int64_t next_status_at = k_uptime_get() + RUNTIME_COMBO_MONITOR_INITIAL_STATUS_DELAY_MS;

    (void)p1;
    (void)p2;
    (void)p3;

    for (;;) {
        struct runtime_combo_monitor_queue_item item;
        while (k_msgq_get(&runtime_combo_monitor_queue, &item, K_NO_WAIT) == 0) {
            emit_event(&item);
        }

        if (k_uptime_get() >= next_status_at) {
            if (emit_status_after_drain()) {
                next_status_at = k_uptime_get() + RUNTIME_COMBO_MONITOR_STATUS_INTERVAL_MS;
            }
            continue;
        }

        int64_t wait_ms = next_status_at - k_uptime_get();
        if (k_msgq_get(&runtime_combo_monitor_queue, &item, K_MSEC(wait_ms)) == 0) {
            emit_event(&item);
        }
    }
}

K_THREAD_DEFINE(runtime_combo_monitor_thread_id, CONFIG_ZMK_RUNTIME_COMBO_MONITOR_STACK_SIZE,
                runtime_combo_monitor_thread, NULL, NULL, NULL,
                K_LOWEST_APPLICATION_THREAD_PRIO, 0, 0);

void zmk_runtime_combo_monitor_enqueue(const struct runtime_combo_config *combo, uint8_t phase,
                                       int32_t error, bool release_failure) {
    struct runtime_combo_monitor_queue_item item;
    k_spinlock_key_t key;

    if (!valid_combo(combo) || !valid_phase(phase)) {
        return;
    }
    item = (struct runtime_combo_monitor_queue_item){
        .combo = *combo,
        .phase = phase,
        .error = error,
        .release_failure = release_failure,
    };
    key = k_spin_lock(&runtime_combo_monitor_queue_lock);
    if (phase == RUNTIME_COMBO_LIFECYCLE_ACTIVATED) {
        runtime_combo_monitor_active = true;
        runtime_combo_monitor_active_combo = item.combo;
    } else {
        runtime_combo_monitor_active = false;
        memset(&runtime_combo_monitor_active_combo, 0, sizeof(runtime_combo_monitor_active_combo));
    }
    if (k_msgq_put(&runtime_combo_monitor_queue, &item, K_NO_WAIT) != 0) {
        atomic_inc(&runtime_combo_monitor_dropped_reports);
    }
    k_spin_unlock(&runtime_combo_monitor_queue_lock, key);
}

void zmk_runtime_combo_monitor_set_engine_initialized(void) {
    k_spinlock_key_t key = k_spin_lock(&runtime_combo_monitor_queue_lock);

    runtime_combo_monitor_engine_initialized = true;
    k_spin_unlock(&runtime_combo_monitor_queue_lock, key);
}

static int runtime_combo_monitor_init(void) {
    runtime_combo_monitor_session = (uint16_t)sys_rand32_get();
    if (runtime_combo_monitor_session == 0) {
        runtime_combo_monitor_session = 1;
    }
    return 0;
}

SYS_INIT(runtime_combo_monitor_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif
