# ABI validation plan

The first validation pass is intentionally observational. It does not patch, load, or overwrite the currently installed modules.

## Pass A — module exports

Use `check_exports.py` on the existing built DLLs to record the exported entry points. Run it against both the old SDK and, later, the replacement modules.

Example using the project's deployment layout:

```bash
python3 rewrite/abi/check_exports.py \
  --server "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/dlls/hl.so" \
  --client "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/cl_dlls/client.so"
```

The script checks symbol presence only. It does not prove that a function has the correct signature or that callback tables have the correct layout.

## Pass B — layout and call verification

Before writing ABI structures, produce a versioned layout specification for the selected engine revision. Verification must cover:

- Target architecture, pointer width, integer widths, alignment and calling conventions.
- Sizes, alignments and important offsets of each structure that crosses the module boundary.
- Every callback slot's order and signature in each function table.
- Exported symbol names and module initialization order.
- Engine-owned entity lifetime and private-data ownership.
- The Xash-specific extensions actually used by the project.

Any layout result must be captured as a checked-in test fixture generated from an independently specified ABI description. It must not depend on including the legacy Valve-restricted headers in the replacement build.

## Pass C — isolated load test

Build a separate replacement server module and client module. Do not change the existing `server` or `client` targets.

Load the new modules only in a disposable copy of the game install. Verify startup, map load, entity dispatch and clean shutdown before migrating gameplay. A failed test must leave the currently working game install untouched.

## Pass D — behavioural regression

Migrate one small entity family at a time and compare old/new behaviour on the same maps. Record expected behaviour before changing implementation. Existing project-specific effects are regression requirements, not optional cleanup.


## Pass A.1 — compile-only i386 layout probe

A standalone CMake project now exists under `rewrite/`. It does not link to the legacy SDK, does not use Valve-restricted headers, and does not modify the active game modules.

Configure it explicitly for i386 and build outside the worktree:

```bash
cmake -S rewrite -B /tmp/hlsdk-rewrite-abi-i386 \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS=-m32

cmake --build /tmp/hlsdk-rewrite-abi-i386 --verbose
```

The target contains compile-time checks for 32-bit pointers, the 159-slot Xash3D engine-function table, the 50-slot server callback table, the 5-slot new-server callback table, and the two final engine-function slot offsets.

A successful build validates those compile-time assumptions only. It does not load a module, call the engine, prove every callback signature, or validate the full entity/global/network structure layouts.

Before running the compile-only probe, record the architecture of the installed reference modules:

```bash
file \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/dlls/hl.so" \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/cl_dlls/client.so"

readelf -h \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/dlls/hl.so" \
  | grep -E 'Class:|Machine:'

readelf -h \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/cl_dlls/client.so" \
  | grep -E 'Class:|Machine:'
```


## Pass A.2 — isolated server entry-point smoke test

The rewrite tree contains an ABI-only shared module and a small dynamic-loader host:

- `abi/server_entrypoints.cpp` exports `GiveFnptrsToDll`, `GetEntityAPI`, and `GetEntityAPI2`.
- `abi/loader_smoke_test.cpp` opens that test module with `dlopen`, resolves the three names, negotiates version 140, and invokes one synthetic `GameInit` callback.
- That test callback calls only the typed `ServerPrint`, `Time`, and `PrecacheModel` wrappers against a fake engine table. The other 49 server callback slots remain null. It contains no gameplay and is **not a functioning game DLL**.

Build and run it in the isolated build directory:

```bash
cmake -S rewrite -B /tmp/hlsdk-rewrite-abi-i386 \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS=-m32

cmake --build /tmp/hlsdk-rewrite-abi-i386 --verbose

ctest --test-dir /tmp/hlsdk-rewrite-abi-i386 --output-on-failure
```

Expected test name: `hlsdk_rewrite_server_module_entrypoints`.

Do not copy `hlsdk_server_abi_probe.so` into the active game directory or rename it to `hl.so`. Its only purpose is to exercise the exported entry points and version negotiation in a local test process.

