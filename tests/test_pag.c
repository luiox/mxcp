/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 标定页（PAG）测试：切页、软件换页、段和页的信息、段模式、复制页、资源保护、异步回调。
 */
#include "sim.h"
#include "test_util.h"

/* 拼一个地址扩展为 0 的地址 */
static mxcp_addr_t make_addr(uint32_t addr)
{
    mxcp_addr_t a;
    a.addr = addr;
    a.ext = 0u;
    return a;
}

#if MXCP_ENABLE_PAG

/* GET_PAG_PROCESSOR_INFO，要求回 given 的属性和 2 个段 */
static void get_processor_info(uint8_t prop)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PAG_PROCESSOR_INFO);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(2u);
    EXP_U8(prop);
    EXPECT_REPLY();
}

static void set_cal_page(uint8_t mode, uint8_t segment, uint8_t page)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(mode);
    CMD_U8(segment);
    CMD_U8(page);
    EXPECT_OK();
}

static void get_cal_page(uint8_t mode, uint8_t segment, uint8_t page)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_CAL_PAGE);
    CMD_U8(mode);
    CMD_U8(segment);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(page);
    EXPECT_REPLY();
}

/* GET_PAGE_INFO，要求回错误包 */
static void page_info_error(uint8_t segment, uint8_t page, uint8_t err)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PAGE_INFO);
    CMD_U8(0u);
    CMD_U8(segment);
    CMD_U8(page);
    EXPECT_ERR(err);
}

