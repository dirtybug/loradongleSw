#include "At.h"
#include "AppAssert.h"
#include "../DebugUart/DebugUart.h"
#include "../../Task/AtControl/Task_AtControl.h"
#include <stdarg.h>
#include <string.h>

/* ============================================================================
 * Defines & local types
 * ========================================================================== */

#define AT_P_BOOL                { AT_PARAM_BOOL,   0, 1 }
#define AT_P_STR(mn, mx)         { AT_PARAM_STR,    (mn), (mx) }
#define AT_P_UINT(mn, mx)        { AT_PARAM_UINT,   (mn), (mx) }
#define AT_P_INT(mn, mx)         { AT_PARAM_INT,    (mn), (mx) }
#define AT_P_HEX(mn, mx)         { AT_PARAM_HEX,    (mn), (mx) }
#define AT_P_HEXBUF(mn, mx)      { AT_PARAM_HEXBUF, (mn), (mx) }

#define AT_FREQ433_MIN           410000000
#define AT_FREQ433_MAX           493000000
#define AT_FREQ868_MIN           850000000
#define AT_FREQ868_MAX           930000000
#define AT_SF_MIN                5
#define AT_SF_MAX                12
#define AT_BW_MIN                62
#define AT_BW_MAX                500
#define AT_CR_MIN                5
#define AT_CR_MAX                8
#define AT_PREAMBLE_MIN          4
#define AT_PREAMBLE_MAX          65535
#define AT_TXP_MIN               (-9)
#define AT_TXP_MAX               22
#define AT_SEND_MAX_BYTES        SX126X_CMD_MAX_PAYLOAD

#define AT_RES_ERR               (-1)
#define AT_RES_PENDING           0
#define AT_RES_DONE              1

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} at_buf_t;

/* ============================================================================
 * Static function declarations
 * ========================================================================== */

#define AT_CMD_PROTO(name) \
    static int8_t name(at_target_t target, at_reply_src_t source, \
                       const at_arg_t *args, uint8_t argc, char *reply, size_t size)

#define AT_REPLY_PROTO(name) \
    static size_t name(at_target_t target, const at_cmd_entry_t *entry, \
                       const sx126x_reply_t replies[SX126X_COUNT], \
                       char *reply, size_t size)

AT_CMD_PROTO(At_CmdPing);
AT_CMD_PROTO(At_CmdVer);
AT_CMD_PROTO(At_CmdHelp);
AT_CMD_PROTO(At_CmdSys);
AT_CMD_PROTO(At_CmdCoex);
AT_CMD_PROTO(At_CmdMesh);
AT_CMD_PROTO(At_CmdLed);

AT_REPLY_PROTO(At_ReplyPwr);
AT_REPLY_PROTO(At_ReplyMode);
AT_REPLY_PROTO(At_ReplyData);
AT_REPLY_PROTO(At_ReplyFreq);
AT_REPLY_PROTO(At_ReplyCfg);
AT_REPLY_PROTO(At_ReplyPkt);
AT_REPLY_PROTO(At_ReplySync);
AT_REPLY_PROTO(At_ReplyTxp);
AT_REPLY_PROTO(At_ReplyStat);
AT_REPLY_PROTO(At_ReplyReg);

static void At_BufInit(at_buf_t *out, char *buf, size_t cap);
static void At_BufCh(at_buf_t *out, char ch);
static void At_BufStr(at_buf_t *out, const char *s);
static size_t At_ReplyFmt(char *reply, size_t size, const char *fmt, ...);
static size_t At_ReplyOk(char *reply, size_t size);
static size_t At_ReplyErr(char *reply, size_t size);
static bool At_ParseU32(const char *s, uint32_t *out);
static bool At_ParseI32(const char *s, int32_t *out);
static bool At_HexNibble(char ch, uint8_t *out);
static bool At_ParseHex(const char *s, uint32_t *u32_out,
                        const char **raw_out, uint16_t *len_out);
static int8_t At_MatchList(const char *s, const char *const *list, uint8_t count);
static bool At_ParseArg(const at_param_spec_t *spec, const char *token, at_arg_t *arg);
static const char *At_ModeName(sx126x_mode_t mode);
static const char *At_MeshName(sx126x_mesh_route_t route);
static sx126x_id_t At_TargetRadio(at_target_t target);
static const char *At_TargetTag(at_target_t target);
static void At_FormatHex(char *out, uint16_t val, uint8_t digits);
static uint32_t At_BoolBit(bool value);
static const at_cmd_entry_t *At_LookupByOp(at_target_t target, sx126x_cmd_op_t op);
static int8_t At_DispatchRadio(at_target_t target, at_reply_src_t source,
                               const at_cmd_entry_t *entry, const at_arg_t *args, uint8_t argc);
static size_t At_ExecuteLine(char *line, at_reply_src_t source, char *reply, size_t reply_size);

/* ============================================================================
 * Static variables (command registry at top of file)
 * ========================================================================== */

