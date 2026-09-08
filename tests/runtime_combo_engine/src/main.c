#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <zmk/combos/runtime_combo_engine.h>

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

struct invocation {
    uint32_t combo_id;
    bool pressed;
    int64_t timestamp;
};

struct observed_lifecycle {
    struct runtime_combo_config combo;
    uint8_t phase;
    int32_t error;
    bool release_failure;
};

static struct runtime_combo_config configs[4];
static uint8_t config_count;
static uint8_t current_layer;
static struct invocation invocations[8];
static uint8_t invocation_count;
static struct runtime_combo_position_event replayed[8];
static uint8_t replayed_count;
static int64_t scheduled_at;
static int invoke_result;
static struct observed_lifecycle observed[8];
static uint8_t observed_count;

static int fake_snapshot(struct runtime_combo_config *out, uint8_t max_count,
                         uint8_t *actual_count) {
    uint8_t count = config_count < max_count ? config_count : max_count;
    memcpy(out, configs, count * sizeof(*out));
    *actual_count = count;
    return 0;
}

static uint8_t fake_layer(void) { return current_layer; }

static int fake_invoke(const struct runtime_combo_config *combo, bool pressed, int64_t timestamp) {
    invocations[invocation_count++] = (struct invocation){
        .combo_id = combo->combo_id,
        .pressed = pressed,
        .timestamp = timestamp,
    };
    return invoke_result;
}

static void fake_notify(const struct runtime_combo_config *combo, uint8_t phase, int32_t error,
                        bool release_failure) {
    observed[observed_count++] = (struct observed_lifecycle){
        .combo = *combo,
        .phase = phase,
        .error = error,
        .release_failure = release_failure,
    };
}

static int fake_replay(const struct runtime_combo_position_event *event) {
    replayed[replayed_count++] = *event;
    return 0;
}

static void fake_schedule(int64_t timestamp) { scheduled_at = timestamp; }
static void fake_cancel(void) { scheduled_at = 0; }

static struct runtime_combo_config combo(uint32_t id, uint32_t a, uint32_t b, uint32_t c,
                                         uint8_t key_count, uint32_t timeout_ms, bool slow_release,
                                         uint32_t layer_mask) {
    return (struct runtime_combo_config){
        .combo_id = id,
        .key_positions = {a, b, c},
        .key_count = key_count,
        .timeout_ms = timeout_ms,
        .behavior_local_id = 1,
        .param1 = 0x01070052,
        .layer_mask = layer_mask,
        .slow_release = slow_release,
        .active = true,
    };
}

static void reset(void) {
    static const struct runtime_combo_engine_adapter adapter = {
        .snapshot = fake_snapshot,
        .highest_layer = fake_layer,
        .invoke = fake_invoke,
        .replay = fake_replay,
        .schedule_at = fake_schedule,
        .cancel_schedule = fake_cancel,
        .notify = fake_notify,
    };
    memset(configs, 0, sizeof(configs));
    config_count = 0;
    current_layer = 0;
    memset(invocations, 0, sizeof(invocations));
    invocation_count = 0;
    memset(replayed, 0, sizeof(replayed));
    replayed_count = 0;
    scheduled_at = 0;
    invoke_result = 0;
    memset(observed, 0, sizeof(observed));
    observed_count = 0;
    zmk_runtime_combo_engine_test_reset(&adapter);
}

static int send(uint32_t position, bool pressed, int64_t timestamp) {
    struct runtime_combo_position_event event = {
        .source = 0xff,
        .position = position,
        .pressed = pressed,
        .timestamp = timestamp,
    };
    return zmk_runtime_combo_engine_test_event(&event);
}

static int test_f_j_and_reverse_order(void) {
    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, false, 0);
    config_count = 1;
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 100));
    CHECK_EQ(150, scheduled_at);
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 120));
    CHECK_EQ(1, invocation_count);
    CHECK(invocations[0].pressed, "F+J must press the saved behavior");
    CHECK_EQ(0, replayed_count);
    CHECK_EQ(RUNTIME_COMBO_EVENT_HANDLED, send(13, false, 130));
    CHECK_EQ(2, invocation_count);
    CHECK(!invocations[1].pressed, "normal release must release on the first combo key");
    CHECK_EQ(RUNTIME_COMBO_EVENT_HANDLED, send(18, false, 140));

    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, false, 0);
    config_count = 1;
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 200));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 210));
    CHECK_EQ(1, invocation_count);
    CHECK_EQ(0, replayed_count);
    return 0;
}

