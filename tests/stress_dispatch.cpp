/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 只有主机测试使用 C++ 线程。生产者复用各自的 CAN FD 缓冲区，协议线程逐字节校验。
 */
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include "mxcp/mxcp_dispatch.h"

namespace {
constexpr unsigned producers = 4;
constexpr unsigned per_producer = 10000;
mxcp_dispatch_t inbox{};
std::mutex mutex;
thread_local bool in_lock = false;
std::atomic<bool> failed{false};
std::atomic<unsigned> finished{0};
std::atomic<unsigned> retries{0};
std::thread::id owner;
unsigned expected[producers]{};
unsigned replies = 0;

uintptr_t enter(void *)
{
    mutex.lock();
    in_lock = true;
    return 0;
}

void leave(void *, uintptr_t)
{
    in_lock = false;
    mutex.unlock();
}

uint8_t respond(const mxcp_can_frame_t *frame)
{
    if (in_lock || std::this_thread::get_id() != owner || frame->data[0] != MXCP_PID_RES) {
        failed = true;
    }
    ++replies;
    return 0;
}

uint8_t receive(uint8_t source, const uint8_t *data, uint16_t len, uint8_t *, uint16_t *n, uint16_t)
{
    if (in_lock || std::this_thread::get_id() != owner || source >= producers || len != 62 ||
        mxcp_le32(data) != expected[source]) {
        failed = true;
        return MXCP_ERR_GENERIC;
    }
    const unsigned seq = expected[source]++;
    for (unsigned i = 4; i < len; ++i) {
        if (data[i] != static_cast<uint8_t>(seq + i + source)) {
            failed = true;
        }
    }
    *n = 0;
    return MXCP_OK;
}

void produce(uint8_t source)
{
    uint8_t data[64];
    const mxcp_can_frame_t frame = {0x7E1, data, 64, 1, 0};
    for (unsigned seq = 0; seq < per_producer && !failed; ++seq) {
        data[0] = MXCP_CMD_USER;
        data[1] = source;
        mxcp_le32_put(&data[2], seq);
        for (unsigned i = 6; i < sizeof(data); ++i) {
            data[i] = static_cast<uint8_t>(seq + i - 2 + source);
        }
        while (!failed) {
            auto result = mxcp_post_can(&inbox, &frame);
            if (result == MXCP_DISPATCH_OK) {
                break;
            }
            if (result != MXCP_DISPATCH_FULL) {
                failed = true;
                break;
            }
            ++retries;
            std::this_thread::yield();
        }
        std::memset(data, 0, sizeof(data));
    }
    ++finished;
}
} // namespace

int main()
{
    owner = std::this_thread::get_id();
    mxcp_callbacks_t cb{};
    cb.user_cmd = receive;
    mxcp_can_cfg_t cfg{};
    cfg.xcp.callbacks = &cb;
    cfg.master_id = 0x7E1;
    cfg.slave_id = 0x7E2;
    cfg.is_fd = 1;
    cfg.can_send = respond;
    mxcp_can_init(&cfg);
    const uint8_t connect[] = {MXCP_CMD_CONNECT, 0};
    mxcp_can_rx(cfg.master_id, connect, sizeof(connect), 1);
    const mxcp_dispatch_lock_t lock = {nullptr, enter, leave};
    if (!mxcp_is_connected() || mxcp_dispatch_init(&inbox, &lock) != MXCP_DISPATCH_OK) {
        return 1;
    }
    std::thread threads[producers];
    for (unsigned i = 0; i < producers; ++i) {
        threads[i] = std::thread(produce, static_cast<uint8_t>(i));
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    mxcp_dispatch_stats_t stats{};
    while (!failed) {
        if (mxcp_dispatch_run(&inbox, 7) != MXCP_DISPATCH_OK || std::chrono::steady_clock::now() > deadline) {
            failed = true;
            break;
        }
        const bool done = (finished == producers);
        if (mxcp_dispatch_stats(&inbox, &stats) != MXCP_DISPATCH_OK) {
            failed = true;
        }
        if (done && stats.depth == 0) {
            break;
        }
        std::this_thread::yield();
    }
    for (auto &t : threads) {
        t.join();
    }
    for (unsigned count : expected) {
        if (count != per_producer) {
            failed = true;
        }
    }
    if (replies != 1 + producers * per_producer || stats.can_full != retries || stats.high_water >= MXCP_DISPATCH_CAPACITY) {
        failed = true;
    }
    std::printf("producers=%u responses=%u retries=%u high_water=%u result=%s\n", producers, replies,
                retries.load(), static_cast<unsigned>(stats.high_water), failed ? "failed" : "passed");
    return failed ? 1 : 0;
}
