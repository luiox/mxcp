-- SPDX-License-Identifier: Apache-2.0
-- Copyright 2026 luiox

-- 生成一个测试程序，链接到对应的协议栈库变体。配置宏从库那里继承
function mxcp_test(name, lib)
    target(name)
        set_kind("binary")
        set_group("test")
        add_files("*.c")
        add_deps(lib)
        add_tests("protocol")
    target_end()
end

mxcp_test("test_mxcp", "mxcp")
mxcp_test("test_mxcp_queued", "mxcp_queued")
mxcp_test("test_mxcp_be", "mxcp_be")
mxcp_test("test_mxcp_block", "mxcp_block")
mxcp_test("test_mxcp_min", "mxcp_min")
mxcp_test("test_mxcp_port", "mxcp_port")
mxcp_test("test_mxcp_limits", "mxcp_limits")

-- 仅主机压测使用 C++ 标准线程，库和板级示例仍为 C99。
target("stress_dispatch")
    set_kind("binary")
    set_group("test")
    set_languages("c++17")
    add_deps("mxcp_queued")
    add_files("stress_dispatch.cpp")
    if is_plat("linux") then
        add_syslinks("pthread")
    end
    if is_plat("windows") then
        add_cxxflags("/utf-8", {tools = {"cl", "clang_cl"}})
    end
    add_tests("multicore", {timeout = 60000})
target_end()

target("test_e3119")
    set_kind("binary")
    set_group("test")
    add_deps("e3119_xcp")
    add_files("e3119/test_e3119.c")
    add_tests("single_image")
target_end()