static const at_param_spec_t p_bool[]    = { AT_P_BOOL };
static const at_param_spec_t p_help[]    = { AT_P_STR(3, 3) };
static const at_param_spec_t p_mesh[]    = { AT_P_STR(3, 4) };
static const at_param_spec_t p_mode[]    = { AT_P_STR(2, 4) };
static const at_param_spec_t p_freqall[] = {
    AT_P_UINT(433, AT_FREQ868_MAX),
    AT_P_UINT(AT_FREQ433_MIN, AT_FREQ868_MAX)
};
static const at_param_spec_t p_cfg[] = {
    AT_P_UINT(AT_SF_MIN, AT_SF_MAX),
    AT_P_UINT(AT_BW_MIN, AT_BW_MAX),
    AT_P_UINT(AT_CR_MIN, AT_CR_MAX)
};
static const at_param_spec_t p_pkt[] = {
    AT_P_UINT(AT_PREAMBLE_MIN, AT_PREAMBLE_MAX),
    AT_P_BOOL,
    AT_P_BOOL
};
static const at_param_spec_t p_sync[] = { AT_P_HEX(0, 0xFFFF) };
static const at_param_spec_t p_txp[]  = { AT_P_INT(AT_TXP_MIN, AT_TXP_MAX) };
static const at_param_spec_t p_send[] = { AT_P_HEXBUF(1, AT_SEND_MAX_BYTES) };
static const at_param_spec_t p_reg[]  = { AT_P_HEX(0, 0xFFFF), AT_P_HEX(0, 0xFF) };

static const at_cmd_entry_t at_cmd_table[] = {
    /* System / Control (SYS) */
    { "AT",          AT_TARGET_SYS,  0U, 0U, SX126X_OP_NONE, NULL,          At_CmdPing, NULL },
    { "AT+VER",      AT_TARGET_SYS,  0U, 0U, SX126X_OP_NONE, NULL,          At_CmdVer,  NULL },
    { "AT+HELP",     AT_TARGET_SYS,  0U, 1U, SX126X_OP_NONE, p_help,        At_CmdHelp, NULL },
    { "AT+SYS",      AT_TARGET_SYS,  0U, 0U, SX126X_OP_NONE, NULL,          At_CmdSys,  NULL },
    { "AT+COEX",     AT_TARGET_SYS,  0U, 1U, SX126X_OP_NONE, p_bool,        At_CmdCoex, NULL },
    { "AT+MESH",     AT_TARGET_SYS,  0U, 1U, SX126X_OP_NONE, p_mesh,        At_CmdMesh, NULL },
    { "AT+LED",      AT_TARGET_SYS,  0U, 1U, SX126X_OP_NONE, p_bool,        At_CmdLed,  NULL },

    /* Per-Band LoRa Commands: AT+433<cmd> (SX1268) and AT+868<cmd> (SX1262) */
    { "PWR",         AT_TARGET_BAND, 0U, 1U, SX126X_OP_PWR,  p_bool,        NULL, At_ReplyPwr  },
    { "RST",         AT_TARGET_BAND, 0U, 0U, SX126X_OP_RST,  NULL,          NULL, NULL         },
    { "MODE",        AT_TARGET_BAND, 0U, 1U, SX126X_OP_MODE, p_mode,        NULL, At_ReplyMode },
    { "DATA",        AT_TARGET_BAND, 0U, 1U, SX126X_OP_DATA, p_mode,        NULL, At_ReplyData },
    { "FREQ",        AT_TARGET_BAND, 0U, 1U, SX126X_OP_FREQ, &p_freqall[1], NULL, At_ReplyFreq },
    { "CFG",         AT_TARGET_BAND, 0U, 3U, SX126X_OP_CFG,  p_cfg,         NULL, At_ReplyCfg  },
    { "PKT",         AT_TARGET_BAND, 0U, 3U, SX126X_OP_PKT,  p_pkt,         NULL, At_ReplyPkt  },
    { "SYNC",        AT_TARGET_BAND, 0U, 1U, SX126X_OP_SYNC, p_sync,        NULL, At_ReplySync },
    { "TXP",         AT_TARGET_BAND, 0U, 1U, SX126X_OP_TXP,  p_txp,         NULL, At_ReplyTxp  },
    { "SEND",        AT_TARGET_BAND, 1U, 1U, SX126X_OP_SEND, p_send,        NULL, NULL         },
    { "STAT",        AT_TARGET_BAND, 0U, 0U, SX126X_OP_STAT, NULL,          NULL, At_ReplyStat },
    { "REG",         AT_TARGET_BAND, 1U, 2U, SX126X_OP_REG,  p_reg,         NULL, At_ReplyReg  },

    /* Dual-Band Combined Controls (ALL) */
    { "AT+FREQ",     AT_TARGET_ALL,  0U, 2U, SX126X_OP_FREQ, p_freqall,     NULL, At_ReplyFreq },
    { "AT+ALLPWR",   AT_TARGET_ALL,  0U, 1U, SX126X_OP_PWR,  p_bool,        NULL, At_ReplyPwr  },
    { "AT+ALLRST",   AT_TARGET_ALL,  0U, 0U, SX126X_OP_RST,  NULL,          NULL, NULL         },
    { "AT+ALLMODE",  AT_TARGET_ALL,  0U, 1U, SX126X_OP_MODE, p_mode,        NULL, At_ReplyMode },
    { "AT+ALLDATA",  AT_TARGET_ALL,  0U, 1U, SX126X_OP_DATA, p_mode,        NULL, At_ReplyData },
    { "AT+ALLSTAT",  AT_TARGET_ALL,  0U, 0U, SX126X_OP_STAT, NULL,          NULL, At_ReplyStat }
};

