#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <zmk/combos/runtime_combo_monitor.h>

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

static struct runtime_combo_config combo(void) {
    return (struct runtime_combo_config){
        .combo_id = 0x12345678,
        .key_positions = {13, 18, 200, 0},
        .key_count = 3,
        .behavior_local_id = 0x9abc,
        .param1 = 0x89abcdef,
        .param2 = 0xfedcba98,
        .active = true,
    };
}

static int test_f5_activation_encodes_unsigned_binding_and_target_mask(void) {
    struct runtime_combo_config value = combo();
    uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE];

    CHECK(zmk_runtime_combo_monitor_encode_event(report, 0xbeef, 0x1020, &value,
                                                  RUNTIME_COMBO_LIFECYCLE_ACTIVATED, 0, false),
          "activation must encode into a complete report");
    CHECK_EQ(0xf5, report[0]);
    CHECK_EQ(1, report[1]);
    CHECK_EQ(1, report[2]);
    CHECK_EQ(0, report[3]);
    CHECK_EQ(0xef, report[4]);
    CHECK_EQ(0xbe, report[5]);
    CHECK_EQ(0x20, report[6]);
    CHECK_EQ(0x10, report[7]);
    CHECK_EQ(0x78, report[8]);
    CHECK_EQ(0x56, report[9]);
    CHECK_EQ(0x34, report[10]);
    CHECK_EQ(0x12, report[11]);
    CHECK_EQ(0xbc, report[12]);
    CHECK_EQ(0x9a, report[13]);
    CHECK_EQ(3, report[14]);
    CHECK_EQ(0x07, report[15]);
    CHECK_EQ(0xef, report[16]);
    CHECK_EQ(0xcd, report[17]);
    CHECK_EQ(0xab, report[18]);
    CHECK_EQ(0x89, report[19]);
    CHECK_EQ(0x98, report[20]);
    CHECK_EQ(0xba, report[21]);
    CHECK_EQ(0xdc, report[22]);
    CHECK_EQ(0xfe, report[23]);
    CHECK_EQ(13, report[24]);
    CHECK_EQ(18, report[25]);
    CHECK_EQ(200, report[26]);
    CHECK_EQ(0, report[27]);
    CHECK_EQ(0, report[28]);
    CHECK_EQ(0, report[31]);
    return 0;
}

static int test_f5_failure_encodes_signed_error_and_unrepresentable_positions(void) {
    struct runtime_combo_config value = combo();
    uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE];

    value.key_count = 2;
    value.key_positions[0] = 1;
    value.key_positions[1] = 300;
    CHECK(zmk_runtime_combo_monitor_encode_event(report, 1, 2, &value,
                                                  RUNTIME_COMBO_LIFECYCLE_FAILED, INT32_MIN, true),
          "failure must encode into a complete report");
    CHECK_EQ(0xf5, report[0]);
    CHECK_EQ(3, report[2]);
    CHECK_EQ(0x03, report[3]);
    CHECK_EQ(2, report[14]);
    CHECK_EQ(0, report[15]);
    CHECK_EQ(0, report[24]);
    CHECK_EQ(0, report[25]);
    CHECK_EQ(0, report[26]);
    CHECK_EQ(0, report[27]);
    CHECK_EQ(0x00, report[28]);
    CHECK_EQ(0x00, report[29]);
    CHECK_EQ(0x00, report[30]);
    CHECK_EQ(0x80, report[31]);
    return 0;
}

static int test_f6_inactive_status_marks_overflow_and_zeros_binding_snapshot(void) {
    uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE];

    CHECK(zmk_runtime_combo_monitor_encode_status(report, 1, 2, true, true, 17, NULL),
          "inactive status must encode into a complete report");
    CHECK_EQ(0xf6, report[0]);
    CHECK_EQ(1, report[1]);
    CHECK_EQ(0x0b, report[2]);
    CHECK_EQ(0, report[3]);
    CHECK_EQ(1, report[4]);
    CHECK_EQ(2, report[6]);
    for (uint8_t index = 8; index < 28; index++) {
        CHECK_EQ(0, report[index]);
    }
    CHECK_EQ(17, report[28]);
    CHECK_EQ(0, report[29]);
    CHECK_EQ(0, report[30]);
    CHECK_EQ(0, report[31]);
    return 0;
}

static int test_f6_active_status_retains_target_mask_and_reports_unrepresentable_positions(void) {
    struct runtime_combo_config value = combo();
    uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE];

    value.key_positions[2] = 300;
    CHECK(zmk_runtime_combo_monitor_encode_status(report, 1, 2, true, false, 0, &value),
          "active status must encode into a complete report");
    CHECK_EQ(0xf6, report[0]);
    CHECK_EQ(0x17, report[2]);
    CHECK_EQ(3, report[14]);
    CHECK_EQ(0x07, report[15]);
    CHECK_EQ(0, report[24]);
    CHECK_EQ(0, report[25]);
    CHECK_EQ(0, report[26]);
    CHECK_EQ(0, report[27]);
    return 0;
}

static int test_status_rejects_invalid_key_count_without_reading_past_combo_positions(void) {
    long page_size = sysconf(_SC_PAGESIZE);
    uint8_t *mapping;
    struct runtime_combo_config *value;
    uint8_t report[ZMK_RUNTIME_COMBO_MONITOR_REPORT_SIZE];

    CHECK(page_size > 0, "host page size must be available for the read-boundary fixture");
    mapping = mmap(NULL, (size_t)page_size * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1,
                   0);
    CHECK(mapping != MAP_FAILED, "host must allocate a guarded combo fixture");
    CHECK_EQ(0, mprotect(mapping + page_size, (size_t)page_size, PROT_NONE));
    value = (struct runtime_combo_config *)(mapping + page_size - sizeof(*value));
    memset(value, 0, sizeof(*value));
    value->key_count = UINT8_MAX;
    CHECK(!zmk_runtime_combo_monitor_encode_status(report, 1, 2, true, false, 0, value),
          "invalid active snapshots must be rejected before inspecting positions");
    CHECK_EQ(0, munmap(mapping, (size_t)page_size * 2));
    return 0;
}

int main(void) {
    return test_f5_activation_encodes_unsigned_binding_and_target_mask() ||
           test_f5_failure_encodes_signed_error_and_unrepresentable_positions() ||
           test_f6_inactive_status_marks_overflow_and_zeros_binding_snapshot() ||
           test_f6_active_status_retains_target_mask_and_reports_unrepresentable_positions() ||
           test_status_rejects_invalid_key_count_without_reading_past_combo_positions();
}
