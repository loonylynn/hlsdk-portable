# Shared-data ABI — pinned Xash3D i386 contract

## Scope and provenance

This record specifies the cross-module data records for the project's pinned
Xash3D FWGS revision:

- Repository: `loonylynn/xash3d-fwgs`
- Branch at audit: `feature/shallow-water-ripples-step1`
- Commit: `e4c85f34cbfabaecefe7b8564015621b4decd001`
- Reference declarations: `engine/progdefs.h`, `engine/edict.h`, and
  `common/xash3d_types.h`.

The replacement declarations are independently authored in
`abi/shared_data_layout.hpp`. That file does not include the reference
headers, and it contains no engine implementation or gameplay logic. Its
purpose is to represent the exact data shape expected at this module boundary.

This is a technical ABI record, not legal advice. Keep the reference headers
out of the rewrite build. An independent compiler-generated comparison against
the local Xash3D checkout at
`7fdbf25a2dcc2ab31b2530347a907976912f803c` has now passed for the records
and members listed below. This establishes layout agreement for the audited
32-bit Linux target; it does not establish runtime compatibility or legal
clearance.

## i386 assumptions and expected layout

The current deployment target is 32-bit Linux i386. The contract assumes
32-bit pointers, 32-bit signed integer fields/string handles, 32-bit floats,
8-bit byte fields, and natural 4-byte alignment. No custom packing is used.

| Record | Size | Alignment | Field count |
|---|---:|---:|---:|
| `GlobalVarsE4C85F3` | 172 | 4 | 31 |
| `EntityVarsE4C85F3` | 676 | 4 | 123 |
| `EdictE4C85F3` | 804 | 4 | 9 top-level fields |
| `AreaLinkE4C85F3` | 8 | 4 | 2 pointers |
| `EntityLeafNumbersE4C85F3` | 96 | 4 | 24 × 32-bit or 48 × 16-bit |

## Global server-variable field offsets

Offsets are decimal byte offsets from the start of the record. Vector fields
occupy 12 bytes; pointer fields occupy 4 bytes on this target; scalar values
and string handles occupy 4 bytes.

| Field | Offset |
|---|---:|
| `time` | 0 |
| `frametime` | 4 |
| `force_retouch` | 8 |
| `mapname` | 12 |
| `startspot` | 16 |
| `deathmatch` | 20 |
| `coop` | 24 |
| `teamplay` | 28 |
| `serverflags` | 32 |
| `found_secrets` | 36 |
| `v_forward` | 40 |
| `v_up` | 52 |
| `v_right` | 64 |
| `trace_allsolid` | 76 |
| `trace_startsolid` | 80 |
| `trace_fraction` | 84 |
| `trace_endpos` | 88 |
| `trace_plane_normal` | 100 |
| `trace_plane_dist` | 112 |
| `trace_ent` | 116 |
| `trace_inopen` | 120 |
| `trace_inwater` | 124 |
| `trace_hitgroup` | 128 |
| `trace_flags` | 132 |
| `changelevel` | 136 |
| `cdAudioTrack` | 140 |
| `maxClients` | 144 |
| `maxEntities` | 148 |
| `pStringBase` | 152 |
| `pSaveData` | 156 |
| `vecLandmarkOffset` | 160 |

## Per-entity variable field offsets

Offsets are decimal byte offsets from the start of the record. Three-component
vectors occupy 12 bytes. String handles and scalar fields occupy 4 bytes.
Entity references are 4-byte pointers. `controller` occupies 4 bytes and
`blending` occupies 2 bytes; natural padding brings the following `scale`
field to offset 324.

