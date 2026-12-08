# Raw catalog direct access mode (unsupported / no guarantee)

TEM-0224 adds a direct access mode to the X1 raw registration catalog.

> **This mode is UNSUPPORTED and carries NO GUARANTEE.**
> The copy path (`copy_raw_out` / `copy_raw_in`) is unchanged and remains the
> formal path. The direct mode is a spare route for hot read loops only.

## What it does

Within the host process, a registered slot can expose its backing store as a
pointer/view instead of copying the bytes out. Reads are the primary purpose;
writes use the same mechanism and are limited to slots whose write semantics
are plain storage.

## Opt-in only (default disabled)

The mode is off by default and is reachable only through an explicit opt-in:

- core: `VM_TEMPLATE::set_raw_direct_access(true)` /
  `EMU::raw_catalog_set_direct_access(true)`;
- Mac mailbox: the command `machine-catalog.direct-mode` with the payload
  `enabled=true` (`enabled=false` opts out again).

`machine-catalog.direct.read` and `machine-catalog.direct.write` answer
`{"status":"direct_disabled"}` while the mode is off.

## Mailbox commands

| Command | Payload | Reply |
| --- | --- | --- |
| `machine-catalog.direct-mode` | `enabled=true\|false` | `{"status":"ok","direct_access":"enabled\|disabled","guarantee":"unsupported_no_guarantee"}` |
| `machine-catalog.direct.read` | `generation=.. slot_id=.. offset=.. length=..` | bytes in `data_base64`, plus `"guarantee":"unsupported_no_guarantee"` |
| `machine-catalog.direct.write` | `generation=.. slot_id=.. offset=.. data_base64=..` | `accepted_bytes`, `changed_units` |

## No-guarantee marking in the catalog

- every catalog entry carries
  `"direct_access":{"available":..,"guarantee":"unsupported_no_guarantee","requires_opt_in":true,"risks":[..],"generation_fence":".."}`;
- the catalog carries a top level `"direct_access_policy"` object
  (`"default":"disabled"`, opt-in command, unchanged copy-path note, fence,
  risks);
- the catalog carries the `machine.direct_access` information section with the
  same statement in prose.

## Known risks

- `pointer_staleness_after_generation_replacement` — a pointer can become
  stale when the catalog generation is replaced;
- `thread_safety_is_caller_responsibility` — the caller owns the
  synchronization;
- `internal_layout_may_change_without_notice` — the internal backing layout
  may change at any time.

## Minimum safety fence (generation)

A direct handle records the catalog generation observed at acquisition time.
When the generation is replaced the handle is invalid: a read or write through
it fails with `stale_generation` and touches no memory.

```text
handle.generation            = generation at acquire time
raw_direct_view_valid(handle) = handle.valid && handle.generation == current generation
```

## Slots with a direct view

Only slots with a stable fixed span in the owning device publish a direct
view: `x1turbo.display.text_vram`, `x1turbo.display.attribute_vram`,
`x1turbo.display.kanji_vram` (X1turbo / X1turboZ), `x1turbo.memory.main_ram`,
`x1turbo.memory.extra_ram` (X1turbo / X1turboZ) and `x1turbo.memory.ipl_rom`
(read only). Computed or dynamically allocated regions (registers, CRTC
shadow, PCG / Gaiji planes, EMM RAM) publish no direct view and answer
`direct_unavailable`; the copy path stays their only route.

## Verification level

The boss lowered the verification level for this ticket: build success,
`run_home_checks` PASS, and for the representative slot
`x1turbo.display.text_vram` a direct read that returns the same bytes as a
copy read plus a direct write that is reflected in a later copy read.
Exhaustive per-slot / per-mode / boundary verification is not claimed.

See also `MewMew/Designs/TEM-0224/direct-access-mode.md` for the design notes.
