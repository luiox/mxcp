/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 激励（STIM）测试：上位机发来的激励帧按编号收进对应的 ODT，等事件触发才写进存储器，匹配不上就当命令处理。
 */
#include "sim.h"
#include "test_util.h"

#if MXCP_ENABLE_DAQ && MXCP_ENABLE_STIM

/* 开了暂存区时，激励数据是在事件触发那一步写进存储器的 */
#if MXCP_STIM_QUEUE > 0
#define STIM_WRITES_ON_EVENT 1
#else
#define STIM_WRITES_ON_EVENT 0
#endif

static void stim_frame(const uint8_t *data, uint8_t len)
{
    uint8_t irq = sim_irq_enabled;
    sim_tx_count = 0u;
    mxcp_can_rx(SIM_MASTER_ID, data, len, 0u);
    CHECK_EQ(sim_irq_enabled, irq);
}

static void stim_event(uint16_t channel)
{
    uint8_t irq = sim_irq_enabled;
    sim_tx_count = 0u;
    mxcp_event(channel);
    CHECK_EQ(sim_irq_enabled, irq);
}

/* 配置一个激励列表：odt_count 个 ODT，每个一个 size 字节的元素，第 o 个 ODT 写到 RAM 偏移 64 + o * size */
static void setup_stim_list(uint8_t odt_count, uint8_t size, uint8_t mode, uint8_t prescaler)
{
    uint8_t o;
    sim_alloc_lists(1u, odt_count, 1u);
    for (o = 0u; o < odt_count; o++) {
        sim_set_daq_ptr(0u, o, 0u);
        sim_write_daq(size, SIM_RAM_BASE + 64u + ((uint32_t)o * size));
    }
    sim_set_daq_mode(0u, (uint8_t)(MXCP_DAQ_DIRECTION_STIM | mode), 0u, prescaler);
    sim_daq_start(0u, 0u);
}

/* 检查 RAM 偏移 64 开始的 n 个字节 */
static void check_values(const uint8_t *expected, uint8_t n)
{
    CHECK_MEM(&sim_ram[64], expected, n);
}

