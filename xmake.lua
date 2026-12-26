set_project("mlaunch")
set_version("0.2.0")
set_xmakever("2.8.3")

add_rules("mode.debug", "mode.release")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})
add_repositories("luiox-repo https://github.com/luiox/luiox-repo.git")
option("winxp")
    set_default(false)
    set_showmenu(true)
    set_description("Build the x86 static XP compatibility release (tools/build_xp.ps1)")
option_end()

option("xp_tests")
    set_default(false)
    set_showmenu(true)
    set_description("Also build the standalone x86 XP core test runner")
option_end()

option("duilib_src")
    set_default("")
    set_showmenu(true)
    set_description("DuiLib_DuiEditor source tree (empty = pinned git package)")
option_end()
local duilib_src = get_config("duilib_src") or ""
if duilib_src ~= "" then
    includes(path.join(duilib_src, "xmake.lua"))
else
    -- Keep standalone and CI builds on the same Win32 DPI/EDIT fixes as the local build.
    add_requires("duilib 4014be091d527d031306b9d18597014dd6f62e89")
end
local enable_tests = not has_config("winxp") or has_config("xp_tests")
if enable_tests then
    add_requires("gtest")
end

-- libca options: only enable C++ core, disable embedded MCU and demo
set_config("with_core", true)
set_config("with_em", false)
set_config("with_demo", false)
set_config("with_tests", false)

includes("third_party/libca")

-- 纯 CRUD 核心：数据模型、JSON 持久化、备份轮转、journal、软删除/撤销。
-- 不依赖 DuiLib / shell32 / ole32，可被 core_tests 独立链接测试。
target("mlaunch-core")
    set_kind("static")
    set_languages("cxx17")
    add_cxxflags("/utf-8")

    if is_mode("debug") then
        set_symbols("debug")
        set_optimize("none")
    else
        set_optimize("faster")
    end

    add_defines("UNICODE", "_UNICODE", "WIN32", "_WINDOWS")
    add_includedirs("src/core", {public = true})
    add_files("src/core/*.cpp", "src/core/utils/*.cpp")
    add_packages("nlohmann_json")
    add_deps("libca_json")
    -- MD5 走 CryptoAPI
    add_syslinks("advapi32")

local function load_xp_thunks(target)
    assert(is_arch("x86") and is_mode("release") and get_config("runtimes") == "MT",
           "XP requires x86 release /MT. Run tools/build_xp.ps1")
    local obj = path.join(os.projectdir(), "build", "xp", "YY_Thunks_for_WinXP.obj")
    assert(os.isfile(obj), "Run tools/build_xp.ps1 to prepare YY-Thunks")
    target:add("files", obj)
end

-- DuiLib UI 层：窗口、控制器、渲染、shell 服务实现。
target("mlaunch")
    set_kind("binary")
    set_languages("cxx17")
    add_cxxflags("/utf-8")

    if is_mode("debug") then
        set_symbols("debug")
        set_optimize("none")
        -- 仅 Debug 构建启用控制台输出（main.cpp 据此决定是否 AllocConsole）。
        add_defines("MLAUNCH_DEV_CONSOLE")
    else
        set_optimize("faster")
    end

    add_defines("UNICODE", "_UNICODE", "WIN32", "_WINDOWS", "UILIB_STATIC")
    add_includedirs("src/ui", {public = true})

    -- Use the project version for both the fixed and display fields in VERSIONINFO.
    set_configdir("$(builddir)/generated/mlaunch")
    add_configfiles("src/ui/mlaunch_version.h.in")
    add_includedirs("$(builddir)/generated/mlaunch")
    add_files("src/ui/*.cpp", "src/ui/preview.rc")
    add_headerfiles("src/ui/*.h")
    add_packages("nlohmann_json")
    if duilib_src ~= "" then
        add_deps("DuiLib")
        add_defines("WINDOWS")
    else
        add_packages("duilib")
    end
    add_deps("mlaunch-core")
    -- Keep the Common Controls and execution-level manifest when only the EXE is copied.
    add_ldflags("/MANIFEST:EMBED", {force = true})
    if has_config("winxp") then
        on_load(load_xp_thunks)
        add_defines("MLAUNCH_XP")
        add_ldflags("/SUBSYSTEM:WINDOWS,5.01", {force = true})
    end

    add_syslinks("user32", "gdi32", "gdiplus", "comctl32", "comdlg32", "ole32", "oleaut32", "imm32", "winmm", "version", "uxtheme", "shell32", "advapi32", "dwmapi")

-- 纯核心测试：不链接 DuiLib / shell32 / ole32，注入 fake 执行器。
target("core_tests")
    set_enabled(enable_tests)
    if has_config("winxp") then
        on_load(load_xp_thunks)
        add_ldflags("/SUBSYSTEM:CONSOLE,5.01", {force = true})
    end
    set_kind("binary")
    set_languages("cxx17")
    add_cxxflags("/utf-8")

    if is_mode("debug") then
        set_symbols("debug")
        set_optimize("none")
    else
        set_optimize("faster")
    end

    add_defines("UNICODE", "_UNICODE", "WIN32", "_WINDOWS")
    add_files("tests/*.cpp")
    add_packages("gtest")
    add_deps("mlaunch-core")
    add_syslinks("advapi32")
