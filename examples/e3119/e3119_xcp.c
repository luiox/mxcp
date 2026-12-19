/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * E3119 单镜像台架示例。驱动负责中断收帧，协议任务只轮询驱动队列。
 */
#include "e3119_xcp.h"

#if !defined(E3119_CONFIG_H) || MXCP_ENABLE_DISPATCH || MXCP_DIRECT_MEMORY_ACCESS || MXCP_ENABLE_CMD_PENDING || MXCP_ENABLE_DAQ_PID_OFF || MXCP_WIRE_BIG_ENDIAN
#error "Build the entire E3119 example with MXCP_USER_CONFIG=e3119_config.h"
#endif

static e3119_receive_t receive_frame;
static e3119_send_t try_send;
static uint8_t image[6];
static uint32_t timestamp;
static uint8_t reply[8];
static uint8_t pending;

/* 只映射线上的 6 个字节，不暴露结构体填充、指针或物理地址。 */
static uint8_t read_sample(mxcp_addr_t addr, uint8_t *dst, uint32_t len)
{
    if ((addr.ext != 0u) || (addr.addr < E3119_XCP_SAMPLE_BASE) || (len > sizeof(image)) ||
        (addr.addr - E3119_XCP_SAMPLE_BASE > sizeof(image) - len)) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    (void)memcpy(dst, &image[addr.addr - E3119_XCP_SAMPLE_BASE], len);
    return MXCP_OK;
}

static uint32_t sample_time(void)
{
    return timestamp;
}

/* 本配置固定 8 字节、带 PID、无异步操作，每条接收命令至多产生一个应答。
 * 应答忙时先保存，暂停取下一条命令。DAQ 仍使用库的发送队列，不得越过应答。 */
static uint8_t transmit(const mxcp_can_frame_t *frame)
{
    if (pending != 0u) {
        return 1u;
    }
    if (try_send(frame) == 0u) {
        return 0u;
    }
    if (frame->data[0] < MXCP_PID_SERV) {
        return 1u;
    }
    (void)memcpy(reply, frame->data, frame->len);
    pending = frame->len;
    return 0u;
}

static const mxcp_callbacks_t callbacks = {
    .read_mem = read_sample,
    .get_timestamp = sample_time
};
static const mxcp_event_cfg_t events[] = {
    {1u, MXCP_TIME_UNIT_1MS, 0u, MXCP_DAQ_MAX_LISTS, "1ms"}
};
static const mxcp_can_cfg_t config = {
    .xcp = {.callbacks = &callbacks, .events = events, .event_count = 1u,
            .protected_resources = MXCP_RES_CAL_PAG},
    .master_id = E3119_XCP_RX_ID, .slave_id = E3119_XCP_TX_ID,
    .pad_to_8 = 1u, .pad_byte = 0xCCu, .daq_id_fixed = 1u, .can_send = transmit
};

uint8_t e3119_xcp_init(e3119_receive_t receive, e3119_send_t send)
{
    pending = 0u;
    receive_frame = receive;
    try_send = send;
    if ((receive == NULL) || (send == NULL)) {
        mxcp_can_init(NULL);
        return 0u;
    }
    mxcp_can_init(&config);
    return 1u;
}

uint8_t e3119_xcp_step(e3119_sample_t sample)
{
    uint8_t i;
    if ((receive_frame == NULL) || (try_send == NULL)) {
        return 0u;
    }
    timestamp = sample.time_us;
    mxcp_le32_put(image, sample.cycle);
    mxcp_le16_put(&image[4], sample.value);
    if (pending != 0u) {
        const mxcp_can_frame_t frame = {E3119_XCP_TX_ID, reply, pending, 0u, 0u};
        if (try_send(&frame) == 0u) {
            pending = 0u;
        }
    }
    for (i = 0u; (i < E3119_XCP_RX_BUDGET) && (pending == 0u); i++) {
        mxcp_can_frame_t frame;
        if (receive_frame(&frame) == 0u) {
            break;
        }
        mxcp_can_rx_frame(&frame);
    }
    mxcp_main_function();
    mxcp_event(0u);
    return (uint8_t)(pending != 0u);
}