static const char *const mode_names[4] = { "OFF", "STBY", "RX", "TX" };
static const char *const data_names[3] = { "OFF", "SOCK", "AT" };
static const char *const mesh_names[4] = { "OFF", "433", "868", "DUAL" };
static const char *const help_groups[4] = { "SYS", "433", "868", "ALL" };

/* ============================================================================
 * Static functions
 * ========================================================================== */

static void At_BufInit(at_buf_t *out, char *buf, size_t cap)
{
    out->buf = buf;
    out->cap = cap;
    out->len = 0U;
    if (cap > 0U) {
        buf[0] = '\0';
    }
}

static void At_BufCh(at_buf_t *out, char ch)
{
    if ((out->cap > 0U) && ((out->len + 1U) < out->cap)) {
        out->buf[out->len] = ch;
        out->len++;
        out->buf[out->len] = '\0';
    }
}

static void At_BufStr(at_buf_t *out, const char *s)
{
    for (size_t i = 0U; s[i] != '\0'; ++i) {
        At_BufCh(out, s[i]);
    }
}

static size_t At_ReplyFmt(char *reply, size_t size, const char *fmt, ...)
{
    APP_ASSERT((reply != NULL) && (size > 0U));
    va_list ap;
    va_start(ap, fmt);
    int n = DebugUart_VFormat(reply, (uint16_t)(size - 1U), fmt, ap);
    va_end(ap);
    size_t pos = size - 1U;
    if ((n > 0) && ((size_t)n < size)) {
        pos = (size_t)n;
    }
    reply[pos] = '\0';
    at_buf_t b = { .buf = reply, .cap = size, .len = pos };
    At_BufStr(&b, "\r\nOK\r\n");
    return b.len;
}

static size_t At_ReplyOk(char *reply, size_t size)
{
    APP_ASSERT((reply != NULL) && (size >= 5U));
    (void)memcpy(reply, "OK\r\n", 5U);
    return 4U;
}

static size_t At_ReplyErr(char *reply, size_t size)
{
    APP_ASSERT((reply != NULL) && (size >= 8U));
    (void)memcpy(reply, "ERROR\r\n", 8U);
    return 7U;
}

static void At_FormatHex(char *out, uint16_t val, uint8_t digits)
{
    static const char hex[] = "0123456789ABCDEF";
    for (uint8_t i = 0U; i < digits; ++i) {
        uint8_t shift = (uint8_t)((digits - 1U - i) * 4U);
        out[i] = hex[(val >> shift) & 0x0FU];
    }
    out[digits] = '\0';
}

static uint32_t At_BoolBit(bool value)
{
    if (value) {
        return 1U;
    }
    return 0U;
}

static bool At_ParseU32(const char *s, uint32_t *out)
{
    APP_ASSERT(s != NULL);
    if (s[0] == '\0') {
        return false;
    }
    uint32_t val = 0U;
    for (size_t i = 0U; s[i] != '\0'; ++i) {
        if ((s[i] < '0') || (s[i] > '9')) {
            return false;
        }
        uint32_t d = (uint32_t)(s[i] - '0');
        if (val > ((UINT32_MAX - d) / 10U)) {
            return false;
        }
        val = (val * 10U) + d;
    }
    *out = val;
    return true;
}

static bool At_ParseI32(const char *s, int32_t *out)
{
    APP_ASSERT(s != NULL);
    if (s[0] == '\0') {
        return false;
    }
    bool neg = (s[0] == '-');
    size_t idx = 0U;
    if (neg || (s[0] == '+')) {
        idx = 1U;
    }
    uint32_t mag = 0U;
    bool parsed = At_ParseU32(&s[idx], &mag);
    if (!parsed) {
        return false;
    }
    if (neg) {
        if (mag > 2147483648U) {
            return false;
        }
        if (mag == 2147483648U) {
            *out = INT32_MIN;
        } else {
            *out = -(int32_t)mag;
        }
    } else {
        if (mag > 2147483647U) {
            return false;
        }
        *out = (int32_t)mag;
    }
    return true;
}

static bool At_HexNibble(char ch, uint8_t *out)
{
    if ((ch >= '0') && (ch <= '9')) {
        *out = (uint8_t)(ch - '0');
        return true;
    }
    if ((ch >= 'A') && (ch <= 'F')) {
        *out = (uint8_t)(ch - 'A' + 10);
        return true;
    }
    return false;
}

static bool At_ParseHex(const char *s, uint32_t *u32_out, const char **raw_out, uint16_t *len_out)
{
    APP_ASSERT(s != NULL);
    if (s[0] == '\0') {
        return false;
    }
    const char *hex = s;
    if ((s[0] == '0') && (s[1] == 'X')) {
        hex = &s[2];
    }
    size_t hlen = strlen(hex);
    if (hlen == 0U) {
        return false;
    }
    uint32_t val = 0U;
    for (size_t i = 0U; i < hlen; ++i) {
        uint8_t nib = 0U;
        bool valid = At_HexNibble(hex[i], &nib);
        if (!valid) {
            return false;
        }
        if (i < 8U) {
            val = (val << 4U) | (uint32_t)nib;
        }
    }
    *u32_out = val;
    *raw_out = hex;
    *len_out = (uint16_t)hlen;
    return true;
}

