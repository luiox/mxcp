/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * STIM 接收与写回。运行中的 ODT 不允许改配置；停表时释放尚未提交的数据。
 */
#include "mxcp_priv.h"

#if MXCP_ENABLE_DAQ && MXCP_ENABLE_STIM
/* 即时与事件触发两条路径使用同样的元素边界和错误计数。 */
static void stim_write(const mxcp_odt_t *odt, const uint8_t *data, uint16_t len)
{
    uint16_t pos = 0u;
    uint16_t i;
    for (i = 0u; i < odt->entry_count; i++) {
        const mxcp_entry_t *e = &mxcp.daq.entries[odt->first_entry + i];
        mxcp_addr_t a = {e->addr, e->ext};
        if (pos + e->size > len) {
            mxcp_count(&mxcp.daq_stats.stim_write_errors);
            return;
        }
        if ((e->size != 0u) && (mxcp_mem_write(a, &data[pos], e->size) != MXCP_OK)) {
            mxcp_count(&mxcp.daq_stats.stim_write_errors);
        }
        pos = (uint16_t)(pos + e->size);
    }
}

#if MXCP_STIM_STAGE
/* 给 ODT 找一块暂存区。ODT 已经有暂存区时沿用，新数据覆盖旧数据。没有空闲的返回 0 */
static uint8_t stim_slot_alloc(mxcp_odt_t *odt)
{
    uint8_t s;
    if (odt->stim != 0u) {
        mxcp_count(&mxcp.daq_stats.stim_overwritten);
        return odt->stim;
    }
    for (s = 0u; s < MXCP_STIM_QUEUE; s++) {
        if (mxcp.daq.stim_used[s] == 0u) {
            mxcp.daq.stim_used[s] = 1u;
            odt->stim = (uint8_t)(s + 1u);
            return odt->stim;
        }
    }
    return 0u;
}

static void slot_free(mxcp_odt_t *odt)
{
    mxcp.daq.stim_used[odt->stim - 1u] = 0u;
    odt->stim = 0u;
}

void mxcp_stim_release(mxcp_odt_t *odt)
{
    mxcp_critical_t saved;
    MXCP_CRITICAL_ENTER(saved);
    if (odt->stim != 0u) {
        slot_free(odt);
    }
    MXCP_CRITICAL_LEAVE(saved);
}

/* 先复制并释放槽，应用的内存回调在临界区外执行。 */
void mxcp_stim_commit(mxcp_odt_t *odt, uint8_t *buf)
{
    mxcp_critical_t saved;
    uint8_t len = 0u;
    MXCP_CRITICAL_ENTER(saved);
    if (odt->stim != 0u) {
        uint8_t slot = (uint8_t)(odt->stim - 1u);
        len = mxcp.daq.stim_len[slot];
        (void)memcpy(buf, mxcp.daq.stim_buf[slot], len);
        slot_free(odt);
    }
    MXCP_CRITICAL_LEAVE(saved);
    if (len != 0u) {
        stim_write(odt, buf, len);
    }
}
#endif

/* 收到一帧激励数据：匹配运行中的激励 ODT，放进暂存区或者直接写进存储器 */
uint8_t mxcp_stim_rx(const uint8_t *dto, uint16_t len)
{
    uint16_t i;
    uint8_t pid;

    if ((mxcp.cfg == NULL) || (dto == NULL) || (len < 1u) || (mxcp.daq.running == 0u)) {
        return 0u;
    }
    pid = dto[0];
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        mxcp_list_t *l = &mxcp.daq.lists[i];
        mxcp_odt_t *odt;
        uint16_t odt_index;
        uint16_t pos = 1u;
        uint16_t size;
        const uint8_t required = MXCP_DAQ_RUNNING | MXCP_DAQ_DIRECTION_STIM;
        if (((l->flags & required) != required) || (l->first_pid == MXCP_PID_UNASSIGNED) || (pid < l->first_pid)) {
            continue;
        }
        odt_index = (uint16_t)(pid - l->first_pid);
        if (odt_index >= l->odt_count) {
            continue;
        }
        odt = &mxcp.daq.odts[l->first_odt + odt_index];
        if ((odt_index == 0u) && ((l->flags & MXCP_DAQ_TIMESTAMP) != 0u)) {
            pos = (uint16_t)(pos + MXCP_DAQ_TIMESTAMP_SIZE); /* 跳过第一个 ODT 的时间戳位置 */
        }
        size = mxcp_odt_size(odt);
        if (len < (uint16_t)(pos + size)) {
            return 0u; /* 长度不对，不是给这个 ODT 的 */
        }
#if MXCP_STIM_STAGE
        {
            mxcp_critical_t saved;
            uint8_t slot;
            MXCP_CRITICAL_ENTER(saved);
            slot = stim_slot_alloc(odt);
            if (slot != 0u) {
                mxcp.daq.stim_len[slot - 1u] = (uint8_t)size;
                (void)memcpy(mxcp.daq.stim_buf[slot - 1u], &dto[pos], size);
            } else {
                mxcp_count(&mxcp.daq_stats.stim_dropped);
            }
            MXCP_CRITICAL_LEAVE(saved);
        }
#else
        stim_write(odt, &dto[pos], size);
#endif
        return 1u;
    }
    return 0u;
}
#else
uint8_t mxcp_stim_rx(const uint8_t *dto, uint16_t len)
{
    MXCP_UNUSED(dto);
    MXCP_UNUSED(len);
    return 0u;
}
#endif
