# Lua 5.5.1 dependency

- Upstream: [Lua 5.5.1](https://www.lua.org/versions.html#5.5)
- Source archive: `https://www.lua.org/ftp/lua-5.5.1.tar.gz`
- SHA-256: `1C4B4068D67061F2A2231AD2B5422E77ACEA1487EA9890F6320AF614F4373DCE`
- License: MIT License (see `doc/readme.html`).
- Release date: 2026-07-24.

The official source distribution is vendored verbatim in this directory without modifying upstream files.
`3rdparty/CMakeLists.txt` defines the static C library target `IncubatorLua` from `src/*.c`, excluding the
standalone CLI entry points `lua.c` and `luac.c`. Configuration and build do not access the network.
`IncubatorRuntime` links `IncubatorLua` privately; public engine headers do not expose Lua headers.
