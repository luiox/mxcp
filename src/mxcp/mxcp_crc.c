/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_crc.c
 *
 * BUILD_CHECKSUM 用的校验算法，共 9 种，类型码见 MXCP_CKSUM_xxx。
 *
 * 算法参数按 ASAM MCD-1 XCP Part 1 的校验算法一节，并和 pyxcp 的实现逐项核对过。
 * tests/test_checksum.c 里有按这些定义独立算出来的参考值：
 *   ADD_11、ADD_12、ADD_14  所有字节求和，分别保留低 8、16、32 位
 *   ADD_22、ADD_24          按 16 位字求和，分别保留低 16、32 位，末尾不足补 0
 *   ADD_44                  按 32 位双字求和，末尾不足补 0
 *   CRC_16                  多项式 0x8005，初值 0，输入输出都反转
 *   CRC_16_CITT             多项式 0x1021，初值 0xFFFF，不反转
 *   CRC_32                  多项式 0x04C11DB7 反射形式 0xEDB88320，初值和结果异或 0xFFFFFFFF
 * 按字求和时字节数按报文字节序解释，也就是 CONNECT 回复里告诉上位机的字节序。
 *
 * 用法是流式的：init 一次，update 若干次，最后 value 取结果。
 */
#include "mxcp_priv.h"

void mxcp_cksum_init(mxcp_cksum_t *c, uint8_t type)
{
    (void)memset(c, 0, sizeof(*c));
    c->type = type;
    c->crc = (type == MXCP_CKSUM_CRC_16_CITT) ? 0xFFFFu : 0u;
    c->crc32 = 0xFFFFFFFFu;
}

/* 处理凑满 4 字节的一段，按字求和的算法在这里累加 */
static void add_word(mxcp_cksum_t *c, const uint8_t *p)
{
    c->words = (uint32_t)(c->words + mxcp_get_u16(p) + mxcp_get_u16(&p[2]));
    c->dwords += mxcp_get_u32(p);
}

static void crc16_byte(mxcp_cksum_t *c, uint8_t b)
{
    uint8_t i;
    c->crc = (uint16_t)(c->crc ^ b);
    for (i = 0u; i < 8u; i++) {
        if ((c->crc & 1u) != 0u) {
            c->crc = (uint16_t)((c->crc >> 1) ^ 0xA001u);
        } else {
            c->crc = (uint16_t)(c->crc >> 1);
        }
    }
}

static void crc16_citt_byte(mxcp_cksum_t *c, uint8_t b)
{
    uint8_t i;
    c->crc = (uint16_t)(c->crc ^ ((uint16_t)b << 8));
    for (i = 0u; i < 8u; i++) {
        if ((c->crc & 0x8000u) != 0u) {
            c->crc = (uint16_t)((c->crc << 1) ^ 0x1021u);
        } else {
            c->crc = (uint16_t)(c->crc << 1);
        }
    }
}

static void crc32_byte(mxcp_cksum_t *c, uint8_t b)
{
    uint8_t i;
    c->crc32 ^= b;
    for (i = 0u; i < 8u; i++) {
        if ((c->crc32 & 1u) != 0u) {
            c->crc32 = (c->crc32 >> 1) ^ 0xEDB88320u;
        } else {
            c->crc32 >>= 1;
        }
    }
}

void mxcp_cksum_update(mxcp_cksum_t *c, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    for (i = 0u; i < len; i++) {
        uint8_t b = data[i];
        c->bytes = (uint32_t)(c->bytes + b);
        switch (c->type) {
        case MXCP_CKSUM_CRC_16:
            crc16_byte(c, b);
            break;
        case MXCP_CKSUM_CRC_16_CITT:
            crc16_citt_byte(c, b);
            break;
        case MXCP_CKSUM_CRC_32:
            crc32_byte(c, b);
            break;
        default:
            /* 求和类算法：先攒够 4 字节再按字累加，跨多次 update 也不会错位 */
            c->tail[c->tail_len] = b;
            c->tail_len++;
            if (c->tail_len >= 4u) {
                add_word(c, c->tail);
                c->tail_len = 0u;
            }
            break;
        }
    }
}

uint32_t mxcp_cksum_value(const mxcp_cksum_t *c)
{
    uint8_t pad[4];
    mxcp_cksum_t t;
    switch (c->type) {
    case MXCP_CKSUM_ADD_11:
        return c->bytes & 0xFFu;
    case MXCP_CKSUM_ADD_12:
        return c->bytes & 0xFFFFu;
    case MXCP_CKSUM_ADD_14:
        return c->bytes;
    case MXCP_CKSUM_ADD_22:
    case MXCP_CKSUM_ADD_24:
    case MXCP_CKSUM_ADD_44:
        /* 末尾不足一个字的部分补 0 再累加 */
        t = *c;
        if (t.tail_len != 0u) {
            (void)memset(pad, 0, sizeof(pad));
            (void)memcpy(pad, t.tail, t.tail_len);
            add_word(&t, pad);
        }
        if (c->type == MXCP_CKSUM_ADD_22) {
            return t.words & 0xFFFFu;
        }
        if (c->type == MXCP_CKSUM_ADD_24) {
            return t.words;
        }
        return t.dwords;
    case MXCP_CKSUM_CRC_16:
    case MXCP_CKSUM_CRC_16_CITT:
        return c->crc;
    case MXCP_CKSUM_CRC_32:
        return c->crc32 ^ 0xFFFFFFFFu;
    default:
        return 0u;
    }
}
