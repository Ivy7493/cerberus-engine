//! eng — shared engine library (2D Vulkan renderer, input, audio, Steam/UDP
//! networking), built as a static library with GLFW compiled in.
//!
//!   zig build                            # → zig-out/lib/libeng.a + headers
//!   zig build --watch -fincremental      # rebuild on save
//!   zig build -Dsteam=false              # drop Steamworks
//!   zig build -Dtarget=x86_64-linux-gnu.2.31   # portable Linux (any distro with glibc ≥ 2.31)
//!   zig build -Dtarget=x86_64-windows-gnu      # Windows, cross-compiled
//!
//! Headers for Vulkan, GLM, X11, xkbcommon and Wayland come from pkg-config
//! (the devenv provides them) for every target, so the native, old-glibc and
//! Windows builds all take the same path. Nothing links against X11/Wayland:
//! GLFW dlopen()s them at runtime.
//!
//! Zig games consume it as a dependency:
//!
//!   const eng_build = @import("eng");
//!   const eng = b.dependency("eng", .{ .target = target, .optimize = optimize, .steam = steam });
//!   eng_build.link(b, exe, eng);
//!   _ = eng_build.installSteamRuntime(b, eng, exe, b.path("steam_appid.txt"));
//!   const bytecode = eng_build.compileScripts(b, eng, b.path("scripts"));  // release: .lua → .luac
const std = @import("std");

const eng_sources = [_][]const u8{
    "src/core/CrashLog.cpp",
    "src/platform/Window.cpp",
    "src/platform/Input.cpp",
    "src/platform/FrameLimiter.cpp",
    "src/render/VulkanContext.cpp",
    "src/render/Swapchain.cpp",
    "src/render/VulkanUtils.cpp",
    "src/render/Renderer2D.cpp",
    "src/render/StbImage.cpp",
    "src/render/Text.cpp",
    "src/render/Shapes.cpp",
    "src/render/DrawList.cpp",
    "src/render3d/Mesh3D.cpp",
    "src/render3d/ModelFile.cpp",
    "src/render3d/Renderer3D.cpp",
    "src/ui/Ui.cpp",
    "src/ui/Widgets.cpp",
    "src/net/UdpSocket.cpp",
    "src/net/UdpTransport.cpp",
    "src/net/SteamPlatform.cpp",
    "src/net/SteamTransport.cpp",
    "src/net/LagTransport.cpp",
    "src/script/Scripts.cpp",
    "src/ecs/Registry.cpp",
    "src/ecs/World.cpp",
    "src/ecs/LuaEcs.cpp",
    "src/ecs/Content.cpp",
    "src/ecs/Replication.cpp",
    "src/dev/Overlay.cpp",
    "src/editor/ColorMixer.cpp",
    "src/editor/Editor.cpp",
    "src/editor/Game.cpp",
    "src/editor/History.cpp",
    "src/editor/ItemTool.cpp",
    "src/editor/MapDocument.cpp",
    "src/editor/PaintTool.cpp",
    "src/editor/SkyTool.cpp",
    "src/editor/TerrainMeshes.cpp",
    "src/editor/TerrainTool.cpp",
};
/// eng::map, which has to give the same numbers on every machine: no fused
/// multiply-adds, whatever the CPU offers.
const map_sources = [_][]const u8{
    "src/map/Terrain.cpp",
    "src/map/Items.cpp",
    "src/map/Brush.cpp",
    "src/map/MapFolder.cpp",
};

/// Lua 5.4's core and the libraries eng::Scripts exposes. Not io, os, debug
/// or package (loadlib), nor linit.c (Scripts opens what it wants), nor the
/// lua/luac front ends. lstrlib.c is third_party/lua's patched copy (pattern
/// matching charged to the instruction budget), not the tarball's.
const lua_sources = [_][]const u8{
    "lapi.c",    "lcode.c",   "lctype.c",  "ldebug.c",   "ldo.c",     "ldump.c",
    "lfunc.c",   "lgc.c",     "llex.c",    "lmem.c",     "lobject.c", "lopcodes.c",
    "lparser.c", "lstate.c",  "lstring.c", "ltable.c",   "ltm.c",     "lundump.c",
    "lvm.c",     "lzio.c",    "lauxlib.c", "lbaselib.c", "lcorolib.c", "lmathlib.c",
    "ltablib.c", "lutf8lib.c",
};
const lua_public_headers = [_][]const u8{ "lua.h", "luaconf.h", "lauxlib.h", "lualib.h" };
/// The tarball's headers, minus the patched luaconf.h.
const lua_all_headers = [_][]const u8{
    "lapi.h",    "lauxlib.h", "lcode.h",   "lctype.h",  "ldebug.h",  "ldo.h",     "lfunc.h",
    "lgc.h",     "ljumptab.h", "llex.h",   "llimits.h", "lmem.h",    "lobject.h", "lopcodes.h",
    "lopnames.h", "lparser.h", "lprefix.h", "lstate.h", "lstring.h", "ltable.h",  "ltm.h",
    "lua.h",     "lualib.h",  "lundump.h", "lvm.h",     "lzio.h",
};
/// Files third_party/lua replaces (see its headers' "eng:" notes).
const lua_patched = [_][]const u8{ "luaconf.h", "lstrlib.c" };

