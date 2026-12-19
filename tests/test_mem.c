/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 存储器访问测试：传输地址、上传、下载、位修改、校验、资源保护。
 */
#include "sim.h"
#include "test_util.h"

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

/* 发 UPLOAD，要求回来的正好是 expected 的 n 字节 */
static void upload(const uint8_t *expected, uint8_t n)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(n);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES(expected, n);
    EXPECT_REPLY();
}

/* 发 BUILD_CHECKSUM，要求回复的算法和结果正确 */
static void checksum(uint32_t len, uint32_t want)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_BUILD_CHECKSUM);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(len);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(MXCP_CHECKSUM_TYPE);
    EXP_U16(0u);
    EXP_U32(want);
    EXPECT_REPLY();
}

void test_mem(void)
{
    uint8_t exp4[4];
    uint8_t low;
    uint8_t pattern[63];
    uint16_t i;
    uint16_t max_cto = sim_max_cto();

    sim_init(0u);
    for (i = 0u; i < SIM_RAM_SIZE; i++) {
        sim_ram[i] = (uint8_t)i;
    }
    for (i = 0u; i < sizeof(pattern); i++) {
        pattern[i] = (uint8_t)(0xF0u - i);
    }
    sim_connect();

    /* 地址扩展不是 0：SET_MTA 能设，访问时被拒 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_MTA);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    CMD_U32(SIM_RAM_BASE);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_ACCESS_DENIED);

    /* SET_MTA 加 UPLOAD，传输地址跟着后移 */
    set_mta(SIM_RAM_BASE + 4u);
    upload(&sim_ram[4], 4u);
    upload(&sim_ram[8], 2u);
    upload(&sim_ram[10], 1u);
    /* 回复一帧装不下 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8((uint8_t)max_cto);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* SHORT_UPLOAD：读完传输地址指到数据后面 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_RAM_BASE + 100u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES(&sim_ram[100], 4u);
    EXPECT_REPLY();
    upload(&sim_ram[104], 2u);
    /* 地址不可访问 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(0x00000010u);
    EXPECT_ERR(MXCP_ERR_ACCESS_DENIED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U8(2u);
    CMD_U32(SIM_RAM_BASE);
    EXPECT_ERR(MXCP_ERR_ACCESS_DENIED);
    /* 超出可访问范围 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(7u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_RAM_BASE + SIM_RAM_SIZE - 4u);
    EXPECT_ERR(MXCP_ERR_ACCESS_DENIED);
    /* 一帧装不下 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8((uint8_t)max_cto);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_RAM_BASE);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* DOWNLOAD：只写 N 字节，总线上补齐的字节不能写进去 */
    set_mta(SIM_RAM_BASE + 200u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD);
    CMD_U8(4u);
    CMD_U8(11u);
    CMD_U8(22u);
    CMD_U8(33u);
    CMD_U8(44u);
    EXPECT_OK();
    CHECK_EQ(sim_ram[200], 11u);
    CHECK_EQ(sim_ram[201], 22u);
    CHECK_EQ(sim_ram[202], 33u);
    CHECK_EQ(sim_ram[203], 44u);
    CHECK_EQ(sim_ram[204], (uint8_t)204u);
    CHECK_EQ(sim_ram[205], (uint8_t)205u);
    upload(&sim_ram[204], 4u);
    /* N 超过一帧能装的数量 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD);
    CMD_U8((uint8_t)max_cto);
    CMD_U8(0u);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    /* 开了块模式：N 超过一包容量就是整块的总字节数。这一帧补齐的字节都算数据，收满之前不回复 */
    EXPECT_SILENT();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
    CMD_U8(2u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_OK();
    CHECK_EQ(sim_ram[214], 0u);
    CHECK_EQ(sim_ram[215], 0u);
    CHECK_EQ(sim_ram[216], (uint8_t)216u); /* 最后一条里补齐的字节不算数据 */
    /* 块已经结束，再发 DOWNLOAD_NEXT 是顺序错误 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
    CMD_U8(2u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
#else
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    /* 没有开过块的 DOWNLOAD_NEXT */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
    CMD_U8(2u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
#endif

#if MXCP_ENABLE_MASTER_BLOCK_MODE
    {
        const uint16_t max_data = (uint16_t)(max_cto - 2u);
        /* 三整包再加 2 字节，最后一条凑不满 */
        const uint16_t total = (uint16_t)((3u * max_data) + 2u);
        const uint32_t base = SIM_RAM_BASE + 340u;
        uint16_t pos;
        uint16_t left;
        uint16_t n;

#if MXCP_BLOCK_TIMEOUT_MS > 0
        /* 已接收的中间包重装倒计时。超时不回滚前缀，迟到的续包不能写入。 */
        set_mta(SIM_RAM_BASE + 420u);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD);
        CMD_U8(14u);
        CMD_BYTES(pattern, 6u);
        EXPECT_SILENT();
        CHECK_EQ(mxcp_advance_time(MXCP_BLOCK_TIMEOUT_MS - 1u), MXCP_TIMEOUT_NONE);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
        CMD_U8(8u);
        CMD_BYTES(&pattern[6], 6u);
        EXPECT_SILENT();
        CHECK_EQ(mxcp_advance_time(MXCP_BLOCK_TIMEOUT_MS - 1u), MXCP_TIMEOUT_NONE);
        CHECK_EQ(mxcp_advance_time(1u), MXCP_TIMEOUT_BLOCK);
        EXPECT_ASYNC_ERR(MXCP_ERR_SEQUENCE);
        CHECK_EQ(mxcp_advance_time(UINT32_MAX), MXCP_TIMEOUT_NONE);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
        CMD_U8(2u);
        CMD_BYTES(&pattern[12], 2u);
        EXPECT_ERR(MXCP_ERR_SEQUENCE);
        CHECK_MEM(&sim_ram[420], pattern, 12u);
        CHECK_EQ(sim_ram[432], 432u & 0xFFu);
#endif
        /* 主机块模式：DOWNLOAD 的 N 是整块总字节数，后面的 DOWNLOAD_NEXT 接着发，收满才回复 */
        set_mta(base);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD);
        CMD_U8((uint8_t)total);
        CMD_BYTES(pattern, max_data);
        EXPECT_SILENT();
        pos = max_data;
        left = (uint16_t)(total - max_data);
        while (left != 0u) {
            n = (left > max_data) ? max_data : left;
            CMD_BEGIN();
            CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
            CMD_U8((uint8_t)n);
            CMD_BYTES(&pattern[pos], (uint8_t)n);
            if (left != n) {
                EXPECT_SILENT();
            }
            pos = (uint16_t)(pos + n);
            left = (uint16_t)(left - n);
        }
        EXPECT_OK();
        CHECK_EQ(mxcp_advance_time(UINT32_MAX), MXCP_TIMEOUT_NONE);
        CHECK_MEM(&sim_ram[340], pattern, (size_t)total);
        /* 块后面的存储器没动，传输地址在整块后面 */
        CHECK_EQ(sim_ram[340u + total], (uint8_t)(340u + total));
        upload(&sim_ram[340u + total], 2u);

        /* 块没传完来了别的命令：要求上位机重新同步，这个块作废，已经收到的数据已经写进去了 */
        set_mta(SIM_RAM_BASE + 380u);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD);
        CMD_U8(20u);
        CMD_BYTES(pattern, max_data);
        EXPECT_SILENT();
        CHECK_MEM(&sim_ram[380], pattern, (size_t)max_data);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_SET_MTA);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U32(SIM_RAM_BASE);
        EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
        CMD_U8(2u);
        CMD_U8(0u);
        CMD_U8(0u);
        EXPECT_ERR(MXCP_ERR_SEQUENCE);

        /* 不同命令族的续包不能接管当前块，错误后不能继续写。 */
        set_mta(SIM_RAM_BASE + 380u);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD);
        CMD_U8(20u);
        CMD_BYTES(pattern, max_data);
        EXPECT_SILENT();
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_PROGRAM_NEXT);
        CMD_U8(1u);
        CMD_U8(0x77u);
        EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
        CMD_U8(1u);
        CMD_U8(0x77u);
        EXPECT_ERR(MXCP_ERR_SEQUENCE);
        CHECK_EQ(sim_ram[380u + max_data], (uint8_t)(380u + max_data));

        /* 写不进去：回错误，块作废 */
        set_mta(SIM_FLASH_BASE);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD);
        CMD_U8(20u);
        CMD_BYTES(pattern, max_data);
        EXPECT_ERR(MXCP_ERR_ACCESS_DENIED);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD_NEXT);
        CMD_U8(2u);
        CMD_U8(0u);
        CMD_U8(0u);
        EXPECT_ERR(MXCP_ERR_SEQUENCE);
    }
