# ABI declaration provenance

## Xash3D engine callback name/index manifest

File: xash_engine_slots_e4c85f3.hpp

The slot names and their zero-based ordering were recorded from the public API layout in:

- Repository: loonylynn/xash3d-fwgs
- Branch at audit: feature/shallow-water-ripples-step1
- Commit: e4c85f34cbfabaecefe7b8564015621b4decd001
- Reference location: engine/eiface.h, the enginefuncs_t field sequence

The reference header carries a Valve restrictive-use notice. The rewrite file is a newly authored numeric/name manifest: it contains only callback identifiers and their observed positions. It does not include the reference header, reproduce callback prototypes, comments, structure definitions, inline code, or implementation.

This provenance record is a technical source record, not legal advice or a conclusion that any particular reuse is permitted. Keep the manifest isolated from copied source. Every future ABI type declaration and implementation must have its own provenance record and review.

## Scope and limitations

- Indices are zero-based.
- The manifest is pinned to the commit above; it is not a promise of compatibility with another Xash3D revision.
- It records names and order only. It does not validate parameter types, return types, calling conventions, pointed-to structures, ownership rules, or runtime semantics.
- The current i386 layout probe validates the table's 159 pointer slots and the two critical tail offsets. It does not validate each callback's callable type.
- CheckParm is slot 157 and PEntityOfEntIndexAllEntities is slot 158 in this pinned revision.
## Initial typed engine-service wrappers

File: `engine_api.hpp`

The first typed wrapper set declares only three function-pointer signatures needed
for a minimal service bridge:

- `ServerPrint`: accepts one read-only message string and returns no value.
- `Time`: accepts no arguments and returns a floating-point engine time.
- `PrecacheModel`: accepts a model path and returns an integer resource index.

Their slot positions are represented by the independent index manifest:
`ServerPrint` (81), `Time` (93), and `PrecacheModel` (0).

These are handwritten compatibility declarations for the pinned Xash3D FWGS
revision `e4c85f34cbfabaecefe7b8564015621b4decd001`, reference location
`engine/eiface.h` / `enginefuncs_t`. The replacement does not include that
header and does not copy its structure or implementation. The declarations
are limited to these three calls; no other engine function is callable through
this wrapper yet.

The fake-engine test supplies matching local function pointers in the audited
slots, then checks that the wrappers dispatch to the correct callbacks and
handle null tables/slots. This verifies the wrapper mechanics and selected
function types in the current i386 build, not compatibility with a live engine
or the complete ABI of pointed-to objects.

## Synthetic GameInit integration test

The ABI test module's `ProbeGameInit` callback is test-only. It uses the
independently declared wrappers in `engine_api.hpp` for the three functions
listed above. It does not add gameplay behavior, does not define player or
entity callbacks, and must never be installed as the project's active
`hl.so`. The loader test supplies a synthetic engine table whose callbacks
record their arguments and return fixed test values.


## Shared data ABI records

Files: `shared_data_layout.hpp`, `shared_data_layout_probe.cpp`,
`shared_data_layout_test.cpp`, and `shared_data_layout.md`.

The i386 records are independently authored from the pinned Xash3D
`engine/progdefs.h`, `engine/edict.h`, and `common/xash3d_types.h`
layout requirements. The replacement header contains no include of those
reference files. Its sizes and offsets are recorded in
`shared_data_layout.md`; the compile-only probe asserts every member offset
for the 31-field global record and 123-field entity-variable record, plus the
nine top-level entity-slot members.

The independently authored layout declarations were compared successfully
against the compiler-generated Xash3D layouts from the user's local checkout
at commit `7fdbf25a2dcc2ab31b2530347a907976912f803c`. The original audit
baseline was `e4c85f34cbfabaecefe7b8564015621b4decd001`; the relevant
reference headers have identical Git blob IDs at both commits, including
`engine/eiface.h`, `engine/progdefs.h`, `engine/edict.h`,
`common/const.h`, `common/xash3d_types.h`, and `common/port.h`.

The audit-only translation unit was generated outside the repository and
compiled for Linux i386 with `-m32 -std=c++17 -fsyntax-only`. Its 167
field-offset checks and record size/alignment assertions passed. The
restricted reference headers remain external audit inputs, not rewrite
dependencies.

