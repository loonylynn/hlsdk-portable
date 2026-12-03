# Entity map KeyValue contract

## Engine-facing ABI

The independently declared v140 callback is DLL_FUNCTIONS slot 6:

- Slot 0: GameInit
- Slot 1: Spawn / DispatchSpawn
- Slots 2–5: Think, Use, Touch and Blocked (not implemented by this probe)
- Slot 6: KeyValue

The callback type is a void function receiving the engine-owned edict pointer
and a pointer to KeyValueData. The rewrite-side
KeyValueDataE4C85F3 record contains three mutable C-string pointers
(classname, key name and value), followed by a 32-bit handled flag. On the
current i386 target it is 16 bytes, with member offsets 0, 4, 8 and 12.

The declaration and slot position are independently recorded in
server_api.hpp. No restricted SDK header is included by the replacement.

## Collection behavior

After GameInit has bound the engine table and initialized the class-definition
table, KeyValue callbacks are accepted for live edict/serial handles. The
collector copies all three incoming strings into fixed-size storage; it never
retains pointers into the engine's temporary parser buffers. Every property
lookup also checks the edict's current free flag and serial number, preventing
a saved handle from reading data after the engine frees or reuses that slot.
When a lookup or capacity query observes that a stored record's edict has
advanced to a new serial, the obsolete record is retired. A new entity using
that edict address can therefore reclaim the slot. A stale caller handle is
rejected without clearing properties already captured for the newer serial.

The collector is a bounded fixed-array component. Runtime template parameters
select pending entity capacity, properties per entity, and maximum classname,
key and value lengths. The ABI probe currently uses 64 pending entities,
32 properties per entity, a 64-byte classname buffer, a 64-byte key buffer
and a 256-byte value buffer. Those are fixture limits, not production map
limits. They must be sized against the final deployment's entity population
and observed map data before a production DLL is considered.

Repeated keys are preserved as separate entries in arrival order. The
property_at() accessor enumerates every occurrence. The scalar get() helper
returns the most recent occurrence, which is convenient for one-value fields
without losing the earlier entries needed by a future multi-value handler.

The module sets fHandled to 1 only when a property has been copied into the
bounded store. It sets fHandled to 0 on malformed input, stale/freed edicts,
class-name mismatch, uninitialized runtime, or capacity/length exhaustion.
Here fHandled means the module accepted and retained the input for its later
class-level processing; it does not claim that this foundation phase already
implements every entity's property schema or semantic validation.

Property data remains available during both the class construction callback
and Spawn callback. After DispatchSpawn returns, the runtime clears that
edict's pending property record. Entity retirement also clears matching
records through the runtime's private-data release route, and GameShutdown
clears the entire store.

## Ownership and limitations

- Xash remains the owner of edicts, edict serials and private-data blocks.
- The collector owns only its fixed arrays and copied strings.
- No dynamic allocation, file parsing, entity creation, target resolution,
  value-to-field conversion, or save/restore is implemented here.
- Capacity exhaustion fails closed. The probe does not attempt a map load or
  measure real map property distributions.
- The smoke test invokes KeyValue before Spawn in a synthetic loader process;
  it does not establish live-engine map-load compatibility.

## Tests

entity_keyvalue_store_test.cpp covers copied strings, ordered duplicate keys,
latest-value lookup, per-entity and total-entity capacity, overlong/empty/null
input, class mismatch, free/stale handles, stale-slot reclamation after edict
reuse, isolation of a new serial generation from an old handle, and explicit
cleanup.

entity_runtime_test.cpp covers rejection before GameInit class setup,
fHandled behavior, property visibility during Spawn, and cleanup after Spawn.

loader_smoke_test.cpp resolves the actual slot-6 callback from the module's
DLL_FUNCTIONS table, sends duplicate and distinct properties, verifies
malformed input is not marked handled, then calls Spawn and checks the copied
values from inside the module-owned synthetic class callback.


## Typed class properties (Pass B.14)

`entity_properties.hpp` adds a non-owning `EntityPropertyReaderE4C85F3`
over a live entity's copied KeyValue record. A class construct or Spawn callback
can obtain it through `runtime.property_reader(handle)`.

The reader provides strict accessors for strings, base-10 integers, finite
floating-point values, booleans (`0`, `1`, `true`, `false`, case-insensitive),
and three-component whitespace-separated vectors. Numeric parsers reject
trailing junk, range errors and non-finite floats. Vector parsing writes its
output only after all three components have parsed successfully.

A class may declare a fixed `EntityPropertyRuleE4C85F3` array describing each
known key's type, whether it is required, and an optional textual default.
`validate_schema()` rejects duplicate/invalid schema keys, missing required
properties, invalid present values and invalid defaults. A missing optional
property with a valid default is accepted; the class callback can retrieve the
textual default with `raw_or_default()` and convert it with the public
`parse_integer_text()`, `parse_float_text()`, `parse_boolean_text()` or
`parse_vector3_text()` helpers. These helpers use the same strict conversion
rules as the entity-key accessors and do not partially modify output values.

The schema mechanism is generic infrastructure, not a completed catalogue of
Half-Life entity schemas. This pass does not invent per-entity defaults,
silently coerce malformed values, or change the original map text. Class
callbacks remain responsible for selecting their own rules and applying
validated values to their own object state.

The B.14 test covers representative `func_door` values, all supported types,
required/default rules, duplicate schema keys, malformed values, strict
numeric parsing, preservation of output values on failure, and invalidation
after the backing KeyValue record is cleared.
