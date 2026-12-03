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
