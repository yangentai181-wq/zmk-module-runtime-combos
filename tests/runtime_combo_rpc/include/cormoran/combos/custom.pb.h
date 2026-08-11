#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef size_t pb_size_t;

typedef struct {
    uint32_t behavior_id;
    uint32_t param1;
    uint32_t param2;
} cormoran_combos_Binding;

typedef struct {
    uint32_t combo_id;
    pb_size_t key_positions_count;
    uint32_t key_positions[4];
    uint32_t timeout_ms;
    bool has_binding;
    cormoran_combos_Binding binding;
    uint32_t layer_mask;
    bool slow_release;
} cormoran_combos_ComboConfig;

typedef struct {
    bool has_combo;
    cormoran_combos_ComboConfig combo;
} cormoran_combos_SetComboRequest;

typedef struct { bool success; } cormoran_combos_SetComboResponse;
typedef struct { uint32_t combo_id; } cormoran_combos_DeleteComboRequest;
typedef struct { bool success; } cormoran_combos_DeleteComboResponse;
typedef struct { char dummy_field; } cormoran_combos_GetAllCombosRequest;
typedef struct {
    pb_size_t combos_count;
    cormoran_combos_ComboConfig combos[16];
} cormoran_combos_GetAllCombosResponse;
typedef struct { char message[64]; } cormoran_combos_ErrorResponse;

typedef struct {
    pb_size_t which_response_type;
    union {
        cormoran_combos_ErrorResponse error;
        cormoran_combos_SetComboResponse set_combo;
        cormoran_combos_DeleteComboResponse delete_combo;
        cormoran_combos_GetAllCombosResponse get_all_combos;
    } response_type;
} cormoran_combos_Response;

#define cormoran_combos_SetComboResponse_init_zero {0}
#define cormoran_combos_DeleteComboResponse_init_zero {0}
#define cormoran_combos_GetAllCombosResponse_init_zero {0}
#define cormoran_combos_ErrorResponse_init_zero {{0}}
#define cormoran_combos_Response_error_tag 1
#define cormoran_combos_Response_set_combo_tag 2
#define cormoran_combos_Response_delete_combo_tag 3
#define cormoran_combos_Response_get_all_combos_tag 4
