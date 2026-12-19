/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 刷写（PGM）测试：信息命令、资源保护、刷写流程、刷写期间允许的命令、异步回调、主机块模式。
 */
#include "sim.h"
#include "test_util.h"

#if MXCP_ENABLE_PGM
#if MXCP_ENABLE_CHECKSUM
#include "mxcp/mxcp_priv.h"
#endif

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

/* 第 index 帧应该是 PROGRAM_START 的回复 */
static void expect_start_reply(uint8_t index)
{
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    EXP_U8(MXCP_PGM_COMM_MASTER_BLOCK_MODE);
    EXP_U8((uint8_t)sim_max_cto());
    EXP_U8(MXCP_BLOCK_MAX_BS);
    EXP_U8(0u);
    EXP_U8(0u);
#else
    EXP_U8(0u);
    EXP_U8((uint8_t)sim_max_cto());
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(0u);
#endif
    EXPECT_FRAME(index, SIM_SLAVE_ID);
}

static void program_start(void)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    (void)sim_send();
    expect_start_reply(0u);
}

static void get_pgm_info(uint8_t prop)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PGM_PROCESSOR_INFO);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(prop);
    EXP_U8(2u); /* 扇区数 */
    EXPECT_REPLY();
}

static void get_sector_info(uint8_t mode, uint8_t sector, uint32_t value)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SECTOR_INFO);
    CMD_U8(mode);
    CMD_U8(sector);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(1u); /* 擦除序列号 */
    EXP_U8(1u); /* 编程序列号 */
    EXP_U8(1u); /* 编程方法 */
    EXP_U32(value);
    EXPECT_REPLY();
}

/* PROGRAM：一次写 n 字节，期望回 [FF] */
static void program(const uint8_t *data, uint8_t n)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(n);
    CMD_BYTES(data, n);
    EXPECT_OK();
}

/* PROGRAM：一次写 n 字节，期望回错误包 */
static void program_err(const uint8_t *data, uint8_t n, uint8_t err)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(n);
    CMD_BYTES(data, n);
    EXPECT_ERR(err);
}

/* PROGRAM_CLEAR：mode 0 从传输地址擦 len 字节，mode 1 擦传输地址所在的扇区 */
static void program_clear(uint8_t mode, uint32_t len, uint8_t err)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_CLEAR);
    CMD_U8(mode);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(len);
    if (err == 0u) {
        EXPECT_OK();
    } else {
        EXPECT_ERR(err);
    }
}

static void check_flash(uint32_t addr, const uint8_t *data, uint16_t n)
{
    CHECK_MEM(&sim_flash[addr - SIM_FLASH_BASE], data, n);
}

/* sim_flash 从 addr 开始的 len 个字节是不是都擦成了 0xFF */
static void check_erased(uint32_t addr, uint32_t len)
{
    uint32_t i;
    uint8_t ok = 1u;
    for (i = 0u; i < len; i++) {
        if (sim_flash[addr - SIM_FLASH_BASE + i] != 0xFFu) {
            ok = 0u;
        }
    }
    CHECK_EQ(ok, 1u);
}

