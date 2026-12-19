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
mxcp_test("test_mxcp_be", "mxcp_be")
mxcp_test("test_mxcp_block", "mxcp_block")
mxcp_test("test_mxcp_min", "mxcp_min")
mxcp_test("test_mxcp_port", "mxcp_port")
mxcp_test("test_mxcp_limits", "mxcp_limits")