A passing test still does not prove the complete engine callback function signatures, the 159 individual engine-function types, or live in-engine entity lifecycle behaviour. Those are later validation phases.

## Pass B.1 — pinned engine callback slot-name inventory

The rewrite now has an independently authored name/index manifest at
`abi/xash_engine_slots_e4c85f3.hpp`. It maps all 159 engine callback positions
for the pinned Xash3D revision without importing the restricted engine header
or reproducing any callback prototypes.

The manifest is accompanied by `abi/provenance.md`, which records its source
revision and the limits of what the manifest establishes.

The layout probe now checks that the named positions agree with the existing
opaque table contract:

- `CheckParm`: slot 157, byte offset 628 on i386.
- `PEntityOfEntIndexAllEntities`: slot 158, byte offset 632 on i386.
- Total engine callback table: 159 pointer slots, 636 bytes on i386.

Re-run Pass A.1 and Pass A.2 after updating the worktree. The next bridge task
is not to declare all 159 function signatures at once. It is to identify the
small set of engine functions needed for module initialization and basic
single-player lifecycle, define their ABI types independently, and add
compile-time/call-boundary tests for that subset before expanding by subsystem.
The map is a positional index reference only; never call a slot through a
function-pointer type until that exact signature and its dependent ABI types
have been reviewed.
## Pass B.2 — first typed engine-service bridge

The rewrite now contains `abi/engine_api.hpp`, a narrow typed view over the
pinned 159-slot table. The first callable services are:

- `server_print()` — slot 81
- `engine_time()` — slot 93
- `precache_model()` — slot 0

The view keeps the raw engine table opaque and checks for a null table, null
slot, and null string argument before dispatch. Its function-pointer casts are
deliberately limited to these individually reviewed signatures.

A fake-engine test populates only those three table positions and verifies
dispatch, argument/result handling, and null handling. The dynamic-loader test
also passes the fake table through `GiveFnptrsToDll` and invokes the synthetic
`GameInit` callback, proving this narrow path end to end inside the test process.
It does not invoke a live Xash3D engine and does not validate entity, movement,
save/restore, or client interfaces.

Build and run:

```bash
cmake -S rewrite -B /tmp/hlsdk-rewrite-abi-i386 \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS=-m32

cmake --build /tmp/hlsdk-rewrite-abi-i386 --verbose

ctest --test-dir /tmp/hlsdk-rewrite-abi-i386 --output-on-failure
```

Expected tests:
- `hlsdk_rewrite_server_module_entrypoints`
- `hlsdk_rewrite_engine_api_dispatch`

Do not install either probe module in the game directory. This stage only
tests the adapter against a synthetic engine function table.


## Pass B.3 — shared-data layout probe (i386)

The rewrite now defines its own data-only records in
`abi/shared_data_layout.hpp` for the pinned Xash3D revision:

- `GlobalVarsE4C85F3`: 31 fields, 172 bytes, alignment 4.
- `EntityVarsE4C85F3`: 123 fields, 676 bytes, alignment 4.
- `EdictE4C85F3`: 9 top-level fields, 804 bytes, alignment 4.
- The entity leaf-number union reserves 96 bytes; the area link is 8 bytes.

`abi/shared_data_layout_probe.cpp` asserts every global-variable and
entity-variable field offset, every top-level edict offset, and the expected
sizes, alignments and plain-record properties. The runtime test uses synthetic
records only. No real engine memory is accessed.

After pulling, run the same i386 CMake build and CTest commands. Expected test
names are:

- `hlsdk_rewrite_server_module_entrypoints`
- `hlsdk_rewrite_engine_api_dispatch`
- `hlsdk_rewrite_shared_data_layout`

**Important verification boundary:** these assertions prove internal
consistency with the independently recorded layout values; they do not by
themselves compare the declarations with the compiler's layout of the pinned
engine headers. Before any live-engine access, compile a disposable audit-only
translation unit against the exact Xash3D commit and compare all listed
`sizeof`/`offsetof` results. Keep that reference-header audit outside
`rewrite/`; the replacement build must remain independent of the restricted
headers.


