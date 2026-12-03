# Entity class registration contract

## Purpose

The class registry is initialized once by the game module during GameInit.
Gameplay entities do not register themselves while maps are spawning. The
module provides a fixed definition array and the runtime commits it before
DispatchSpawn can dispatch any class.

This is a registration mechanism, not a gameplay framework. It does not yet
implement map key/value parsing, entity-specific storage schemas, target
resolution, save/restore, or any HL1 entity implementation.

## Definition table

Each EntityClassDefinitionE4C85F3 contains:

- A classname string.
- A non-throwing construction callback.
- A non-throwing Spawn callback.
- An optional opaque, non-owning context pointer.

The production table should have static module lifetime and should be declared
in one controlled registration unit. Its classnames are copied into the
runtime's fixed-capacity registry during initialization. The descriptor array
itself is read synchronously and is not retained.

Callback functions must remain loaded for the module lifetime. Every non-null
context pointer must refer to storage that outlives the registration and every
entity dispatch that can use it. Static-duration context storage is the
preferred production rule. The registry does not own, copy, or destroy
contexts.

## Initialization and failure behavior

GiveFnptrsToDll binds the engine table to the module-owned runtime.
GameInit then calls EntityRuntimeE4C85F3::initialize_classes with the
module's complete definition array.

Initialization is rejected when the engine table has not been bound or when
the class table has already been initialized. The registry performs a full
validation pass before writing any entry. Null arrays, invalid names or
callbacks, duplicate classnames, and capacity overflow fail without leaving
a partially registered batch. A successful commit seals the registry against
later one-at-a-time or batch registration.

An empty definition array is allowed and seals an intentionally empty class
table. Dispatch fails closed with ClassesNotInitialized before successful
initialization. Unknown classnames, stale/freed edicts, construction failures,
and Spawn failures do not fall through to another class.

The registry uses fixed arrays and copies bounded classname strings. It does
not allocate heap memory, own edicts, allocate private data, or change Xash3D
entity ownership. The engine remains authoritative for edict slots, serials,
and private-data allocation/release.

## Shutdown

GameShutdown may clear the class table and unbind the engine only after the
private-object registry reports zero live C++ roots. A refused shutdown leaves
the table sealed and dispatchable. Successful shutdown clears the table and
allows a later module initialization cycle to bind and register a new set.

## Validation boundary

entity_class_registry_test.cpp checks atomic batch validation, duplicate
rejection within the batch, null/invalid definition rejection, capacity
overflow without partial writes, sealing, rejection of late registrations,
clear/reset behavior, and the earlier construct/Spawn dispatch contract.

entity_runtime_test.cpp checks that initialization before engine binding is
rejected, dispatch before class initialization is rejected, duplicate batch
failure is non-mutating, successful initialization is one-shot, and shutdown
is blocked while an engine-owned C++ root remains alive.

loader_smoke_test.cpp loads only the isolated ABI probe. Its synthetic class
definition is owned by the module and installed during the probe's GameInit.
The test no longer exports a class-registration function to the host. This
does not constitute a live Xash map-load test or a production gameplay class
table.


## Think, Use, Touch and Blocked event callbacks (Pass B.15)

A class definition may additionally provide four optional, non-throwing event
callbacks:

- `think`: receives the event entity handle and the shared class context.
- `use`, `touch`, and `blocked`: receive the event entity handle, the
  other participating entity handle, and the shared class context.

An absent event callback is an explicit unsupported capability. Dispatch
returns `CallbackNotRegistered` and never calls a null function pointer.
A null engine-supplied `other` pointer is represented by an empty handle and
is permitted by the pair-event interface. A non-null but freed/stale
other-entity handle is rejected with `InvalidOtherEntity`.

The module runtime exposes `dispatch_think()`, `dispatch_use()`,
`dispatch_touch()`, and `dispatch_blocked()`. It checks engine binding,
class initialization, entity liveness and generation before resolving the
registered classname. The server v140 ABI adapter declares and fills the
corresponding `DLL_FUNCTIONS` slots: Think 2, Use 3, Touch 4 and Blocked 5.
The callback signatures are independently declared in `server_api.hpp`.

Callbacks may synchronously remove the event entity or the other entity. The
dispatcher copies the callback pointer and context before entering user code
and does not dereference either edict or the registry entry after the callback
returns. This rule is intentional: the engine owns edict storage and a
successful removal changes its live/free generation state during the callback.
Callbacks must not throw exceptions across the C ABI; the registered callback
types are `noexcept`.

The event-dispatch unit test covers all four event kinds, callback argument
routing, optional callbacks, null other pointers, pre-initialization dispatch,
unknown/missing classname service, invalid and stale handles, and synchronous
removal of either participant. The loader smoke test additionally invokes the
actual v140 callback-table slots and verifies that valid events reach the
module-owned class handlers.