static int8_t At_MatchList(const char *s, const char *const *list, uint8_t count)
{
    for (uint8_t i = 0U; i < count; ++i) {
        int cmp = strcmp(s, list[i]);
        if (cmp == 0) {
            return (int8_t)i;
        }
    }
    return -1;
}

static bool At_ParseArg(const at_param_spec_t *spec, const char *token, at_arg_t *arg)
{
    (void)memset(arg, 0, sizeof(*arg));
    arg->type = spec->type;
    arg->str = token;
    arg->str_len = (uint16_t)strlen(token);

    switch (spec->type) {
    case AT_PARAM_UINT: {
        bool ok = At_ParseU32(token, &arg->u32);
        return ok && (arg->u32 >= (uint32_t)spec->min) && (arg->u32 <= (uint32_t)spec->max);
    }
    case AT_PARAM_INT: {
        bool ok = At_ParseI32(token, &arg->i32);
        return ok && (arg->i32 >= spec->min) && (arg->i32 <= spec->max);
    }
    case AT_PARAM_BOOL: {
        int is_one = strcmp(token, "1");
        int is_on = strcmp(token, "ON");
        if ((is_one == 0) || (is_on == 0)) {
            arg->flag = true;
            return true;
        }
        int is_zero = strcmp(token, "0");
        int is_off = strcmp(token, "OFF");
        if ((is_zero == 0) || (is_off == 0)) {
            arg->flag = false;
            return true;
        }
        return false;
    }
    case AT_PARAM_HEX: {
        bool ok = At_ParseHex(token, &arg->u32, &arg->str, &arg->str_len);
        return ok && (arg->str_len <= 8U) &&
               (arg->u32 >= (uint32_t)spec->min) &&
               (arg->u32 <= (uint32_t)spec->max);
    }
    case AT_PARAM_HEXBUF: {
        bool ok = At_ParseHex(token, &arg->u32, &arg->str, &arg->str_len);
        if (!ok) {
            return false;
        }
        return ((arg->str_len & 1U) == 0U) &&
               ((int32_t)(arg->str_len / 2U) >= spec->min) &&
               ((int32_t)(arg->str_len / 2U) <= spec->max);
    }
    case AT_PARAM_STR:
        return ((int32_t)arg->str_len >= spec->min) &&
               ((int32_t)arg->str_len <= spec->max);
    case AT_PARAM_NONE:
    default:
        return false;
    }
}

static const char *At_ModeName(sx126x_mode_t mode)
{
    uint32_t idx = (uint32_t)mode;
    if (idx < 4U) {
        return mode_names[idx];
    }
    return "OFF";
}

static const char *At_MeshName(sx126x_mesh_route_t route)
{
    uint32_t idx = (uint32_t)route;
    if (idx < 4U) {
        return mesh_names[idx];
    }
    return "OFF";
}

static sx126x_id_t At_TargetRadio(at_target_t target)
{
    if (target == AT_TARGET_868) {
        return SX126X_868;
    }
    return SX126X_433;
}

static const char *At_TargetTag(at_target_t target)
{
    if (target == AT_TARGET_868) {
        return "868";
    }
    return "433";
}

static int8_t At_CmdPing(at_target_t target, at_reply_src_t source,
                         const at_arg_t *args, uint8_t argc, char *reply, size_t size)
{
    (void)target; (void)source; (void)args; (void)argc;
    size_t len = At_ReplyOk(reply, size);
    if (len > 0U) {
        return AT_RES_DONE;
    }
    return AT_RES_ERR;
}

static int8_t At_CmdVer(at_target_t target, at_reply_src_t source,
                        const at_arg_t *args, uint8_t argc, char *reply, size_t size)
{
    (void)target; (void)source; (void)args; (void)argc;
    (void)At_ReplyFmt(reply, size, "+VER:LoRa_DualBand_R2,STM32G0B1,433+868");
    return AT_RES_DONE;
}

static int8_t At_CmdHelp(at_target_t target, at_reply_src_t source,
                         const at_arg_t *args, uint8_t argc, char *reply, size_t size)
{
    (void)target; (void)source;
    if (argc == 0U) {
        (void)At_ReplyFmt(reply, size, "+HELP:GROUPS=SYS,433,868,ALL (AT+HELP=<GROUP>)");
        return AT_RES_DONE;
    }
    int8_t idx = At_MatchList(args[0].str, help_groups, 4U);
    if (idx < 0) {
        return AT_RES_ERR;
    }
    at_target_t filter = (at_target_t)idx;
    bool is_band = (filter == AT_TARGET_433) || (filter == AT_TARGET_868);
    at_target_t want = filter;
    if (is_band) {
        want = AT_TARGET_BAND;
    }
    at_buf_t b;
    At_BufInit(&b, reply, size);
    At_BufStr(&b, "+HELP:");
    size_t count = sizeof(at_cmd_table) / sizeof(at_cmd_table[0]);
    bool first = true;
    for (size_t i = 0U; i < count; ++i) {
        if (at_cmd_table[i].target == want) {
            if (!first) {
                At_BufCh(&b, ',');
            }
            if (is_band) {
                At_BufStr(&b, "AT+");
                At_BufStr(&b, At_TargetTag(filter));
            }
            At_BufStr(&b, at_cmd_table[i].cmd);
            first = false;
        }
    }
    At_BufStr(&b, "\r\nOK\r\n");
    return AT_RES_DONE;
}

