# GoldSrc / Xash3D module ABI contract

This document records the compatibility boundary that the replacement must satisfy. It is a requirements inventory, not a copied SDK header and not a claim that the old declarations are safe to redistribute.

## Server module boundary

The current project exposes these server-side entry points:

- `GiveFnptrsToDll`: receives the engine function table and global-variable block during module initialization.
- `GetEntityAPI` and `GetEntityAPI2`: provide the versioned game-DLL callback table. The current project requests interface version 140.
- `Server_GetPhysicsInterface`: a Xash3D-specific physics extension implemented in the current server source for the ragdoll/physics integration. Its presence in the built module's dynamic symbol table must be verified; a source definition alone does not prove that the loader can resolve it.

The callback table is positional ABI. Its field order, field types, calling convention, and pointer width are part of the contract. A replacement must not reorder, omit, or silently change callbacks.

The engine-facing operations that the server adapter must eventually cover include:

- Entity allocation, named-entity creation, private-data access, removal and string conversion.
- Model/sound precaching, model assignment, origin/size updates and collision state.
- Tracing, movement helpers, entity searches, PVS and visibility-related services.
- Sound emission, message creation, network messages and user messages.
- Cvar, command, file, resource and engine time/global-state services.
- Save/restore and level-transition support.
- Game-DLL callbacks for client lifecycle, map lifecycle, entity lifecycle, player commands, movement, networking and client packing.

## Engine-owned entity memory

The engine owns each entity slot and its engine-side bookkeeping. The game module receives an entity pointer and stores game-owned state through the private-data mechanism. The replacement must preserve this ownership boundary.

Required compatibility concepts:

- An engine entity handle/pointer that remains valid only under the engine's lifetime rules.
- Engine-managed entity variables used by maps and the simulation.
- Stable entity identity across slot reuse (serial/generation information).
- A well-defined private game-object association.
- Correct handling of removal, deferred removal and engine-owned world/client entities.

The replacement runtime must not allocate a second authoritative world or assume it can change the engine's entity-memory layout. The internal C++ entity object is separate from the engine entity slot.

## Shared state and client boundary

The broader replacement also needs independently specified contracts for:

- Global server state and map/global-transition state.
- Network entity state and client data.
- Weapon prediction data and client/server shared movement inputs/outputs.
- Player movement traces, collision entities and user-command data.
- Client engine callbacks and client-module exports.
- Xash3D extension APIs used by this project, including the render API and physics interface.

These are separate ABI surfaces. They should be introduced in stages rather than copied into one giant header before their consumers are understood.

## Current source inventory (names only)

The existing SDK locations that reveal which contracts are used are:

| Area | Current reference locations |
|---|---|
| Server engine contract | `engine/eiface.h`, `engine/progdefs.h`, `engine/edict.h` |
| Shared constants and network state | `common/const.h`, `common/entity_state.h` |
| Movement/prediction | `pm_shared/pm_defs.h`, `pm_shared/pm_shared.c` |
| Server module exports | `dlls/h_export.cpp`, `dlls/cbase.cpp` |
| Client module exports | `cl_dll/cdll_int.cpp`, `cl_dll/` |
| Build coupling | `dlls/CMakeLists.txt`, `cl_dll/CMakeLists.txt` |

These files are audit references only. Do not copy their declarations or implementation into the rewrite directory.

## Compatibility rules

1. The first ABI target is 32-bit Linux (i386), matching the current local deployment.
2. Match the exact Xash3D revision used by the game build before validating layouts. The working engine branch at audit time is `feature/shallow-water-ripples-step1` (`e4c85f3`).
3. Define C-compatible boundary types and exported functions separately from the C++ gameplay runtime.
4. Keep ABI-facing structures plain, fixed-layout and free of C++ virtual methods, STL containers, exceptions and RTTI.
5. Do not expose internal C++ object pointers as engine-owned entity structures. Use a private-data bridge with explicit lifetime handling.
6. Treat Xash3D extensions as optional, versioned capabilities. Do not assume a stock GoldSrc engine provides them.
7. Do not import ReHLDS or ReGameDLL headers just because their repository-level license is permissive; inspect individual file notices and transitive dependencies first.
8. Record the provenance of every ABI declaration and third-party component before adding implementation code.

## Explicitly out of scope for this first bridge

No gameplay behavior is migrated here. In particular, player movement, camera-only effects, viewmodel motion, injury/bleeding, temporal feedback, weapons, NPCs, Game Instructor, HUD, ragdolls and water remain untouched.


## Shared data ABI — pinned i386 stage

The rewrite now has independently authored data-only views for the pinned
Xash3D global-variable, entity-variable, and engine-owned entity-slot records
in `abi/shared_data_layout.hpp`. Their expected sizes, alignment, complete
field offsets, and ownership rules are recorded in
`abi/shared_data_layout.md` and enforced by the compile-only
`hlsdk_rewrite_shared_data_probe` target.

These types are non-owning ABI views. The engine owns entity slots, area links,
leaf storage, and the private-data allocation. Game code must not allocate or
free those objects directly. The C++ runtime's entity objects will remain
separate and refer to engine records through validated handles.

The independently authored shared-data records have now passed a
compiler-generated comparison against the local Xash3D checkout at
`7fdbf25a2dcc2ab31b2530347a907976912f803c` for Linux i386. The audit
compared record sizes, alignments, and the declared field offsets against the
actual engine headers. This closes the shared-data layout gate for the
specific audited records; it does not validate runtime entity lifecycle,
callable signatures beyond previously tested wrappers, or the complete
engine ABI.

The next isolated service slice is specified in
[entity lifecycle bridge contract](entity_lifecycle_contract.md). It covers
engine-managed creation/removal, private-data access, string handles,
index conversion, and stale-handle protection. Its fake-engine tests are a
required gate before gameplay migration.


## Optional new-server callback interface

The pinned interface also exposes optional NEW_DLL_FUNCTIONS version 1,
a five-slot callback table negotiated through GetNewDLLFunctions. Its
OnFreeEntPrivateData callback is invoked by Xash before the engine releases
an entity's private-data allocation. The rewrite declares this callback
surface independently in abi/new_dll_api.hpp. A test-only loader fixture
now verifies version negotiation and slot-0 dispatch; it does not yet provide
the production destructor registry required for C++ entity objects.


## Private-object destruction

The optional `OnFreeEntPrivateData` callback now has an isolated fixed-capacity
registry implementation in `abi/private_object_registry.hpp`. Each record is
keyed by entity pointer, serial number, and exact private-data block. The
registry invokes a registered non-throwing destructor once, retires the
record before calling user code, and never frees engine memory. A later
production module entrypoint must own and route the callback through a
long-lived registry instance before C++ objects are placed in private data.


## Typed entity-root construction

The independently authored `abi/entity_object_factory.hpp` provides a
narrow, type-specific placement-construction helper. It uses engine allocation
and release callbacks, validates the live entity handle and exact private-data
association, and registers a non-throwing root destructor. It never owns the
engine block or edict. This primitive is not yet a full entity class registry,
map spawn system, or gameplay runtime.