## Pass B.4 — NEW_DLL_FUNCTIONS v1 and private-data release callback

The replacement now specifies the optional five-slot NEW_DLL_FUNCTIONS
interface in `abi/new_dll_api.hpp`, with version 1 and independently
declared callable types for its five callback positions. The isolated server
ABI fixture exports `GetNewDLLFunctions` and registers a test-only
`OnFreeEntPrivateData` callback in slot 0.

The dynamic-loader smoke test now verifies:

- Export discovery for `GetNewDLLFunctions`.
- Successful version-1 negotiation and a five-slot table with only slot 0 set.
- Invocation of `OnFreeEntPrivateData` with a synthetic edict containing
  non-null private data.
- Safe no-op handling for a null edict in the fixture callback.
- Version mismatch reporting and null-argument rejection.

The callback in this ABI fixture is deliberately instrumentation only. It
prints a test message; it does not own or destroy C++ objects. The replacement
must implement its real object-destructor registry before constructing C++
objects in engine-managed private data.

The pinned Xash loader treats this interface as optional: it looks up
`GetNewDLLFunctions`, requests version 1, and clears the table if negotiation
fails. The pinned `SV_FreePrivateData` calls slot 0 before releasing the
private-data block. The `engine/server/sv_game.c` blob is identical between
the audited reference commit `e4c85f34cbfabaecefe7b8564015621b4decd001`
and the user's engine checkout commit
`7fdbf25a2dcc2ab31b2530347a907976912f803c`.

Run the normal i386 configure/build/CTest commands. This remains a synthetic
module test and must not be installed into the active game directory.


## Pass B.5 — private-object destructor registry

The fixed-capacity registry is tested without a running engine. The fake-engine
test verifies valid registration, duplicate and mismatched identity rejection,
serial mismatch rejection, exact destructor dispatch, repeated callback
idempotence, explicit destruction followed by engine callback, replacement of
the private-data block, callback while the edict free flag is set, re-entrant
callback safety, null inputs, and capacity exhaustion.

The test does not allocate or free private-data memory. It models the Xash
ordering in which the old `pvPrivateData` remains attached during
`OnFreeEntPrivateData`, then the engine releases or replaces the block.


## Pass B.6 — module-owned destructor callback integration

The loader smoke test resolves a test-only registration export, registers a
synthetic object whose address equals the engine private-data pointer, and
invokes the negotiated `OnFreeEntPrivateData` function pointer. It verifies
duplicate registration rejection, block and serial mismatch rejection,
exactly-once destructor dispatch, and harmless null/unmatched callbacks.
This validates the fixture's module-owned registry lifetime and callback route,
not live Xash loading or production registry capacity.


## Pass B.7 — typed C++ entity-root construction

`abi/entity_object_factory.hpp` adds a type-specific construction/access
helper over the engine lifecycle bridge and private-object registry. Its fake
engine test verifies:

- Allocation uses the engine service and requests exactly `sizeof(T)`.
- Construction occurs only when the edict has no existing private-data block
  and the engine release service is available.
- The root object is placement-constructed at the beginning of the engine
  block and can be retrieved only through a live matching handle and registry
  entry.
- Explicit release destroys the object once before the engine frees the block.
- An engine-driven private-data release reaches the registry callback and
  destroys the root once.
- Stale handles, foreign private data, and missing release services are
  rejected without allocating a replacement block.

The initial helper requires `noexcept` constructors/destructors and supports
types aligned no more strictly than `std::max_align_t`. It does not create
entity slots, own engine memory, or implement classname registration/map
spawn dispatch.

Reconfigure, build and run all isolated tests after pulling the change. The
new expected test is `hlsdk_rewrite_entity_object_factory`. Do not install
the test module or any artifact into the active game directory.


## Pass B.8 — classname registration and spawn dispatch

The new `abi/entity_class_registry.hpp` provides a fixed-capacity registry
mapping copied classname strings to non-throwing construct and spawn callbacks.
The dispatcher obtains the classname through the engine string service and
requires a live entity/serial handle. Unknown classes fail closed and do not
invoke callbacks. Construction must succeed before spawn is called.