/// Lua is compiled as C++: errors become exceptions, so they unwind C++
/// frames (destructors run) in bindings instead of longjmp()ing past them.
/// The string-hash seed is constant: with the default (address + time) each
/// state hashes differently, so pairs() order would differ between server
/// and clients.
const lua_flags = [_][]const u8{ "-std=c++20", "-Dluai_makeseed(L)=0u", "-w" };

const glfw_common = [_][]const u8{
    "context.c",     "init.c",         "input.c",       "monitor.c",
    "platform.c",    "vulkan.c",       "window.c",      "egl_context.c",
    "osmesa_context.c", "null_init.c", "null_monitor.c", "null_window.c",
    "null_joystick.c",
};
const glfw_linux = [_][]const u8{
    "posix_time.c",  "posix_thread.c", "posix_module.c", "posix_poll.c",
    "linux_joystick.c", "xkb_unicode.c",
    "x11_init.c",    "x11_monitor.c",  "x11_window.c",   "glx_context.c",
    "wl_init.c",     "wl_monitor.c",   "wl_window.c",
};
const glfw_windows = [_][]const u8{
    "win32_time.c",  "win32_thread.c", "win32_module.c", "win32_init.c",
    "win32_joystick.c", "win32_monitor.c", "win32_window.c", "wgl_context.c",
};
const wayland_protocols = [_][]const u8{
    "wayland",                           "viewporter",
    "xdg-shell",                         "idle-inhibit-unstable-v1",
    "pointer-constraints-unstable-v1",   "relative-pointer-unstable-v1",
    "fractional-scale-v1",               "xdg-activation-v1",
    "xdg-decoration-unstable-v1",
};

/// Header-only pkg-config packages: their include dirs are all eng needs.
const pc_headers_common = [_][]const u8{ "vulkan", "glm" };
const pc_headers_linux = [_][]const u8{
    "x11", "xcursor", "xrandr", "xinerama", "xi", "xext", "xrender", "xfixes", "xkbcommon", "wayland-client",
};

const shaders = [_][]const u8{
    "sprite.vert",    "sprite.frag",
    "mesh3d.vert",    "mesh3d.frag",
    "shadow3d.vert",  "scene2d.vert",
    "scene2d.frag",   "fullscreen.vert",
    "style3d.frag",   "bloom.frag",
    "occlusion.frag",
};
/// #included by the above: named so that editing one rebuilds them.
const shader_includes = [_][]const u8{"scene3d.glsl"};

