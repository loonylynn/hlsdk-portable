# Entity target relationship contract — B.16

## Scope

This pass provides the low-level target relationship mechanism used by
entity-class callbacks. It is a runtime primitive, not a migration of every
Half-Life entity's target behavior.

The implementation remains tied to the reviewed Xash3D engine function table
revision `e4c85f34cbfabaecefe7b8564015621b4decd001` and the replacement's
i386 ABI declarations. It does not include or compile against the legacy SDK
or the engine's restricted interface headers.

## Engine-owned fields and services

The pinned engine exposes `pfnFindEntityByString` in engine-function slot 14
with the signature:

```cpp
edict_t* (*)(edict_t* start_after, const char* field, const char* value)
```

This file independently declares the corresponding i386 function type in
`entity_lifecycle.hpp`.

The standard `target` and `targetname` values are already represented by
the engine-owned string-handle fields in `EntityVarsE4C85F3`. Target lookup
asks the engine to find entities whose `targetname` equals the source
entity's `target`; the replacement does not build a second targetname index.

`killtarget` is not an `entvars` member. It is copied by the existing bounded
KeyValue store, converted to an engine string handle via the reviewed
`AllocString` service during Spawn, then retained in
`EntityKillTargetRegistryE4C85F3`. The registry owns only the relationship
record; the engine owns the string-pool memory.

## Dispatch order and callback contract

`EntityRuntimeE4C85F3::fire_targets` performs these steps:

1. Validate the source and optional activator by edict pointer and serial.
2. Resolve the source's `target` and its retained `killtarget` string.
3. Snapshot all killtarget and targetname matches into bounded handle arrays.
   Capacity/search failure returns before removal or callback dispatch begins.
4. Remove killtarget matches first.
5. Dispatch target-use callbacks to the snapshotted target handles. Handles
   removed by killtarget or an earlier callback are rejected as stale and
   counted as skipped.

The callback shape is:

```cpp
void callback(
    EntityHandle target,
    EntityHandle activator,
    EntityHandle caller,
    EntityUseType use_type,
    float value,
    void* context) noexcept;
```

The three entity roles are intentionally distinct. The callback receives the
target as its entity/self, the original activator, and the source entity as
caller. The use type values are `Off`, `On`, `Set`, and `Toggle`. Callback
contexts remain non-owning and must outlive the registered class definition
and every dispatch that can reach it.

The callback and context are copied out of the class registry before user code
runs. The runtime does not dereference the target or registry entry after the
callback returns. Subsequent target handles are resolved again before use.
Callbacks are `noexcept`; exceptions must not cross the module boundary.

## Capacity and failure behavior

- Killtarget relationship capacity defaults to the pending KeyValue entity
  capacity. Production code can select another template capacity.
- Each targetname and killtarget match snapshot defaults to 128 entries.
- An unavailable string/search service, stale source or activator, failed
  lookup, and capacity overflow produce explicit statuses.
- A target with no registered target-use callback is counted as skipped.
- A target that is no longer live when its turn arrives is counted as skipped.
- A killtarget entity that the engine refuses to remove is counted as a
  removal failure; other matches continue.

These values are conservative fixture defaults, not validated limits for
arbitrary maps. Production capacities require map/entity-count measurements.

## Explicit non-goals

This pass does not implement `delay`, delayed-use scheduling, target recursion
limits, cycle detection, save/restore of runtime target metadata, multithreaded
dispatch, or every legacy `SUB_UseTargets` edge case. It also does not change
the existing v140 engine-facing `Use` callback ABI. The new target-use
callback is an internal C++ dispatch path.

## Validation boundary

`entity_targets_test.cpp` supplies synthetic edicts, a fake engine string
pool, fake `FindEntityByString`, and fake `RemoveEntity` functions. It verifies
lookup, killtarget-first removal, activator/caller semantics, and safe
snapshot dispatch under synchronous self/other removal.

The test does not prove live Xash map parser behavior, load a BSP, or replace a
live server module. Those remain later integration checks.