void test_pgm(void)
{
    static const uint8_t values[4] = {0x11u, 0x22u, 0x33u, 0x44u};
    static const uint8_t and_mask[4] = {0xF0u, 0x0Fu, 0xFFu, 0x00u};
    static const uint8_t and_result[4] = {0x10u, 0x02u, 0x33u, 0x00u};
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    static const uint8_t tail[1] = {0x5Au};
#endif
    uint8_t buf[64];
    uint8_t big[100];
    uint16_t max_cto = sim_max_cto();
    uint16_t max_data = (uint16_t)(max_cto - 2u);
    uint16_t i;
    uint8_t status;
    uint8_t protection;
    uint8_t (*saved_start)(void);
    uint8_t (*saved_clear)(mxcp_addr_t addr, uint32_t len);

    for (i = 0u; i < 64u; i++) {
        buf[i] = (uint8_t)(i + 1u);
    }
    for (i = 0u; i < 100u; i++) {
        big[i] = (uint8_t)((i * 7u) + 3u);
    }

    sim_init(0u);
    sim_connect();

#if MXCP_ENABLE_CMD_PENDING && MXCP_CMD_TIMEOUT_MS > 0
    /* PROGRAM_START 超时不能进入刷写状态，也不能触发复位回调。 */
    sim_unlock(MXCP_RES_PGM);
    sim_pending_mode = 1u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    (void)sim_send();
    sim_tx_count = 0u;
    CHECK_EQ(mxcp_advance_time(UINT32_MAX), MXCP_TIMEOUT_COMMAND);
    EXPECT_ASYNC_ERR(MXCP_ERR_GENERIC);
    CHECK_EQ(sim_pgm_reset_count, 0u);
    program_err(values, 4u, MXCP_ERR_SEQUENCE);
    sim_init(0u);
    sim_connect();
#endif
#if MXCP_ENABLE_MASTER_BLOCK_MODE && MXCP_BLOCK_TIMEOUT_MS > 0
    sim_unlock(MXCP_RES_PGM);
    program_start();
    set_mta(SIM_FLASH_BASE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(7u);
    CMD_BYTES(buf, 6u);
    EXPECT_SILENT();
    CHECK_EQ(mxcp_advance_time(MXCP_BLOCK_TIMEOUT_MS), MXCP_TIMEOUT_BLOCK);
    EXPECT_ASYNC_ERR(MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_NEXT);
    CMD_U8(1u);
    CMD_U8(0x55u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    CHECK_EQ(sim_program_bytes, 6u);
    CHECK_EQ(sim_flash[6], 0xFFu);
    CHECK_EQ(sim_pgm_reset_count, 0u);
    sim_init(0u);
    sim_connect();
#endif
    /* 信息命令不需要解锁 */
    get_pgm_info((uint8_t)(MXCP_PGM_PROP_ABSOLUTE | MXCP_PGM_PROP_FUNCTIONAL));
    get_sector_info(0u, 0u, SIM_FLASH_BASE);
    get_sector_info(1u, 0u, 512u);
    get_sector_info(0u, 1u, SIM_FLASH_BASE + 512u);
    get_sector_info(1u, 1u, 512u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SECTOR_INFO);
    CMD_U8(2u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SECTOR_INFO);
    CMD_U8(0u);
    CMD_U8(2u);
    EXPECT_ERR(MXCP_ERR_SEGMENT_NOT_VALID);

    /* 刷写资源锁着 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    program_clear(MXCP_PGM_CLEAR_ABSOLUTE, 4u, MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_MAX);
    CMD_BYTES(buf, (uint8_t)(max_cto - 1u));
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_RESET);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_PREPARE);
    CMD_U8(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    sim_unlock(MXCP_RES_PGM);

    /* 还没进入刷写状态 */
    program_clear(MXCP_PGM_CLEAR_ABSOLUTE, 4u, MXCP_ERR_SEQUENCE);
    program_err(values, 4u, MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_MAX);
    CMD_BYTES(buf, (uint8_t)(max_cto - 1u));
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_RESET);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_PREPARE);
    CMD_U8(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_NEXT);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
#endif

#if MXCP_ENABLE_DAQ
    /* 测量在运行时不能开始刷写 */
    sim_unlock(MXCP_RES_DAQ);
    sim_alloc_lists(1u, 1u, 1u);
    sim_set_daq_ptr(0u, 0u, 0u);
    sim_write_daq(4u, SIM_RAM_BASE);
    sim_set_daq_mode(0u, 0u, 0u, 1u);
    sim_daq_start(0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_DAQ_ACTIVE);
    CHECK_EQ(sim_pgm_start_count, 0u);
    sim_daq_stop(0u);
#endif

    /* 进入刷写状态 */
    program_start();
    CHECK_EQ(sim_pgm_start_count, 1u);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_PGM_START);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);

    /* 刷写期间不允许的命令 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_ID);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD);
    CMD_U8(1u);
    CMD_U8(0x11u);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_DOWNLOAD);
    CMD_U8(1u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_RAM_BASE);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_MODIFY_BITS);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_USER);
    CMD_U8(0x01u);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_COMM_MODE_INFO);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
#if MXCP_ENABLE_DAQ
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_DAQ_PROCESSOR_INFO);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);
#endif
    /* 刷写期间允许的命令 */
    sim_read_status(&status, &protection);
    CHECK_EQ(status, 0u);
    CHECK_EQ(protection, (uint8_t)(sim_resources() & (uint8_t)~(MXCP_RES_CAL_PAG | MXCP_RES_PGM | MXCP_RES_DAQ)));
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_FLASH_BASE);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0xFFu);
    EXP_U8(0xFFu);
    EXP_U8(0xFFu);
    EXP_U8(0xFFu);
    EXPECT_REPLY();