const steam_sdk = "third_party/steamworks";
const physx = @import("third_party/physx/sources.zig");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const steam = b.option(bool, "steam", "Link Steamworks (lobbies + P2P transport)") orelse true;
    const physics = b.option(bool, "physics", "Build eng::physics (PhysX), as the library eng_physics") orelse false;
    const os = target.result.os.tag;
    if (os != .linux and os != .windows) @panic("eng builds for Linux and Windows only");
    const is_windows = os == .windows;

    const mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .link_libcpp = true,
    });
    addPublicMacros(mod, is_windows);

    // Build options that change eng's headers travel with them, in a generated
    // eng/config.h: ENG_HAVE_STEAM changes SteamPlatform's layout, so libeng.a
    // and the game must never disagree on it (they did once in delve: the
    // engine overwrote the stack past the game's smaller SteamPlatform).
    const config = b.addWriteFiles();
    const config_h = config.add("eng/config.h", if (steam)
        "#pragma once\n// Generated by eng's build.zig.\n#define ENG_HAVE_STEAM 1\n"
    else
        "#pragma once\n// Generated by eng's build.zig: built with -Dsteam=false.\n");
    mod.addIncludePath(config.getDirectory());
    if (steam) {
        // link()/installSteamRuntime() find these on the dependency, so a
        // game can't link Steam into a non-Steam libeng or vice versa.
        b.addNamedLazyPath("steam_api_link", b.path(steamLib(is_windows, .link)));
        b.addNamedLazyPath("steam_api_runtime", b.path(steamLib(is_windows, .runtime)));
    }

    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, mod, pkg);

    const cxx_flags = [_][]const u8{"-std=c++20"};

    // ── GLFW 3.4, built from source ──────────────────────────────────────────
    // Its own library: GLFW's sources refuse the header-option macros
    // (GLFW_INCLUDE_NONE) that eng and games are compiled with.
    const glfw = b.dependency("glfw", .{});
    const glfw_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    glfw_mod.addIncludePath(glfw.path("include"));
    glfw_mod.addCSourceFiles(.{ .root = glfw.path("src"), .files = &glfw_common, .flags = glfwFlags(is_windows) });
    if (is_windows) {
        glfw_mod.addCSourceFiles(.{ .root = glfw.path("src"), .files = &glfw_windows, .flags = glfwFlags(true) });
        for ([_][]const u8{ "gdi32", "user32", "shell32" }) |lib| glfw_mod.linkSystemLibrary(lib, .{});
    } else {
        for (pc_headers_linux) |pkg| addPkgConfigIncludes(b, glfw_mod, pkg);
        glfw_mod.addCSourceFiles(.{ .root = glfw.path("src"), .files = &glfw_linux, .flags = glfwFlags(false) });
        const protocols = b.addWriteFiles();
        for (wayland_protocols) |name| {
            const xml = glfw.path(b.fmt("deps/wayland/{s}.xml", .{name}));
            for ([_][2][]const u8{ .{ "client-header", "-client-protocol.h" }, .{ "private-code", "-client-protocol-code.h" } }) |kind| {
                const scan = b.addSystemCommand(&.{ "wayland-scanner", kind[0] });
                scan.addFileArg(xml);
                const out_name = b.fmt("{s}{s}", .{ name, kind[1] });
                _ = protocols.addCopyFile(scan.addOutputFileArg(out_name), out_name);
            }
        }
        glfw_mod.addIncludePath(protocols.getDirectory());
        for ([_][]const u8{ "dl", "pthread", "m" }) |lib| glfw_mod.linkSystemLibrary(lib, .{});
    }
    const glfw_lib = b.addLibrary(.{ .name = "glfw3", .linkage = .static, .root_module = glfw_mod });
    mod.linkLibrary(glfw_lib);
    mod.addIncludePath(glfw.path("include"));
    if (is_windows) {
        for ([_][]const u8{ "ws2_32", "winmm" }) |lib| mod.linkSystemLibrary(lib, .{});
    } else {
        for ([_][]const u8{ "dl", "pthread", "m" }) |lib| mod.linkSystemLibrary(lib, .{});
    }

    // ── Clay (UI layout; games use its CLAY() macros through <clay.h>) ───────
    // Its implementation is plain C99, compiled once here; the header also
    // compiles as C++20, which is how eng::ui and games include it.
    const clay = b.dependency("clay", .{});
    mod.addCSourceFile(.{ .file = b.path("src/ui/Clay.c"), .flags = &.{ "-std=c99", "-w" } });
    mod.addIncludePath(clay.path(""));

    // ── Shaders → SPIR-V embedded as C arrays (no runtime shader files) ──────
    const gen = b.addWriteFiles();
    for (shaders) |shader| {
        const glslc = b.addSystemCommand(&.{ "glslc", "-mfmt=c" });
        glslc.addFileArg(b.path(b.fmt("shaders/{s}", .{shader})));
        for (shader_includes) |header| glslc.addFileInput(b.path(b.fmt("shaders/{s}", .{header})));
        glslc.addArg("-o");
        const inc = glslc.addOutputFileArg(b.fmt("{s}.inc", .{shader}));
        _ = gen.addCopyFile(inc, b.fmt("{s}.inc", .{shader}));
    }
    mod.addIncludePath(gen.getDirectory());

    // ── Lua 5.4 (built into eng; headers installed under lua/) ──────────────
    const lua = b.dependency("lua", .{});
    const lua_src = luaSources(b, lua);
    const lua_headers = luaHeaders(b, lua_src);
    addLua(mod, lua_src, lua_headers);

    // eng-luac: the bytecode compiler for release scripts, a host tool.
    const luac_mod = b.createModule(.{
        .target = b.graph.host,
        .optimize = .ReleaseSafe,
        .link_libc = true,
        .link_libcpp = true,
    });
    addLua(luac_mod, lua_src, lua_headers);
    luac_mod.addCSourceFile(.{ .file = b.path("tools/eng_luac.cpp"), .flags = &cxx_flags });
    b.installArtifact(b.addExecutable(.{ .name = "eng-luac", .root_module = luac_mod }));

    // ── eng itself ───────────────────────────────────────────────────────────
    mod.addCSourceFiles(.{ .files = &eng_sources, .flags = &cxx_flags });
    mod.addCSourceFiles(.{ .files = &map_sources, .flags = &(cxx_flags ++ .{"-ffp-contract=off"}) });
    // stb_truetype rasterizes font atlases: its own library, always built
    // ReleaseFast, or in Debug a new text size stalls a frame for ~80ms while
    // it bakes (a per-file -O2 flag loses to zig's Debug flags).
    const stbtt_mod = b.createModule(.{ .target = target, .optimize = .ReleaseFast, .link_libc = true, .link_libcpp = true });
    stbtt_mod.addCSourceFile(.{ .file = b.path("src/render/StbTruetype.cpp"), .flags = &.{ "-std=c++20", "-w" } });
    stbtt_mod.addIncludePath(b.path("third_party"));
    mod.linkLibrary(b.addLibrary(.{ .name = "eng_stbtt", .linkage = .static, .root_module = stbtt_mod }));
    // miniaudio's implementation TU trips plenty of warnings; keep eng quiet.
    mod.addCSourceFile(.{ .file = b.path("src/audio/Audio.cpp"), .flags = &(cxx_flags ++ .{"-w"}) });
    mod.addIncludePath(b.path("include"));
    mod.addIncludePath(b.path("third_party"));
    if (steam) mod.addIncludePath(b.path(steam_sdk ++ "/public"));

    const lib = b.addLibrary(.{ .name = "eng", .linkage = .static, .root_module = mod });
    lib.installHeadersDirectory(b.path("include/eng"), "eng", .{});
    lib.installHeader(config_h, "eng/config.h");
    lib.installHeadersDirectory(lua_headers.getDirectory().path(b, "lua"), "lua", .{});
    lib.installHeadersDirectory(glfw.path("include/GLFW"), "GLFW", .{});
    lib.installHeader(clay.path("clay.h"), "clay.h");
    if (steam) lib.installHeadersDirectory(b.path(steam_sdk ++ "/public/steam"), "steam", .{});
    b.installArtifact(lib);

    // ── eng::physics: PhysX and the layer over it ───────────────────────────
    // A library of its own, for games that ask (a minute to build the first
    // time). Always optimized, for the oldest CPU and without fused
    // multiply-adds, so that it gives the same numbers in every build.
    const px_target = b.resolveTargetQuery(blk: {
        var q = target.query;
        q.cpu_arch = .x86_64;
        q.os_tag = os;
        q.abi = target.result.abi;
        q.cpu_model = .{ .explicit = &std.Target.x86.cpu.x86_64_v2 };
        q.cpu_features_add = .empty;
        q.cpu_features_sub = .empty;
        break :blk q;
    });
    const px_mod = b.createModule(.{ .target = px_target, .optimize = .ReleaseFast, .link_libc = true, .link_libcpp = true });
    const px_flags = [_][]const u8{
        "-std=c++20", "-w", "-ffp-contract=off", "-fno-strict-aliasing", "-DNDEBUG", "-DPX_PHYSX_STATIC_LIB", "-DDISABLE_CUDA_PHYSX", "-DPX_SUPPORT_PVD=0", "-DPX_SUPPORT_OMNI_PVD=0",
    };
    const px_root = b.path("third_party/physx");
    px_mod.addCSourceFiles(.{ .root = px_root, .files = &physx.common, .flags = &px_flags });
    px_mod.addCSourceFiles(.{ .root = px_root, .files = if (is_windows) &physx.windows else &physx.linux, .flags = &px_flags });
    px_mod.addCSourceFile(.{ .file = b.path("src/physics/Physics.cpp"), .flags = &px_flags });
    px_mod.addIncludePath(b.path("include"));
    px_mod.addIncludePath(b.path("third_party/physx/include"));
    for (physx.includes) |dir| px_mod.addIncludePath(b.path(b.fmt("third_party/physx/{s}", .{dir})));
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, px_mod, pkg);
    if (is_windows) px_mod.linkSystemLibrary("ws2_32", .{});
    const px_lib = b.addLibrary(.{ .name = "eng_physics", .linkage = .static, .root_module = px_mod });
    if (physics) b.installArtifact(px_lib);
    const pt_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    pt_mod.addCSourceFile(.{ .file = b.path("tests/physics_test.cpp"), .flags = &(cxx_flags ++ .{"-ffp-contract=off"}) });
    pt_mod.addIncludePath(b.path("include"));
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, pt_mod, pkg);
    pt_mod.linkLibrary(px_lib);
    const physics_test = b.addExecutable(.{ .name = "physics_test", .root_module = pt_mod });
    const run_physics = b.addRunArtifact(physics_test);
    const physics_step = b.step("physics-test", "Run eng::physics' tests (-Dtarget=x86_64-windows-gnu -fwine for Windows')");
    physics_step.dependOn(&run_physics.step);
    physics_step.dependOn(&b.addInstallArtifact(physics_test, .{}).step);

    // ── Demos: visual checks for a module each (Linux dev builds) ───────────
    //   zig build ui-demo      [-- --screenshot out.png] [-- --fonts dir]
    //   zig build scene3d-demo [-- --style pixel|cel|smooth] [-- --screenshot out.png]
    // Linked like link() does for games, but against this build's libeng.
    if (!is_windows) {
        const demos = [_][3][]const u8{
            .{ "ui-demo", "examples/ui_demo.cpp", "Build and run eng::ui's demo" },
            .{ "scene3d-demo", "examples/scene3d_demo.cpp", "Build and run eng::Renderer3D's demo" },
        };
        for (demos) |d| {
            const demo_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
            demo_mod.addCSourceFile(.{ .file = b.path(d[1]), .flags = &cxx_flags });
            demo_mod.linkLibrary(lib);
            addPublicMacros(demo_mod, false);
            for (pc_headers_common) |pkg| addPkgConfigIncludes(b, demo_mod, pkg);
            if (steam) {
                demo_mod.addObjectFile(b.path(steamLib(false, .link)));
                demo_mod.addRPath(b.path(steam_sdk ++ "/redistributable_bin/linux64"));
            }
            demo_mod.addObjectFile(.{ .cwd_relative = vulkanLoader(b) });
            const demo = b.addExecutable(.{ .name = d[0], .root_module = demo_mod });
            const run_demo = b.addRunArtifact(demo);
            run_demo.setCwd(b.path("."));
            run_demo.addPassthruArgs();
            b.step(d[0], d[2]).dependOn(&run_demo.step);
        }
    }

    // ── The map editor's demo: for Linux and Windows ─────────────────────────
    //   zig build map-editor-demo [-- maps/name]             # build it and run it
    //   zig build map-editor [-Dtarget=x86_64-windows-gnu]   # only put it in zig-out/map-editor/, ready to copy
    {
        const demo_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
        demo_mod.addCSourceFile(.{ .file = b.path("examples/map_editor_demo.cpp"), .flags = &cxx_flags });
        demo_mod.linkLibrary(lib);
        addPublicMacros(demo_mod, is_windows);
        for (pc_headers_common) |pkg| addPkgConfigIncludes(b, demo_mod, pkg);
        // No Steam: nothing in it is used, so nothing needs its library.
        demo_mod.addObjectFile(if (is_windows) vulkanImportLib(b, b.path("third_party/vulkan/vulkan-1.def")) else .{ .cwd_relative = vulkanLoader(b) });
        const demo = b.addExecutable(.{ .name = "map_editor_demo", .root_module = demo_mod });
        if (target.query.glibc_version != null) demo.linker_allow_shlib_undefined = true;
        const dir: std.Build.InstallDir = .{ .custom = "map-editor" };
        const install = b.step("map-editor", "Put the map editor demo in zig-out/map-editor");
        install.dependOn(&b.addInstallArtifact(demo, .{ .dest_dir = .{ .override = dir } }).step);
        install.dependOn(&b.addInstallDirectory(.{ .source_dir = b.path("examples/fonts"), .install_dir = dir, .install_subdir = "fonts" }).step);
        const run_demo = b.addRunArtifact(demo);
        run_demo.setCwd(b.path("."));
        run_demo.addPassthruArgs();
        b.step("map-editor-demo", "Build and run the map editor's demo").dependOn(&run_demo.step);
    }

    // ── zig build test ───────────────────────────────────────────────────────
    const test_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    test_mod.addCSourceFile(.{ .file = b.path("tests/script_test.cpp"), .flags = &cxx_flags });
    test_mod.addIncludePath(b.path("include"));
    test_mod.addIncludePath(lua_headers.getDirectory());
    test_mod.linkLibrary(lib);
    const script_test = b.addExecutable(.{ .name = "script_test", .root_module = test_mod });
    const run_test = b.addRunArtifact(script_test);
    const compiled = b.addRunArtifact(b.addExecutable(.{ .name = "eng-luac-test", .root_module = luac_mod }));
    compiled.addDirectoryArg(b.path("tests/scripts"));
    run_test.addDirectoryArg(compiled.addOutputDirectoryArg("scripts"));
    const ecs_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    ecs_mod.addCSourceFile(.{ .file = b.path("tests/ecs_test.cpp"), .flags = &cxx_flags });
    ecs_mod.addIncludePath(b.path("include"));
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, ecs_mod, pkg);
    ecs_mod.linkLibrary(lib);
    const run_ecs = b.addRunArtifact(b.addExecutable(.{ .name = "ecs_test", .root_module = ecs_mod }));
    const luaecs_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    luaecs_mod.addCSourceFile(.{ .file = b.path("tests/luaecs_test.cpp"), .flags = &cxx_flags });
    luaecs_mod.addIncludePath(b.path("include"));
    luaecs_mod.addIncludePath(lua_headers.getDirectory());
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, luaecs_mod, pkg);
    luaecs_mod.linkLibrary(lib);
    const run_luaecs = b.addRunArtifact(b.addExecutable(.{ .name = "luaecs_test", .root_module = luaecs_mod }));
    const content_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    content_mod.addCSourceFile(.{ .file = b.path("tests/content_test.cpp"), .flags = &cxx_flags });
    content_mod.addIncludePath(b.path("include"));
    content_mod.addIncludePath(lua_headers.getDirectory());
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, content_mod, pkg);
    content_mod.linkLibrary(lib);
    const run_content = b.addRunArtifact(b.addExecutable(.{ .name = "content_test", .root_module = content_mod }));
    const repl_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    repl_mod.addCSourceFile(.{ .file = b.path("tests/replication_test.cpp"), .flags = &cxx_flags });
    repl_mod.addIncludePath(b.path("include"));
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, repl_mod, pkg);
    repl_mod.linkLibrary(lib);
    const run_repl = b.addRunArtifact(b.addExecutable(.{ .name = "replication_test", .root_module = repl_mod }));
    // The map's data half, alone too: zig build map-test (-Dtarget=x86_64-windows-gnu -fwine).
    const map_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    map_mod.addCSourceFile(.{ .file = b.path("tests/map_test.cpp"), .flags = &(cxx_flags ++ .{"-ffp-contract=off"}) });
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, map_mod, pkg);
    map_mod.linkLibrary(lib);
    const run_map = b.addRunArtifact(b.addExecutable(.{ .name = "map_test", .root_module = map_mod }));
    run_map.addDirectoryArg(b.path("tests/maps/hills"));
    b.step("map-test", "Run eng::map's tests").dependOn(&run_map.step);
    const model_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true, .link_libcpp = true });
    model_mod.addCSourceFile(.{ .file = b.path("tests/model_test.cpp"), .flags = &cxx_flags });
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, model_mod, pkg);
    model_mod.linkLibrary(lib);
    const run_model = b.addRunArtifact(b.addExecutable(.{ .name = "model_test", .root_module = model_mod }));
    run_model.addDirectoryArg(b.path("tests/models"));
    const test_step = b.step("test", "Run eng's own tests (scripting, ECS, the Lua bridge, content/mods, replication, maps, model files)");
    test_step.dependOn(&run_model.step);
    test_step.dependOn(&run_repl.step);
    test_step.dependOn(&run_map.step);
    test_step.dependOn(&run_content.step);
    test_step.dependOn(&run_test.step);
    test_step.dependOn(&run_ecs.step);
    test_step.dependOn(&run_luaecs.step);
}

