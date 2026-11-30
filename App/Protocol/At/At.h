#ifndef AT_H
#define AT_H

#include "../Sx126x/Sx126x.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AT_MAX_LINE       96U
#define AT_MAX_PARAMS     3U
#define AT_MAX_REPLY      128U

typedef enum {
    AT_PARAM_NONE = 0,
    AT_PARAM_UINT,
    AT_PARAM_INT,
    AT_PARAM_BOOL,
    AT_PARAM_HEX,
    AT_PARAM_HEXBUF,
    AT_PARAM_STR
} at_param_type_t;

typedef enum {
    AT_TARGET_SYS = 0,
    AT_TARGET_433,
    AT_TARGET_868,
    AT_TARGET_ALL,
    AT_TARGET_BAND
} at_target_t;

typedef enum {
    AT_SRC_CTRL = 0,
    AT_SRC_DATA_433,
    AT_SRC_DATA_868,
    AT_SRC_DIRECT
} at_reply_src_t;

typedef struct {
    at_param_type_t type;
    int32_t min;
    int32_t max;
} at_param_spec_t;

typedef struct {
    at_param_type_t type;
    uint32_t u32;
    int32_t i32;
    bool flag;
    const char *str;
    uint16_t str_len;
} at_arg_t;

typedef struct at_cmd_entry_t at_cmd_entry_t;

typedef int8_t (*at_cmd_fn_t)(at_target_t target, at_reply_src_t source,
                              const at_arg_t *args, uint8_t argc,
                              char *reply, size_t reply_size);

typedef size_t (*at_reply_fn_t)(at_target_t target, const at_cmd_entry_t *entry,
                                const sx126x_reply_t replies[SX126X_COUNT],
                                char *reply, size_t reply_size);

struct at_cmd_entry_t {
    const char *cmd;
    at_target_t target;
    uint8_t min_params;
    uint8_t max_params;
    sx126x_cmd_op_t radio_op;
    const at_param_spec_t *params;
    at_cmd_fn_t handler;
    at_reply_fn_t reply_fn;
};

size_t At_Process(const uint8_t *cmd, size_t cmd_len, at_reply_src_t source,
                  char *reply, size_t reply_size);
size_t At_FormatRadioReply(at_target_t target, const sx126x_reply_t replies[SX126X_COUNT],
                           char *reply, size_t reply_size);

#endif