#if MXCP_ENABLE_CHECKSUM
    {
        /* 传输地址已经移到读过的 4 字节后面，接着算的还是 4 个 0xFF */
        static const uint8_t erased[4] = {0xFFu, 0xFFu, 0xFFu, 0xFFu};
        mxcp_cksum_t c;
        mxcp_cksum_init(&c, MXCP_CHECKSUM_TYPE);
        mxcp_cksum_update(&c, erased, 4u);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_BUILD_CHECKSUM);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U32(4u);
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U8(MXCP_CHECKSUM_TYPE);
        EXP_U16(0u);
        EXP_U32(mxcp_cksum_value(&c));
        EXPECT_REPLY();
    }
#else
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_BUILD_CHECKSUM);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(4u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
#endif
    {
        const uint8_t discovery[] = {MXCP_CMD_TRANSPORT_LAYER, MXCP_TL_CAN_GET_SLAVE_ID, 0x58u, 0x43u, 0x50u, 0u};
        uint8_t encoded[4];
        mxcp_le32_put(encoded, SIM_MASTER_ID);
        sim_tx_count = 0u;
        mxcp_can_rx(SIM_BROADCAST_ID, discovery, (uint8_t)sizeof(discovery), 0u);
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_BYTES("XCP", 3u);
        EXP_BYTES(encoded, sizeof(encoded));
        EXPECT_ASYNC_REPLY();
    }
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_PGM_START);

    /* 传输地址是 0：应用的擦除回调拒绝 */
    program_clear(MXCP_PGM_CLEAR_ABSOLUTE, 4u, MXCP_ERR_ACCESS_DENIED);
    CHECK_EQ(sim_clear_count, 1u);

    /* PROGRAM 写数据，传输地址跟着往后走 */
    set_mta(SIM_FLASH_BASE + 16u);
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 16u, values, 4u);
    CHECK_EQ(sim_program_count, 1u);
    CHECK_EQ(sim_program_bytes, 4u);
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 20u, values, 4u);
    CHECK_EQ(sim_program_count, 2u);

    /* N 为 0：不调用回调，传输地址不动 */
    program(values, 0u);
    CHECK_EQ(sim_program_count, 2u);
    CHECK_EQ(sim_program_bytes, 8u);

    /* 帧里的数据不够 N 个字节：语法错误。CAN FD 下帧长度可以任意，才能构造出这种情况 */
    if (max_cto > 8u) {
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_PROGRAM);
        CMD_U8((uint8_t)max_data);
        CMD_BYTES(buf, (uint8_t)(max_data - 1u));
        EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    }
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    /* 开了块模式：N 超过一包容量就是整块的总字节数，最后一条里补齐的字节不算数据 */
    set_mta(SIM_FLASH_BASE + 700u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8((uint8_t)(max_cto - 1u));
    CMD_BYTES(buf, (uint8_t)max_data);
    EXPECT_SILENT();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_NEXT);
    CMD_U8(1u);
    CMD_U8(0x5Au);
    EXPECT_OK();
    check_flash(SIM_FLASH_BASE + 700u, buf, max_data);
    check_flash(SIM_FLASH_BASE + 700u + max_data, tail, 1u);
    check_erased(SIM_FLASH_BASE + 700u + (uint32_t)(max_cto - 1u), 4u);
