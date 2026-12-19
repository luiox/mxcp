/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 测量（DAQ）测试：动态分配的顺序和错误码、事件采样、时间戳、分频、丢帧指示、发送队列、
 * 启停方式、编号分配、各种配置错误。
 */
#include "sim.h"
#include "test_util.h"

#if MXCP_ENABLE_DAQ

/* 选中一个列表：START_STOP_DAQ_LIST 的 MODE = 2 */
static void select_list(uint16_t daq, uint8_t first_pid)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(MXCP_DAQ_SELECT);
    CMD_U16(daq);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(first_pid);
    EXPECT_REPLY();
}

static void synch(uint8_t mode)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_SYNCH);
    CMD_U8(mode);
    EXPECT_OK();
}

static void get_list_info_err(uint16_t daq, uint8_t err)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_LIST_INFO);
    CMD_U8(0u);
    CMD_U16(daq);
    EXPECT_ERR(err);
}

void test_daq(void)
{
    uint8_t props;
    uint8_t status;
    uint8_t i;
    uint16_t max_odt = MXCP_DAQ_MAX_ODTS;
    uint16_t max_entries = MXCP_DAQ_MAX_ENTRIES;
    const uint32_t a = SIM_RAM_BASE + 0u; /* 4 字节 */
    const uint32_t b = SIM_RAM_BASE + 4u; /* 2 字节 */
    const uint32_t c = SIM_RAM_BASE + 8u; /* 2 字节 */

    sim_init(0u);
    for (i = 0u; i < 64u; i++) {
        sim_ram[i] = (uint8_t)(0x11u * (i + 1u));
    }
    sim_connect();

    /* DAQ 资源锁着 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_FREE_DAQ);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    sim_unlock(MXCP_RES_DAQ);

    /* 处理器信息 */
    props = (uint8_t)(MXCP_DAQ_PROP_CONFIG_TYPE | MXCP_DAQ_PROP_PRESCALER);
#if MXCP_DAQ_TIMESTAMP_SIZE > 0
    props |= MXCP_DAQ_PROP_TIMESTAMP;
#endif
#if MXCP_ENABLE_DAQ_PID_OFF
    props |= MXCP_DAQ_PROP_PID_OFF;
#endif
#if MXCP_DAQ_OVERLOAD_PID
    props |= MXCP_DAQ_PROP_OVERLOAD_PID;
#endif
    if (max_odt > 255u) {
        max_odt = 255u;
    }
    if (max_entries > 255u) {
        max_entries = 255u;
    }
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_PROCESSOR_INFO);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(props);
    EXP_U16(MXCP_DAQ_MAX_LISTS);
    EXP_U16(2u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXPECT_REPLY();

    /* 分辨率信息 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_RESOLUTION_INFO);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(1u);
    EXP_U8(MXCP_DAQ_MAX_ENTRY_SIZE);
    EXP_U8(1u);
    EXP_U8(MXCP_DAQ_MAX_ENTRY_SIZE);
    EXP_U8((uint8_t)((MXCP_DAQ_TIMESTAMP_UNIT << MXCP_TS_MODE_UNIT_SHIFT) | MXCP_DAQ_TIMESTAMP_SIZE));
    EXP_U16(MXCP_DAQ_TIMESTAMP_TICKS);
    EXPECT_REPLY();

    /* 分配顺序 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    get_list_info_err(0u, MXCP_ERR_OUT_OF_RANGE);

    /* ALLOC_DAQ */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_DAQ);
    CMD_U8(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_DAQ);
    CMD_U8(0u);
    CMD_U16(200u);
    EXPECT_ERR(MXCP_ERR_MEMORY_OVERFLOW);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_FREE_DAQ);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_DAQ);
    CMD_U8(0u);
    CMD_U16(2u);
    EXPECT_OK();
    /* 重复 ALLOC_DAQ 要先 FREE_DAQ */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_DAQ);
    CMD_U8(0u);
    CMD_U16(1u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);

    /* 列表信息：两个方向都支持，ODT 和元素按池子里剩余的数量报 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_LIST_INFO);
    CMD_U8(0u);
    CMD_U16(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
#if MXCP_ENABLE_STIM
    EXP_U8((uint8_t)(MXCP_DAQ_LIST_DIR_DAQ | MXCP_DAQ_LIST_DIR_STIM));
#else
    EXP_U8(MXCP_DAQ_LIST_DIR_DAQ);
#endif
    EXP_U8((uint8_t)max_odt);
    EXP_U8((uint8_t)max_entries);
    EXP_U16(0u);
    EXPECT_REPLY();
    get_list_info_err(2u, MXCP_ERR_OUT_OF_RANGE);

    /* ALLOC_ODT */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(2u);
    EXPECT_OK();
    /* 同一个列表分两次 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT);
    CMD_U8(0u);
    CMD_U16(1u);
    CMD_U8(1u);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT);
    CMD_U8(0u);
    CMD_U16(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT);
    CMD_U8(0u);
    CMD_U16(7u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* ALLOC_ODT_ENTRY */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(0u);
    CMD_U8(2u);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(1u);
    EXPECT_OK();
    /* 元素池不够 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(1u);
    CMD_U8(0u);
    CMD_U8(253u);
    EXPECT_ERR(MXCP_ERR_MEMORY_OVERFLOW);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(1u);
    CMD_U8(0u);
    CMD_U8(2u);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(2u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* SET_DAQ_PTR 和 WRITE_DAQ：指针写完一个元素后自动后移，到 ODT 末尾跳到下一个 ODT */
    sim_set_daq_ptr(0u, 0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_PTR);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(2u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_PTR);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_PTR);
    CMD_U8(0u);
    CMD_U16(5u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    sim_write_daq(4u, a);
    sim_write_daq(2u, b);
    sim_write_daq(2u, c);
    /* 列表 0 的元素写完了，指针失效 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_READ_DAQ);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ);
    CMD_U8(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    CMD_U32(a);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    /* 长度不合法 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(a);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ);
    CMD_U8(0u);
    CMD_U8((uint8_t)(MXCP_DAQ_MAX_ENTRY_SIZE + 1u));
    CMD_U8(0u);
    CMD_U32(a);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    /* READ_DAQ */
    sim_set_daq_ptr(0u, 1u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_READ_DAQ);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(2u);
    EXP_U8(0u);
    EXP_U32(c);
    EXPECT_REPLY();

    /* WRITE_DAQ_MULTIPLE：经典 CAN 一帧放不下一个元素 */
    if (sim_max_cto() < 10u) {
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_WRITE_DAQ_MULTIPLE);
        CMD_U8(1u);
        EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    }

    /* SET_DAQ_LIST_MODE 和 GET_DAQ_LIST_MODE */
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_LIST_MODE);
    CMD_U8(0u);
    CMD_U16(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U16(0u);
    EXP_U8(1u);
    EXP_U8(0u);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U16(9u);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(2u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    /* SELECTED 位不能由上位机设 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8(MXCP_DAQ_SELECTED);
    CMD_U16(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    sim_set_daq_mode(1u, 0u, 1u, 5u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_LIST_MODE);
    CMD_U8(0u);
    CMD_U16(1u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U16(1u);
    EXP_U8(5u);
    EXP_U8(0u);
    EXPECT_REPLY();

    /* 元素还没写就启动 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(MXCP_DAQ_START);
    CMD_U16(1u);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    CHECK_EQ(mxcp_is_daq_running(), 0u);

    /* 启动：回复第一个编号，连接状态里有 DAQ 在运行 */
    sim_daq_start(0u, 0u);
    CHECK_EQ(mxcp_is_daq_running(), 1u);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, (uint8_t)MXCP_SS_DAQ_RUNNING);
    /* 已在运行的列表再启动一次只回编号 */
    sim_daq_start(0u, 0u);
    /* 模式值不合法、列表不存在 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(3u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(MXCP_DAQ_START);
    CMD_U16(9u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* 事件触发：一个 ODT 一帧，帧首字节是 ODT 的绝对编号 */
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 2u);
    EXP_BEGIN();
    EXP_U8(0x00u);
    EXP_BYTES(&sim_ram[0], 6u);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
    EXP_BEGIN();
    EXP_U8(0x01u);
    EXP_BYTES(&sim_ram[8], 2u);
    EXPECT_FRAME(1u, SIM_SLAVE_ID);
    /* 别的事件通道上没有这个列表 */
    sim_tx_count = 0u;
    mxcp_event(1u);
    CHECK_EQ(sim_tx_count, 0u);

    /* 运行中不能改配置 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_FREE_DAQ);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_DAQ);
    CMD_U8(0u);
    CMD_U16(1u);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_ODT);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_PTR);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ);
    CMD_U8(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    CMD_U32(a);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CLEAR_DAQ_LIST);
    CMD_U8(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_CLEAR_DAQ_REQ);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);

    /* 停止：不再有测量帧 */
    sim_daq_stop(0u);
    CHECK_EQ(mxcp_is_daq_running(), 0u);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, 0u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 0u);

    /* 时间戳占第一个 ODT 的 PID 后面：编号加时间戳加 4 字节元素是 9 字节，经典 CAN 一帧放不下 */
    sim_alloc_lists(1u, 2u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(4u, SIM_RAM_BASE + 16u);
    sim_write_daq(4u, SIM_RAM_BASE + 32u);
    sim_set_daq_mode(0u, MXCP_DAQ_TIMESTAMP, 0u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(MXCP_DAQ_START);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    /* 不带时间戳就放得下 */
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_daq_stop(0u);

    /* 换成放得下的元素 */
    sim_alloc_lists(1u, 2u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, SIM_RAM_BASE + 16u);
    sim_write_daq(2u, SIM_RAM_BASE + 32u);
    sim_set_daq_mode(0u, MXCP_DAQ_TIMESTAMP, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_time = 0x11223344u;
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 2u);
    EXP_BEGIN();
    EXP_U8(0x00u);
    EXP_U32(0x11223344u);
    EXP_BYTES(&sim_ram[16], 2u);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
    /* 第二个 ODT 没有时间戳 */
    EXP_BEGIN();
    EXP_U8(0x01u);
    EXP_BYTES(&sim_ram[32], 2u);
    EXPECT_FRAME(1u, SIM_SLAVE_ID);

    /* 分频 3：三触发一采样 */
    sim_daq_stop(0u);
    sim_set_daq_mode(0u, 0u, 0u, 3u);
    sim_daq_start(0u, 0u);
    mxcp_event(0u);
    mxcp_event(0u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 2u);

    /* 发送忙：先进队列，队列满了丢帧，下一帧的编号最高位置 1 */
    sim_daq_stop(0u);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_tx_busy = 0xFFu;
#if MXCP_DAQ_TX_QUEUE > 0
    for (i = 0u; i < (uint8_t)(MXCP_DAQ_TX_QUEUE / 2u); i++) {
        mxcp_event(0u);
    }
#endif
    mxcp_event(0u); /* 这次的两帧都发不出去，队列也满了 */
    sim_tx_busy = 0u;
    sim_tx_count = 0u;
    mxcp_main_function();
    CHECK_EQ(sim_tx_count, (uint8_t)MXCP_DAQ_TX_QUEUE);
    CHECK_EQ(mxcp_daq_stats().daq_tx_dropped, 2u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 2u);
    EXP_BEGIN();
    EXP_U8(MXCP_DAQ_OVERLOAD_PID ? 0x80u : 0u);
    EXP_BYTES(&sim_ram[16], 2u);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
    /* 第二个 ODT 不带丢帧标志：丢帧标志只加在这个列表下一个 ODT 的编号上，并且只带一次 */
    EXP_BEGIN();
    EXP_U8(0x01u);
    EXP_BYTES(&sim_ram[32], 2u);
    EXPECT_FRAME(1u, SIM_SLAVE_ID);
    /* 丢帧标志只带一次 */
    sim_tx_count = 0u;
    mxcp_event(0u);
    EXP_BEGIN();
    EXP_U8(0x00u);
    EXP_BYTES(&sim_ram[16], 2u);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);

#if MXCP_DAQ_TX_QUEUE > 0
    /*
     * 中断已经关着时调用（相当于从中断里调用）：事件采样时发送忙，两帧进队列；
     * 调用结束中断还是关着的，不会把中断打开。
     */
    sim_tx_busy = 0xFFu;
    sim_irq_enabled = 0u;
    sim_tx_count = 0u;
    mxcp_event(0u);
    mxcp_main_function();
    CHECK_EQ(sim_irq_enabled, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    sim_tx_busy = 0u;
    sim_irq_enabled = 1u;
    mxcp_main_function();
    CHECK_EQ(sim_irq_enabled, 1u);
    CHECK_EQ(sim_tx_count, 2u);
    sim_tx_count = 0u;
#endif

    /* START_STOP_SYNCH：选中、一起启动、一起停止 */
    synch(MXCP_SYNCH_STOP_ALL);
    CHECK_EQ(mxcp_is_daq_running(), 0u);
    select_list(0u, 0u);
    CHECK_EQ(mxcp_is_daq_running(), 0u);
    synch(MXCP_SYNCH_START_SELECTED);
    CHECK_EQ(mxcp_is_daq_running(), 1u);
    /* 选中的位启动后清掉，再发停止选中就不起作用 */
    synch(MXCP_SYNCH_STOP_SELECTED);
    CHECK_EQ(mxcp_is_daq_running(), 1u);
    select_list(0u, 0u);
    synch(MXCP_SYNCH_STOP_SELECTED);
    CHECK_EQ(mxcp_is_daq_running(), 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_SYNCH);
    CMD_U8(3u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);

    /* 两个列表的编号不重复，停止后编号还回去 */
    sim_alloc_lists(2u, 2u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, SIM_RAM_BASE + 16u);
    sim_write_daq(2u, SIM_RAM_BASE + 20u);
    sim_set_daq_ptr(1u, 0u, 0u);
    sim_write_daq(2u, SIM_RAM_BASE + 24u);
    sim_write_daq(2u, SIM_RAM_BASE + 28u);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_set_daq_mode(1u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_daq_start(1u, 2u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 4u);
    for (i = 0u; i < 4u; i++) {
        CHECK_EQ(sim_tx[i].data[0], i);
    }
#if MXCP_DAQ_TX_QUEUE >= 4
    /* 驱动只忙一次时，后续 ODT 不能越过已经排队的第一帧。 */
    sim_tx_count = 0u;
    sim_tx_busy = 1u;
    mxcp_event(0u);
    mxcp_main_function();
    CHECK_EQ(sim_tx_count, 4u);
    for (i = 0u; i < 4u; i++) {
        CHECK_EQ(sim_tx[i].data[0], i);
    }
    /* 停止单个列表时只丢弃该列表的旧帧，保留其他列表的发送顺序。 */
    sim_tx_busy = 0xFFu;
    mxcp_event(0u);
    sim_tx_busy = 0u;
#endif
    /* 停止后编号还回去，再启动拿到的是最小的空闲编号 */
    sim_daq_stop(0u);
#if MXCP_DAQ_TX_QUEUE >= 4
    sim_tx_count = 0u;
    mxcp_main_function();
    CHECK_EQ(sim_tx_count, 2u);
    CHECK_EQ(sim_tx[0].data[0], 2u);
    CHECK_EQ(sim_tx[1].data[0], 3u);
#endif
    sim_daq_start(1u, 2u); /* 列表 1 没停过，编号不变 */
    sim_daq_stop(1u);
    sim_daq_start(0u, 0u);
    sim_daq_stop(0u);
    sim_daq_start(1u, 0u);
    synch(MXCP_SYNCH_STOP_ALL);
    /* 没有任何配置时不能同步启动 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_FREE_DAQ);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_SYNCH);
    CMD_U8(MXCP_SYNCH_START_SELECTED);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);

    /* 同一个 ODT 的元素加起来一帧装不下 */
    sim_alloc_lists(1u, 1u, 2u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(4u, a);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ);
    CMD_U8(0u);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U32(b);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    /* 同一个位置重写时按覆盖后的长度算，不会重复累加 */
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(4u, a);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, a);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 1u);
    sim_daq_stop(0u);

    /* CLEAR_DAQ_LIST：清掉元素内容和模式 */
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, a);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CLEAR_DAQ_LIST);
    CMD_U8(0u);
    CMD_U16(0u);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(MXCP_DAQ_START);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CLEAR_DAQ_LIST);
    CMD_U8(0u);
    CMD_U16(9u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* SET_REQUEST 的 CLEAR_DAQ 清空整个动态配置 */
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, a);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_CLEAR_DAQ_REQ);
    EXPECT_OK();
    get_list_info_err(0u, MXCP_ERR_OUT_OF_RANGE);
    CHECK_EQ(sim_requests, 0u);

    /* 事件通道信息，名字放到传输地址 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_EVENT_INFO);
    CMD_U8(0u);
    CMD_U16(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
#if MXCP_ENABLE_STIM
    EXP_U8((uint8_t)(MXCP_DAQ_EVENT_DAQ | MXCP_DAQ_EVENT_STIM));
#else
    EXP_U8(MXCP_DAQ_EVENT_DAQ);
#endif
    EXP_U8(4u);
    EXP_U8(3u);
    EXP_U8(1u);
    EXP_U8(MXCP_TIME_UNIT_1MS);
    EXP_U8(1u);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(3u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES("1ms", 3u);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_EVENT_INFO);
    CMD_U8(0u);
    CMD_U16(9u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* 时间 */
    sim_time = 0xAABBCCDDu;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_CLOCK);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U32(0xAABBCCDDu);
    EXPECT_REPLY();