static int test_timeout_replays_normal_key(void) {
    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, false, 0);
    config_count = 1;
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 100));
    zmk_runtime_combo_engine_test_timeout(150);
    CHECK_EQ(1, replayed_count);
    CHECK_EQ(13, replayed[0].position);
    CHECK(replayed[0].pressed, "timeout must replay the captured press");
    CHECK_EQ(0, invocation_count);
    CHECK_EQ(RUNTIME_COMBO_EVENT_BUBBLE, send(13, false, 160));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 170));
    zmk_runtime_combo_engine_test_timeout(220);
    CHECK_EQ(2, replayed_count);
    CHECK_EQ(18, replayed[1].position);
    return 0;
}

static int test_layer_and_slow_release(void) {
    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, true, 1U << 2);
    config_count = 1;
    current_layer = 1;
    CHECK_EQ(RUNTIME_COMBO_EVENT_BUBBLE, send(13, true, 100));

    current_layer = 2;
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 200));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 210));
    CHECK_EQ(RUNTIME_COMBO_EVENT_HANDLED, send(13, false, 220));
    CHECK_EQ(1, invocation_count);
    CHECK_EQ(RUNTIME_COMBO_EVENT_HANDLED, send(18, false, 230));
    CHECK_EQ(2, invocation_count);
    CHECK(!invocations[1].pressed, "slow release must wait for the final combo key");
    return 0;
}

static int test_shared_prefix_waits_for_longer_combo(void) {
    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, false, 0);
    configs[1] = combo(2, 13, 18, 20, 3, 100, false, 0);
    config_count = 2;
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 100));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 120));
    CHECK_EQ(0, invocation_count);
    zmk_runtime_combo_engine_test_timeout(150);
    CHECK_EQ(0, invocation_count);
    CHECK_EQ(200, scheduled_at);
    zmk_runtime_combo_engine_test_timeout(200);
    CHECK_EQ(1, invocation_count);
    CHECK_EQ(1, invocations[0].combo_id);

    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, false, 0);
    configs[1] = combo(2, 13, 18, 20, 3, 100, false, 0);
    config_count = 2;
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 300));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 320));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(20, true, 340));
    CHECK_EQ(1, invocation_count);
    CHECK_EQ(2, invocations[0].combo_id);
    return 0;
}

static int test_authoritative_lifecycle_observes_invoke_and_release(void) {
    reset();
    configs[0] = combo(0x12345678, 13, 18, 0, 2, 50, false, 0);
    config_count = 1;

    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 100));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 120));
    CHECK_EQ(1, observed_count);
    CHECK_EQ(1, observed[0].phase);
    CHECK_EQ(0, observed[0].error);
    CHECK_EQ(0x12345678, observed[0].combo.combo_id);
    CHECK(!observed[0].release_failure, "activation must not be marked as a release failure");
    CHECK_EQ(0, scheduled_at);

    CHECK_EQ(RUNTIME_COMBO_EVENT_HANDLED, send(13, false, 130));
    CHECK_EQ(2, observed_count);
    CHECK_EQ(2, observed[1].phase);
    CHECK_EQ(0, observed[1].error);
    CHECK(!observed[1].release_failure, "successful release must not be marked as a failure");
    return 0;
}

static int test_failed_invoke_observes_failure_and_replays_captured_keys(void) {
    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, false, 0);
    config_count = 1;
    invoke_result = -EIO;

    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 100));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 120));
    CHECK_EQ(1, observed_count);
    CHECK_EQ(3, observed[0].phase);
    CHECK_EQ(-EIO, observed[0].error);
    CHECK(!observed[0].release_failure, "failed press must not be a release failure");
    CHECK_EQ(2, replayed_count);
    CHECK_EQ(13, replayed[0].position);
    CHECK_EQ(18, replayed[1].position);
    CHECK_EQ(0, scheduled_at);
    return 0;
}

static int test_failed_release_observes_distinguishable_failure(void) {
    reset();
    configs[0] = combo(1, 13, 18, 0, 2, 50, false, 0);
    config_count = 1;

    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(13, true, 100));
    CHECK_EQ(RUNTIME_COMBO_EVENT_CAPTURED, send(18, true, 120));
    invoke_result = -EIO;
    CHECK_EQ(RUNTIME_COMBO_EVENT_HANDLED, send(13, false, 130));
    CHECK_EQ(2, observed_count);
    CHECK_EQ(3, observed[1].phase);
    CHECK_EQ(-EIO, observed[1].error);
    CHECK(observed[1].release_failure, "failed release must be distinguishable from failed invoke");
    CHECK_EQ(RUNTIME_COMBO_EVENT_HANDLED, send(18, false, 140));
    CHECK_EQ(2, observed_count);
    return 0;
}

int main(void) {
    return test_f_j_and_reverse_order() || test_timeout_replays_normal_key() ||
           test_layer_and_slow_release() || test_shared_prefix_waits_for_longer_combo() ||
           test_authoritative_lifecycle_observes_invoke_and_release() ||
           test_failed_invoke_observes_failure_and_replays_captured_keys() ||
           test_failed_release_observes_distinguishable_failure();
}