#else
    /* N 比一包能带的字节多：语法错误 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8((uint8_t)(max_cto - 1u));
    CMD_BYTES(buf, (uint8_t)max_data);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
#endif

    /* 应用报错：回错误包，传输地址不动 */
    set_mta(SIM_RAM_BASE);
    program_err(values, 4u, MXCP_ERR_ACCESS_DENIED);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    CHECK_EQ(sim_program_count, 4u); /* 上面那个块调了两次 */
#else
    CHECK_EQ(sim_program_count, 2u);
#endif
    set_mta(SIM_FLASH_BASE + 24u);
    program(&buf[4], 4u);
    check_flash(SIM_FLASH_BASE + 24u, &buf[4], 4u);

    /* Flash 只能把 1 变成 0：和原来的值按位与 */
    set_mta(SIM_FLASH_BASE + 16u);
    program(and_mask, 4u);
    check_flash(SIM_FLASH_BASE + 16u, and_result, 4u);

    /* PROGRAM_MAX：固定写 max_cto - 1 字节 */
    set_mta(SIM_FLASH_BASE + 100u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_MAX);
    CMD_BYTES(buf, (uint8_t)(max_cto - 1u));
    EXPECT_OK();
    check_flash(SIM_FLASH_BASE + 100u, buf, (uint16_t)(max_cto - 1u));
    /* PROGRAM_MAX 之后传输地址在数据后面，接着 PROGRAM 就写在那里 */
    set_mta(SIM_FLASH_BASE + 200u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_MAX);
    CMD_BYTES(buf, (uint8_t)(max_cto - 1u));
    EXPECT_OK();
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 200u + (uint32_t)(max_cto - 1u), values, 4u);
    if (max_cto > 8u) {
        /* CAN FD 下帧可以比规定的短 */
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_PROGRAM_MAX);
        CMD_BYTES(buf, 10u);
        EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    }

    /* 先在第二个扇区写点数据，等会验证功能擦除只擦一个扇区 */
    set_mta(SIM_FLASH_BASE + 600u);
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 600u, values, 4u);

    /* 功能擦除：擦传输地址所在的扇区，这里擦第一个扇区 */
    set_mta(SIM_FLASH_BASE + 16u);
    program_clear(MXCP_PGM_CLEAR_FUNCTIONAL, 0u, 0u);
    CHECK_EQ(sim_clear_count, 2u);
    CHECK_EQ(sim_clear_len, 0u);
    check_erased(SIM_FLASH_BASE, 512u);
    check_flash(SIM_FLASH_BASE + 600u, values, 4u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_CLEAR);
    CMD_U8(2u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
    program_clear(MXCP_PGM_CLEAR_ABSOLUTE, 0u, MXCP_ERR_CMD_SYNTAX);
    CHECK_EQ(sim_clear_count, 2u);

    /* 绝对擦除：从传输地址擦指定长度 */
    set_mta(SIM_FLASH_BASE + 512u);
    program_clear(MXCP_PGM_CLEAR_ABSOLUTE, 16u, 0u);
    CHECK_EQ(sim_clear_count, 3u);
    CHECK_EQ(sim_clear_addr.addr, SIM_FLASH_BASE + 512u);
    CHECK_EQ(sim_clear_len, 16u);
    check_erased(SIM_FLASH_BASE + 512u, 16u);
    check_flash(SIM_FLASH_BASE + 600u, values, 4u);

    /* PROGRAM_PREPARE */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_PREPARE);
    CMD_U8(0u);
    CMD_U16(0u);
    EXPECT_OK();
    CHECK_EQ(sim_prepare_count, 1u);
    /* 回读 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_FLASH_BASE + 600u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES(values, 4u);
    EXPECT_REPLY();

    /* PROGRAM_RESET：回复之后会话结束，上位机要重新 CONNECT */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_RESET);
    EXPECT_OK();
    CHECK_EQ(sim_pgm_reset_count, 1u);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_DISCONNECT);
    CHECK_EQ(mxcp_is_connected(), 0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_SESSION_TERMINATED);
    EXPECT_FRAME(1u, SIM_SLAVE_ID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_STATUS);
    EXPECT_SILENT();

    /* 重新连接后资源重新上锁 */
    sim_connect();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);

    /* 刷写期间断开连接：通知应用刷写结束 */
    sim_unlock(MXCP_RES_PGM);
    program_start();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    CHECK_EQ(sim_pgm_reset_count, 2u);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_DISCONNECT);
    CHECK_EQ(mxcp_is_connected(), 0u);

    /* 重复 CONNECT 和 SYNCH 保留当前刷写会话。 */
    sim_connect();
    sim_unlock(MXCP_RES_PGM);
    program_start();
    sim_connect();
    CHECK_EQ(sim_pgm_reset_count, 2u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);

    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    set_mta(SIM_FLASH_BASE + 16u);
    program_clear(MXCP_PGM_CLEAR_ABSOLUTE, 16u, 0u);
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 16u, values, 4u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    CHECK_EQ(sim_pgm_reset_count, 3u);

    /* 没有 pgm_start 回调：不支持刷写 */
    saved_start = sim_callbacks.pgm_start;
    saved_clear = sim_callbacks.pgm_clear;
    sim_callbacks.pgm_start = NULL;
    sim_config(0u, 1u, 0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CONNECT);
    CMD_U8(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8((uint8_t)(sim_resources() & (uint8_t)~MXCP_RES_PGM));
    EXP_U8((uint8_t)(MXCP_CMB_OPTIONAL | (MXCP_WIRE_BIG_ENDIAN ? MXCP_CMB_BYTE_ORDER_MOTOROLA : 0u)));
    EXP_U8((uint8_t)max_cto);
    EXP_U16(sim_max_dto());
    EXP_U8(MXCP_VERSION_MAJOR);
    EXP_U8(1u);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PGM_PROCESSOR_INFO);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SECTOR_INFO);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);

    /* 没有 pgm_clear 回调：不能擦除，属性里没有 ABSOLUTE */
    sim_callbacks.pgm_start = saved_start;
    sim_callbacks.pgm_clear = NULL;
    sim_config(0u, 1u, 0u, 0u);
    sim_connect();
    get_pgm_info(0u);
    program_start();
    set_mta(SIM_FLASH_BASE + 16u);
    program_clear(MXCP_PGM_CLEAR_ABSOLUTE, 4u, MXCP_ERR_CMD_UNKNOWN);
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 16u, values, 4u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_RESET);
    EXPECT_OK();
    sim_callbacks.pgm_clear = saved_clear;