#if MXCP_ENABLE_DAQ_PID_OFF
    /* 不带编号的测量帧 */
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(6u, SIM_RAM_BASE + 40u);
    sim_set_daq_mode(0u, MXCP_DAQ_PID_OFF, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 1u);
    EXP_BEGIN();
    EXP_BYTES(&sim_ram[40], 6u);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
#else
    sim_alloc_lists(1u, 1u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8(MXCP_DAQ_PID_OFF);
    CMD_U16(0u);
    CMD_U16(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, a);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
#endif

    /* 读取失败仍补零，不能把失败样本误判成一次成功的零值采样。 */
    sim_daq_stop(0u);
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(2u, SIM_RAM_BASE + SIM_RAM_SIZE - 1u);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(mxcp_daq_stats().daq_read_errors, 1u);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(sim_tx[0].data[1], 0u);
    CHECK_EQ(sim_tx[0].data[2], 0u);

    /* 断开连接停止测量，配置清空 */
    CHECK_EQ(mxcp_is_daq_running(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    CHECK_EQ(mxcp_is_daq_running(), 0u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 0u);
    sim_connect();
    get_list_info_err(0u, MXCP_ERR_OUT_OF_RANGE);
}
#else
void test_daq(void)
{
    /* 测量功能被裁掉：相关命令都不认识 */
    sim_init(0u);
    sim_connect();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_PROCESSOR_INFO);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_FREE_DAQ);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 0u);
}
#endif