#endif

    /* DOWNLOAD_MAX：固定 max_cto - 1 字节 */
    set_mta(SIM_RAM_BASE + 300u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD_MAX);
    CMD_BYTES(pattern, (uint16_t)(max_cto - 1u));
    EXPECT_OK();
    CHECK_MEM(&sim_ram[300], pattern, (size_t)(max_cto - 1u));
    CHECK_EQ(sim_ram[300u + max_cto - 1u], (uint8_t)(300u + max_cto - 1u));

    /* SHORT_DOWNLOAD：经典 CAN 一帧放不下数据，CAN FD 可以 */
    set_mta(SIM_RAM_BASE + 32u);
    if (max_cto < 16u) {
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_SHORT_DOWNLOAD);
        CMD_U8(1u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U32(SIM_RAM_BASE + 250u);
        EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    } else {
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_SHORT_DOWNLOAD);
        CMD_U8(4u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U32(SIM_RAM_BASE + 250u);
        CMD_U8(0x5Au);
        CMD_U8(0x5Bu);
        CMD_U8(0x5Cu);
        CMD_U8(0x5Du);
        EXPECT_OK();
        CHECK_EQ(sim_ram[250], 0x5Au);
        CHECK_EQ(sim_ram[253], 0x5Du);
        CHECK_EQ(sim_ram[254], (uint8_t)254u);
        upload(&sim_ram[254], 2u);
    }

    /*
     * MODIFY_BITS：新值 = (原值 & (与掩码 << 移位)) ^ (异或掩码 << 移位)，传输地址不动。
     * 原来的值在存储器里是 40 41 42 43。与掩码为 1 的位保留，为 0 的位清零，再和异或掩码异或。
     * 掩码作用在按报文字节序解释出来的 32 位值上，最低字节小端时是 40，大端时是 43
     */
    low = (MXCP_WIRE_BIG_ENDIAN != 0) ? sim_ram[323] : sim_ram[320];
    set_mta(SIM_RAM_BASE + 320u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_MODIFY_BITS);
    CMD_U8(0u);
    CMD_U16(0x00FFu);
    CMD_U16(0x00A5u);
    EXPECT_OK();
    mxcp_put_u32(exp4, ((uint32_t)low) ^ 0x00A5u);
    CHECK_MEM(&sim_ram[320], exp4, 4u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_MODIFY_BITS);
    CMD_U8(8u);
    CMD_U16(0x00F0u);
    CMD_U16(0x0030u);
    EXPECT_OK();
    mxcp_put_u32(exp4, 0x00003000u);
    CHECK_MEM(&sim_ram[320], exp4, 4u);
    upload(&sim_ram[320], 4u);
    /* 移位最大 16 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_MODIFY_BITS);
    CMD_U8(17u);
    CMD_U16(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

#if MXCP_ENABLE_CHECKSUM
    {
        static const uint8_t sample[32] = {
            0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
            0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10,
            0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
            0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF, 0x00,
        };
        uint32_t want32;
        uint32_t want128;
        uint32_t pos;
        mxcp_cksum_t c;

        (void)memcpy(&sim_ram[0], sample, sizeof(sample));
        for (i = 32u; i < 128u; i++) {
            sim_ram[i] = (uint8_t)(i * 3u);
        }
        /* 参考值用协议栈的算法函数逐字节算，算法本身由 test_checksum 用独立参考值验证 */
        mxcp_cksum_init(&c, MXCP_CHECKSUM_TYPE);
        for (pos = 0u; pos < 32u; pos++) {
            mxcp_cksum_update(&c, &sim_ram[pos], 1u);
        }
        want32 = mxcp_cksum_value(&c);
        for (; pos < 128u; pos++) {
            mxcp_cksum_update(&c, &sim_ram[pos], 1u);
        }
        want128 = mxcp_cksum_value(&c);