void test_pag(void)
{
    mxcp_addr_t addr;
    mxcp_addr_t out;
    uint8_t i;
    uint8_t (*saved_cb)(uint8_t segment, uint8_t mode);

    sim_init(0u);
    for (i = 0u; i < 64u; i++) {
        sim_ram[i] = (uint8_t)i;
    }
    sim_ram[SIM_SEG_LEN + 0u] = 0x5Au; /* 标定段 0 第 1 页的第一个字节 */
    sim_ram[SIM_SEG_LEN + 3u] = 0xC3u;
    sim_connect();

    /* 处理器信息：应用提供了段模式回调，所以支持冻结 */
    get_processor_info(MXCP_PAG_FREEZE_SUPPORTED);

    /* 只切 XCP 用的页：应用的回调被调用，ECU 页不变 */
    sim_set_page_count = 0u;
    set_cal_page(MXCP_CAL_XCP, 0u, 1u);
    CHECK_EQ(sim_set_page_count, 1u);
    CHECK_EQ(sim_ecu_page, 0u);
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);
    /* 查 ECU 用的页是问应用 */
    get_cal_page(MXCP_CAL_ECU, 0u, 0u);
    get_cal_page(MXCP_CAL_ALL, 0u, 0u);
    /* 软件换页：第 0 页范围内的地址换成第 1 页上的对应地址 */
    addr = make_addr(SIM_SEG0_PAGE0 + 3u);
    addr.ext = 2u;
    mxcp_pag_translate(addr, &out);
    CHECK_EQ(out.addr, SIM_SEG0_PAGE1 + 3u);
    CHECK_EQ(out.ext, 2u);
    /* 不在段里的地址原样返回 */
    mxcp_pag_translate(make_addr(SIM_SEG1_PAGE0), &out);
    CHECK_EQ(out.addr, SIM_SEG1_PAGE0);
    /* 段末尾的下一个字节不算在段里 */
    mxcp_pag_translate(make_addr(SIM_SEG0_PAGE0 + SIM_SEG_LEN), &out);
    CHECK_EQ(out.addr, SIM_SEG0_PAGE0 + SIM_SEG_LEN);
    /* 存储器访问经过软件换页，读到的是第 1 页 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SHORT_UPLOAD);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_SEG0_PAGE0);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0x5Au);
    EXP_U8(0x00u);
    EXP_U8(0x00u);
    EXP_U8(0xC3u);
    EXPECT_REPLY();

    /* 只切 ECU 页：XCP 用的页不变 */
    set_cal_page(MXCP_CAL_ECU, 0u, 0u);
    CHECK_EQ(sim_ecu_page, 0u);
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);
    set_cal_page(MXCP_CAL_ECU, 0u, 1u);
    CHECK_EQ(sim_ecu_page, 1u);
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);
    get_cal_page(MXCP_CAL_ECU, 0u, 1u);
    /* 两个都切 */
    set_cal_page((uint8_t)(MXCP_CAL_ECU | MXCP_CAL_XCP), 0u, 0u);
    CHECK_EQ(sim_ecu_page, 0u);
    get_cal_page(MXCP_CAL_XCP, 0u, 0u);
    get_cal_page(MXCP_CAL_ECU, 0u, 0u);
    get_cal_page(MXCP_CAL_ALL, 0u, 0u);
    /* 只有一个页的段 */
    set_cal_page((uint8_t)(MXCP_CAL_ECU | MXCP_CAL_XCP), 1u, 0u);
    get_cal_page(MXCP_CAL_XCP, 1u, 0u);

    /* SET_CAL_PAGE 的错误 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(0x04u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(9u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_SEGMENT_NOT_VALID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(0u);
    CMD_U8(5u);
    EXPECT_ERR(MXCP_ERR_PAGE_NOT_VALID);
    /* GET_CAL_PAGE 的错误 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_CAL_PAGE);
    CMD_U8(0x40u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(9u);
    EXPECT_ERR(MXCP_ERR_SEGMENT_NOT_VALID);

    /* GET_SEGMENT_INFO：MODE 0 回页数和映射信息，段名放到传输地址 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(2u); /* 页数 */
    EXP_U8(0u);
    EXP_U8(1u); /* 映射数 */
    EXP_U8(0u); /* 压缩方法 */
    EXP_U8(0u); /* 加密方法 */
    EXP_U8(0u);
    EXP_U8(0u); /* 映射信息：段号 */
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UPLOAD);
    CMD_U8(3u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_BYTES("cal", 3u);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
    CMD_U8(0u);
    CMD_U8(1u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(1u);
    EXP_U8(0u);
    EXP_U8(1u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(1u);
    EXPECT_REPLY();
    if (sim_max_cto() < 12u) {
        /* 回复有 12 字节，经典 CAN 一帧装不下 */
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
        CMD_U8(1u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U8(0u);
        EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
        CMD_U8(2u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U8(0u);
        EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    } else {
        /* MODE 1 带地址扩展，MODE 2 带段起始地址，MODE 3 带段长度 */
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
        CMD_U8(1u);
        CMD_U8(0u);
        CMD_U8(0u);
        CMD_U8(0u);
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U8(2u);
        EXP_U8(0u);
        EXP_U8(1u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U32(0u);
        EXPECT_REPLY();
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
        CMD_U8(2u);
        CMD_U8(1u);
        CMD_U8(0u);
        CMD_U8(0u);
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U8(1u);
        EXP_U8(0u);
        EXP_U8(1u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U32(SIM_SEG1_PAGE0);
        EXPECT_REPLY();
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
        CMD_U8(3u);
        CMD_U8(1u);
        CMD_U8(0u);
        CMD_U8(0u);
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U8(1u);
        EXP_U8(0u);
        EXP_U8(1u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U32(SIM_SEG_LEN);
        EXPECT_REPLY();
    }
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
    CMD_U8(4u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEGMENT_INFO);
    CMD_U8(0u);
    CMD_U8(9u);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_SEGMENT_NOT_VALID);

    /* GET_PAGE_INFO */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PAGE_INFO);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8((uint8_t)(MXCP_PAGE_ECU_WITH | MXCP_PAGE_XCP_READ_WITH | MXCP_PAGE_XCP_WRITE_WITHOUT));
    EXP_U8(0u);
    EXP_U8(0u);
    EXPECT_REPLY();
    page_info_error(0u, 5u, MXCP_ERR_PAGE_NOT_VALID);
    page_info_error(9u, 0u, MXCP_ERR_SEGMENT_NOT_VALID);

    /* SET_SEGMENT_MODE 和 GET_SEGMENT_MODE */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_SEGMENT_MODE);
    CMD_U8(MXCP_SEGMENT_FREEZE);
    CMD_U8(0u);
    EXPECT_OK();
    CHECK_EQ(sim_seg_mode, MXCP_SEGMENT_FREEZE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEGMENT_MODE);
    CMD_U8(0u);
    CMD_U8(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(MXCP_SEGMENT_FREEZE);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_SEGMENT_MODE);
    CMD_U8(0u);
    CMD_U8(0u);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_SEGMENT_MODE);
    CMD_U8(2u);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_SEGMENT_MODE);
    CMD_U8(0u);
    CMD_U8(9u);
    EXPECT_ERR(MXCP_ERR_SEGMENT_NOT_VALID);

    /* COPY_CAL_PAGE：应用把第 0 页复制到第 1 页 */
    sim_ram[SIM_SEG_LEN + 3u] = 0x00u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_COPY_CAL_PAGE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_OK();
    CHECK_EQ(sim_copy_count, 1u);
    CHECK_EQ(sim_copy_src_seg, 0u);
    CHECK_EQ(sim_copy_src_page, 0u);
    CHECK_EQ(sim_copy_dst_seg, 0u);
    CHECK_EQ(sim_copy_dst_page, 1u);
    CHECK_EQ(sim_ram[SIM_SEG_LEN + 3u], 3u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_COPY_CAL_PAGE);
    CMD_U8(0u);
    CMD_U8(9u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_PAGE_NOT_VALID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_COPY_CAL_PAGE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(9u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_SEGMENT_NOT_VALID);

#if MXCP_ENABLE_CMD_PENDING
    /* 异步回调：先回 EV_CMD_PENDING，做完才回回复 */
    sim_pending_mode = 1u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(0u);
    CMD_U8(1u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_CMD_BUSY);
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXPECT_ASYNC_OK();
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);
    /* 做完时报错：页不变 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(0u);
    CMD_U8(0u);
    (void)sim_send();
    sim_tx_count = 0u;
    mxcp_cmd_done(0x31u);
    EXPECT_ASYNC_ERR(MXCP_ERR_GENERIC);
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);
    /* 已经取消的切页不能在下一次异步操作成功时生效。 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(0u);
    CMD_U8(0u);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    /* 复制页也可以异步 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_COPY_CAL_PAGE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXPECT_ASYNC_OK();
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);
    sim_pending_mode = 0u;
#endif

    /* 断开后 XCP 用的页回到第 0 页 */
    set_cal_page(MXCP_CAL_XCP, 0u, 1u);
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    sim_connect();
    get_cal_page(MXCP_CAL_XCP, 0u, 0u);

    /* CAL_PAG 资源锁着时不能改页，查信息的命令不受影响 */
    sim_config(0u, 1u, 0u, MXCP_RES_CAL_PAG);
    sim_connect();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_CAL_PAGE);
    CMD_U8(MXCP_CAL_XCP);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_SEGMENT_MODE);
    CMD_U8(MXCP_SEGMENT_FREEZE);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_COPY_CAL_PAGE);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(1u);
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    get_cal_page(MXCP_CAL_XCP, 0u, 0u);
    get_processor_info(MXCP_PAG_FREEZE_SUPPORTED);
    sim_unlock(MXCP_RES_CAL_PAG);
    set_cal_page(MXCP_CAL_XCP, 0u, 1u);
    get_cal_page(MXCP_CAL_XCP, 0u, 1u);

    /* 应用不提供查页回调：ECU 和 ALL 模式回 MODE_NOT_VALID，查 XCP 用的页照常 */
    saved_cb = sim_callbacks.get_cal_page;
    sim_callbacks.get_cal_page = NULL;
    sim_config(0u, 1u, 0u, 0u);
    sim_connect();
    get_cal_page(MXCP_CAL_XCP, 0u, 0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_CAL_PAGE);
    CMD_U8(MXCP_CAL_ECU);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_CAL_PAGE);
    CMD_U8(MXCP_CAL_ALL);
    CMD_U8(0u);
    EXPECT_ERR(MXCP_ERR_MODE_NOT_VALID);
    sim_callbacks.get_cal_page = saved_cb;
}
#else
void test_pag(void)
{
    mxcp_addr_t out;
    /* 标定页功能被裁掉：命令不认识，软件换页原样返回 */
    sim_init(0u);
    sim_connect();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_PAG_PROCESSOR_INFO);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
    mxcp_pag_translate(make_addr(SIM_RAM_BASE), &out);
    CHECK_EQ(out.addr, SIM_RAM_BASE);
}
#endif