static int8_t At_CmdSys(at_target_t target, at_reply_src_t source,
                        const at_arg_t *args, uint8_t argc, char *reply, size_t size)
{
    (void)target; (void)source; (void)args; (void)argc;
    sx126x_state_t r433, r868;
    Sx126x_GetState(SX126X_433, &r433);
    Sx126x_GetState(SX126X_868, &r868);
    uint32_t usb = At_BoolBit(Task_AtControl_IsUsbPowerEnabled());
    uint32_t susp = At_BoolBit(Task_AtControl_IsUsbSuspended());
    uint32_t coex = At_BoolBit(Sx126x_GetCoex());
    (void)At_ReplyFmt(reply, size,
                      "+SYS:USB=%u,SUSP=%u,COEX=%u,MESH=%s,433=%s,868=%s",
                      usb, susp, coex,
                      At_MeshName(Sx126x_GetMeshRoute()),
                      At_ModeName(r433.mode),
                      At_ModeName(r868.mode));
    return AT_RES_DONE;
}

static int8_t At_CmdCoex(at_target_t target, at_reply_src_t source,
                         const at_arg_t *args, uint8_t argc, char *reply, size_t size)
{
    (void)target; (void)source;
    if (argc == 0U) {
        (void)At_ReplyFmt(reply, size, "+COEX:%u", At_BoolBit(Sx126x_GetCoex()));
        return AT_RES_DONE;
    }
    Sx126x_SetCoex(args[0].flag);
    (void)At_ReplyOk(reply, size);
    return AT_RES_DONE;
}

static int8_t At_CmdMesh(at_target_t target, at_reply_src_t source,
                         const at_arg_t *args, uint8_t argc, char *reply, size_t size)
{
    (void)target; (void)source;
    if (argc == 0U) {
        (void)At_ReplyFmt(reply, size, "+MESH:%s", At_MeshName(Sx126x_GetMeshRoute()));
        return AT_RES_DONE;
    }
    int8_t idx = At_MatchList(args[0].str, mesh_names, 4U);
    if (idx < 0) {
        return AT_RES_ERR;
    }
    Sx126x_SetMeshRoute((sx126x_mesh_route_t)idx);
    (void)At_ReplyOk(reply, size);
    return AT_RES_DONE;
}

static int8_t At_CmdLed(at_target_t target, at_reply_src_t source,
                        const at_arg_t *args, uint8_t argc, char *reply, size_t size)
{
    (void)target; (void)source;
    if (argc == 0U) {
        (void)At_ReplyFmt(reply, size, "+LED:%u", At_BoolBit(Task_AtControl_GetLed()));
        return AT_RES_DONE;
    }
    Task_AtControl_SetLed(args[0].flag);
    (void)At_ReplyOk(reply, size);
    return AT_RES_DONE;
}

static size_t At_ReplyPwr(at_target_t target, const at_cmd_entry_t *entry,
                          const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    if (target == AT_TARGET_ALL) {
        return At_ReplyFmt(reply, size, "%s:%u,%u", &entry->cmd[2],
                           At_BoolBit(replies[SX126X_433].data.state.powered),
                           At_BoolBit(replies[SX126X_868].data.state.powered));
    }
    sx126x_id_t radio = At_TargetRadio(target);
    return At_ReplyFmt(reply, size, "+%s%s:%u", At_TargetTag(target), entry->cmd,
                       At_BoolBit(replies[radio].data.state.powered));
}

static size_t At_ReplyMode(at_target_t target, const at_cmd_entry_t *entry,
                           const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    if (target == AT_TARGET_ALL) {
        return At_ReplyFmt(reply, size, "%s:%s,%s", &entry->cmd[2],
                           At_ModeName(replies[SX126X_433].data.state.mode),
                           At_ModeName(replies[SX126X_868].data.state.mode));
    }
    sx126x_id_t radio = At_TargetRadio(target);
    return At_ReplyFmt(reply, size, "+%s%s:%s", At_TargetTag(target), entry->cmd,
                       At_ModeName(replies[radio].data.state.mode));
}

static size_t At_ReplyData(at_target_t target, const at_cmd_entry_t *entry,
                           const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    if (target == AT_TARGET_ALL) {
        return At_ReplyFmt(reply, size, "%s:%s,%s", &entry->cmd[2],
                           data_names[replies[SX126X_433].data_mode],
                           data_names[replies[SX126X_868].data_mode]);
    }
    sx126x_id_t radio = At_TargetRadio(target);
    return At_ReplyFmt(reply, size, "+%s%s:%s", At_TargetTag(target), entry->cmd,
                       data_names[replies[radio].data_mode]);
}

static size_t At_ReplyFreq(at_target_t target, const at_cmd_entry_t *entry,
                           const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    if (target == AT_TARGET_ALL) {
        return At_ReplyFmt(reply, size, "%s:433=%u,868=%u", &entry->cmd[2],
                           replies[SX126X_433].data.state.cfg.freq_hz,
                           replies[SX126X_868].data.state.cfg.freq_hz);
    }
    sx126x_id_t radio = At_TargetRadio(target);
    return At_ReplyFmt(reply, size, "+%s%s:%u", At_TargetTag(target), entry->cmd,
                       replies[radio].data.state.cfg.freq_hz);
}

