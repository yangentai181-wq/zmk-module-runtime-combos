#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <zmk/combos/runtime_combos.h>

#define CHECK(condition, message)                                                                  \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, message);                    \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(expected, actual)                                                                 \
    do {                                                                                           \
        long long expected_value = (long long)(expected);                                         \
        long long actual_value = (long long)(actual);                                             \
        if (expected_value != actual_value) {                                                      \
            fprintf(stderr, "FAIL %s:%d: expected %lld, got %lld\n", __FILE__, __LINE__,          \
                    expected_value, actual_value);                                                 \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int save_result;
static int save_calls;
static char saved_key[16];
static struct runtime_combo_config saved_value;

static int fake_save(const char *key, const void *value, size_t len) {
    save_calls++;
    snprintf(saved_key, sizeof(saved_key), "%s", key);
    if (len == sizeof(saved_value)) {
        memcpy(&saved_value, value, len);
    }
    return save_result;
}

static bool fake_behavior_exists(zmk_behavior_local_id_t behavior_id) {
    return behavior_id == 1;
}

static struct runtime_combo_config combo(uint32_t id, uint32_t first, uint32_t second,
                                         uint32_t layer_mask) {
    return (struct runtime_combo_config){
        .combo_id = id,
        .key_positions = {first, second},
        .key_count = 2,
        .timeout_ms = 50,
        .behavior_local_id = 1,
        .param1 = 0x01070052,
        .layer_mask = layer_mask,
        .active = true,
    };
}

static void reset(void) {
    save_result = 0;
    save_calls = 0;
    memset(saved_key, 0, sizeof(saved_key));
    memset(&saved_value, 0, sizeof(saved_value));
    zmk_runtime_combos_test_reset(fake_save, fake_behavior_exists);
}

static int snapshot_one(struct runtime_combo_config *out) {
    uint8_t count = 0;
    CHECK_EQ(0, zmk_runtime_combos_snapshot(out, 1, &count));
    CHECK_EQ(1, count);
    return 0;
}

static int test_validation_and_normalization(void) {
    struct runtime_combo_config value = combo(1, 18, 13, 0);
    struct runtime_combo_config out;

    reset();
    CHECK_EQ(0, zmk_runtime_combos_set(&value));
    CHECK_EQ(1, save_calls);
    CHECK(strcmp(saved_key, "rtc/c0") == 0, "set must preserve the rtc/cN settings key");
    CHECK(saved_value.active, "persisted combo must be active");
    CHECK_EQ(13, saved_value.key_positions[0]);
    CHECK_EQ(18, saved_value.key_positions[1]);
    CHECK_EQ(0, snapshot_one(&out));
    CHECK_EQ(13, out.key_positions[0]);
    CHECK_EQ(18, out.key_positions[1]);

    reset();
    value = combo(1, 13, 18, 0);
    value.key_count = 1;
    CHECK_EQ(-EINVAL, zmk_runtime_combos_set(&value));
    value.key_count = 5;
    CHECK_EQ(-EINVAL, zmk_runtime_combos_set(&value));
    value = combo(1, 13, 13, 0);
    CHECK_EQ(-EINVAL, zmk_runtime_combos_set(&value));
    value = combo(1, 13, 18, 0);
    value.timeout_ms = 0;
    CHECK_EQ(-EINVAL, zmk_runtime_combos_set(&value));
    value.timeout_ms = 1001;
    CHECK_EQ(-EINVAL, zmk_runtime_combos_set(&value));
    value = combo(1, 13, 18, 0);
    value.behavior_local_id = 99;
    CHECK_EQ(-EINVAL, zmk_runtime_combos_set(&value));
    CHECK_EQ(0, save_calls);
    return 0;
}

static int test_layer_overlap_validation(void) {
    struct runtime_combo_config first = combo(1, 13, 18, 1U << 2);
    struct runtime_combo_config overlap = combo(2, 18, 13, 1U << 2);
    struct runtime_combo_config global = combo(2, 13, 18, 0);
    struct runtime_combo_config disjoint = combo(2, 13, 18, 1U << 3);
    uint8_t count = 0;
    struct runtime_combo_config out[2];

    reset();
    CHECK_EQ(0, zmk_runtime_combos_set(&first));
    CHECK_EQ(-EEXIST, zmk_runtime_combos_set(&overlap));
    CHECK_EQ(-EEXIST, zmk_runtime_combos_set(&global));
    CHECK_EQ(0, zmk_runtime_combos_set(&disjoint));
    CHECK_EQ(0, zmk_runtime_combos_snapshot(out, 2, &count));
    CHECK_EQ(2, count);
    return 0;
}

static int test_set_and_delete_rollback(void) {
    struct runtime_combo_config original = combo(1, 13, 18, 0);
    struct runtime_combo_config replacement = combo(1, 5, 6, 0);
    struct runtime_combo_config out;

    reset();
    CHECK_EQ(0, zmk_runtime_combos_set(&original));

    save_result = -EIO;
    CHECK_EQ(-EIO, zmk_runtime_combos_set(&replacement));
    CHECK_EQ(0, snapshot_one(&out));
    CHECK_EQ(13, out.key_positions[0]);
    CHECK_EQ(18, out.key_positions[1]);

    CHECK_EQ(-EIO, zmk_runtime_combos_delete(1));
    CHECK_EQ(0, snapshot_one(&out));
    CHECK_EQ(1, out.combo_id);

    save_result = 0;
    CHECK_EQ(0, zmk_runtime_combos_delete(1));
    CHECK(!saved_value.active, "delete must persist an inactive slot before publishing it");
    uint8_t count = 99;
    CHECK_EQ(0, zmk_runtime_combos_snapshot(&out, 1, &count));
    CHECK_EQ(0, count);
    return 0;
}

static int test_boot_load_rejects_invalid_slots(void) {
    struct runtime_combo_config valid = combo(1, 13, 18, 0);
    struct runtime_combo_config invalid = combo(2, 20, 20, 0);
    struct runtime_combo_config out[2];
    uint8_t count = 0;

    reset();
    CHECK_EQ(0, zmk_runtime_combos_test_load_slot(0, &valid));
    CHECK_EQ(-EINVAL, zmk_runtime_combos_test_load_slot(1, &invalid));
    CHECK_EQ(0, zmk_runtime_combos_snapshot(out, 2, &count));
    CHECK_EQ(1, count);
    CHECK_EQ(1, out[0].combo_id);
    return 0;
}

int main(void) {
    return test_validation_and_normalization() || test_layer_overlap_validation() ||
           test_set_and_delete_rollback() || test_boot_load_rejects_invalid_slots();
}