/// Lua's sources as eng builds them: the tarball's, with third_party/lua's
/// patched luaconf.h (float numbers) and lstrlib.c (pattern matching on the
/// instruction budget) in place of its own. One directory, because Lua's
/// files include each other with quotes (their own directory first).
fn luaSources(b: *std.Build, lua: *std.Build.Dependency) *std.Build.Step.WriteFile {
    const wf = b.addWriteFiles();
    for (lua_sources ++ lua_all_headers) |f| _ = wf.addCopyFile(lua.path(b.fmt("src/{s}", .{f})), f);
    for (lua_patched) |f| _ = wf.addCopyFile(b.path(b.fmt("third_party/lua/{s}", .{f})), f);
    return wf;
}

/// Lua's public headers under a lua/ prefix (<lua/lua.h>), as games see them.
fn luaHeaders(b: *std.Build, src: *std.Build.Step.WriteFile) *std.Build.Step.WriteFile {
    const wf = b.addWriteFiles();
    for (lua_public_headers) |h| _ = wf.addCopyFile(src.getDirectory().path(b, h), b.fmt("lua/{s}", .{h}));
    return wf;
}

fn addLua(m: *std.Build.Module, src: *std.Build.Step.WriteFile, headers: *std.Build.Step.WriteFile) void {
    m.addCSourceFiles(.{ .root = src.getDirectory(), .files = &(lua_sources ++ [_][]const u8{"lstrlib.c"}), .flags = &lua_flags, .language = .cpp });
    m.addIncludePath(headers.getDirectory());
}

