/*
 * Copyright (c) 2026 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 * Runtime combo configuration — validates, stores, and persists combo settings.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifndef RUNTIME_COMBO_STORAGE_HOST_TEST
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#endif

#include <zmk/combos/runtime_combos.h>

#ifndef RUNTIME_COMBO_STORAGE_HOST_TEST
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);
#else
#define LOG_DBG(...)
#define LOG_ERR(...)
#define LOG_WRN(...)
#endif

#define SETTINGS_KEY "rtc"

static struct runtime_combo_config combos[CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT];

#ifndef RUNTIME_COMBO_STORAGE_HOST_TEST
K_MUTEX_DEFINE(combos_mutex);
K_MUTEX_DEFINE(combos_write_mutex);

static void data_lock(void) { k_mutex_lock(&combos_mutex, K_FOREVER); }
static void data_unlock(void) { k_mutex_unlock(&combos_mutex); }
static void write_lock(void) { k_mutex_lock(&combos_write_mutex, K_FOREVER); }
static void write_unlock(void) { k_mutex_unlock(&combos_write_mutex); }

static int persist_one(const char *key, const void *value, size_t len) {
    return settings_save_one(key, value, len);
}

static bool behavior_exists(zmk_behavior_local_id_t behavior_id) {
    return zmk_behavior_find_behavior_name_from_local_id(behavior_id) != NULL;
}
#else
static zmk_runtime_combos_test_save_cb test_save_cb;
static zmk_runtime_combos_test_behavior_exists_cb test_behavior_exists_cb;

static void data_lock(void) {}
static void data_unlock(void) {}
static void write_lock(void) {}
static void write_unlock(void) {}

static int persist_one(const char *key, const void *value, size_t len) {
    return test_save_cb == NULL ? -ENOSYS : test_save_cb(key, value, len);
}

static bool behavior_exists(zmk_behavior_local_id_t behavior_id) {
    return test_behavior_exists_cb != NULL && test_behavior_exists_cb(behavior_id);
}
#endif

static void normalize_positions(struct runtime_combo_config *combo) {
    for (uint8_t i = 1; i < combo->key_count; i++) {
        uint32_t value = combo->key_positions[i];
        uint8_t j = i;
        while (j > 0 && combo->key_positions[j - 1] > value) {
            combo->key_positions[j] = combo->key_positions[j - 1];
            j--;
        }
        combo->key_positions[j] = value;
    }
}

static bool same_positions(const struct runtime_combo_config *a,
                           const struct runtime_combo_config *b) {
    return a->key_count == b->key_count &&
           memcmp(a->key_positions, b->key_positions,
                  a->key_count * sizeof(a->key_positions[0])) == 0;
}

static bool layers_overlap(uint32_t a, uint32_t b) {
    return a == 0 || b == 0 || (a & b) != 0;
}

static int validate_shape(const struct runtime_combo_config *combo) {
    if (!combo->active) {
        return 0;
    }
    if (combo->key_count < 2 || combo->key_count > ZMK_RUNTIME_COMBOS_MAX_KEYS ||
        combo->timeout_ms < 1 || combo->timeout_ms > 1000 ||
        !behavior_exists(combo->behavior_local_id)) {
        return -EINVAL;
    }
    return 0;
}

static int validate_combo(const struct runtime_combo_config *combo, int excluded_slot) {
    int rc = validate_shape(combo);
    if (rc != 0 || !combo->active) {
        return rc;
    }
    for (uint8_t i = 1; i < combo->key_count; i++) {
        if (combo->key_positions[i - 1] == combo->key_positions[i]) {
            return -EINVAL;
        }
    }
    for (int i = 0; i < CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT; i++) {
        if (i == excluded_slot || !combos[i].active) {
            continue;
        }
        if (same_positions(combo, &combos[i]) && layers_overlap(combo->layer_mask, combos[i].layer_mask)) {
            return -EEXIST;
        }
    }
    return 0;
}

static int parse_slot_name(const char *name) {
    uint32_t value = 0;
    const char *cursor;

    if (name == NULL || name[0] != 'c' || name[1] == '\0') {
        return -ENOENT;
    }
    for (cursor = name + 1; *cursor != '\0'; cursor++) {
        if (*cursor < '0' || *cursor > '9') {
            return -ENOENT;
        }
        value = value * 10U + (uint32_t)(*cursor - '0');
        if (value >= CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT) {
            return -EINVAL;
        }
    }
    return (int)value;
}

static int load_slot(uint8_t slot, const struct runtime_combo_config *combo);

#ifndef RUNTIME_COMBO_STORAGE_HOST_TEST
static int settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    struct runtime_combo_config loaded;
    int index = parse_slot_name(name);
    if (index < 0) {
        return index;
    }
    if (len != sizeof(loaded)) {
        LOG_ERR("Invalid settings size for combo %d", index);
        return -EINVAL;
    }
    int rc = read_cb(cb_arg, &loaded, sizeof(loaded));
    if (rc < 0) {
        return rc;
    }
    if (rc != sizeof(loaded)) {
        return -EINVAL;
    }
    rc = load_slot(index, &loaded);
    if (rc != 0) {
        LOG_WRN("Ignoring invalid runtime combo slot %d", index);
        return 0;
    }
    LOG_DBG("Loaded combo %d (id=%d, keys=%d)", index, loaded.combo_id, loaded.key_count);
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(runtime_combos, SETTINGS_KEY, NULL, settings_set, NULL, NULL);
#endif

static int find_slot_by_id(uint32_t combo_id) {
    for (int i = 0; i < CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT; i++) {
        if (combos[i].active && combos[i].combo_id == combo_id) {
            return i;
        }
    }
    return -1;
}

static int find_free_slot(void) {
    for (int i = 0; i < CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT; i++) {
        if (!combos[i].active) {
            return i;
        }
    }
    return -1;
}

static int save_slot(int index, const struct runtime_combo_config *value) {
    char key[16];
    snprintf(key, sizeof(key), SETTINGS_KEY "/c%d", index);
    return persist_one(key, value, sizeof(*value));
}

int zmk_runtime_combos_snapshot(struct runtime_combo_config *out, uint8_t max_count,
                                uint8_t *actual_count) {
    uint8_t count = 0;
    if (max_count > 0 && out == NULL) {
        return -EINVAL;
    }
    data_lock();
    for (int i = 0; i < CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT && count < max_count; i++) {
        if (combos[i].active) {
            out[count++] = combos[i];
        }
    }
    data_unlock();
    if (actual_count != NULL) {
        *actual_count = count;
    }
    return 0;
}

int zmk_runtime_combos_get_all(struct runtime_combo_config *out, uint8_t max_count,
                               uint8_t *actual_count) {
    return zmk_runtime_combos_snapshot(out, max_count, actual_count);
}

int zmk_runtime_combos_set(const struct runtime_combo_config *combo) {
    struct runtime_combo_config candidate;
    int slot;
    int rc;
    if (combo == NULL) {
        return -EINVAL;
    }
    candidate = *combo;
    candidate.active = true;
    rc = validate_shape(&candidate);
    if (rc != 0) {
        return rc;
    }
    normalize_positions(&candidate);

    write_lock();
    data_lock();
    slot = find_slot_by_id(candidate.combo_id);
    if (slot < 0) {
        slot = find_free_slot();
    }
    rc = slot < 0 ? -ENOMEM : validate_combo(&candidate, slot);
    data_unlock();
    if (rc != 0) {
        write_unlock();
        return rc;
    }

    rc = save_slot(slot, &candidate);
    if (rc == 0) {
        data_lock();
        combos[slot] = candidate;
        data_unlock();
        LOG_DBG("Set combo slot %d (id=%d)", slot, candidate.combo_id);
    } else {
        LOG_ERR("Failed to save combo %d: %d", slot, rc);
    }
    write_unlock();
    return rc;
}

int zmk_runtime_combos_delete(uint32_t combo_id) {
    struct runtime_combo_config deleted = {0};
    int slot;
    int rc;

    write_lock();
    data_lock();
    slot = find_slot_by_id(combo_id);
    data_unlock();
    if (slot < 0) {
        write_unlock();
        return -ENOENT;
    }
    rc = save_slot(slot, &deleted);
    if (rc == 0) {
        data_lock();
        combos[slot] = deleted;
        data_unlock();
        LOG_DBG("Deleted combo slot %d (id=%d)", slot, combo_id);
    } else {
        LOG_ERR("Failed to save deleted combo %d: %d", slot, rc);
    }
    write_unlock();
    return rc;
}

static int load_slot(uint8_t slot, const struct runtime_combo_config *combo) {
    struct runtime_combo_config candidate;
    int rc;
    if (slot >= CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT || combo == NULL) {
        return -EINVAL;
    }
    candidate = *combo;
    if (!candidate.active) {
        memset(&candidate, 0, sizeof(candidate));
    } else {
        rc = validate_shape(&candidate);
        if (rc != 0) {
            data_lock();
            memset(&combos[slot], 0, sizeof(combos[slot]));
            data_unlock();
            return rc;
        }
        normalize_positions(&candidate);
    }
    data_lock();
    rc = validate_combo(&candidate, slot);
    if (rc == 0) {
        combos[slot] = candidate;
    } else {
        memset(&combos[slot], 0, sizeof(combos[slot]));
    }
    data_unlock();
    return rc;
}

#ifdef RUNTIME_COMBO_STORAGE_HOST_TEST
int zmk_runtime_combos_test_load_slot(uint8_t slot, const struct runtime_combo_config *combo) {
    return load_slot(slot, combo);
}

void zmk_runtime_combos_test_reset(zmk_runtime_combos_test_save_cb save_cb,
                                   zmk_runtime_combos_test_behavior_exists_cb behavior_exists_cb) {
    memset(combos, 0, sizeof(combos));
    test_save_cb = save_cb;
    test_behavior_exists_cb = behavior_exists_cb;
}
#endif