The new CTest target is `hlsdk_rewrite_entity_class_registry`. The registry
does not allocate engine entities or private data and is not yet wired to the
module's real `DispatchSpawn` entrypoint. The callback context is non-owning;
production code must ensure it outlives all registrations.


## Pass B.9 — server Spawn callback integration

The server ABI fixture now declares the first two `DLL_FUNCTIONS` v140
positions in `abi/server_api.hpp`: GameInit at slot 0 and Spawn/DispatchSpawn
at slot 1. The fixture fills slot 1 with a typed adapter that captures the
engine entity pointer and serial, then delegates to the fixed-capacity
classname registry. Its test-only registration export allows the loader host
to register synthetic callbacks without adding gameplay code to the module.

The loader smoke test invokes slot 1 through the function table returned by
`GetEntityAPI2`. It verifies classname resolution through the engine string
service, construct-before-spawn ordering, callback context propagation,
unknown-class rejection, construction-failure isolation, and rejection of a
freed edict. The same table is also checked through legacy `GetEntityAPI`.

This is still a probe-module integration test. The registry capacity and
test-only registration export are not production settings; real class
registration and callbacks must be internal to the eventual game module.
Only the first two server callback signatures have been declared here. Other
server callback slots remain null and untyped.


## Pass B.10 — factory-backed classname dispatch

`abi/entity_factory_dispatch_test.cpp` combines the classname registry,
`EntityObjectFactoryE4C85F3`, the engine private-data allocation/release
services, and the module-style private-object destructor registry in one
synthetic integration test. It verifies the complete sequence:

1. Resolve an entity classname through the fake engine string service.
2. Dispatch the registered construct callback.
3. Allocate private data through the engine service.
4. Placement-construct and register a typed C++ root object.
5. Dispatch Spawn and retrieve/check the same typed object.
6. Simulate `OnFreeEntPrivateData`, destroy the object exactly once, then
   clear the engine-owned private-data pointer.

After pulling, run the standard i386 configure/build/CTest commands. The
new expected test is `hlsdk_rewrite_entity_factory_dispatch`, bringing the
isolated suite to eight tests.

This still uses fake engine services and does not load a map or change the
server module's production class registration. It validates composition of
the primitives, not live-engine behavior or a finished gameplay framework.

## Pass B.11 — module-owned entity runtime composition

`abi/entity_runtime.hpp` introduces `EntityRuntimeE4C85F3`, a non-copyable
composition root that owns one stable `EntityLifecycleE4C85F3`, the
private-object destructor registry, and the classname registry. The engine
function table is bound after `GiveFnptrsToDll` without moving the lifecycle
object, so typed factories created from the runtime keep valid references to
the same lifecycle and private-object registry.

The ABI fixture now routes its `DispatchSpawn` and `OnFreeEntPrivateData`
callbacks through the same module-static runtime instance. Test-only
registration seams also use that runtime rather than separate global
registries. Capacities remain fixture values, not production recommendations.

`abi/entity_runtime_test.cpp` verifies late engine binding, rejection of
dispatch before binding, class registration, typed factory construction,
Spawn access to the same object, and engine-driven exactly-once destruction
through the runtime's OnFree route. The new CTest is
`hlsdk_rewrite_entity_runtime`.

Run the standard i386 configure/build/CTest commands. This remains synthetic
engine testing; it does not validate live Xash map loading, module unload
ordering, production class registration, or gameplay behavior. In particular,
callback contexts are non-owning and must outlive every registered class.
Runtime shutdown is guarded: it refuses to clear class registrations or unbind
the engine table while any private C++ object remains registered. After the
engine has delivered all `OnFreeEntPrivateData` callbacks, `GameShutdown`
clears class registrations and unbinds the engine table. The loader smoke test
negotiates and invokes both NEW_DLL_FUNCTIONS callbacks, then confirms that
Spawn dispatch fails closed after shutdown. The runtime unit test also checks
that an attempted early shutdown is rejected and a clean shutdown succeeds.