/// Compiles every .lua under `src_dir` to bytecode (same relative paths,
/// .luac) with eng-luac, built from the same Lua sources as the runtime.
/// Syntax errors fail the build. Install the result next to the game for
/// release; in dev, point eng::Scripts at the source tree instead.
pub fn compileScripts(b: *std.Build, eng_dep: *std.Build.Dependency, src_dir: std.Build.LazyPath) std.Build.LazyPath {
    const run = b.addRunArtifact(eng_dep.artifact("eng-luac"));
    // Every build: zig's cache doesn't see files added to (or removed from)
    // the directory, so a new script would be missing from the output (and
    // from release packages). Compiling a few dozen small files is cheap.
    run.has_side_effects = true;
    run.addDirectoryArg(src_dir);
    return run.addOutputDirectoryArg("scripts");
}

fn glfwFlags(is_windows: bool) []const []const u8 {
    return if (is_windows)
        &.{ "-std=c99", "-D_GLFW_WIN32", "-DUNICODE", "-D_UNICODE", "-w" }
    else
        &.{ "-std=c99", "-D_GLFW_X11", "-D_GLFW_WAYLAND", "-D_DEFAULT_SOURCE", "-DHAVE_MEMFD_CREATE", "-w" };
}

/// Header subtrees each pkg-config package owns, for when pkg-config gives no
/// -I because the headers sit in the default include dir (/usr/include on a
/// normal distro: pkg-config strips that). Adding all of /usr/include is fine
/// natively but breaks cross builds — Linux's libc headers then clash with
/// MinGW's or the target glibc's — so only these are copied out of it.
/// A trailing '/' marks a directory.
const pc_header_entries = [_]struct { []const u8, []const []const u8 }{
    .{ "vulkan", &.{ "vulkan/", "vk_video/" } },
    .{ "glm", &.{"glm/"} },
    .{ "x11", &.{"X11/"} },
    .{ "xcursor", &.{"X11/"} },
    .{ "xrandr", &.{"X11/"} },
    .{ "xinerama", &.{"X11/"} },
    .{ "xi", &.{"X11/"} },
    .{ "xext", &.{"X11/"} },
    .{ "xrender", &.{"X11/"} },
    .{ "xfixes", &.{"X11/"} },
    .{ "xkbcommon", &.{"xkbcommon/"} },
    .{ "wayland-client", &.{ "wayland-client.h", "wayland-client-core.h", "wayland-client-protocol.h", "wayland-util.h", "wayland-version.h" } },
};

