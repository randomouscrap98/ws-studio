# wswantool reproducibility patch

`wf-wswantool` lays out ROM sections with `table.sort()` in
`wf/internal/tool/wswantool/elf2rom/allocator.lua`. Lua 5.4 randomises its
sort pivot (`l_randomizePivot` in `lstate.c`), and the comparator leaves
many entries equal (same type, bank, alignment, emptiness and size). Their
order therefore changed between processes, and so did the ROM layout.

The files under `lua/` are a copy of the Lua modules from the Wonderful
install with two changes:

- `allocator.lua`: each entry gets an `order` number when it is added, and
  the allocation comparator uses it as the final tie-break. The add order
  is the deterministic ELF section order, so the sort result no longer
  depends on the pivot.
- `main.lua`: `sort_initfini_sections` also breaks equal priorities by
  section name.

`wsc/engine.mk` puts `lua/` first on `WF_LUA_PATH`, which `wf-lua` reads.
Nothing in `/opt/wonderful` is modified. The patch itself is kept in
`.agent/reports/C45s-wswantool.patch` for the Wonderful maintainers.

Upstream source: Wonderful's Lua modules as installed on 2026-11-24
(Lua 5.4.9, `wswantool` copyright 2025 Adrian "asie" Siekierka, MIT).