With this addition the isolated suite contains nine CTest cases.
For the pinned Xash checkout `7fdbf25a2dcc2ab31b2530347a907976912f803c`,
the audited unload sequence is `SV_UnloadProgs` -> `SV_DeactivateServer` ->
`SV_FreeEdicts` -> `SV_FreeEdict` -> `SV_FreePrivateData`/
`OnFreeEntPrivateData` -> `GameShutdown`. This is why the runtime can require
zero live object registrations at GameShutdown. Re-audit this ordering before
changing the pinned engine revision.

## Pass B.12 — one-shot module-owned entity class registration

The class registry now accepts a complete array of entity definitions in one
atomic operation. It validates all classnames, callbacks, duplicates and
capacity before changing any entry. On success it seals the registry; late
single or batch registrations are rejected until a safe runtime shutdown
clears it.

The module runtime exposes an explicit GameInit-time initialization path.
Class initialization before engine binding and repeated initialization are
rejected. Spawn dispatch also fails closed before the class table is ready.
The engine-facing probe module owns its synthetic class table and submits it
during GameInit; the previous exported classname-registration test seam has
been removed.

The class-definition array is read synchronously and its classname strings
are copied into fixed-capacity storage. Callback contexts remain non-owning:
the production rule is static-duration context storage that remains valid
until every entity using that class has been released and GameShutdown has
completed. No heap allocation or engine-owned entity/private-data ownership
was introduced.

The existing tests now additionally cover:
- Duplicate names within a batch, invalid/null definitions, and capacity
  overflow without partial registration.
- Successful sealing, rejection of later registration, and clear/reset.
- Class initialization before engine binding, dispatch before initialization,
  repeated initialization, and failure atomicity.
- Module-owned class definitions installed from GameInit in the dlopen probe.

See [entity class registration contract](entity_class_registration_contract.md)
for the initialization and callback-context lifetime rules.

Re-run the full i386 CMake build and CTest suite. This remains an isolated
synthetic ABI probe; it does not validate production entity capacities, live
Xash map loading, map key/value parsing, save/restore, or migrated gameplay.


## Pass B.13 — map KeyValue callback and bounded property capture

The independently declared v140 server callback table now includes KeyValue at
slot 6. `server_api.hpp` declares the 16-byte i386 KeyValueData record and
asserts the offsets of its three string pointers and handled flag. The
provenance record pins the observed slot and record layout to the selected
Xash3D revision without including its restricted interface header.

The entity runtime now owns a fixed-capacity pending map-property store.
KeyValue copies incoming classname, key and value strings; it does not retain
the engine's temporary parser pointers. Duplicate keys are preserved in their
original order. `property_at()` exposes every occurrence, while scalar
`get()` returns the latest occurrence.

The probe runtime uses fixture limits of 64 pending entities and 32 properties
per entity, with 64-byte classname/key buffers and 256-byte value buffers.
These are not final production limits. The runtime template exposes these
capacities so they can be set after the real map/entity requirements are
audited. Capacity and length failures leave the property store unchanged and
set `fHandled` to zero.

Properties remain available during class construction and Spawn callbacks,
then the runtime clears the entity's pending record after DispatchSpawn returns.
The private-data release path and GameShutdown also clear pending records.

New tests cover the KeyValue record layout, ordered duplicate properties,
latest-value lookup, property/entity capacity, malformed and oversized input,
classname consistency, stale/free handles, runtime initialization order,
property access during Spawn, cleanup, and module callback dispatch in the
synthetic loader test.

The suite now contains ten CTest cases. Reconfigure, build and run the full
i386 suite after pulling. This is still a synthetic map-callback test; it is
not a live Xash map-load test and does not yet implement class-specific
property conversion, entity key schemas, targets, save/restore or gameplay.
See [entity KeyValue contract](entity_keyvalue_contract.md) for limits and
ownership rules.


## Pass B.14 — typed entity properties and class schemas