/// A package's headers as system include paths (so warnings in them stay
/// quiet), from pkg-config at configure time. Works for cross targets too,
/// unlike zig's native path detection. Falls back to the package's own
/// subtrees of its includedir (pkg-config strips -I/usr/include) or, when
/// pkg-config doesn't know the package at all (Arch's glm ships no .pc), of
/// the system include dirs.
pub fn addPkgConfigIncludes(b: *std.Build, m: *std.Build.Module, pkg: []const u8) void {
    const entries = for (pc_header_entries) |e| {
        if (std.mem.eql(u8, e[0], pkg)) break e[1];
    } else null;

    const includedir: []const u8 = switch (b.runFallible(&.{ "pkg-config", "--cflags-only-I", pkg }, .{ .stderr_behavior = .ignore })) {
        .success => |out| blk: {
            var found = false;
            var it = std.mem.tokenizeAny(u8, out, " \t\r\n");
            while (it.next()) |flag| {
                if (!std.mem.startsWith(u8, flag, "-I")) continue;
                m.addSystemIncludePath(.{ .cwd_relative = flag[2..] });
                found = true;
            }
            if (found) return;
            break :blk std.mem.trim(u8, pkgConfig(b, &.{ "--variable=includedir", pkg }), " \t\r\n");
        },
        .spawn_failed => std.process.fatal("eng: pkg-config not found (run inside `devenv shell`, or install pkg-config)", .{}),
        .bad_exit_code, .crashed => systemIncludeDirWith(b, pkg, entries orelse
            std.process.fatal("eng: pkg-config doesn't know '{s}' (install its development package, or use devenv)", .{pkg})),
    };

    const isolated = b.addWriteFiles();
    for (entries orelse std.process.fatal(
        "eng: pkg-config gave no include dir for '{s}' and build.zig doesn't know which headers it owns (add it to pc_header_entries)",
        .{pkg},
    )) |entry| {
        if (std.mem.endsWith(u8, entry, "/")) {
            const dir = entry[0 .. entry.len - 1];
            _ = isolated.addCopyDirectory(.{ .cwd_relative = b.pathJoin(&.{ includedir, dir }) }, dir, .{});
        } else {
            _ = isolated.addCopyFile(.{ .cwd_relative = b.pathJoin(&.{ includedir, entry }) }, entry);
        }
    }
    m.addSystemIncludePath(isolated.getDirectory());
}

