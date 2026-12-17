/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 校验算法测试。
 *
 * 参考值是这样来的：按 pyxcp 里 9 种算法的定义（求和、按字求和、CRC 表、zlib.crc32）
 * 用独立脚本对下面这 32 字节算出来的。每种算法再用 1、3、5、7 字节分段的方式喂进去，
 * 结果必须和一次喂完一样。
 */
#include "test_util.h"

#include "../src/mxcp_priv.h"

/* 32 字节样本：1 到 16，241 到 255，再加一个 0 */
static const uint8_t sample[32] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
    0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10,
    0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF, 0x00,
};

typedef struct {
    uint8_t type;
    uint32_t little;
    uint32_t big;
} vector_t;

static const vector_t vectors[] = {
    {MXCP_CKSUM_ADD_11, 0x00000010u, 0x00000010u},
    {MXCP_CKSUM_ADD_12, 0x00000F10u, 0x00000F10u},
    {MXCP_CKSUM_ADD_14, 0x00000F10u, 0x00000F10u},
    {MXCP_CKSUM_ADD_22, 0x00001800u, 0x00000710u},
    {MXCP_CKSUM_ADD_24, 0x00071800u, 0x00080710u},
    {MXCP_CKSUM_ADD_44, 0x140C03F8u, 0xFC040B10u},
    {MXCP_CKSUM_CRC_16, 0x0000C76Au, 0x0000C76Au},
    {MXCP_CKSUM_CRC_16_CITT, 0x00009D50u, 0x00009D50u},
    {MXCP_CKSUM_CRC_32, 0x89CD97CEu, 0x89CD97CEu},
};

/* 每次最多喂 chunk 字节 */
static uint32_t calc(uint8_t type, uint32_t chunk)
{
    mxcp_cksum_t c;
    uint32_t pos = 0u;
    mxcp_cksum_init(&c, type);
    while (pos < sizeof(sample)) {
        uint32_t n = (uint32_t)sizeof(sample) - pos;
        if (n > chunk) {
            n = chunk;
        }
        mxcp_cksum_update(&c, &sample[pos], n);
        pos += n;
    }
    return mxcp_cksum_value(&c);
}

void test_checksum(void)
{
    uint16_t i;
    for (i = 0u; i < (uint16_t)(sizeof(vectors) / sizeof(vectors[0])); i++) {
        uint32_t want = MXCP_WIRE_BIG_ENDIAN ? vectors[i].big : vectors[i].little;
        CHECK_EQ(calc(vectors[i].type, sizeof(sample)), want);
        CHECK_EQ(calc(vectors[i].type, 1u), want);
        CHECK_EQ(calc(vectors[i].type, 3u), want);
        CHECK_EQ(calc(vectors[i].type, 5u), want);
        CHECK_EQ(calc(vectors[i].type, 7u), want);
    }
    /* 空数据：求和为 0，CRC_16_CITT 的初值原样出来，CRC_32 是 0 */
    {
        mxcp_cksum_t c;
        mxcp_cksum_init(&c, MXCP_CKSUM_ADD_44);
        CHECK_EQ(mxcp_cksum_value(&c), 0u);
        mxcp_cksum_init(&c, MXCP_CKSUM_CRC_16_CITT);
        CHECK_EQ(mxcp_cksum_value(&c), 0xFFFFu);
        mxcp_cksum_init(&c, MXCP_CKSUM_CRC_32);
        CHECK_EQ(mxcp_cksum_value(&c), 0u);
    }
}
