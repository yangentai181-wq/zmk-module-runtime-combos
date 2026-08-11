#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef RUNTIME_COMBO_STORAGE_HOST_TEST
typedef uint16_t zmk_behavior_local_id_t;
#else
#include <zmk/behavior.h>
#endif

#define ZMK_RUNTIME_COMBOS_MAX_KEYS 4

struct runtime_combo_config {
    uint32_t combo_id;
    uint32_t key_positions[ZMK_RUNTIME_COMBOS_MAX_KEYS];
    uint8_t key_count;
    uint32_t timeout_ms;
    zmk_behavior_local_id_t behavior_local_id;
    uint32_t param1;
    uint32_t param2;
    uint32_t layer_mask;
    bool slow_release;
    bool active;
};

int zmk_runtime_combos_snapshot(struct runtime_combo_config *out, uint8_t max_count,
                                uint8_t *actual_count);

int zmk_runtime_combos_get_all(struct runtime_combo_config *out, uint8_t max_count,
                               uint8_t *actual_count);

int zmk_runtime_combos_set(const struct runtime_combo_config *combo);

int zmk_runtime_combos_delete(uint32_t combo_id);

#ifdef RUNTIME_COMBO_STORAGE_HOST_TEST
typedef int (*zmk_runtime_combos_test_save_cb)(const char *key, const void *value, size_t len);
typedef bool (*zmk_runtime_combos_test_behavior_exists_cb)(zmk_behavior_local_id_t behavior_id);

void zmk_runtime_combos_test_reset(zmk_runtime_combos_test_save_cb save_cb,
                                   zmk_runtime_combos_test_behavior_exists_cb behavior_exists_cb);
int zmk_runtime_combos_test_load_slot(uint8_t slot,
                                      const struct runtime_combo_config *combo);
#endif
