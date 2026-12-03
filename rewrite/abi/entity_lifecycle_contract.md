# Entity lifecycle bridge contract

## Scope

This is the next isolated ABI implementation slice after the shared-data
compiler comparison passed for the local Linux i386 Xash3D revision
`7fdbf25a2dcc2ab31b2530347a907976912f803c`.

The bridge will expose only the engine services required to create, identify,
associate private game state with, and remove entities. It is not a gameplay
entity system and does not migrate any legacy gameplay code.

## Engine service slots

The names and zero-based positions below are already present in the
independently authored `xash_engine_slots_e4c85f3.hpp` manifest:

| Purpose | Service | Slot |
|---|---|---:|
| Find a free entity slot | `CreateEntity` | 21 |
| Request entity removal | `RemoveEntity` | 22 |
| Create an entity from a string handle | `CreateNamedEntity` | 23 |
| Allocate engine-owned private data | `PvAllocEntPrivateData` | 63 |
| Retrieve engine-owned private data | `PvEntPrivateData` | 64 |
| Release engine-owned private data | `FreeEntPrivateData` | 65 |
| Convert a string handle to text | `SzFromIndex` | 66 |
| Allocate an engine string handle | `AllocString` | 67 |
| Convert an entity pointer to an index | `IndexOfEdict` | 71 |
| Resolve an entity index to a pointer | `PEntityOfEntIndex` | 72 |

The initial implementation must use these exact slots for the pinned interface.
It must not import `engine/eiface.h` or legacy SDK headers into the rewrite.

## Entity handles

An internal entity handle is a non-owning pair:

- The engine-provided entity-slot pointer.
- The `serialnumber` value observed when the handle was captured.

A handle is resolvable only when its pointer is non-null, the engine record is
not marked free, and the record's current serial number matches the captured
serial. This protects internal references from silently resolving to a
different entity after slot reuse.

The wrapper must not allocate, free, move, or copy an engine entity slot. It
must not assume a slot pointer remains usable after engine removal unless the
engine's documented lifetime rules allow it. After requesting removal, code
must not blindly dereference the old handle; it must validate or reacquire it.

The wrapper cannot independently prove that an arbitrary pointer belongs to
the engine's entity pool. Entity pointers entering the system must originate
from engine callbacks or already validated engine-owned records.

## Private game data

Private data is allocated, retrieved, and released only through the matching
engine services. The rewrite must not use `new`, `delete`, `malloc`, or
`free` on the engine's private-data allocation.

The first bridge exposes raw non-owning access only. It does not yet construct
C++ entity objects in engine-owned storage.

The pinned Xash implementation establishes these lifetime rules:

- `SV_FreePrivateData` calls the registered `NEW_DLL_FUNCTIONS` callback
  `pfnOnFreeEntPrivateData` (slot 0) before releasing the engine-owned block,
  then clears `pvPrivateData`.
- `pfnPvAllocEntPrivateData` first calls `SV_FreePrivateData`; allocating a
  second block for an entity therefore destroys/releases the previous block
  before allocating the replacement.
- `SV_FreeEdict`, reached by successful `RemoveEntity`, also releases private
  data before incrementing `serialnumber` and marking the edict free.

Consequently, C++ objects must not be placement-constructed in private data
until the rewrite registers and tests `pfnOnFreeEntPrivateData`. That callback
must perform the object's destruction only; the engine remains responsible
for freeing the memory. Code must not manually destroy an object and then let
the engine's on-free callback destroy it again.

The size parameter must be range-checked for the pinned Linux i386 ABI.
The build must assert that `sizeof(long) == 4` before using the engine's
allocation callback.

## String handles and indices

Classnames are represented at the engine boundary by the existing 32-bit
string-handle type. Named creation must obtain that handle through the
engine's string service rather than passing a raw C string where an integer
handle is expected.

Entity pointer/index conversion must use the engine services. The bridge
must reject null or invalid inputs and must not manufacture entity pointers
from integer arithmetic.

## Required fake-engine tests

The first implementation is not complete until a fake engine table verifies:

1. Entity creation returns the exact engine-provided slot.
2. Named creation passes the engine-allocated classname handle.
3. Removal dispatches exactly once and to the correct slot.
4. Private-data allocation, retrieval, and explicit release dispatch to the
   correct slots with the original entity and requested size.
5. Pointer-to-index and index-to-pointer conversion preserve identity.
6. Null tables, null slots, null pointers, invalid sizes, and invalid handles
   fail without calling an engine function.
7. A freed handle is rejected.
8. A handle captured before slot reuse is rejected after the same slot is
   assigned a different serial number.
