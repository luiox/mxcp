/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_can.c
 *
 * XCP on CAN / CAN FD 传输层。
 *
 * 帧格式：一帧就是一个命令包或数据包，命令包第一个字节是命令码，数据包第一个字节是 PID。
 * CAN FD 帧超过 8 字节时长度只能是 12、16、20、24、32、48、64 之一，补齐时按这个表取。
 */
#include "mxcp/mxcp_can.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CAN_MAX_FRAME 64u

static const uint16_t can_fd_lengths[] = {8u, 12u, 16u, 20u, 24u, 32u, 48u, 64u};

/* 补齐后的帧长度：经典 CAN 补到 8 字节，CAN FD 取不小于 len 的那几个规定长度之一 */
static uint16_t pad_len(uint8_t is_fd, uint16_t len)
{
    uint16_t target = 8u;
    if (is_fd != 0u) {
        uint16_t i;
        for (i = 0u; i < (uint16_t)(sizeof(can_fd_lengths) / sizeof(can_fd_lengths[0])); i++) {
            if (can_fd_lengths[i] >= len) {
                target = can_fd_lengths[i];
                break;
            }
        }
    }
    if (target > CAN_MAX_FRAME) {
        target = CAN_MAX_FRAME;
    }
    return target;
}

typedef struct {
    const mxcp_can_cfg_t *cfg;
    uint16_t max_cto;
    uint16_t max_dto;
    uint32_t daq_id[MXCP_DAQ_MAX_LISTS]; /* 每个测量列表的发送 ID */
    uint8_t daq_id_set[MXCP_DAQ_MAX_LISTS];
} can_state_t;

static can_state_t can_state;
static mxcp_cfg_t can_xcp_cfg; /* 交给协议层的配置，transport 指向本层 */

static void send_response(const uint8_t *data, uint16_t len);
static uint8_t send_daq(const uint8_t *data, uint16_t len, uint16_t daq_list);
static uint8_t transport_cmd(const uint8_t *cto, uint16_t len, uint8_t *resp, uint16_t *resp_len);

static mxcp_transport_t can_transport = {
    8u,
    8u,
    1u,
    0u,
    send_response,
    send_daq,
    transport_cmd,
};

/* 发一帧。check_busy 为 1 时把驱动的忙状态返回给调用者 */
static uint8_t send_frame(uint32_t id, const uint8_t *data, uint16_t len, uint8_t check_busy)
{
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    uint8_t buf[CAN_MAX_FRAME];
    mxcp_can_frame_t frame;
    uint16_t n = len;
    uint8_t r;

    if ((cfg == NULL) || (cfg->can_send == NULL) || (len == 0u) || (len > can_state.max_dto)) {
        return 0u; /* 超过一帧的回复在 CAN 上发不出去，协议层的回复长度不会超过 max_dto */
    }
    (void)memcpy(buf, data, len);
    if (cfg->pad_to_8 != 0u) {
        const uint16_t target = pad_len(cfg->is_fd, len);
        while (n < target) {
            buf[n] = cfg->pad_byte;
            n++;
        }
    }
    frame.id = id;
    frame.data = buf;
    frame.len = (uint8_t)n;
    frame.is_fd = cfg->is_fd;
    frame.is_extended = cfg->is_extended;
    r = cfg->can_send(&frame);
    return (check_busy != 0u) ? r : 0u;
}

static void send_response(const uint8_t *data, uint16_t len)
{
    (void)send_frame(can_state.cfg->slave_id, data, len, 0u);
}

static uint8_t send_daq(const uint8_t *data, uint16_t len, uint16_t daq_list)
{
    uint32_t id = can_state.cfg->slave_id;
    if ((daq_list < MXCP_DAQ_MAX_LISTS) && (can_state.daq_id_set[daq_list] != 0u)) {
        id = can_state.daq_id[daq_list];
    }
    return send_frame(id, data, len, 1u);
}

/*
 * 传输层专用命令 0xF2 的三个 CAN 子命令：
 *   GET_SLAVE_ID [F2][FF]['X']['C']['P'][ID 字节数] 回 ['X']['C']['P'][从站 ID]
 *   GET_DAQ_ID   [F2][FE][列表编号 2]               回 [测量列表 ID 是否固定 4]
 *   SET_DAQ_ID   [F2][FD][列表编号 2][CAN ID 4]     回空
 */
static uint8_t transport_cmd(const uint8_t *cto, uint16_t len, uint8_t *resp, uint16_t *resp_len)
{
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    uint16_t list;
    if ((len < 2u) || (resp == NULL) || (resp_len == NULL)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    *resp_len = 0u;
    switch (cto[1]) {
    case MXCP_TL_CAN_GET_SLAVE_ID:
        if ((len < 6u) || (cto[2] != 0x58u) || (cto[3] != 0x43u) || (cto[4] != 0x50u)) {
            return MXCP_ERR_CMD_SYNTAX; /* 报文里带的三个字符是 X、C、P */
        }
        resp[0] = 0x58u;
        resp[1] = 0x43u;
        resp[2] = 0x50u;
        if (cto[5] == 2u) {
            mxcp_put_u16(&resp[3], (uint16_t)cfg->slave_id); /* 标准帧 ID 用 2 字节 */
            *resp_len = 5u;
        } else {
            mxcp_put_u32(&resp[3], cfg->slave_id);
            *resp_len = 7u;
        }
        return MXCP_OK;
    case MXCP_TL_CAN_GET_DAQ_ID:
        if (len < 4u) {
            return MXCP_ERR_CMD_SYNTAX;
        }
        list = mxcp_get_u16(&cto[2]);
        if (list >= MXCP_DAQ_MAX_LISTS) {
            return MXCP_ERR_OUT_OF_RANGE;
        }
        mxcp_put_u32(resp, (cfg->daq_id_fixed != 0u) ? 1u : 0u);
        *resp_len = 4u;
        return MXCP_OK;
    case MXCP_TL_CAN_SET_DAQ_ID:
        if (len < 8u) {
            return MXCP_ERR_CMD_SYNTAX;
        }
        if (cfg->daq_id_fixed != 0u) {
            return MXCP_ERR_WRITE_PROTECTED;
        }
        list = mxcp_get_u16(&cto[2]);
        if (list >= MXCP_DAQ_MAX_LISTS) {
            return MXCP_ERR_OUT_OF_RANGE;
        }
        can_state.daq_id[list] = mxcp_get_u32(&cto[4]);
        can_state.daq_id_set[list] = 1u;
        return MXCP_OK;
    default:
        return MXCP_ERR_CMD_UNKNOWN;
    }
}

void mxcp_can_init(const mxcp_can_cfg_t *cfg)
{
    (void)memset(&can_state, 0, sizeof(can_state));
    if (cfg == NULL) {
        return;
    }
    can_state.cfg = cfg;
    can_state.max_cto = (cfg->is_fd != 0u) ? CAN_MAX_FRAME : 8u;
    can_state.max_dto = can_state.max_cto;
    can_transport.max_cto = can_state.max_cto;
    can_transport.max_dto = can_state.max_dto;

    can_xcp_cfg = cfg->xcp;
    can_xcp_cfg.transport = &can_transport;
    mxcp_init(&can_xcp_cfg);
}

void mxcp_can_rx(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd)
{
    MXCP_UNUSED(is_fd);
    if ((can_state.cfg == NULL) || (data == NULL) || (len == 0u)) {
        return;
    }
    if (id != can_state.cfg->master_id) {
        return;
    }
    if (mxcp_stim_rx(data, len) == 0u) {
        mxcp_rx(data, len);
    }
}

#ifdef __cplusplus
}
#endif