static size_t At_ReplyCfg(at_target_t target, const at_cmd_entry_t *entry,
                          const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    const sx126x_lora_cfg_t *cfg = &replies[At_TargetRadio(target)].data.state.cfg;
    return At_ReplyFmt(reply, size, "+%s%s:SF=%u,BW=%u,CR=%u",
                       At_TargetTag(target), entry->cmd,
                       (uint32_t)cfg->sf, (uint32_t)cfg->bw_khz, (uint32_t)cfg->cr);
}

static size_t At_ReplyPkt(at_target_t target, const at_cmd_entry_t *entry,
                          const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    const sx126x_lora_cfg_t *cfg = &replies[At_TargetRadio(target)].data.state.cfg;
    return At_ReplyFmt(reply, size, "+%s%s:PRE=%u,CRC=%u,IQ=%u",
                       At_TargetTag(target), entry->cmd,
                       (uint32_t)cfg->preamble_len,
                       At_BoolBit(cfg->crc_on),
                       At_BoolBit(cfg->iq_invert));
}

static size_t At_ReplySync(at_target_t target, const at_cmd_entry_t *entry,
                           const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    const sx126x_lora_cfg_t *cfg = &replies[At_TargetRadio(target)].data.state.cfg;
    char sw[5];
    At_FormatHex(sw, cfg->sync_word, 4U);
    return At_ReplyFmt(reply, size, "+%s%s:0x%s",
                       At_TargetTag(target), entry->cmd, sw);
}

static size_t At_ReplyTxp(at_target_t target, const at_cmd_entry_t *entry,
                          const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    const sx126x_lora_cfg_t *cfg = &replies[At_TargetRadio(target)].data.state.cfg;
    return At_ReplyFmt(reply, size, "+%s%s:%d",
                       At_TargetTag(target), entry->cmd, (int32_t)cfg->tx_power_dbm);
}

static size_t At_ReplyStat(at_target_t target, const at_cmd_entry_t *entry,
                           const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    if (target == AT_TARGET_ALL) {
        const sx126x_state_t *s433 = &replies[SX126X_433].data.state;
        const sx126x_state_t *s868 = &replies[SX126X_868].data.state;
        return At_ReplyFmt(reply, size,
                           "%s:433=%s(TX=%u,RX=%u),868=%s(TX=%u,RX=%u)", &entry->cmd[2],
                           At_ModeName(s433->mode), s433->tx_count, s433->rx_count,
                           At_ModeName(s868->mode), s868->tx_count, s868->rx_count);
    }
    const sx126x_state_t *st = &replies[At_TargetRadio(target)].data.state;
    return At_ReplyFmt(reply, size,
                       "+%s%s:%s,F=%u,SF=%u,BW=%u,P=%d,RSSI=%d,SNR=%d,TX=%u,RX=%u",
                       At_TargetTag(target), entry->cmd, At_ModeName(st->mode), st->cfg.freq_hz,
                       (uint32_t)st->cfg.sf, (uint32_t)st->cfg.bw_khz,
                       (int32_t)st->cfg.tx_power_dbm, (int32_t)st->last_rssi_dbm,
                       (int32_t)st->last_snr_db, st->tx_count, st->rx_count);
}

static size_t At_ReplyReg(at_target_t target, const at_cmd_entry_t *entry,
                          const sx126x_reply_t replies[SX126X_COUNT], char *reply, size_t size)
{
    const sx126x_cmd_reg_t *reg = &replies[At_TargetRadio(target)].data.reg;
    char addr[5];
    char val[3];
    At_FormatHex(addr, reg->addr, 4U);
    At_FormatHex(val, (uint16_t)reg->val, 2U);
    return At_ReplyFmt(reply, size, "+%s%s:0x%s,0x%s",
                       At_TargetTag(target), entry->cmd, addr, val);
}

static const at_cmd_entry_t *At_LookupByOp(at_target_t target, sx126x_cmd_op_t op)
{
    at_target_t want = AT_TARGET_BAND;
    if (target == AT_TARGET_ALL) {
        want = AT_TARGET_ALL;
    }
    size_t count = sizeof(at_cmd_table) / sizeof(at_cmd_table[0]);
    for (size_t i = 0U; i < count; ++i) {
        if ((at_cmd_table[i].target == want) && (at_cmd_table[i].radio_op == op)) {
            return &at_cmd_table[i];
        }
    }
    return NULL;
}

