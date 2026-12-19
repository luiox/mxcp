-- SPDX-License-Identifier: Apache-2.0
-- Copyright 2026 luiox

-- 应用层示例，演示程序和目标板示例都用它。板级接口 board.h 由各个目标自己实现
target("app_xcp")
    set_kind("static")
    set_group("examples")
    add_deps("mxcp")
    add_files("common/app_xcp.c")
    add_headerfiles("common/(app_xcp.h)", "common/(board.h)")
    add_includedirs("common", {public = true})

-- 主机上能跑的演示：假的 CAN 总线和假的 Flash，一个脚本扮演上位机把协议栈走一遍
if not is_plat("cross") then
    target("host_demo")
        set_kind("binary")
        set_group("examples")
        add_deps("app_xcp")
        add_files("host_demo/*.c")
    target_end()
end

-- 目标板上挂任务和中断的写法，编成静态库。用交叉编译器编译时同时检查移植层能不能编过
target("xcp_integration")
    set_kind("static")
    set_group("examples")
    add_deps("app_xcp")
    add_files("target/xcp_integration.c")
    if has_config("mxcp_dispatch") then
        add_files("target/xcp_multicore.c")
    end
