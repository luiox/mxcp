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
#include "mxcp_priv.h"

#ifdef __cplusplus
extern "C" {
#endif

#if MXCP_CAN_FRAME_MAX != 8 && MXCP_CAN_FRAME_MAX != 64
#error "MXCP_CAN_FRAME_MAX must be 8 or 64"
#endif
#if MXCP_CAN_CTO_QUEUE < 0 || MXCP_CAN_CTO_QUEUE > 255
#error "MXCP_CAN_CTO_QUEUE must be in [0, 255]"
#endif
#if MXCP_CAN_CTO_QUEUE == 1 && (MXCP_ENABLE_CMD_PENDING || MXCP_ENABLE_PGM)
#error "Pending commands and PROGRAM_RESET need two CTO slots or a guaranteed driver (0)"
#endif

static const uint8_t can_fd_lengths[] = {12u, 16u, 20u, 24u, 32u, 48u, 64u};

static uint16_t fd_payload_len(uint16_t len)
{
    size_t i;
    if (len <= 8u) {
        return len;
    }
    for (i = 0; i < sizeof(can_fd_lengths) / sizeof(can_fd_lengths[0]); ++i) {
        if (len <= can_fd_lengths[i]) {
            return can_fd_lengths[i];
        }
    }
    return 0u;
}

typedef struct {
    const mxcp_can_cfg_t *cfg;
    uint16_t max_cto;
    uint16_t max_dto;
#if MXCP_ENABLE_DAQ
    uint32_t daq_id[MXCP_DAQ_MAX_LISTS]; /* 每个测量列表的发送 ID */
    uint8_t daq_id_set[MXCP_DAQ_MAX_LISTS];
#endif
    uint8_t discovery_echoed;
    mxcp_can_stats_t stats;
#if MXCP_CAN_CTO_QUEUE > 0
    uint8_t head;
    uint8_t len[MXCP_CAN_CTO_QUEUE];
    uint8_t data[MXCP_CAN_CTO_QUEUE][MXCP_CAN_FRAME_MAX];
#endif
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

static uint32_t wire_id(uint32_t id, uint8_t extended)
{
    return id | ((extended != 0u) ? MXCP_CAN_EXTENDED_ID : 0u);
}

static uint8_t valid_wire_id(uint32_t id)
{
    if ((id & MXCP_CAN_EXTENDED_ID) != 0u) {
        return (id & ~MXCP_CAN_EXTENDED_ID) <= UINT32_C(0x1fffffff);
    }
    return id <= UINT32_C(0x7ff);
}

/* 只尝试一次，驱动未接收时由调用方决定如何排队。 */
static uint8_t send_frame(uint32_t id, const uint8_t *data, uint16_t len)
{
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    uint8_t buf[MXCP_CAN_FRAME_MAX];
    mxcp_can_frame_t frame;
    uint16_t n;

    if ((cfg == NULL) || (cfg->can_send == NULL) || (len == 0u) || (len > can_state.max_dto)) {
        return 0u; /* 超过一帧的回复在 CAN 上发不出去，协议层的回复长度不会超过 max_dto */
    }
    (void)memcpy(buf, data, len);
    n = ((cfg->pad_to_8 != 0u) && (len < 8u)) ? 8u : len;
    if (cfg->is_fd != 0u) {
        n = fd_payload_len(n);
    }
    if (n > len) {
        (void)memset(buf + len, cfg->pad_byte, (size_t)(n - len));
    }
    frame.id = id & ~MXCP_CAN_EXTENDED_ID;
    frame.data = buf;
    frame.len = (uint8_t)n;
    frame.is_fd = cfg->is_fd;
    frame.is_extended = (uint8_t)((id & MXCP_CAN_EXTENDED_ID) != 0u);
    return cfg->can_send(&frame);
}

mxcp_can_stats_t mxcp_can_stats(void)
{
    return can_state.stats;
}

uint8_t mxcp_can_tx_pending(void)
{
    return (mxcp.cfg == &can_xcp_cfg) ? can_state.stats.depth : 0u;
}

static uint8_t try_cto(const uint8_t *data, uint16_t len)
{
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    if (send_frame(wire_id(cfg->slave_id, cfg->is_extended), data, len) != 0u) {
        mxcp_count(&can_state.stats.cto_busy);
        return 1u;
    }
    return 0u;
}

void mxcp_can_flush_cto(void)
{
#if MXCP_CAN_CTO_QUEUE > 0
    while (mxcp_can_tx_pending() != 0u) {
        uint8_t head = can_state.head;
        if (try_cto(can_state.data[head], can_state.len[head]) != 0u) {
            break;
        }
        can_state.head = (uint8_t)((head + 1u) % MXCP_CAN_CTO_QUEUE);
        can_state.stats.depth--;
    }
#endif
}

/* 所有 CTO 使用同一个固定 ID。队列保存未补齐的数据，不能保留临时应答指针。 */
static void send_response(const uint8_t *data, uint16_t len)
{
    mxcp_can_stats_t *stats = &can_state.stats;
    if ((len == 0u) || (len > can_state.max_cto)) {
        mxcp_count(&stats->cto_dropped);
        return;
    }
    if ((stats->depth == 0u) && (try_cto(data, len) == 0u)) {
        return;
    }
#if MXCP_CAN_CTO_QUEUE > 0
    /* 主动事件不能占用异步命令最终应答或块超时错误的位置。 */
    uint8_t reserved = mxcp_is_cmd_pending();
#if MXCP_BLOCK_TIMER
    if (mxcp.block_next != 0u) {
        reserved = 1u;
    }
#endif
    if ((uint16_t)stats->depth + reserved < MXCP_CAN_CTO_QUEUE) {
        uint8_t tail = (uint8_t)((can_state.head + stats->depth) % MXCP_CAN_CTO_QUEUE);
        (void)memcpy(can_state.data[tail], data, len);
        can_state.len[tail] = (uint8_t)len;
        stats->depth++;
        if (stats->high_water < stats->depth) {
            stats->high_water = stats->depth;
        }
        return;
    }
#endif
    mxcp_count(&stats->cto_dropped);
}

static uint8_t send_daq(const uint8_t *data, uint16_t len, uint16_t daq_list)
{
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    uint32_t id = wire_id(cfg->slave_id, cfg->is_extended);
#if MXCP_ENABLE_DAQ
    if ((daq_list < MXCP_DAQ_MAX_LISTS) && (can_state.daq_id_set[daq_list] != 0u)) {
        id = can_state.daq_id[daq_list];
    }
#else
    MXCP_UNUSED(daq_list);
#endif
    return (can_state.stats.depth != 0u) ? 1u : send_frame(id, data, len);
}

/* CAN 传输规范 1.1 §2.2–2.3。GET_SLAVE_ID 由广播入口独立处理。 */
static uint8_t transport_cmd(const uint8_t *cto, uint16_t len, uint8_t *resp, uint16_t *resp_len)
{
#if MXCP_ENABLE_DAQ
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    uint16_t list;
    uint8_t stim;
    uint32_t id;
#else
    MXCP_UNUSED(cto);
#endif
    if ((len < 2u) || (resp == NULL) || (resp_len == NULL)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    *resp_len = 0u;
#if MXCP_ENABLE_DAQ
    if ((cto[1] != MXCP_TL_CAN_GET_DAQ_ID) && (cto[1] != MXCP_TL_CAN_SET_DAQ_ID)) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    if (len < ((cto[1] == MXCP_TL_CAN_SET_DAQ_ID) ? 8u : 4u)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    list = mxcp_get_u16(&cto[2]);
    if (list >= mxcp.daq.list_count) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    stim = (uint8_t)((mxcp.daq.lists[list].flags & MXCP_DAQ_DIRECTION_STIM) != 0u);
    if (cto[1] == MXCP_TL_CAN_GET_DAQ_ID) {
        id = wire_id((stim != 0u) ? cfg->master_id : cfg->slave_id, cfg->is_extended);
        if ((stim == 0u) && (can_state.daq_id_set[list] != 0u)) {
            id = can_state.daq_id[list];
        }
        resp[0] = (uint8_t)((cfg->daq_id_fixed != 0u) || (stim != 0u));
        resp[1] = 0u;
        resp[2] = 0u;
        mxcp_put_u32(&resp[3], id);
        *resp_len = 7u;
        return MXCP_OK;
    }
    if ((cfg->daq_id_fixed != 0u) || (stim != 0u)) {
        return MXCP_ERR_WRITE_PROTECTED;
    }
    if ((mxcp.daq.lists[list].flags & MXCP_DAQ_RUNNING) != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    id = mxcp_get_u32(&cto[4]);
    if (!valid_wire_id(id) || (id == wire_id(cfg->master_id, cfg->is_extended)) ||
        ((cfg->broadcast_enabled != 0u) && (id == cfg->broadcast_id))) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    can_state.daq_id[list] = id;
    can_state.daq_id_set[list] = 1u;
    return MXCP_OK;
#else
    return MXCP_ERR_CMD_UNKNOWN;
#endif
}

/* CAN 传输规范 1.1 §2.1。发现报文里的 CMD/STIM CAN ID 固定用 Intel 字节序。 */
static void can_discovery(const uint8_t *data, uint8_t len)
{
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    uint8_t resp[8] = {MXCP_PID_RES, 0x58u, 0x43u, 0x50u};
    if (((len != 6u) && (len != 8u)) || (data[0] != MXCP_CMD_TRANSPORT_LAYER) ||
        (data[1] != MXCP_TL_CAN_GET_SLAVE_ID) || (data[2] != resp[1]) ||
        (data[3] != resp[2]) || (data[4] != resp[3])) {
        return;
    }
    if ((data[5] == 1u) && (can_state.discovery_echoed != 0u)) {
        resp[1] = (uint8_t)~resp[1];
        resp[2] = (uint8_t)~resp[2];
        resp[3] = (uint8_t)~resp[3];
    } else if (data[5] != 0u) {
        return;
    }
    mxcp_le32_put(&resp[4], wire_id(cfg->master_id, cfg->is_extended));
    /* 广播发现按实际发送成功推进握手，忙时等待主站重发。 */
    if ((can_state.stats.depth == 0u) && (try_cto(resp, (uint16_t)sizeof(resp)) == 0u)) {
        can_state.discovery_echoed = (uint8_t)(data[5] == 0u);
    }
}

void mxcp_can_init(const mxcp_can_cfg_t *cfg)
{
    uint32_t max_id;
    (void)memset(&can_state, 0, sizeof(can_state));
    if ((cfg == NULL) || (cfg->can_send == NULL) || (cfg->master_id == cfg->slave_id)) {
        mxcp_init(NULL);
        return;
    }
    max_id = (cfg->is_extended != 0u) ? UINT32_C(0x1fffffff) : UINT32_C(0x7ff);
    if ((cfg->master_id > max_id) || (cfg->slave_id > max_id) ||
        ((cfg->broadcast_enabled != 0u) && (!valid_wire_id(cfg->broadcast_id) ||
            (cfg->broadcast_id == wire_id(cfg->master_id, cfg->is_extended)) ||
            (cfg->broadcast_id == wire_id(cfg->slave_id, cfg->is_extended))))) {
        mxcp_init(NULL);
        return;
    }
    if ((cfg->is_fd != 0u) && (MXCP_CAN_FRAME_MAX < 64)) {
        mxcp_init(NULL);
        return;
    }
    can_state.cfg = cfg;
    can_state.max_cto = (cfg->is_fd != 0u) ? MXCP_CAN_FRAME_MAX : 8u;
    can_state.max_dto = can_state.max_cto;
    can_transport.max_cto = can_state.max_cto;
    can_transport.max_dto = can_state.max_dto;

    can_xcp_cfg = cfg->xcp;
    can_xcp_cfg.transport = &can_transport;
    mxcp_init(&can_xcp_cfg);
    if (mxcp.cfg == NULL) {
        can_state.cfg = NULL; /* 协议配置无效时也不响应广播发现 */
        return;
    }
#if MXCP_CAN_CTO_QUEUE > 0
    mxcp.flush_cto = mxcp_can_flush_cto;
#endif
}

void mxcp_can_rx(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd)
{
    mxcp_can_frame_t frame;
    if ((mxcp.cfg != &can_xcp_cfg) || (can_state.cfg == NULL)) {
        return;
    }
    frame.id = id;
    frame.data = data;
    frame.len = len;
    frame.is_fd = is_fd;
    frame.is_extended = can_state.cfg->is_extended;
    mxcp_can_rx_frame(&frame);
}

uint8_t mxcp_can_frame_valid(const mxcp_can_frame_t *frame)
{
    if ((frame == NULL) || (frame->data == NULL) || (frame->len == 0u) ||
        ((frame->id & MXCP_CAN_EXTENDED_ID) != 0u) || !valid_wire_id(wire_id(frame->id, frame->is_extended))) {
        return 0u;
    }
    return (uint8_t)((frame->is_fd != 0u) ? (frame->len == fd_payload_len(frame->len)) : (frame->len <= 8u));
}

void mxcp_can_rx_frame(const mxcp_can_frame_t *frame)
{
    const mxcp_can_cfg_t *cfg = can_state.cfg;
    uint32_t id;
    if ((mxcp.cfg != &can_xcp_cfg) || (cfg == NULL) || !mxcp_can_frame_valid(frame) || ((frame->is_fd != 0u) != (cfg->is_fd != 0u))) {
        return;
    }
    id = wire_id(frame->id, frame->is_extended);
    if ((cfg->broadcast_enabled != 0u) && (id == cfg->broadcast_id)) {
        can_discovery(frame->data, frame->len);
        return;
    }
    if ((id != wire_id(cfg->master_id, cfg->is_extended)) ||
        ((mxcp_is_connected() == 0u) && (frame->data[0] != MXCP_CMD_CONNECT))) {
        return;
    }
    /* 在执行下一条可能写入数据的命令之前，必须先交付前一条应答。 */
    if (can_state.stats.depth != 0u) {
        mxcp_count(&can_state.stats.rx_blocked);
        return;
    }
    if (mxcp_stim_rx(frame->data, frame->len) == 0u) {
#if MXCP_ENABLE_DAQ
        /* FREE_DAQ 或重新建立会话后，同一个编号属于新的动态列表。 */
        if ((frame->data[0] == MXCP_CMD_ALLOC_DAQ) && (mxcp.daq.list_count == 0u)) {
            (void)memset(can_state.daq_id_set, 0, sizeof(can_state.daq_id_set));
        }
#endif
        mxcp_rx(frame->data, frame->len);
    }
}

#ifdef __cplusplus
}
#endif