| Field | Offset |
|---|---:|
| `classname` | 0 |
| `globalname` | 4 |
| `origin` | 8 |
| `oldorigin` | 20 |
| `velocity` | 32 |
| `basevelocity` | 44 |
| `clbasevelocity` | 56 |
| `movedir` | 68 |
| `angles` | 80 |
| `avelocity` | 92 |
| `punchangle` | 104 |
| `v_angle` | 116 |
| `endpos` | 128 |
| `startpos` | 140 |
| `impacttime` | 152 |
| `starttime` | 156 |
| `fixangle` | 160 |
| `idealpitch` | 164 |
| `pitch_speed` | 168 |
| `ideal_yaw` | 172 |
| `yaw_speed` | 176 |
| `modelindex` | 180 |
| `model` | 184 |
| `viewmodel` | 188 |
| `weaponmodel` | 192 |
| `absmin` | 196 |
| `absmax` | 208 |
| `mins` | 220 |
| `maxs` | 232 |
| `size` | 244 |
| `ltime` | 256 |
| `nextthink` | 260 |
| `movetype` | 264 |
| `solid` | 268 |
| `skin` | 272 |
| `body` | 276 |
| `effects` | 280 |
| `gravity` | 284 |
| `friction` | 288 |
| `light_level` | 292 |
| `sequence` | 296 |
| `gaitsequence` | 300 |
| `frame` | 304 |
| `animtime` | 308 |
| `framerate` | 312 |
| `controller` | 316 |
| `blending` | 320 |
| `scale` | 324 |
| `rendermode` | 328 |
| `renderamt` | 332 |
| `rendercolor` | 336 |
| `renderfx` | 348 |
| `health` | 352 |
| `frags` | 356 |
| `weapons` | 360 |
| `takedamage` | 364 |
| `deadflag` | 368 |
| `view_ofs` | 372 |
| `button` | 384 |
| `impulse` | 388 |
| `chain` | 392 |
| `dmg_inflictor` | 396 |
| `enemy` | 400 |
| `aiment` | 404 |
| `owner` | 408 |
| `groundentity` | 412 |
| `spawnflags` | 416 |
| `flags` | 420 |
| `colormap` | 424 |
| `team` | 428 |
| `max_health` | 432 |
| `teleport_time` | 436 |
| `armortype` | 440 |
| `armorvalue` | 444 |
| `waterlevel` | 448 |
| `watertype` | 452 |
| `target` | 456 |
| `targetname` | 460 |
| `netname` | 464 |
| `message` | 468 |
| `dmg_take` | 472 |
| `dmg_save` | 476 |
| `dmg` | 480 |
| `dmgtime` | 484 |
| `noise` | 488 |
| `noise1` | 492 |
| `noise2` | 496 |
| `noise3` | 500 |
| `speed` | 504 |
| `air_finished` | 508 |
| `pain_finished` | 512 |
| `radsuit_finished` | 516 |
| `pContainingEntity` | 520 |
| `playerclass` | 524 |
| `maxspeed` | 528 |
| `fov` | 532 |
| `weaponanim` | 536 |
| `pushmsec` | 540 |
| `bInDuck` | 544 |
| `flTimeStepSound` | 548 |
| `flSwimTime` | 552 |
| `flDuckTime` | 556 |
| `iStepLeft` | 560 |
| `flFallVelocity` | 564 |
| `gamestate` | 568 |
| `oldbuttons` | 572 |
| `groupinfo` | 576 |
| `iuser1` | 580 |
| `iuser2` | 584 |
| `iuser3` | 588 |
| `iuser4` | 592 |
| `fuser1` | 596 |
| `fuser2` | 600 |
| `fuser3` | 604 |
| `fuser4` | 608 |
| `vuser1` | 612 |
| `vuser2` | 624 |
| `vuser3` | 636 |
| `vuser4` | 648 |
| `euser1` | 660 |
| `euser2` | 664 |
| `euser3` | 668 |
| `euser4` | 672 |

## Engine-owned entity-slot prefix

| Field | Offset | Size |
|---|---:|---:|
| `free` | 0 | 4 |
| `serialnumber` | 4 | 4 |
| `area` | 8 | 8 |
| `headnode` | 16 | 4 |
| `num_leafs` | 20 | 4 |
| `leafnums` union | 24 | 96 |
| `freetime` | 120 | 4 |
| `pvPrivateData` | 124 | 4 |
| `v` (entity variables) | 128 | 676 |

The leaf-number union reserves 96 bytes. The pinned Xash layout exposes both
24 32-bit leaf indices and 48 16-bit leaf indices in the same storage.

## Ownership and lifetime contract

- The engine owns the entity slot, the area-list links, leaf-number storage,
  free/serial metadata, and the private-data allocation referenced by
  `pvPrivateData`.
- The game module may access entity records only while the engine's lifetime
  rules permit it. A slot can be freed and reused; persistent internal handles
  must account for the serial number to detect stale references.
- The game module must not allocate or free the engine's `edict` record or
  take allocator ownership of `pvPrivateData`. Private data must be obtained
  and released through the engine's designated services.
- Internal C++ entity objects remain separate from the engine-owned record.
  Do not put virtual methods, STL containers, references, exceptions, or
  owning smart pointers in these ABI-facing records.
- A pointer stored in a field does not extend the target object's lifetime.

## Tests and their limits

`shared_data_layout_probe.cpp` checks every declared global-variable and
entity-variable field offset, all top-level entity-slot offsets, sizes,
alignments, standard-layout status, and trivial-copyability at compile time.
`shared_data_layout_test.cpp` checks basic synthetic field and pointer
round-tripping.

These checks establish that the handwritten declarations match the
independently recorded i386 layout values. They do not alone prove that the
values match the compiled engine. The next validation step is to compile a
temporary layout dumper against the user's local checkout at the exact commit
above, compare its `sizeof` and `offsetof` output with this file, and keep
that legacy-header-based audit code outside `rewrite/`.

Only after that independent comparison passes should typed entity-allocation,
private-data, lookup, and removal wrappers be introduced. Entity removal and
serial-number-based slot reuse must be covered with a fake-engine lifecycle
test before gameplay migration.