/// The first system include dir (the ones pkg-config itself treats as system:
/// PKG_CONFIG_SYSTEM_INCLUDE_PATH, else /usr/include and /usr/local/include)
/// holding a package's headers, for packages with no .pc file.
fn systemIncludeDirWith(b: *std.Build, pkg: []const u8, entries: []const []const u8) []const u8 {
    const dirs = b.graph.environ_map.get("PKG_CONFIG_SYSTEM_INCLUDE_PATH") orelse "/usr/include:/usr/local/include";
    var it = std.mem.tokenizeScalar(u8, dirs, ':');
    while (it.next()) |dir| {
        const probe = std.mem.trimEnd(u8, entries[0], "/");
        std.Io.Dir.cwd().access(b.graph.io, b.pathJoin(&.{ dir, probe }), .{}) catch continue;
        return dir;
    }
    std.process.fatal("eng: '{s}' not found by pkg-config or in {s} (install its development package, or use devenv)", .{ pkg, dirs });
}

/// Runs pkg-config, turning failures into a readable message instead of a
/// crash in the build script.
fn pkgConfig(b: *std.Build, args: []const []const u8) []const u8 {
    const argv = std.mem.concat(b.allocator, []const u8, &.{ &.{"pkg-config"}, args }) catch @panic("OOM");
    return switch (b.runFallible(argv, .{ .stderr_behavior = .inherit })) {
        .success => |out| out,
        .spawn_failed => std.process.fatal("eng: pkg-config not found (run inside `devenv shell`, or install pkg-config)", .{}),
        .bad_exit_code, .crashed => std.process.fatal(
            "eng: `pkg-config {s}` failed — is the package's development package installed? (devenv provides all of them)",
            .{std.mem.join(b.allocator, " ", args) catch @panic("OOM")},
        ),
    };
}

/// Links eng into a game: libeng.a, the Vulkan loader, libsteam_api if this
/// eng dependency was built with Steam, and eng's public macros.
///
/// Use this rather than a bare `linkLibrary`. Include paths and system
/// libraries propagate from the artifact, but C macros, library search paths
/// and prebuilt objects don't. Whether Steam is in is read from the
/// dependency itself (and ENG_HAVE_STEAM arrives via eng/config.h), so the
/// game can't disagree with libeng.a about it.
pub fn link(b: *std.Build, exe: *std.Build.Step.Compile, eng_dep: *std.Build.Dependency) void {
    const m = exe.root_module;
    const target = m.resolved_target.?;
    const is_windows = target.result.os.tag == .windows;
    m.linkLibrary(eng_dep.artifact("eng"));
    addPublicMacros(m, is_windows);
    for (pc_headers_common) |pkg| addPkgConfigIncludes(b, m, pkg);
    if (is_windows) {
        m.addObjectFile(vulkanImportLib(b, eng_dep.path("third_party/vulkan/vulkan-1.def")));
    } else {
        m.addObjectFile(.{ .cwd_relative = vulkanLoader(b) });
        // An old-glibc target (x86_64-linux-gnu.2.31) links against this
        // machine's libvulkan, which references newer glibc symbols than the
        // target has; only its DT_NEEDED matters, players' own loader resolves
        // against their glibc. The trade-off: undefined symbols in *any*
        // shared library (e.g. a libsteam_api.so update) then only show up at
        // runtime, so this is limited to explicit-glibc builds — native dev
        // builds keep the check and will catch them.
        if (target.query.glibc_version != null) exe.linker_allow_shlib_undefined = true;
    }
    if (eng_dep.builder.named_lazy_paths.get("steam_api_link")) |lp| m.addObjectFile(lp);
}