static int8_t At_DispatchRadio(at_target_t target, at_reply_src_t source,
                               const at_cmd_entry_t *entry, const at_arg_t *args, uint8_t argc)
{
    APP_ASSERT(entry != NULL);
    sx126x_cmd_t cmd;
    (void)memset(&cmd, 0, sizeof(cmd));
    cmd.op = entry->radio_op;
    cmd.argc = argc;
    cmd.notify_reply = true;

    switch (entry->radio_op) {
    case SX126X_OP_PWR:
        cmd.arg.enable = (argc > 0U) && args[0].flag;
        break;
    case SX126X_OP_MODE:
        if (argc > 0U) {
            int cmp_rx = strcmp(args[0].str, "RX");
            int cmp_stby = strcmp(args[0].str, "STBY");
            int cmp_idle = strcmp(args[0].str, "IDLE");
            bool set_rx = (cmp_rx == 0);
            bool set_stby = (cmp_stby == 0) || (cmp_idle == 0);
            if (!set_rx && !set_stby) {
                return AT_RES_ERR;
            }
            cmd.arg.set_rx = set_rx;
        }
        break;
    case SX126X_OP_DATA:
        if (argc > 0U) {
            int8_t idx = At_MatchList(args[0].str, data_names, 3U);
            if (idx < 0) {
                return AT_RES_ERR;
            }
            cmd.arg.data_mode = (sx126x_data_mode_t)idx;
        }
        break;
    case SX126X_OP_FREQ:
        if (argc > 0U) {
            if (target == AT_TARGET_ALL) {
                if (argc == 1U) {
                    cmd.arg.freq_hz = args[0].u32;
                    if ((cmd.arg.freq_hz >= (uint32_t)AT_FREQ433_MIN) &&
                        (cmd.arg.freq_hz <= (uint32_t)AT_FREQ433_MAX)) {
                        target = AT_TARGET_433;
                    } else if ((cmd.arg.freq_hz >= (uint32_t)AT_FREQ868_MIN) &&
                               (cmd.arg.freq_hz <= (uint32_t)AT_FREQ868_MAX)) {
                        target = AT_TARGET_868;
                    } else {
                        return AT_RES_ERR;
                    }
                } else {
                    if (args[0].u32 == 433U) {
                        target = AT_TARGET_433;
                    } else if (args[0].u32 == 868U) {
                        target = AT_TARGET_868;
                    } else {
                        return AT_RES_ERR;
                    }
                    cmd.arg.freq_hz = args[1].u32;
                    cmd.argc = 1U;
                }
            } else {
                cmd.arg.freq_hz = args[0].u32;
                uint32_t lo = (uint32_t)AT_FREQ433_MIN;
                uint32_t hi = (uint32_t)AT_FREQ433_MAX;
                if (target == AT_TARGET_868) {
                    lo = (uint32_t)AT_FREQ868_MIN;
                    hi = (uint32_t)AT_FREQ868_MAX;
                }
                if ((cmd.arg.freq_hz < lo) || (cmd.arg.freq_hz > hi)) {
                    return AT_RES_ERR;
                }
            }
        }
        break;
    case SX126X_OP_CFG:
        if ((argc != 0U) && (argc != 3U)) {
            return AT_RES_ERR;
        }
        if (argc == 3U) {
            cmd.arg.cfg.sf = (uint8_t)args[0].u32;
            cmd.arg.cfg.bw_khz = (uint16_t)args[1].u32;
            cmd.arg.cfg.cr = (uint8_t)args[2].u32;
        }
        break;
    case SX126X_OP_PKT:
        if ((argc != 0U) && (argc != 3U)) {
            return AT_RES_ERR;
        }
        if (argc == 3U) {
            cmd.arg.pkt.preamble_len = (uint16_t)args[0].u32;
            cmd.arg.pkt.crc_on = args[1].flag;
            cmd.arg.pkt.iq_invert = args[2].flag;
        }
        break;
    case SX126X_OP_SYNC:
        if (argc > 0U) {
            cmd.arg.sync_word = (uint16_t)args[0].u32;
        }
        break;
    case SX126X_OP_TXP:
        if (argc > 0U) {
            cmd.arg.tx_power_dbm = (int8_t)args[0].i32;
        }
        break;
    case SX126X_OP_SEND: {
        uint8_t plen = (uint8_t)(args[0].str_len / 2U);
        cmd.arg.send.length = plen;
        for (uint8_t i = 0U; i < plen; ++i) {
            uint8_t hi = 0U, lo = 0U;
            (void)At_HexNibble(args[0].str[(uint16_t)i * 2U], &hi);
            (void)At_HexNibble(args[0].str[((uint16_t)i * 2U) + 1U], &lo);
            cmd.arg.send.data[i] = (uint8_t)((hi << 4U) | lo);
        }
        break;
    }
    case SX126X_OP_REG:
        cmd.arg.reg.addr = (uint16_t)args[0].u32;
        if (argc == 2U) {
            cmd.arg.reg.val = (uint8_t)args[1].u32;
        }
        break;
    case SX126X_OP_RST:
    case SX126X_OP_STAT:
    case SX126X_OP_NONE:
    case SX126X_OP_COUNT:
    default:
        break;
    }
    bool sent = Task_AtControl_SendRadioCmd(target, source, &cmd);
    if (sent) {
        return AT_RES_PENDING;
    }
    return AT_RES_ERR;
}