#if MXCP_ENABLE_CMD_PENDING
    /* 异步回调：做完之前不算进入刷写状态 */
    sim_config(0u, 1u, 0u, (uint8_t)(sim_resources() & (uint8_t)~MXCP_RES_CAL_PAG));
    sim_connect();
    sim_unlock(MXCP_RES_PGM);
    sim_pending_mode = 1u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(1u);
    CMD_U8(0x11u);
    EXPECT_ERR(MXCP_ERR_CMD_BUSY);
    sim_read_status(NULL, NULL);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_CONNECT);
    sim_tx_count = 0u;
    mxcp_cmd_done(0x31u);
    EXPECT_ASYNC_ERR(MXCP_ERR_GENERIC);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_CLEAR);
    CMD_U8(MXCP_PGM_CLEAR_ABSOLUTE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(4u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);

    /* 取消 PROGRAM_START，下一次保存请求完成时不能误入刷写状态。 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    mxcp_cmd_done(MXCP_OK);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_CONNECT);
    sim_init(0u);
    sim_connect();
    sim_unlock(MXCP_RES_PGM);
    sim_pending_mode = 1u;

    /* 做完时报告成功：回复是 PROGRAM_START 的回复，这时才进入刷写状态 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    expect_start_reply(0u);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_PGM_START);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_PGM_ACTIVE);

    /* PROGRAM_MAX 异步完成后，下一次写从这批数据之后开始。 */
    set_mta(SIM_FLASH_BASE + 200u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_MAX);
    CMD_BYTES(buf, 7u);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    mxcp_cmd_done(MXCP_OK);
    sim_pending_mode = 0u;
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 207u, values, 4u);
    sim_pending_mode = 1u;

    /* 编程异步：回复等做完才发，成功后传输地址才往后走 */
    set_mta(SIM_FLASH_BASE + 16u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXPECT_ERR(MXCP_ERR_CMD_BUSY);
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXPECT_ASYNC_OK();
    check_flash(SIM_FLASH_BASE + 16u, values, 4u);
    /* 做完时报错：回错误包，这一批数据不再使用 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(4u);
    CMD_BYTES(and_mask, 4u);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    sim_tx_count = 0u;
    mxcp_cmd_done(0x24u);
    EXPECT_ASYNC_ERR(MXCP_ERR_ACCESS_DENIED);
    /* 模拟 Flash 在回调里已经写入，不做物理回滚；重试仍应使用原地址。 */
    sim_pending_mode = 0u;
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 20u, and_result, 4u);
    sim_pending_mode = 1u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    set_mta(SIM_FLASH_BASE + 16u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    CHECK_EQ(sim_tx_count, 0u);

    /* 擦除和 PREPARE 也可以异步 */
    set_mta(SIM_FLASH_BASE + 16u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_CLEAR);
    CMD_U8(MXCP_PGM_CLEAR_ABSOLUTE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(4u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXPECT_ASYNC_OK();
    check_erased(SIM_FLASH_BASE + 16u, 4u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_PREPARE);
    CMD_U8(0u);
    CMD_U16(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXPECT_ASYNC_OK();
    sim_pending_mode = 0u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_RESET);
    EXPECT_OK();
    CHECK_EQ(mxcp_is_connected(), 0u);
#endif

#if MXCP_ENABLE_MASTER_BLOCK_MODE
    uint16_t remaining;
    uint16_t offset;
    uint16_t n;

    /*
     * 主机块模式：第一条 PROGRAM 的 N 是整块总字节数，这一条自己带 max_data 字节，
     * 后面用 PROGRAM_NEXT 接着发，最后一条才回复。
     */
    sim_config(0u, 1u, 0u, 0u);
    sim_connect();
    program_start();
    set_mta(SIM_FLASH_BASE + 16u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(100u);
    CMD_BYTES(big, (uint8_t)max_data);
    EXPECT_SILENT();
    remaining = (uint16_t)(100u - max_data);
    offset = max_data;
    while (remaining != 0u) {
        n = (remaining > max_data) ? max_data : remaining;
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_PROGRAM_NEXT);
        CMD_U8((uint8_t)n);
        CMD_BYTES(&big[offset], (uint8_t)n);
        if (remaining != n) {
            EXPECT_SILENT();
        }
        offset = (uint16_t)(offset + n);
        remaining = (uint16_t)(remaining - n);
    }
    EXPECT_OK();
    check_flash(SIM_FLASH_BASE + 16u, big, 100u);
    /* 块传完后传输地址在整块数据后面 */
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 116u, values, 4u);

    /* 块没传完来了别的命令：要求上位机重新同步，这个块作废，已经收到的数据已经写进去了 */
    set_mta(SIM_FLASH_BASE + 120u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(100u);
    CMD_BYTES(big, (uint8_t)max_data);
    EXPECT_SILENT();
    check_flash(SIM_FLASH_BASE + 120u, big, max_data);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_STATUS);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_NEXT);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);

    /* 块传输中应用回 MXCP_PENDING：块作废，回复等做完再发 */
    set_mta(SIM_FLASH_BASE + 300u);
    sim_pending_mode = 1u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(100u);
    CMD_BYTES(big, (uint8_t)max_data);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXPECT_ASYNC_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_NEXT);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    sim_pending_mode = 0u;

    /* N 不超过一包容量时就是单包，不是块 */
    set_mta(SIM_FLASH_BASE + 400u);
    program(values, 4u);
    check_flash(SIM_FLASH_BASE + 400u, values, 4u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_NEXT);
    CMD_U8(4u);
    CMD_BYTES(values, 4u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
#endif
}
#else
void test_pgm(void)
{
    /* 刷写功能被裁掉：命令不认识 */
    sim_init(0u);
    sim_connect();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_START);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_CLEAR);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(0u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_RESET);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PGM_PROCESSOR_INFO);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SECTOR_INFO);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_PROGRAM_PREPARE);
    CMD_U8(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
}
#endif
