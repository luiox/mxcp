/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * CAN / CAN FD 传输层测试：帧补齐、CAN FD 长度、回复长度上限、测量帧的发送 ID、传输层专用命令。
 */
#include "sim.h"
#include "test_util.h"

/* 直接送一帧给传输层，不经过命令缓冲区 */
static void can_rx(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd)
{
    uint8_t irq = sim_irq_enabled;
    sim_tx_count = 0u;
    mxcp_can_rx(id, data, len, is_fd);
    CHECK_EQ(sim_irq_enabled, irq);
}

static void set_mta(uint32_t addr)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_MTA);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(addr);
    EXPECT_OK();
}

/* GET_SLAVE_ID。id_bytes 是命令里要求的 ID 字节数 */
static void get_slave_id(uint8_t id_bytes, uint32_t id)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_TRANSPORT_LAYER);
    CMD_U8(MXCP_TL_CAN_GET_SLAVE_ID);
    CMD_BYTES("XCP", 3u);
    CMD_U8(id_bytes);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES("XCP", 3u);
    if (id_bytes == 2u) {
        EXP_U16(id);
    } else {
        EXP_U32(id);
    }
    EXPECT_REPLY();
}

static void get_daq_id(uint16_t list, uint8_t err, uint32_t fixed)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_TRANSPORT_LAYER);
    CMD_U8(MXCP_TL_CAN_GET_DAQ_ID);
    CMD_U16(list);
    if (err == 0u) {
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U32(fixed);
        EXPECT_REPLY();
    } else {
        EXPECT_ERR(err);
    }
}

static void set_daq_id(uint16_t list, uint32_t id, uint8_t err)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_TRANSPORT_LAYER);
    CMD_U8(MXCP_TL_CAN_SET_DAQ_ID);
    CMD_U16(list);
    CMD_U32(id);
    if (err == 0u) {
        EXPECT_OK();
    } else {
        EXPECT_ERR(err);
    }
}

/*
 * USER 命令，带 n 字节数据，数据是 0 到 n-1。应用回调把子命令码后面的字节原样带回，
 * 命令包不足 8 字节时模拟上位机补的 0 也会被带回来
 */
static void user_cmd(uint8_t n)
{
    uint8_t data[62];
    uint8_t echo = (n < 6u) ? 6u : n; /* 带回来的字节数 */
    uint8_t i;
    for (i = 0u; i < n; i++) {
        data[i] = i;
    }
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_USER);
    CMD_U8(0x42u);
    CMD_BYTES(data, n);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0x42u);
    EXP_BYTES(data, n);
    for (i = n; i < echo; i++) {
        EXP_U8(0u);
    }
    EXPECT_REPLY();
    CHECK_EQ(sim_tx[0].len, sim_padded_len((uint8_t)(2u + echo)));
}

/* SHORT_UPLOAD：从 RAM 地址 addr 读 n 字节 */
static void short_upload(uint8_t n, uint32_t addr, uint8_t err)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(n);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(addr);
    if (err == 0u) {
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_BYTES(&sim_ram[addr - SIM_RAM_BASE], n);
        EXPECT_REPLY();
    } else {
        EXPECT_ERR(err);
    }
}

