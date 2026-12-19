/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 测试入口。每个测试文件测一个模块，全部在主机上跑，不需要真实的 ECU。
 */
#include <stdio.h>

#include "mxcp/mxcp.h"
#include "test_util.h"

int test_checks;
int test_failures;

static void run(const char *name, void (*fn)(void))
{
    int before = test_failures;
    fn();
    printf("%-12s %s\n", name, (test_failures == before) ? "ok" : "FAILED");
}

int main(void)
{
    run("checksum", test_checksum);
    run("session", test_session);
    run("transport", test_transport);
#if MXCP_ENABLE_DISPATCH
    run("dispatch", test_dispatch);
#endif
    run("mem", test_mem);
    run("seed", test_seed);
    run("daq", test_daq);
    run("stim", test_stim);
    run("pag", test_pag);
    run("pgm", test_pgm);
    run("can", test_can);
    printf("%d checks, %d failures\n", test_checks, test_failures);
    return (test_failures != 0) ? 1 : 0;
}