void test_stim(void)
{
    static const uint8_t values1[4] = {0x11u, 0x22u, 0x33u, 0x44u};
    static const uint8_t values2[4] = {0xA1u, 0x22u, 0x33u, 0xA4u};
    static const uint8_t values3[4] = {0xB1u, 0xB2u, 0xB3u, 0xB4u};
    static const uint8_t values4[4] = {0xC1u, 0xC2u, 0xC3u, 0xC4u};
    static const uint8_t untouched[4] = {0x55u, 0x55u, 0x55u, 0x55u};
    uint8_t frame[8];
    uint8_t status;

    sim_init(0u);
    sim_connect();
    sim_unlock(MXCP_RES_DAQ);
    sim_unlock(MXCP_RES_STIM);
    (void)memset(&sim_ram[64], 0x55, 8u);

    /* 一个激励列表：一个 ODT，一个 4 字节元素 */
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(4u, SIM_RAM_BASE + 64u);
    /* 激励列表不能不带编号，否则认不出是哪个 ODT */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8((uint8_t)(MXCP_DAQ_DIRECTION_STIM | MXCP_DAQ_PID_OFF));
    CMD_U16(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    sim_set_daq_mode(0u, MXCP_DAQ_DIRECTION_STIM, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, (uint8_t)MXCP_SS_DAQ_RUNNING);

    /* 没有激励数据时事件不发电流值帧 */
    stim_event(0u);
    CHECK_EQ(sim_tx_count, 0u);
    check_values(untouched, 4u);

    /* 激励帧：编号 0 加 4 字节，没有回复 */
    frame[0] = 0x00u;
    (void)memcpy(&frame[1], values1, 4u);
    (void)memset(&frame[5], 0, 3u);
    stim_frame(frame, 8u);
    CHECK_EQ(sim_tx_count, 0u);
#if STIM_WRITES_ON_EVENT
    /* 先暂存，事件触发才写进存储器 */
    check_values(untouched, 4u);
    stim_event(1u); /* 别的事件通道不触发这个列表 */
    check_values(untouched, 4u);
    stim_event(0u);
#endif
    check_values(values1, 4u);
    CHECK_EQ(sim_tx_count, 0u);

    /* 再发一帧，事件后是新值 */
    (void)memcpy(&frame[1], values2, 4u);
    stim_frame(frame, 8u);
    stim_event(0u);
    check_values(values2, 4u);

    /* 中断已经关着时收激励帧、触发事件，做完之后中断还是关着 */
    sim_irq_enabled = 0u;
    (void)memcpy(&frame[1], values1, 4u);
    stim_frame(frame, 8u);
    stim_event(0u);
    CHECK_EQ(sim_irq_enabled, 0u);
    sim_irq_enabled = 1u;
    check_values(values1, 4u);

    /* 事件之间连发两帧，后一帧覆盖前一帧 */
    (void)memcpy(&frame[1], values1, 4u);
    stim_frame(frame, 8u);
    (void)memcpy(&frame[1], values3, 4u);
    stim_frame(frame, 8u);
    stim_event(0u);
    check_values(values3, 4u);

#if STIM_WRITES_ON_EVENT
    CHECK_EQ(mxcp_daq_stats().stim_overwritten, 1u);
#else
    CHECK_EQ(mxcp_daq_stats().stim_overwritten, 0u);
#endif

    /* 编号不是运行中的激励 ODT：当命令处理。0x05 不是命令，回 ERR_CMD_UNKNOWN，存储器不变 */
    frame[0] = 0x05u;
    frame[1] = 0x99u;
    stim_frame(frame, 8u);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(sim_tx[0].data[0], MXCP_PID_ERR);
    CHECK_EQ(sim_tx[0].data[1], MXCP_ERR_CMD_UNKNOWN);
    check_values(values3, 4u);
    stim_event(0u);
    check_values(values3, 4u);

    /* 长度不够一个 ODT 的数据：也当命令处理 */
    frame[0] = 0x00u;
    frame[1] = 0x77u;
    frame[2] = 0x77u;
    stim_frame(frame, 3u);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(sim_tx[0].data[0], MXCP_PID_ERR);
    check_values(values3, 4u);

    /* 停止列表后不再接收，没等到事件的激励数据作废 */
    (void)memcpy(&frame[1], values4, 4u);
    (void)memset(&frame[5], 0, 3u);
    stim_frame(frame, 8u);
    CHECK_EQ(sim_tx_count, 0u);
#if !STIM_WRITES_ON_EVENT
    check_values(values4, 4u);
#endif
    sim_daq_stop(0u);
    stim_frame(frame, 8u);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(sim_tx[0].data[0], MXCP_PID_ERR);
#if STIM_WRITES_ON_EVENT
    check_values(values3, 4u);
    /* 重新启动后也不会把作废的数据写进去 */
    sim_daq_start(0u, 0u);
    stim_event(0u);
    check_values(values3, 4u);
    sim_daq_stop(0u);
#endif

    /* 带时间戳的激励列表：编号后面的时间戳位置跳过，不写 */
    (void)memset(&sim_ram[64], 0x55, 8u);
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, SIM_RAM_BASE + 64u);
    sim_set_daq_mode(0u, (uint8_t)(MXCP_DAQ_DIRECTION_STIM | MXCP_DAQ_TIMESTAMP), 0u, 1u);
    sim_daq_start(0u, 0u);
    frame[0] = 0x00u;
    frame[1] = 0x01u;
    frame[2] = 0x02u;
    frame[3] = 0x03u;
    frame[4] = 0x04u; /* 时间戳 */
    frame[5] = 0x7Au;
    frame[6] = 0x7Bu;
    stim_frame(frame, 7u);
    CHECK_EQ(sim_tx_count, 0u);
    stim_event(0u);
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(sim_ram[64], 0x7Au);
    CHECK_EQ(sim_ram[65], 0x7Bu);
    /* 数据不够时间戳加元素：当命令处理 */
    stim_frame(frame, 6u);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(sim_tx[0].data[0], MXCP_PID_ERR);
    sim_daq_stop(0u);

    /* 一个列表多个 ODT：各自暂存，一次事件一起写入 */
    (void)memset(&sim_ram[64], 0x55, 8u);
    setup_stim_list(2u, 2u, 0u, 1u);
    frame[0] = 0x00u;
    frame[1] = 0x11u;
    frame[2] = 0x22u;
    stim_frame(frame, 8u);
    frame[0] = 0x01u;
    frame[1] = 0x33u;
    frame[2] = 0x44u;
    stim_frame(frame, 8u);
    CHECK_EQ(sim_tx_count, 0u);
    stim_event(0u);
    CHECK_EQ(sim_ram[64], 0x11u);
    CHECK_EQ(sim_ram[65], 0x22u);
    CHECK_EQ(sim_ram[66], 0x33u);
    CHECK_EQ(sim_ram[67], 0x44u);
    sim_daq_stop(0u);

    /* 分频 3：每 3 次事件才写入一次 */
    (void)memset(&sim_ram[64], 0x55, 8u);
    setup_stim_list(1u, 4u, 0u, 3u);
    frame[0] = 0x00u;
    (void)memcpy(&frame[1], values1, 4u);
    (void)memset(&frame[5], 0, 3u);
    stim_frame(frame, 8u);
#if STIM_WRITES_ON_EVENT
    stim_event(0u);
    stim_event(0u);
    check_values(untouched, 4u);
#endif
    stim_event(0u);
    check_values(values1, 4u);
    sim_daq_stop(0u);

#if MXCP_STIM_QUEUE > 0 && ((MXCP_STIM_QUEUE + 1) <= MXCP_DAQ_MAX_ODTS)
    /* 暂存区用完：多出来的激励帧被丢弃，不写 */
    (void)memset(&sim_ram[64], 0x55, 16u);
    setup_stim_list((uint8_t)(MXCP_STIM_QUEUE + 1u), 1u, 0u, 1u);
    for (status = 0u; status <= MXCP_STIM_QUEUE; status++) {
        frame[0] = status;
        frame[1] = (uint8_t)(0x20u + status);
        stim_frame(frame, 8u);
        CHECK_EQ(sim_tx_count, 0u);
    }
    stim_event(0u);
    for (status = 0u; status < MXCP_STIM_QUEUE; status++) {
        CHECK_EQ(sim_ram[64u + status], (uint8_t)(0x20u + status));
    }
    CHECK_EQ(sim_ram[64u + MXCP_STIM_QUEUE], 0x55u);

    CHECK_EQ(mxcp_daq_stats().stim_dropped, 1u);
    /* 事件之后暂存区空出来，可以再用 */
    frame[0] = (uint8_t)MXCP_STIM_QUEUE;
    frame[1] = 0x77u;
    stim_frame(frame, 8u);
    stim_event(0u);
    CHECK_EQ(sim_ram[64u + MXCP_STIM_QUEUE], 0x77u);
    sim_daq_stop(0u);
#endif

    /* 一个 ODT 的两个元素共用一条写回路径。第二个地址只读。 */
    sim_alloc_lists(1u, 1u, 2u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, SIM_RAM_BASE + 100u);
    sim_write_daq(2u, SIM_FLASH_BASE);
    sim_set_daq_mode(0u, MXCP_DAQ_DIRECTION_STIM, 0u, 1u);
    sim_daq_start(0u, 0u);
    frame[0] = 0u;
    (void)memcpy(&frame[1], values1, 4u);
    stim_frame(frame, 5u);
    stim_event(0u);
    CHECK_MEM(&sim_ram[100], values1, 2u);
    CHECK_EQ(mxcp_daq_stats().stim_write_errors, 1u);
    sim_daq_stop(0u);

    /* 断开连接后激励列表停掉，数据作废 */
    frame[0] = 0x00u;
    frame[1] = 0x88u;
    setup_stim_list(1u, 1u, 0u, 1u);
    sim_ram[64] = 0x55u;
    stim_frame(frame, 8u);
    CHECK_EQ(sim_tx_count, 0u);
#if !STIM_WRITES_ON_EVENT
    sim_ram[64] = 0x55u;
#endif
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    stim_frame(frame, 8u);
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(sim_ram[64], 0x55u);
    CHECK_EQ(mxcp_daq_stats().stim_write_errors, 1u);
    sim_init(0u);
    CHECK_EQ(mxcp_daq_stats().stim_write_errors, 0u);
}
#elif MXCP_ENABLE_DAQ
void test_stim(void)
{
    /* 激励功能被裁掉：激励方向不可用 */
    sim_init(0u);
    sim_connect();
    sim_unlock(MXCP_RES_DAQ);
    sim_alloc_lists(1u, 1u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8(MXCP_DAQ_DIRECTION_STIM);
    CMD_U16(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
}
#else
void test_stim(void)
{
}
#endif
