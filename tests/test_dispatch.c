/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 */
#include "mxcp/mxcp_dispatch.h"

#if MXCP_ENABLE_DISPATCH
#include "sim.h"
#include "test_util.h"

static mxcp_dispatch_t inbox;
static uint8_t locked;

/* 单线程测试锁，验证进入/退出配对，不能用作实际跨核锁。 */
static uintptr_t enter(void *context)
{
    CHECK(context == &locked);
    CHECK_EQ(locked, 0u);
    locked = 1u;
    return 0xB5u;
}

static void leave(void *context, uintptr_t saved)
{
    CHECK(context == &locked);
    CHECK_EQ(locked, 1u);
    CHECK_EQ(saved, 0xB5u);
    locked = 0u;
}

static void send_one(const uint8_t *data, uint8_t len)
{
    mxcp_can_frame_t frame = {SIM_MASTER_ID, data, len, 0u, 0u};
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_run(&inbox, UINT16_MAX), MXCP_DISPATCH_OK);
}

#if MXCP_ENABLE_CMD_PENDING
static mxcp_cmd_token_t submitted;

/* 模拟另一个核在回调返回 PENDING 之前完成作业。 */
static uint8_t save(uint8_t request)
{
    CHECK_EQ(request, MXCP_SS_STORE_CAL_REQ);
    CHECK_EQ(locked, 0u);
    submitted = mxcp_cmd_token();
    CHECK_EQ(mxcp_post_done(&inbox, submitted, MXCP_OK), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_BUSY);
    return MXCP_PENDING;
}
#endif

void test_dispatch(void)
{
    const mxcp_dispatch_lock_t lock = {&locked, enter, leave};
    const mxcp_dispatch_lock_t bad_lock = {&locked, enter, NULL};
    mxcp_dispatch_stats_t stats;
    uint8_t data[64] = {MXCP_CMD_CONNECT, 0u};
    mxcp_can_frame_t frame = {SIM_MASTER_ID, data, 2u, 0u, 0u};
    uint16_t i;

    sim_config(0u, 1u, 0u, 0u);
    CHECK_EQ(mxcp_dispatch_init(NULL, &lock), MXCP_DISPATCH_INVALID);
    CHECK_EQ(mxcp_dispatch_init(&inbox, &bad_lock), MXCP_DISPATCH_INVALID);
    CHECK_EQ(mxcp_dispatch_init(&inbox, &lock), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_post_can(&inbox, NULL), MXCP_DISPATCH_INVALID);
    CHECK_EQ(mxcp_post_done(&inbox, 0u, MXCP_OK), MXCP_DISPATCH_INVALID);
    CHECK_EQ(mxcp_post_done(&inbox, 1u, MXCP_PENDING), MXCP_DISPATCH_INVALID);
    frame.len = 65u;
    frame.is_fd = 1u;
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_INVALID);
    frame.len = 9u;
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_INVALID);
    frame.is_fd = 0u;
    frame.len = 2u;
    frame.id = 0x800u;
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_INVALID);
    frame.id = SIM_MASTER_ID;

    /* 入队后立即覆盖原缓冲区；预算为零不应提前执行 CONNECT。 */
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_OK);
    data[0] = MXCP_CMD_DISCONNECT;
    CHECK_EQ(mxcp_dispatch_run(&inbox, 0u), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_is_connected(), 0u);
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_is_connected(), 1u);

#if MXCP_CAN_CTO_QUEUE > 0
    /* 驱动忙时保留队头；恢复后先补发应答，下一轮再处理后续命令。 */
    sim_tx_busy = 0xFFu;
    sim_tx_count = 0u;
    data[0] = MXCP_CMD_GET_STATUS;
    send_one(data, 1u);
    CHECK_EQ(mxcp_can_tx_pending(), 1u);
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_stats(&inbox, &stats), MXCP_DISPATCH_OK);
    CHECK_EQ(stats.depth, 1u);
    sim_tx_busy = 0u;
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
    CHECK_EQ(sim_tx_count, 2u);
    CHECK_EQ(mxcp_can_stats().rx_blocked, 0u);
    data[0] = MXCP_CMD_DISCONNECT;
