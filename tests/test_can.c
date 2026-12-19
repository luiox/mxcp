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

static void discovery_rx(uint32_t id, uint8_t mode, uint8_t signature)
{
    const uint8_t data[] = {MXCP_CMD_TRANSPORT_LAYER, MXCP_TL_CAN_GET_SLAVE_ID, 0x58u, 0x43u, signature, mode};
    const mxcp_can_frame_t frame = {id, data, (uint8_t)sizeof(data), 0u, 0u};
    sim_tx_count = 0u;
    mxcp_can_rx_frame(&frame);
}

static void get_slave_id(uint8_t mode, uint32_t id)
{
    uint8_t encoded[4];
    mxcp_le32_put(encoded, id);
    discovery_rx(SIM_BROADCAST_ID, mode, 0x50u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    if (mode == 0u) {
        EXP_BYTES("XCP", 3u);
    } else {
        EXP_U8(0xa7u);
        EXP_U8(0xbcu);
        EXP_U8(0xafu);
    }
    EXP_BYTES(encoded, sizeof(encoded));
    EXPECT_FRAME(0u, SIM_SLAVE_ID);
}

static void get_daq_id(uint16_t list, uint8_t err, uint8_t fixed, uint32_t id)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_TRANSPORT_LAYER);
    CMD_U8(MXCP_TL_CAN_GET_DAQ_ID);
    CMD_U16(list);
    if (err == 0u) {
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U8(fixed);
        EXP_U16(0u);
        EXP_U32(id);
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
    const uint8_t echo = (uint8_t)(sim_padded_len((uint8_t)(2u + n)) - 2u);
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

static void test_cto_retry(void)
{
    static const uint8_t connect[] = {MXCP_CMD_CONNECT, 0u};
    sim_init(0u);
    sim_tx_busy = 0xFFu;
    can_rx(SIM_MASTER_ID, connect, 2u, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(mxcp_can_stats().cto_busy, 1u);
#if MXCP_CAN_CTO_QUEUE == 0
    CHECK_EQ(mxcp_can_tx_pending(), 0u);
    CHECK_EQ(mxcp_can_stats().cto_dropped, 1u);
#else
    {
        static const uint8_t disconnect[] = {MXCP_CMD_DISCONNECT};
        uint8_t data[62];
        unsigned i;
        can_rx(SIM_MASTER_ID, disconnect, 1u, 0u);
        CHECK_EQ(mxcp_can_stats().rx_blocked, 1u);
        CHECK_EQ(mxcp_is_connected(), 1u);
        mxcp_main_function();
        CHECK_EQ(mxcp_can_stats().cto_busy, 2u);
        CHECK_EQ(mxcp_can_tx_pending(), 1u);
        sim_tx_busy = 0u;
        mxcp_main_function();
        CHECK_EQ(sim_tx_count, 1u);
        CHECK_EQ(sim_tx[0].data[0], MXCP_PID_RES);
        CHECK_EQ(mxcp_can_tx_pending(), 0u);
        /* 多轮入队使头尾回绕，不能让新事件越过队头。 */
        for (i = 0u; i < 3u; i++) {
            unsigned j;
            sim_tx_count = 0u;
            sim_tx_busy = 1u;
            for (j = 0u; j < MXCP_CAN_CTO_QUEUE; j++) {
                mxcp_send_event((uint8_t)j, NULL, 0u);
            }
            mxcp_send_service_request(0x55u, NULL, 0u);
            CHECK_EQ(sim_tx_count, 0u);
            CHECK_EQ(mxcp_can_stats().high_water, MXCP_CAN_CTO_QUEUE);
            CHECK_EQ(mxcp_can_stats().cto_dropped, i + 1u);
            mxcp_main_function();
            CHECK_EQ(mxcp_can_tx_pending(), 0u);
            for (j = 0u; j < sim_tx_count; j++) {
                CHECK_EQ(sim_tx[j].data[0], MXCP_PID_EV);
                CHECK_EQ(sim_tx[j].data[1], j);
            }
        }
        sim_extended = 1u;
        sim_init(1u);
        sim_connect();
        sim_tx_count = 0u;
        sim_tx_busy = 1u;
        (void)memset(data, 0x35, sizeof(data));
        mxcp_send_service_request(0x40u, data, sizeof(data));
        (void)memset(data, 0, sizeof(data));
        mxcp_can_flush_cto();
        CHECK_EQ(sim_tx_count, 1u);
        CHECK_EQ(sim_tx[0].is_extended, 1u);
        CHECK_EQ(sim_tx[0].is_fd, 1u);
        CHECK_EQ(sim_tx[0].len, 64u);
        CHECK_EQ(sim_tx[0].data[0], MXCP_PID_SERV);
        CHECK_EQ(sim_tx[0].data[63], 0x35u);
        sim_extended = 0u;
    }
#if MXCP_ENABLE_CMD_PENDING
    {
        static const uint8_t store[] = {MXCP_CMD_SET_REQUEST, MXCP_SS_STORE_CAL_REQ};
        unsigned i;
        sim_init(0u);
        sim_connect();
        sim_tx_busy = 0xFFu;
        sim_pending_mode = 1u;
        can_rx(SIM_MASTER_ID, store, 2u, 0u);
        CHECK_EQ(mxcp_is_cmd_pending(), 1u);
        for (i = 1u; i < MXCP_CAN_CTO_QUEUE; i++) {
            mxcp_send_event(MXCP_EV_USER, NULL, 0u);
        }
        CHECK_EQ(mxcp_can_stats().cto_dropped, 1u);
        CHECK_EQ(mxcp_cmd_done_checked(mxcp_cmd_token(), MXCP_OK), 1u);
        CHECK_EQ(mxcp_can_tx_pending(), MXCP_CAN_CTO_QUEUE);
        sim_tx_busy = 0u;
        mxcp_main_function();
        CHECK_EQ(sim_tx[0].data[1], MXCP_EV_CMD_PENDING);
#if MXCP_CAN_CTO_QUEUE <= 64
        CHECK_EQ(sim_tx_count, MXCP_CAN_CTO_QUEUE);
        CHECK_EQ(sim_tx[MXCP_CAN_CTO_QUEUE - 1u].data[0], MXCP_PID_RES);
#endif
    }
#endif
#if MXCP_ENABLE_PGM
    {
        static const uint8_t start[] = {MXCP_CMD_PROGRAM_START};
        static const uint8_t reset[] = {MXCP_CMD_PROGRAM_RESET};
        sim_config(0u, 1u, 0u, 0u);
        sim_connect();
        can_rx(SIM_MASTER_ID, start, 1u, 0u);
        sim_tx_busy = 0xFFu;
        can_rx(SIM_MASTER_ID, reset, 1u, 0u);
        CHECK_EQ(mxcp_is_connected(), 0u);
        CHECK_EQ(mxcp_can_tx_pending(), 2u);
        can_rx(SIM_MASTER_ID, connect, 2u, 0u);
        CHECK_EQ(mxcp_is_connected(), 0u);
        sim_tx_busy = 0u;
        mxcp_main_function();
        CHECK_EQ(sim_tx_count, 2u);
        CHECK_EQ(sim_tx[0].data[0], MXCP_PID_RES);
        CHECK_EQ(sim_tx[1].data[1], MXCP_EV_SESSION_TERMINATED);
        sim_connect();
    }
#endif
    /* 重置传输层后不能把旧应答送进下一次连接。 */
    sim_tx_busy = 0xFFu;
    mxcp_send_event(MXCP_EV_USER, NULL, 0u);
    CHECK_EQ(mxcp_can_tx_pending(), 1u);
    mxcp_can_init(NULL);
    sim_tx_busy = 0u;
    sim_tx_count = 0u;
    mxcp_main_function();
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(mxcp_can_stats().cto_busy, 0u);
    CHECK_EQ(mxcp_can_tx_pending(), 0u);
#endif
}

void test_can(void)
{
    static const uint8_t connect_cmd[12] = {MXCP_CMD_CONNECT, 0u};
    uint8_t data[64];
    uint8_t i;

    for (i = 0u; i < 64u; i++) {
        data[i] = (uint8_t)(i + 1u);
    }

    test_cto_retry();

    /* 经典 CAN，补齐到 8 字节 */
    sim_init(0u);

    /* 发现应答先回显，再反显，并固定使用 Intel 字节序。 */
    discovery_rx(SIM_BROADCAST_ID, 1u, 0x50u);
    CHECK_EQ(sim_tx_count, 0u);
    sim_tx_busy = 1u;
    discovery_rx(SIM_BROADCAST_ID, 0u, 0x50u);
    CHECK_EQ(sim_tx_count, 0u);
    discovery_rx(SIM_BROADCAST_ID, 1u, 0x50u);
    CHECK_EQ(sim_tx_count, 0u);
    discovery_rx(SIM_BROADCAST_ID, 0u, 0x51u);
    CHECK_EQ(sim_tx_count, 0u);
    discovery_rx(SIM_MASTER_ID, 0u, 0x50u);
    CHECK_EQ(sim_tx_count, 0u);
    can_rx(SIM_BROADCAST_ID, connect_cmd, 8u, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    get_slave_id(0u, SIM_MASTER_ID);
    get_slave_id(1u, SIM_MASTER_ID);
    CHECK_EQ(sim_tx[0].len, 8u);
    CHECK_EQ(sim_tx[0].is_fd, 0u);
    CHECK_EQ(sim_tx[0].is_extended, 0u);
    CHECK_EQ(mxcp_is_connected(), 0u);

    /* 别的 ID 的帧、空帧都被忽略 */
    can_rx(0x7E3u, connect_cmd, 8u, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(mxcp_is_connected(), 0u);
    can_rx(SIM_MASTER_ID, NULL, 0u, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    can_rx(SIM_MASTER_ID, connect_cmd, 9u, 0u);
    CHECK_EQ(sim_tx_count, 0u);
    can_rx(SIM_MASTER_ID, connect_cmd, 8u, 1u);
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
    {
        const mxcp_can_frame_t wrong_ide = {SIM_MASTER_ID, connect_cmd, 8u, 0u, 0u};
        mxcp_can_rx_frame(&wrong_ide);
        CHECK_EQ(mxcp_is_connected(), 0u);
    }
    sim_connect();
    CHECK_EQ(sim_tx[0].is_extended, 1u);
    get_slave_id(0u, SIM_MASTER_ID | MXCP_CAN_EXTENDED_ID);
    CHECK_EQ(sim_tx[0].is_extended, 1u);
    sim_extended = 0u;

    /* 测量帧的发送 ID 固定 */
    sim_config(0u, 1u, 1u, 0u);
    sim_connect();
#if MXCP_ENABLE_DAQ
    sim_alloc_lists(1u, 1u, 1u);
    get_daq_id(0u, 0u, 1u, SIM_SLAVE_ID);
    set_daq_id(0u, 0x640u, MXCP_ERR_WRITE_PROTECTED);
#else
    get_daq_id(0u, MXCP_ERR_CMD_UNKNOWN, 0u, 0u);
    set_daq_id(0u, 0x640u, MXCP_ERR_CMD_UNKNOWN);
#endif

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
        EXP_U8((optional & MXCP_CMO_MASTER_BLOCK_MODE) != 0u ? MXCP_BLOCK_MAX_BS : 0u); /* MAX_BS */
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
    get_daq_id(0u, 0u, 0u, SIM_SLAVE_ID);
    get_daq_id(2u, MXCP_ERR_OUT_OF_RANGE, 0u, 0u);
    set_daq_id(0u, 0x800u, MXCP_ERR_OUT_OF_RANGE);
    set_daq_id(0u, SIM_MASTER_ID, MXCP_ERR_OUT_OF_RANGE);
    set_daq_id(0u, MXCP_CAN_EXTENDED_ID | UINT32_C(0x12340), 0u);
    get_daq_id(0u, 0u, 0u, MXCP_CAN_EXTENDED_ID | UINT32_C(0x12340));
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
        EXPECT_FRAME(i, (i < 2u) ? 0x12340u : SIM_SLAVE_ID);
        CHECK_EQ(sim_tx[i].is_extended, (i < 2u) ? 1u : 0u);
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
        CHECK_EQ(sim_tx[i].id, (i < 2u) ? 0x12340u : SIM_SLAVE_ID);
        CHECK_EQ(sim_tx[i].data[0], i);
    }
#endif
    set_daq_id(0u, 0x641u, MXCP_ERR_DAQ_ACTIVE);
    sim_daq_stop(0u);
    sim_daq_stop(1u);
    sim_alloc_lists(1u, 1u, 1u);
    get_daq_id(0u, 0u, 0u, SIM_SLAVE_ID);
#endif

    /* CAN FD：最大 64 字节，补齐到下一个合法长度 */
    sim_init(1u);
    can_rx(SIM_MASTER_ID, connect_cmd, 9u, 1u);
    CHECK_EQ(sim_tx_count, 0u);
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
#if MXCP_MAX_UPLOAD < 63
    short_upload(MXCP_MAX_UPLOAD, SIM_RAM_BASE, 0u);
    short_upload(MXCP_MAX_UPLOAD + 1u, SIM_RAM_BASE, MXCP_ERR_OUT_OF_RANGE);
    set_mta(SIM_RAM_BASE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(MXCP_MAX_UPLOAD + 1u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(MXCP_MAX_UPLOAD);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES(data, MXCP_MAX_UPLOAD);
    EXPECT_REPLY();
#else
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
#endif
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
#if MXCP_ENABLE_USER_CMD
    sim_config(1u, 0u, 0u, 0u);
    sim_connect();
    sim_read_status(NULL, NULL);
    CHECK_EQ(sim_tx[0].len, 6u);
    (void)memcpy(sim_ram, data, 8u);
    short_upload(8u, SIM_RAM_BASE, 0u);
    CHECK_EQ(sim_tx[0].len, 12u);
    CHECK_EQ(sim_tx[0].data[9], 0xCCu);
#endif
}