static size_t At_ExecuteLine(char *line, at_reply_src_t source, char *reply, size_t reply_size)
{
    char *eq = strchr(line, '=');
    char *param_str = NULL;
    if (eq != NULL) {
        *eq = '\0';
        param_str = &eq[1];
    } else {
        size_t llen = strlen(line);
        if ((llen > 0U) && (line[llen - 1U] == '?')) {
            line[llen - 1U] = '\0';
        }
    }

    at_target_t band_target = AT_TARGET_SYS;
    const char *lookup = line;
    int cmp_433 = strncmp(line, "AT+433", 6U);
    int cmp_868 = strncmp(line, "AT+868", 6U);
    if (cmp_433 == 0) {
        band_target = AT_TARGET_433;
        lookup = &line[6];
    } else if (cmp_868 == 0) {
        band_target = AT_TARGET_868;
        lookup = &line[6];
    }

    const at_cmd_entry_t *entry = NULL;
    size_t count = sizeof(at_cmd_table) / sizeof(at_cmd_table[0]);
    bool want_band = (band_target != AT_TARGET_SYS);
    for (size_t i = 0U; i < count; ++i) {
        bool is_band = (at_cmd_table[i].target == AT_TARGET_BAND);
        if (is_band == want_band) {
            int cmp = strcmp(lookup, at_cmd_table[i].cmd);
            if (cmp == 0) {
                entry = &at_cmd_table[i];
                break;
            }
        }
    }
    if (entry == NULL) {
        return At_ReplyErr(reply, reply_size);
    }

    const char *tokens[AT_MAX_PARAMS];
    uint8_t argc = 0U;
    if (param_str != NULL) {
        if (param_str[0] == '\0') {
            return At_ReplyErr(reply, reply_size);
        }
        char *cursor = param_str;
        while (cursor != NULL) {
            if (argc >= AT_MAX_PARAMS) {
                return At_ReplyErr(reply, reply_size);
            }
            char *comma = strchr(cursor, ',');
            if (comma != NULL) {
                *comma = '\0';
            }
            tokens[argc++] = cursor;
            if (comma != NULL) {
                cursor = &comma[1];
            } else {
                cursor = NULL;
            }
        }
    }

    if ((argc < entry->min_params) || (argc > entry->max_params)) {
        return At_ReplyErr(reply, reply_size);
    }

    at_arg_t args[AT_MAX_PARAMS];
    for (uint8_t i = 0U; i < argc; ++i) {
        if (entry->params == NULL) {
            return At_ReplyErr(reply, reply_size);
        }
        bool arg_ok = At_ParseArg(&entry->params[i], tokens[i], &args[i]);
        if (!arg_ok) {
            return At_ReplyErr(reply, reply_size);
        }
    }

    reply[0] = '\0';
    at_target_t eff_target = entry->target;
    if (entry->target == AT_TARGET_BAND) {
        eff_target = band_target;
    }
    int8_t res;
    if (entry->handler != NULL) {
        res = entry->handler(eff_target, source, args, argc, reply, reply_size);
    } else {
        res = At_DispatchRadio(eff_target, source, entry, args, argc);
    }
    if (res == AT_RES_PENDING) {
        return 0U;
    }
    if (res == AT_RES_DONE) {
        return strlen(reply);
    }
    return At_ReplyErr(reply, reply_size);
}

/* ============================================================================
 * Extern functions
 * ========================================================================== */

size_t At_Process(const uint8_t *cmd, size_t cmd_len, at_reply_src_t source,
                  char *reply, size_t reply_size)
{
    APP_ASSERT((cmd != NULL) && (reply != NULL) && (reply_size > 0U));

    size_t start = 0U;
    while ((start < cmd_len) && ((cmd[start] == (uint8_t)'\r') || (cmd[start] == (uint8_t)'\n'))) {
        start++;
    }
    size_t end = cmd_len;
    while ((end > start) && ((cmd[end - 1U] == (uint8_t)'\r') || (cmd[end - 1U] == (uint8_t)'\n'))) {
        end--;
    }
    size_t len = end - start;
    if (len == 0U) {
        return 0U;
    }
    if (len > AT_MAX_LINE) {
        return At_ReplyErr(reply, reply_size);
    }

    char line[AT_MAX_LINE + 1U];
    for (size_t i = 0U; i < len; ++i) {
        uint8_t byte = cmd[start + i];
        if ((byte < 0x20U) || (byte > 0x7EU)) {
            return At_ReplyErr(reply, reply_size);
        }
        if ((byte >= (uint8_t)'a') && (byte <= (uint8_t)'z')) {
            byte = (uint8_t)(byte - (uint8_t)'a' + (uint8_t)'A');
        }
        line[i] = (char)byte;
    }
    line[len] = '\0';
    return At_ExecuteLine(line, source, reply, reply_size);
}

size_t At_FormatRadioReply(at_target_t target, const sx126x_reply_t replies[SX126X_COUNT],
                           char *reply, size_t reply_size)
{
    APP_ASSERT((replies != NULL) && (reply != NULL) && (reply_size > 0U));

    sx126x_cmd_op_t op = SX126X_OP_NONE;
    uint8_t argc = 0U;
    bool ok = false;
    if (target == AT_TARGET_ALL) {
        op = replies[SX126X_433].op;
        argc = replies[SX126X_433].argc;
        ok = replies[SX126X_433].ok && replies[SX126X_868].ok;
    } else {
        sx126x_id_t radio = At_TargetRadio(target);
        op = replies[radio].op;
        argc = replies[radio].argc;
        ok = replies[radio].ok;
    }
    if (!ok) {
        return At_ReplyErr(reply, reply_size);
    }
    const at_cmd_entry_t *entry = At_LookupByOp(target, op);
    APP_ASSERT(entry != NULL);
    if (entry->reply_fn == NULL) {
        return At_ReplyOk(reply, reply_size);
    }
    bool is_query = (argc == 0U) || (op == SX126X_OP_STAT) ||
                    ((op == SX126X_OP_REG) && (argc == 1U));
    if (!is_query) {
        return At_ReplyOk(reply, reply_size);
    }
    return entry->reply_fn(target, entry, replies, reply, reply_size);
}