/// link() for headless executables (tests, simulations) that use only eng's
/// non-graphics parts (ECS, scripting, ByteStream): the library, its headers
/// and public macros, but no Vulkan loader or Steam runtime. A static archive
/// only contributes the objects the executable references, so nothing that
/// needs those gets pulled in.
pub fn linkHeadless(b: *std.Build, exe: *std.Build.Step.Compile, eng_dep: *std.Build.Dependency) void {
    _ = b;
    const m = exe.root_module;
    m.linkLibrary(eng_dep.artifact("eng"));
    addPublicMacros(m, m.resolved_target.?.result.os.tag == .windows);
}

/// vulkan-1.dll's import library, generated from the loader's export list.
fn vulkanImportLib(b: *std.Build, def: std.Build.LazyPath) std.Build.LazyPath {
    const dlltool = b.addSystemCommand(&.{ b.graph.zig_exe, "dlltool", "-m", "i386:x86-64", "-d" });
    dlltool.addFileArg(def);
    dlltool.addArg("-l");
    return dlltool.addOutputFileArg("libvulkan-1.a");
}

/// The build machine's Vulkan loader, linked only for its soname
/// (libvulkan.so.1, which every system with a Vulkan driver has).
fn vulkanLoader(b: *std.Build) []const u8 {
    const libdir = std.mem.trim(u8, pkgConfig(b, &.{ "--variable=libdir", "vulkan" }), " \t\r\n");
    if (libdir.len == 0) std.process.fatal("eng: pkg-config's vulkan.pc has no libdir", .{});
    // The unversioned libvulkan.so is a dev-package symlink some distros
    // split out; the versioned one ships with the loader itself.
    for ([_][]const u8{ "libvulkan.so", "libvulkan.so.1" }) |name| {
        const path = b.pathJoin(&.{ libdir, name });
        std.Io.Dir.cwd().access(b.graph.io, path, .{}) catch continue;
        return path;
    }
    std.process.fatal("eng: no libvulkan.so or libvulkan.so.1 in {s} (install the Vulkan loader)", .{libdir});
}

/// Macros that must match between eng and everything compiled against its
/// headers (option-dependent ones go in the generated eng/config.h instead).
fn addPublicMacros(m: *std.Build.Module, is_windows: bool) void {
    m.addCMacro("GLFW_INCLUDE_NONE", "1"); // no OpenGL anywhere; skips <GL/gl.h>
    if (is_windows) {
        m.addCMacro("WIN32_LEAN_AND_MEAN", "");
        m.addCMacro("NOMINMAX", "");
        // No _WIN32_WINNT: zig predefines it from the target's minimum OS
        // (Windows 10, 0x0A00 by default — also Steam's minimum), and a
        // second definition conflicts with it.
    }
}

const SteamLibKind = enum { link, runtime };

fn steamLib(is_windows: bool, kind: SteamLibKind) []const u8 {
    const dir = steam_sdk ++ "/redistributable_bin/";
    if (!is_windows) return dir ++ "linux64/libsteam_api.so";
    return switch (kind) {
        .link => dir ++ "win64/steam_api64.lib",
        .runtime => dir ++ "win64/steam_api64.dll",
    };
}

/// Per-executable Steam runtime plumbing, if this eng dependency was built
/// with Steam (otherwise a no-op): rpath $ORIGIN on Linux (libsteam_api.so
/// sits next to the binary), and installs the Steam runtime library plus the
/// game's steam_appid.txt into bin/. Hooked to the install step; also
/// returned, for steps that install only part of a project.
pub fn installSteamRuntime(
    b: *std.Build,
    eng_dep: *std.Build.Dependency,
    exe: *std.Build.Step.Compile,
    appid_file: std.Build.LazyPath,
) *std.Build.Step {
    const step = b.step(b.fmt("{s}-steam-runtime", .{exe.name}), "Install the Steam runtime next to the binary");
    if (eng_dep.builder.named_lazy_paths.get("steam_api_runtime")) |runtime| {
        const is_windows = exe.rootModuleTarget().os.tag == .windows;
        if (!is_windows) exe.root_module.addRPathSpecial("$ORIGIN");
        const name = std.fs.path.basename(steamLib(is_windows, .runtime));
        step.dependOn(&b.addInstallFileWithDir(runtime, .bin, name).step);
        step.dependOn(&b.addInstallFileWithDir(appid_file, .bin, "steam_appid.txt").step);
    }
    b.getInstallStep().dependOn(step);
    return step;
}