9. A current handle for the reused slot resolves successfully.
10. No test or wrapper allocates or frees engine entity-slot memory directly.
11. If the engine refuses a removal request (for example, for the world or a
    client edict), the wrapper returns failure and preserves the still-live
    handle. A successful removal invalidates the slot and the caller's handle.

For the pinned Xash implementation, `pfnRemoveEntity` refuses world/client
edict indices and otherwise calls `SV_FreeEdict` synchronously. The wrapper
must verify the resulting handle state instead of assuming that a `void`
callback necessarily removed the entity.

The tests must run in the isolated rewrite build. They must not load or install
the test module into the active game directory.

## Explicitly deferred

- Map key/value parsing and entity spawn dispatch.
- Entity class registration and C++ object construction in private data.
- Targetname/target matching and entity search.
- Save/restore and level transitions.
- Player, NPC, weapon, movement, HUD, camera, ragdoll, water, or other gameplay
  migration.
- Client module ABI changes.

Those systems come only after the service bridge and lifecycle tests pass.


## Private C++ object destructor registry

The isolated implementation in `abi/private_object_registry.hpp` associates
one root C++ object with an engine-owned private-data block using the triple
(entity-slot pointer, serial number, private-data pointer). It uses fixed
caller-selected capacity and performs no heap allocation.

Registration is accepted only while the handle resolves to a live entity and
the edict's current `pvPrivateData` is exactly the supplied block. Duplicate
registrations for an entity, block, or object are rejected. A registration
contains a non-throwing destructor function pointer.

The eventual production `OnFreeEntPrivateData` adapter must call
`PrivateObjectRegistryE4C85F3::on_free_ent_private_data`. The registry
matches the entity pointer, current serial number, and still-attached private
block. It retires the registration before invoking the destructor, preventing
a repeated or re-entrant callback from destroying the same object twice.
It deliberately does not reject `edict->free`: Xash may call
`SV_FreePrivateData` while reinitializing a slot that was already marked
free. The serial and private-block identity remain the relevant checks.

`destroy_now` supports explicit early destruction. It also retires the
registration before calling the destructor, so the later engine callback is
a no-op for that object. It does not release or modify the private-data block.

The registry does not construct objects, allocate private data, free private
data, or own entity slots. Object construction must happen only after a
successful engine allocation and before registration. The caller must placement-construct the root object at the beginning of the
private-data block, then register that same address as both `private_data`
and `object`. The caller must ensure that the registered object is live, its
destructor is valid, and all subobjects are destroyed by its root destructor. A future module
entrypoint must own the registry for the entire interval in which the engine
can invoke callbacks and must route its actual `OnFreeEntPrivateData`
function through that registry.


## Module callback integration boundary

The ABI fixture now owns a long-lived fixed-capacity private-object registry.
Its `GetNewDLLFunctions` slot-0 callback routes directly to
`on_free_ent_private_data`. A test-only exported registration seam allows the
host smoke test to register a synthetic object, invoke the callback through
the negotiated table, and verify exactly-once destruction across the
`dlopen` module boundary. The seam is not a production gameplay API.


## Typed C++ entity-root factory

`EntityObjectFactoryE4C85F3<T, Capacity>` is a type-specific helper over the
engine lifecycle bridge and private-object registry. It:

- Refuses construction for stale handles, entities with an existing
  `pvPrivateData` block, or an engine table without the matching release
  service.
- Requests exactly `sizeof(T)` bytes from the engine; it never allocates the
  entity slot or private-data block itself.
- Requires a non-throwing constructor and destructor, and rejects storage
  whose address does not satisfy `alignof(T)`. Over-aligned types are not
  supported by this initial i386 contract.
- Placement-constructs one root object at the beginning of the engine block
  and registers that exact address with the fixed-capacity registry.
- Returns an object only when the handle is live and the registry confirms the
  exact entity/serial/private-block association.
- Provides explicit `release`, which retires and destroys the root before
  asking the engine to release its block. The engine's subsequent on-free
  callback is therefore a no-op for that registration.

Entity removal or any engine-side private-data replacement still depends on
the module's `OnFreeEntPrivateData` callback being wired to the same
long-lived registry. The factory does not own that callback or the engine
allocation. Its registry must outlive every object registered in it.

The fake-engine test covers construction, typed retrieval, duplicate/foreign
private-data rejection, stale handles, explicit release, engine-driven
release, and refusal when the engine release service is absent. This is a
construction/lifetime primitive, not yet a classname-to-C++-type registry,
map spawn dispatcher, or gameplay entity framework.


## Fixed-capacity classname registry and spawn dispatch