void test_can(void)
{
    static const uint8_t connect_cmd[8] = {MXCP_CMD_CONNECT, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    uint8_t data[64];
    uint8_t i;

    for (i = 0u; i < 64u; i++) {
        data[i] = (uint8_t)(i + 1u);
    }

    /* 经典 CAN，补齐到 8 字节 */
    sim_init(0u);

    /* 传输层专用命令不要求先连接 */
    get_slave_id(2u, SIM_SLAVE_ID);
    CHECK_EQ(sim_tx[0].len, 8u);
    CHECK_EQ(sim_tx[0].data[6], 0xCCu);
    CHECK_EQ(sim_tx[0].data[7], 0xCCu);
    CHECK_EQ(sim_tx[0].is_fd, 0u);
    CHECK_EQ(sim_tx[0].is_extended, 0u);
    get_slave_id(4u, SIM_SLAVE_ID);
    CHECK_EQ(sim_tx[0].len, 8u); /* 回复正好 8 字节，没有补齐 */
    CHECK_EQ(mxcp_get_u32(&sim_tx[0].data[4]), SIM_SLAVE_ID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_TRANSPORT_LAYER);
    CMD_U8(MXCP_TL_CAN_GET_SLAVE_ID);
    CMD_BYTES("XCQ", 3u);
    CMD_U8(2u);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_TRANSPORT_LAYER);
    CMD_U8(MXCP_TL_CAN_GET_SLAVE_ID);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    get_daq_id(0u, 0u, 0u);
    CHECK_EQ(sim_tx[0].len, 8u);
    get_daq_id((uint16_t)MXCP_DAQ_MAX_LISTS, MXCP_ERR_OUT_OF_RANGE, 0u);
    set_daq_id(0u, 0x640u, 0u);
    set_daq_id((uint16_t)MXCP_DAQ_MAX_LISTS, 0x640u, MXCP_ERR_OUT_OF_RANGE);
    /* 经典 CAN 的命令包总是 8 字节，SET_DAQ_ID 不带 ID 时上位机补的 0 就被当成 ID 0 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_TRANSPORT_LAYER);
    CMD_U8(0x00u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    /* 改过发送 ID 不影响 GET_DAQ_ID 的回答，它只回答 ID 是不是固定的 */
    get_daq_id(0u, 0u, 0u);
    CHECK_EQ(mxcp_is_connected(), 0u);

    /* 别的 ID 的帧、空帧都被忽略 */
    can_rx(0x7E3u, connect_cmd, 8u, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(mxcp_is_connected(), 0u);
    can_rx(SIM_MASTER_ID, NULL, 0u, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    sim_connect();
#if MXCP_ENABLE_DAQ
    sim_unlock(MXCP_RES_DAQ);
#endif
    can_rx(0x7E3u, connect_cmd, 8u, 0u);
    CHECK_EQ(sim_tx_count, 0u);

    /* 经典 CAN 下一帧回复最多带 7 个数据字节 */
    (void)memcpy(sim_ram, data, 16u);
    set_mta(SIM_RAM_BASE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(7u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES(data, 7u);
    EXPECT_REPLY();
    CHECK_EQ(sim_tx[0].len, 8u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(8u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    short_upload(7u, SIM_RAM_BASE, 0u);
    short_upload(8u, SIM_RAM_BASE, MXCP_ERR_OUT_OF_RANGE);
    /* 传输地址在上传了 7 字节之后 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(2u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES(&data[7], 2u);
    EXPECT_REPLY();
#if MXCP_ENABLE_DAQ
    /* WRITE_DAQ_MULTIPLE 一个元素要 10 字节，经典 CAN 一帧装不下 */
    sim_alloc_lists(1u, 1u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ_MULTIPLE);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    /* 0 个元素是空操作 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ_MULTIPLE);
    CMD_U8(0u);
    EXPECT_OK();
#endif

    /* 扩展帧：只是发给驱动时带上标志 */
    sim_extended = 1u;
    sim_config(0u, 1u, 0u, 0u);
    sim_connect();
    CHECK_EQ(sim_tx[0].is_extended, 1u);
    get_slave_id(2u, SIM_SLAVE_ID);
    CHECK_EQ(sim_tx[0].is_extended, 1u);
    sim_extended = 0u;

    /* 测量帧的发送 ID 固定 */
    sim_config(0u, 1u, 1u, 0u);
    get_daq_id(0u, 0u, 1u);
    set_daq_id(0u, 0x640u, MXCP_ERR_WRITE_PROTECTED);

    /* 不补齐：回复多长就发多长 */
    sim_config(0u, 0u, 0u, 0u);
    CHECK_EQ(sim_padding(), 0u);
    sim_connect();
    sim_read_status(NULL, NULL);
    CHECK_EQ(sim_tx[0].len, 6u);
    CMD_BEGIN();
    CMD_U8(0x05u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CHECK_EQ(sim_tx[0].len, 2u);
    {
        uint8_t optional = 0u;
#if MXCP_ENABLE_MASTER_BLOCK_MODE
        optional = MXCP_CMO_MASTER_BLOCK_MODE;
#endif
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_COMM_MODE_INFO);
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U8(0u);
        EXP_U8(optional);
        EXP_U8(0u);
        EXP_U8((optional & MXCP_CMO_MASTER_BLOCK_MODE) != 0u ? 255u : 0u); /* MAX_BS */
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U8((uint8_t)((MXCP_VERSION_MAJOR << 4) | MXCP_VERSION_MINOR));
        EXPECT_REPLY();
        CHECK_EQ(sim_tx[0].len, 8u);
    }
    sim_tx_count = 0u;
    mxcp_send_service_request(MXCP_SERV_TEXT, (const uint8_t *)"abc", 3u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_SERV);
    EXP_U8(MXCP_SERV_TEXT);
    EXP_BYTES("abc", 3u);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
    CHECK_EQ(sim_tx[0].len, 5u);
    sim_tx_count = 0u;
    mxcp_send_event(MXCP_EV_SLEEP, NULL, 0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_SLEEP);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
    CHECK_EQ(sim_tx[0].len, 2u);

#if MXCP_ENABLE_DAQ
    /* SET_DAQ_ID 改过的列表用新 ID 发测量帧，别的列表还是用 slave_id */
    sim_config(0u, 1u, 0u, 0u);
    sim_connect();
    sim_alloc_lists(2u, 2u, 1u);
    for (i = 0u; i < 4u; i++) {
        sim_set_daq_ptr((uint16_t)(i / 2u), (uint8_t)(i % 2u), 0u);
        sim_write_daq(2u, SIM_RAM_BASE + 8u + ((uint32_t)i * 16u));
        sim_ram[8u + (i * 16u)] = (uint8_t)(0x10u + i);
        sim_ram[9u + (i * 16u)] = (uint8_t)(0x20u + i);
    }
    set_daq_id(0u, 0x640u, 0u);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_set_daq_mode(1u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_daq_start(1u, 2u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 4u);
    for (i = 0u; i < 4u; i++) {
        EXP_BEGIN();
        EXP_U8(i);
        EXP_U8(0x10u + i);
        EXP_U8(0x20u + i);
        EXPECT_FRAME(i, (i < 2u) ? 0x640u : SIM_SLAVE_ID);
    }
#if MXCP_DAQ_TX_QUEUE > 0
    /* 发送一直忙时四帧都进了队列，发的时候还是用各自列表的 ID */
    sim_tx_busy = 0xFFu;
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 0u);
    sim_tx_busy = 0u;
    sim_tx_count = 0u;
    mxcp_main_function();
    CHECK_EQ(sim_tx_count, 4u);
    for (i = 0u; i < 4u; i++) {
        CHECK_EQ(sim_tx[i].id, (i < 2u) ? 0x640u : SIM_SLAVE_ID);
        CHECK_EQ(sim_tx[i].data[0], i);
    }
#endif
#endif

    /* CAN FD：最大 64 字节，补齐到下一个合法长度 */
    sim_init(1u);
    sim_connect();
    CHECK_EQ(sim_tx[0].len, 8u);
    CHECK_EQ(sim_tx[0].is_fd, 1u);
    sim_read_status(NULL, NULL);
    CHECK_EQ(sim_tx[0].len, 8u);
    CMD_BEGIN();
    CMD_U8(0x05u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CHECK_EQ(sim_tx[0].len, 8u);
    CHECK_EQ(sim_tx[0].data[2], 0xCCu);
#if MXCP_ENABLE_DAQ
    sim_unlock(MXCP_RES_DAQ);
#endif
#if MXCP_ENABLE_USER_CMD
    user_cmd(5u);
    CHECK_EQ(sim_tx[0].len, 8u);
    user_cmd(7u);
    CHECK_EQ(sim_tx[0].len, 12u);
    user_cmd(20u);
    CHECK_EQ(sim_tx[0].len, 24u);
    CHECK_EQ(sim_tx[0].data[22], 0xCCu);
    CHECK_EQ(sim_tx[0].data[23], 0xCCu);
    user_cmd(46u);
    CHECK_EQ(sim_tx[0].len, 48u);
    user_cmd(62u);
    CHECK_EQ(sim_tx[0].len, 64u);
#endif
#if MXCP_ENABLE_PGM
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PGM_PROCESSOR_INFO);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8((uint8_t)(MXCP_PGM_PROP_ABSOLUTE | MXCP_PGM_PROP_FUNCTIONAL));
    EXP_U8(2u);
    EXPECT_REPLY();
    CHECK_EQ(sim_tx[0].len, 8u);
#endif

    (void)memcpy(sim_ram, data, 64u);
    set_mta(SIM_RAM_BASE);
    short_upload(63u, SIM_RAM_BASE, 0u);
    CHECK_EQ(sim_tx[0].len, 64u);
    short_upload(64u, SIM_RAM_BASE, MXCP_ERR_OUT_OF_RANGE);
    set_mta(SIM_RAM_BASE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(63u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES(data, 63u);
    EXPECT_REPLY();
    CHECK_EQ(sim_tx[0].len, 64u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(64u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(0u);
    EXPECT_OK();
    CHECK_EQ(sim_tx[0].len, 8u);
    /* SHORT_DOWNLOAD：[ED][N][保留][地址扩展][地址 4][数据]，一帧 64 字节时数据最多 56 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_DOWNLOAD);
    CMD_U8(56u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_RAM_BASE + 128u);
    CMD_BYTES(data, 56u);
    EXPECT_OK();
    CHECK_MEM(&sim_ram[128], data, 56u);
    CHECK_EQ(sim_cto_len, 64u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_DOWNLOAD);
    CMD_U8(57u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_RAM_BASE + 128u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

#if MXCP_ENABLE_DAQ
    /* WRITE_DAQ_MULTIPLE：从当前指针位置开始写，一次写多个元素，每个 8 字节 */
    sim_alloc_lists(1u, 1u, 2u);
    sim_set_daq_ptr(0u, 0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ_MULTIPLE);
    CMD_U8(2u);
    CMD_U8(0u);
    CMD_U8(8u);
    CMD_U32(SIM_RAM_BASE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(4u);
    CMD_U32(SIM_RAM_BASE + 32u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_OK();
    CHECK_EQ(sim_cto_len, 18u);
    /* 两个元素都写完后指针失效 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_READ_DAQ);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    sim_set_daq_ptr(0u, 0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_READ_DAQ);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(8u);
    EXP_U8(0u);
    EXP_U32(SIM_RAM_BASE);
    EXPECT_REPLY();
    sim_set_daq_ptr(0u, 0u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_READ_DAQ);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(4u);
    EXP_U8(0u);
    EXP_U32(SIM_RAM_BASE + 32u);
    EXPECT_REPLY();
    /* 说有 2 个元素但帧里只有 1 个：语法错误，一个元素都没写，配置还在，指针不动 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ_MULTIPLE);
    CMD_U8(2u);
    CMD_U8(0u);
    CMD_U8(8u);
    CMD_U32(SIM_RAM_BASE);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_READ_DAQ);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(4u);
    EXP_U8(0u);
    EXP_U32(SIM_RAM_BASE + 32u);
    EXPECT_REPLY();
    /* 元素比 ODT 里分到的多：写到第二个之后出错，整个动态配置作废 */
    sim_set_daq_ptr(0u, 0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ_MULTIPLE);
    CMD_U8(3u);
    for (i = 0u; i < 3u; i++) {
        CMD_U8(0u);
        CMD_U8(2u);
        CMD_U32(SIM_RAM_BASE + ((uint32_t)i * 8u));
        CMD_U8(0u);
        CMD_U8(0u);
    }
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_READ_DAQ);
    EXPECT_ERR(MXCP_ERR_DAQ_CONFIG);

    /* CAN FD 下测量帧可以到 64 字节：两个 8 字节元素加 PID 是 17 字节，补齐到 20 */
    (void)memcpy(&sim_ram[0], data, 8u);
    (void)memcpy(&sim_ram[32], &data[8], 8u);
    sim_alloc_lists(1u, 1u, 2u);
    sim_set_daq_ptr(0u, 0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ_MULTIPLE);
    CMD_U8(2u);
    CMD_U8(0u);
    CMD_U8(8u);
    CMD_U32(SIM_RAM_BASE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(8u);
    CMD_U32(SIM_RAM_BASE + 32u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_OK();
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    sim_tx_count = 0u;
    mxcp_event(0u);
    CHECK_EQ(sim_tx_count, 1u);
    EXP_BEGIN();
    EXP_U8(0x00u);
    EXP_BYTES(&sim_ram[0], 8u);
    EXP_BYTES(&sim_ram[32], 8u);
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
    CHECK_EQ(sim_tx[0].len, 20u);
    CHECK_EQ(sim_tx[0].is_fd, 1u);
    for (i = 17u; i < 20u; i++) {
        CHECK_EQ(sim_tx[0].data[i], 0xCCu);
    }
#endif
}
