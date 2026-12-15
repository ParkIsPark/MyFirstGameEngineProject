# Lua 5.4.9

This directory vendors the official Lua 5.4.9 source archive for the engine's
embedded scripting runtime.

- Origin: https://www.lua.org/ftp/lua-5.4.9.tar.gz
- SHA-256 of the pristine upstream archive (not the locally edited files): `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6`
- License: the upstream MIT license is preserved in
  [`5.4.9/doc/readme.html`](5.4.9/doc/readme.html).
- Local modifications: `lua.h` and `lapi.c` add the engine-only
  `LUA_GCINSPECT` option. It uses Lua's existing emergency collector, which
  defers finalizers, for bounded editor property inspection. Lua disables
  instruction hooks while running `__gc`, so normal collection can hang the
  editor even when an inspection hook is active. All normal Lua GC operations
  remain upstream behavior. Visual Studio manifests select the embeddable
  library sources and exclude standalone `lua.c` and `luac.c`.