`abi/entity_class_registry.hpp` introduces a small, allocation-free registry
that copies classname text into fixed-capacity entries. Each registered class
provides two non-throwing callbacks: construct the class's C++ root object,
then execute its spawn behavior. Both callbacks receive the validated
entity/serial handle and an opaque caller-owned context pointer.

`dispatch_spawn` reads the classname string handle from the entity's
engine-owned `entvars`, resolves it through the lifecycle string service,
looks up the registered class, and invokes construction before spawn. It
returns a distinct result for invalid handles, missing classname service,
invalid or unknown classnames, construction failure, and spawn failure.
Unknown classes are left untouched; there is no implicit generic entity
creation and no unsafe fallback.

The registry copies classname bytes (up to its configured maximum), so the
caller need not retain the original classname buffer. Callback context remains
non-owning and must outlive the registry entries. Registration rejects
duplicates, empty/overlong names, missing callbacks, and capacity overflow.
The registry does not allocate edicts or private data, construct objects
itself, own callback contexts, parse map key/value pairs, or call the engine's
DLL spawn callback automatically. Production callbacks can delegate to the
typed entity-object factory introduced in Pass B.7.

The fake-engine test verifies classname-handle resolution, successful
construct-before-spawn ordering, unknown-class rejection, callback failure
isolation, stale-handle rejection, missing string-service handling, duplicate
and invalid registration rejection, copied bounded storage, and capacity
limits. This remains an isolated dispatch primitive rather than a complete
map entity pipeline.


## Server Spawn callback bridge

The pinned server callback table's first entries are GameInit and Spawn.
The independently declared i386 types and positions are in
`abi/server_api.hpp`. The ABI fixture's slot-1 adapter validates the edict
through the lifecycle bridge, then dispatches its classname through the
class registry. A successful test dispatch returns 1; every rejected path
returns 0 in this fixture.

The loader smoke test drives this callback through the module's negotiated
`GetEntityAPI2` table using a fake engine string service. It does not load a
map or call Xash3D's live server. The test registration export and 64-entry
registry are instrumentation only and must not become the production
registration API or final capacity choice.

## Factory-backed classname dispatch (Pass B.10)

`abi/entity_factory_dispatch_test.cpp` now joins the classname registry,
typed entity-object factory, engine lifecycle services, and private-object
destructor registry in one fake-engine test. The registered class's construct
callback requests an engine-owned private-data block and placement-constructs
a typed C++ root through `EntityObjectFactoryE4C85F3`. Its spawn callback
retrieves that exact root through the factory and checks its state before
reporting success.

The test then simulates the engine's `OnFreeEntPrivateData` ordering: the
registry destroys the root while the old private-data pointer is still
attached, and only afterward does the fake engine clear the pointer. It
checks exactly-once destruction and that the factory can no longer retrieve
the object.

This is an end-to-end unit/integration test over synthetic engine services.
It does not add a real gameplay class or prove live Xash map loading. Pass B.11
composes these services into `EntityRuntimeE4C85F3`, which owns one stable
lifecycle bridge, private-object registry, and classname registry. Typed
factories returned by that runtime refer to its owned lifecycle and registry;
class callback contexts must still outlive their registrations.

## Module-owned runtime and shutdown (Pass B.11)

`abi/entity_runtime.hpp` provides the module composition root. It owns a
stable lifecycle bridge, private-object registry, and classname registry.
`GiveFnptrsToDll` binds the engine table into that existing lifecycle object;
factories created before binding still refer to the same runtime-owned
lifecycle and private-object registry. The ABI fixture routes both Spawn and
`OnFreeEntPrivateData` through one module-static runtime.

`shutdown()` refuses to retire the runtime while any private C++ object is
registered. Once the engine has delivered all object-release callbacks, it
clears class registrations and unbinds the engine table. The fixture's
`GameShutdown` callback invokes this guarded operation. This prevents the
runtime from silently discarding live destructor records, but does not prove
the engine's module-unload ordering; live Xash shutdown testing remains a
separate requirement.

Class callback contexts remain non-owning and must outlive their registered
classes. The 4096-object and 64-class capacities in the probe module are
test-fixture values, not finalized production limits.
On the pinned Xash3D revision `7fdbf25a2dcc2ab31b2530347a907976912f803c`,
the unload path in `SV_UnloadProgs` calls `SV_DeactivateServer` before
`pfnGameShutdown`. `SV_DeactivateServer` calls `SV_FreeEdicts`, which
iterates live edicts and calls `SV_FreeEdict`; that path calls
`SV_FreePrivateData`, which invokes `pfnOnFreeEntPrivateData` before releasing
the private block. This source ordering supports the runtime's expectation
that registered objects have received OnFree before GameShutdown on this
pinned engine revision. It must be re-audited if the engine revision changes.