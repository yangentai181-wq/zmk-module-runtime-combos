#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cormoran/combos/custom.pb.h>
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

enum {
    RPC_TEST_SET = 1,
    RPC_TEST_DELETE = 2,
    RPC_TEST_GET_ALL = 3,
};

int zmk_runtime_combo_rpc_test_dispatch(uint8_t kind, const void *request,
                                        cormoran_combos_Response *response);

static int set_result;
static int delete_result;
static struct runtime_combo_config captured_set;
static struct runtime_combo_config snapshot_value;
static uint8_t snapshot_count;

int zmk_runtime_combos_set(const struct runtime_combo_config *combo) {
    captured_set = *combo;
    return set_result;
}

int zmk_runtime_combos_delete(uint32_t combo_id) {
    captured_set.combo_id = combo_id;
    return delete_result;
}

int zmk_runtime_combos_snapshot(struct runtime_combo_config *out, uint8_t max_count,
                                uint8_t *actual_count) {
    if (snapshot_count > 0 && max_count > 0) {
        out[0] = snapshot_value;
    }
    *actual_count = snapshot_count;
    return 0;
}

static void reset(void) {
    set_result = 0;
    delete_result = 0;
    memset(&captured_set, 0, sizeof(captured_set));
    memset(&snapshot_value, 0, sizeof(snapshot_value));
    snapshot_count = 0;
}

static cormoran_combos_SetComboRequest maximum_set_request(void) {
    cormoran_combos_SetComboRequest request = {0};
    request.has_combo = true;
    request.combo.combo_id = UINT32_MAX;
    request.combo.key_positions_count = 4;
    request.combo.key_positions[0] = 1;
    request.combo.key_positions[1] = 2;
    request.combo.key_positions[2] = 3;
    request.combo.key_positions[3] = UINT32_MAX;
    request.combo.timeout_ms = 1000;
    request.combo.has_binding = true;
    request.combo.binding.behavior_id = 1;
    request.combo.binding.param1 = UINT32_MAX;
    request.combo.binding.param2 = UINT32_MAX;
    request.combo.layer_mask = UINT32_MAX;
    request.combo.slow_release = true;
    return request;
}

static int test_set_success_and_failure(void) {
    cormoran_combos_SetComboRequest request = maximum_set_request();
    cormoran_combos_Response response = {0};

    reset();
    CHECK_EQ(0, zmk_runtime_combo_rpc_test_dispatch(RPC_TEST_SET, &request, &response));
    CHECK_EQ(cormoran_combos_Response_set_combo_tag, response.which_response_type);
    CHECK(response.response_type.set_combo.success, "storage success must be explicit true");
    CHECK_EQ(4, captured_set.key_count);
    CHECK_EQ(1000, captured_set.timeout_ms);
    CHECK_EQ(UINT32_MAX, captured_set.key_positions[3]);
    CHECK_EQ(UINT32_MAX, captured_set.param1);
    CHECK_EQ(UINT32_MAX, captured_set.layer_mask);
    CHECK(captured_set.slow_release, "slow release must survive RPC conversion");

    set_result = -EIO;
    memset(&response, 0, sizeof(response));
    CHECK_EQ(-EIO, zmk_runtime_combo_rpc_test_dispatch(RPC_TEST_SET, &request, &response));
    CHECK_EQ(cormoran_combos_Response_error_tag, response.which_response_type);
    CHECK(response.response_type.error.message[0] != '\0', "failure must include ErrorResponse");
    return 0;
}

static int test_zero_timeout_is_not_silently_rewritten(void) {
    cormoran_combos_SetComboRequest request = maximum_set_request();
    cormoran_combos_Response response = {0};
    reset();
    request.combo.timeout_ms = 0;
    set_result = -EINVAL;
    CHECK_EQ(-EINVAL, zmk_runtime_combo_rpc_test_dispatch(RPC_TEST_SET, &request, &response));
    CHECK_EQ(0, captured_set.timeout_ms);
    return 0;
}

static int test_delete_and_snapshot(void) {
    cormoran_combos_DeleteComboRequest delete_request = {.combo_id = 7};
    cormoran_combos_GetAllCombosRequest get_request = {0};
    cormoran_combos_Response response = {0};
    reset();

    CHECK_EQ(0, zmk_runtime_combo_rpc_test_dispatch(RPC_TEST_DELETE, &delete_request, &response));
    CHECK_EQ(cormoran_combos_Response_delete_combo_tag, response.which_response_type);
    CHECK(response.response_type.delete_combo.success, "delete success must be explicit true");
    CHECK_EQ(7, captured_set.combo_id);

    snapshot_value = (struct runtime_combo_config){
        .combo_id = 9,
        .key_positions = {13, 18},
        .key_count = 2,
        .timeout_ms = 50,
        .behavior_local_id = 1,
        .param1 = 42,
        .param2 = 43,
        .layer_mask = 4,
        .slow_release = true,
        .active = true,
    };
    snapshot_count = 1;
    memset(&response, 0, sizeof(response));
    CHECK_EQ(0, zmk_runtime_combo_rpc_test_dispatch(RPC_TEST_GET_ALL, &get_request, &response));
    CHECK_EQ(cormoran_combos_Response_get_all_combos_tag, response.which_response_type);
    CHECK_EQ(1, response.response_type.get_all_combos.combos_count);
    CHECK_EQ(9, response.response_type.get_all_combos.combos[0].combo_id);
    CHECK_EQ(43, response.response_type.get_all_combos.combos[0].binding.param2);
    return 0;
}

int main(void) {
    return test_set_success_and_failure() || test_zero_timeout_is_not_silently_rewritten() ||
           test_delete_and_snapshot();
}