#if MXCP_CHECKSUM_TYPE == MXCP_CKSUM_CRC_16_CITT
        CHECK_EQ(want32, 0x9D50u);
#endif

        set_mta(SIM_RAM_BASE);
        checksum(32u, want32);
        /* 128 字节跨过协议栈内部分段处理的边界 */
        checksum(128u, want128);
        /* 算完传输地址不变 */
        upload(&sim_ram[0], 4u);
        /* 范围里有不可访问的地址 */
        set_mta(SIM_RAM_BASE + SIM_RAM_SIZE - 4u);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_BUILD_CHECKSUM);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U32(8u);
        EXPECT_ERR(MXCP_ERR_ACCESS_DENIED);
        upload(&sim_ram[SIM_RAM_SIZE - 4u], 4u);
    }
#else
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_BUILD_CHECKSUM);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(0u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
#endif

    /* CAL_PAG 资源锁着时不能写，读和校验不受影响 */
    sim_config(0u, 1u, 0u, MXCP_RES_CAL_PAG);
    sim_connect();
    set_mta(SIM_RAM_BASE + 16u);
    upload(&sim_ram[16], 2u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD);
    CMD_U8(1u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD_MAX);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_MODIFY_BITS);
    CMD_U8(0u);
    CMD_U16(0u);
    CMD_U16(0u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
#if MXCP_ENABLE_CHECKSUM
    {
        mxcp_cksum_t c;
        mxcp_cksum_init(&c, MXCP_CHECKSUM_TYPE);
        checksum(0u, mxcp_cksum_value(&c)); /* 长度 0 的结果就是算法的初值 */
    }
#endif
    sim_unlock(MXCP_RES_CAL_PAG);
    /* 上面 UPLOAD 过 2 字节，传输地址已经在 18 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DOWNLOAD);
    CMD_U8(2u);
    CMD_U8(0xA5u);
    CMD_U8(0x5Au);
    EXPECT_OK();
    CHECK_EQ(sim_ram[16], 0u);
    CHECK_EQ(sim_ram[18], 0xA5u);
    CHECK_EQ(sim_ram[19], 0x5Au);
}