#endif
    for (i = 0u; i < MXCP_DISPATCH_CAPACITY - 1u; i++) {
        CHECK_EQ(mxcp_post_event(&inbox, i), MXCP_DISPATCH_OK);
    }
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_FULL);
    CHECK_EQ(mxcp_post_event(&inbox, 0u), MXCP_DISPATCH_FULL);
    CHECK_EQ(mxcp_post_done(&inbox, 1u, MXCP_OK), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_post_done(&inbox, 2u, MXCP_OK), MXCP_DISPATCH_FULL);
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_stats(&inbox, &stats), MXCP_DISPATCH_OK);
    CHECK_EQ(stats.depth, MXCP_DISPATCH_CAPACITY - 1u);
    CHECK_EQ(stats.high_water, MXCP_DISPATCH_CAPACITY);
    CHECK_EQ(stats.can_full, 1u);
    CHECK_EQ(stats.event_full, 1u);
    CHECK_EQ(stats.done_full, 1u);
    CHECK_EQ(stats.stale_done, 0u);
    CHECK_EQ(mxcp_dispatch_run(&inbox, UINT16_MAX), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_stats(&inbox, &stats), MXCP_DISPATCH_OK);
    CHECK_EQ(stats.stale_done, 1u);
    CHECK_EQ(stats.depth, 0u);
    CHECK_EQ(mxcp_is_connected(), 1u);

#if MXCP_ENABLE_CMD_PENDING
    {
        static const uint8_t store[] = {MXCP_CMD_SET_REQUEST, MXCP_SS_STORE_CAL_REQ};
        uint8_t (*original)(uint8_t) = sim_callbacks.on_request;
        sim_callbacks.on_request = save;
        sim_tx_count = 0u;
        send_one(store, sizeof(store));
        CHECK_EQ(mxcp_is_cmd_pending(), 1u);
        CHECK_EQ(sim_tx_count, 1u);
        CHECK_EQ(sim_tx[0].data[0], MXCP_PID_EV);
        CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
        CHECK_EQ(mxcp_is_cmd_pending(), 0u);
        CHECK_EQ(sim_tx_count, 2u);
        CHECK_EQ(sim_tx[1].data[0], MXCP_PID_RES);
        CHECK_EQ(mxcp_post_done(&inbox, submitted, MXCP_OK), MXCP_DISPATCH_OK);
        CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
        CHECK_EQ(sim_tx_count, 2u);
        CHECK_EQ(mxcp_dispatch_stats(&inbox, &stats), MXCP_DISPATCH_OK);
        CHECK_EQ(stats.stale_done, 2u);
        sim_callbacks.on_request = original;
    }
#endif
#if MXCP_ENABLE_DAQ
    /* 事件只投递通道号，采样读取消费时的值。 */
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(1u, SIM_RAM_BASE + 10u);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_tx_count = 0u;
    sim_ram[10] = 0x11u;
    CHECK_EQ(mxcp_post_event(&inbox, 0u), MXCP_DISPATCH_OK);
    sim_ram[10] = 0x22u;
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(sim_tx[0].data[1], 0x22u);
    sim_daq_stop(0u);
#endif
#if MXCP_ENABLE_DAQ && MXCP_ENABLE_STIM
    /* RX 与事件共用 FIFO：先到的 STIM 必须赶上下一次事件。 */
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(1u, SIM_RAM_BASE + 10u);
    sim_set_daq_mode(0u, MXCP_DAQ_DIRECTION_STIM, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_ram[10] = 0u;
    data[0] = 0u;
    data[1] = 0xA5u;
    CHECK_EQ(mxcp_post_can(&inbox, &frame), MXCP_DISPATCH_OK);
#if MXCP_DISPATCH_CAPACITY == 2
    CHECK_EQ(mxcp_dispatch_run(&inbox, 1u), MXCP_DISPATCH_OK);
#endif
    CHECK_EQ(mxcp_post_event(&inbox, 0u), MXCP_DISPATCH_OK);
    data[1] = 0u;
    CHECK_EQ(mxcp_dispatch_run(&inbox, 2u), MXCP_DISPATCH_OK);
    CHECK_EQ(sim_ram[10], 0xA5u);
#endif
    data[0] = MXCP_CMD_DISCONNECT;
    send_one(data, 1u);
    CHECK_EQ(mxcp_is_connected(), 0u);
    CHECK_EQ(mxcp_post_event(&inbox, 0u), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_init(&inbox, &lock), MXCP_DISPATCH_OK);
    CHECK_EQ(mxcp_dispatch_stats(&inbox, &stats), MXCP_DISPATCH_OK);
    CHECK_EQ(stats.depth, 0u);
    CHECK_EQ(stats.high_water, 0u);
    CHECK_EQ(stats.can_full, 0u);
    CHECK_EQ(stats.stale_done, 0u);
    CHECK_EQ(locked, 0u);
}
#endif /* MXCP_ENABLE_DISPATCH */