`entity_properties.hpp` supplies a non-owning reader over an entity's copied
KeyValue record. It provides string, strict integer, finite float, boolean and
three-component vector accessors. Fixed per-class rule arrays describe field
types, required fields and optional textual defaults. Schema validation checks
duplicate rule names, missing required values, malformed present values and
invalid defaults before a class callback applies the values to its own state.

The B.14 test uses representative `func_door` map values and verifies all
supported types, defaults, required fields, malformed numeric/boolean/vector
values, no partial output mutation on parse failure, and invalidation when the
backing property record is cleared.

The suite now contains eleven CTest cases. These tests validate the generic
parser/schema mechanism only; they do not establish authoritative schemas or
default values for every Half-Life classname, nor do they validate live Xash
map loading.


## Pass B.15 — entity Think, Use, Touch and Blocked dispatch

The class registry now stores optional non-throwing Think, Use, Touch and
Blocked callbacks alongside construct/Spawn handlers. The runtime routes the
four server events by live entity/serial handle and registered classname.
Pair callbacks receive both handles; a null `other` pointer is represented by
an empty handle, while a non-null freed or stale other entity fails closed.

The dispatch layer copies its callback and context before invoking user code.
It does not access the entity, other participant or class registry entry after
the callback returns, so a callback may synchronously remove either edict.
Callbacks have `noexcept` function types and must not throw across the module
ABI.

The unit test covers event dispatch, absent callbacks, pre-initialization,
invalid/stale participant handles, callback arguments, and synchronous
self/other removal. The dlopen loader test verifies that the actual v140
`DLL_FUNCTIONS` slots 2–5 are populated and call through to the module-owned
handlers, including null-other acceptance and invalid-other rejection.

The CTest suite now contains twelve cases. These are synthetic engine tests;
they do not constitute live Xash gameplay validation or implement individual
Half-Life entity behavior.


## Pass B.16 — entity target relationships and killtarget dispatch

The runtime now supports bounded target firing using the pinned Xash
`FindEntityByString` engine service. The engine owns the standard
`entvars.target` and `entvars.targetname` string handles. The replacement
uses those fields directly rather than maintaining a duplicate targetname
index.

Because `killtarget` is map metadata rather than an `entvars` member, the
runtime converts its captured KeyValue text to an engine string handle during
Spawn and retains that handle in a fixed-capacity, edict/serial-keyed registry.
The temporary KeyValue record is still cleared after Spawn.

Target firing snapshots both the killtarget and targetname match sets before
changing the entity list. It removes killtarget matches first, then dispatches
the target-use callback to each still-live target. The new callback receives
separate target, activator and caller handles plus use type and value. Callback
and context are copied before entry; each subsequent target handle is checked
again, so a callback may synchronously remove itself, the caller, the
activator, or another target without invalidating the remaining snapshot.

The new `hlsdk_rewrite_entity_targets` test uses a fake engine table to verify
map killtarget capture and cleanup, multiple targetname matches, killtarget
removal-before-use, correct activator/caller/use arguments, stale source
rejection, and synchronous self/other removal during target dispatch.

The suite now contains thirteen CTest cases. These are fake-engine tests, not
live map-loading tests. The initial implementation is deliberately bounded:
the default runtime relationship capacity follows the pending KeyValue entity
capacity, and each target/killtarget search snapshots at most 128 matches.
Those are fixture defaults, not final production map limits. Delayed targets,
threaded dispatch, save/restore of target metadata, and a recursion/cycle
policy are not implemented by this pass.


### B.16 local i386 verification

The user pulled commit `3bf93dd0383cb293ea7058e1626c922fa961f01e`,
reconfigured the existing `/tmp/hlsdk-rewrite-abi-i386` build, completed
the full verbose build successfully, and ran CTest on the local Debian i386
toolchain. All thirteen registered tests passed, including
`hlsdk_rewrite_entity_targets`:

```text
100% tests passed, 0 tests failed out of 13
Total Test time (real) = 0.11 sec
```

This confirms the isolated synthetic test suite on the user's machine. It
does not constitute a live Xash map-load or gameplay test.