This confirms the audited data-layout surface only. It does not validate
every callable engine function signature, runtime semantics, entity lifecycle
behavior, or the complete live-engine ABI.


## NEW_DLL_FUNCTIONS v1 callback surface

File: `new_dll_api.hpp`

The optional version-1 callback table has five pointer positions. The rewrite
keeps the table storage opaque and independently declares callable types for
`OnFreeEntPrivateData`, `GameShutdown`, `ShouldCollide`,
`CvarValue`, and `CvarValue2`. The version number and callback
position inventory were observed from the pinned Xash3D FWGS public interface
at `engine/eiface.h`, commit
`e4c85f34cbfabaecefe7b8564015621b4decd001`.

The engine's optional-interface loading and private-data cleanup behavior were
audited in `engine/server/sv_game.c` at that same commit. Its Git blob
`37e79df859cf306276e05510514d7c86f7cbdf84` is identical at the user's
local engine commit `7fdbf25a2dcc2ab31b2530347a907976912f803c`.
The loader requests version 1 and clears the callback table when negotiation
fails. Entity private-data cleanup invokes `OnFreeEntPrivateData` before
releasing the engine-owned allocation.

The fixture implementation in `server_entrypoints.cpp` is a test-only
callback that records dispatch through the fake engine's `ServerPrint`
service. It is not a production destructor and does not authorize placement
construction of C++ objects in private data. A later runtime must add an
explicit destructor/ownership registry, test it against this callback, and
leave the actual memory release to the engine.


## Private-object destructor registry

File: `private_object_registry.hpp`

This is original rewrite-side C++ infrastructure. It uses the independently
declared entity record and handle from `shared_data_layout.hpp` and
`entity_lifecycle.hpp`, and the callback ordering documented from the
pinned Xash `engine/server/sv_game.c` implementation. It imports no Valve
SDK or Xash engine implementation code. The registry is a fixed-capacity
array, does not allocate, and does not release engine-owned private data.


## KeyValue callback and map property record

Files: `server_api.hpp`, `entity_keyvalue_store.hpp`.

The callback slot position and data-record field sequence were audited against
the v140 interface in `engine/eiface.h` at Xash3D FWGS commit
`7fdbf25a2dcc2ab31b2530347a907976912f803c`. In the 50-entry DLL_FUNCTIONS
table, KeyValue is slot 6 after GameInit, Spawn, Think, Use, Touch and Blocked.
The record contains three mutable character pointers followed by a 32-bit
handled flag; the independently authored i386 declaration asserts a 16-byte
size and offsets 0, 4, 8 and 12.

The replacement declaration in `server_api.hpp` is handwritten as an ABI
record. The callback and record are not included from or linked against the
Valve-restricted header. The new store in `entity_keyvalue_store.hpp` is
original rewrite-side fixed-capacity C++ code; it copies incoming strings,
retains repeated keys in order, and owns no engine entity or parser memory.

The pinned Xash reference header's Git blob at the audited commit was
`24c16ed474212008f076ccd46e7a1699071b4b8d`. This source record establishes
the observed ABI layout only; it is not a legal conclusion or evidence of a
successful live-engine map parse.


## Entity target lookup and string allocation

Files: `entity_lifecycle.hpp`, `entity_targets.hpp`,
`entity_class_registry.hpp`, and `entity_runtime.hpp`.

The replacement independently declares the Xash engine
`FindEntityByString` callback type using the field sequence observed in
`engine/eiface.h` / `enginefuncs_t` at pinned commit
`e4c85f34cbfabaecefe7b8564015621b4decd001`. The callback is slot 14 in the
existing name/index manifest and has the observed shape
`edict_t* (edict_t*, const char*, const char*)`. The same reference interface
declares `AllocString` at slot 67, returning the engine string index.

These callable declarations were inspected from the reference interface; the
restricted header is not included by the rewrite. `entity_targets.hpp` is
new rewrite-side infrastructure: a fixed-capacity registry retains only the
engine string handle for the map's `killtarget` value, keyed by edict pointer
and serial. `target` and `targetname` use the existing independently
declared entity-variable string-handle fields.

The fake-engine test declares local callbacks with the observed signatures
and verifies target lookup and dispatch. This source record establishes the
selected callable declaration shape and slot position; it does not by itself
prove every engine semantic, live-map behavior, or license status.
