# Weapon framework foundation

This folder contains the shared identity, metadata, package-catalogue, runtime
state, and native-behaviour contracts for the modular weapon system. It is
compiled into both the server and client game DLLs. The runtime and behaviour
interfaces are the new architecture boundary; the current GoldSrc entity
adapter remains in place while that boundary is implemented incrementally.

## What it does now

- Stores a weapon's stable textual name, legacy entity classname, and
  optional stable native behaviour key.
- Defines per-instance lifecycle, reload, clip and timing state without storing
  engine pointers or mutating the shared definition.
- Defines a native behaviour callback contract for deploy/holster, frame
  processing, primary/secondary actions, reload stages, idle and custom
  save/restore data.
- Registers native behaviours by stable string key rather than by weapon
  classname or numeric ID.
- Registers existing weapons against their reserved numeric IDs.
- Assigns add-on weapons an available numeric ID.
- Looks weapons up by ID, textual name, or entity classname.
- Loads a root package catalogue, independent package manifests, and their
  weapon-definition JSON files through the game virtual filesystem.
- Sorts packages and the weapons inside each package by stable name before
  assigning add-on IDs.
- Publishes the catalogue atomically, so a failed package cannot leave a
  partially registered set of weapons.
- Provides one generic native entity classname for supported package weapons.
- Registers matching client-side weapon objects for deterministic prediction.
- Executes the initial JSON-configured hitscan behavior using GoldSrc's native
  weapon and bullet systems.

The current reference entry is the existing Glock (ID 2, classname
`weapon_9mmhandgun`). It is listed in the `goldsrc:base` package and loaded
through the same catalogue path used by future add-ons. This exercises the
same definition and numeric ID on both sides without changing the original
pistol implementation.

The shared layer stores identity and gameplay metadata and reads version-1
JSON definitions. Hitscan definitions resolve to the stable native key
`firearm.hitscan`. The new `WeaponBehavior` interface and registry are now
compiled into both DLLs, but no behaviour has been registered with or executed
through the new lifecycle yet. The existing generic hitscan entity still runs
through `CBasePlayerWeapon` and GoldSrc prediction. Built-in weapons retain
their original classes and behaviour until each is migrated and validated.

This is an initial native adapter, not a replacement for every specialized
Half-Life weapon or a script runtime. Projectile, melee, charge, custom-input,
and Luau behaviors remain future work.

## Numeric ID compatibility

The current game code uses fixed-size weapon arrays and GoldSrc's existing
weapon messages/bitset. This foundation keeps that layout unchanged:

| IDs | Purpose |
| --- | --- |
| 0 | No weapon |
| 1-16 | Existing built-in/legacy weapon IDs |
| 17-30 | Available add-on weapon IDs |
| 31 | HEV suit bit |

There is room for **14 add-on weapons at once**. A package catalogue may contain
more definitions, but only 14 can have live IDs until a negotiated protocol
extension is designed. The current loader accepts up to 32 packages and up to
32 definition entries per package; those are catalogue limits, not extra live
weapon slots.

GoldSrc also has a fixed table of 32 ammo slots, with slot zero reserved, so
only 31 distinct ammo names can be registered at once across the game. The
server now refuses to wrap that table and overwrite existing ammo IDs. An
add-on whose ammo names cannot be registered is omitted from the server's
weapon list and rejected when spawned or granted.

The registry does not enlarge `MAX_WEAPONS`, alter `pev->weapons`, or change
`WeaponList`, `CurWeapon`, or prediction data. Add-on weapons require a
framework-enabled client DLL and matching catalogue/package files on the
server and client.

## Package catalogue and load order

The root index is `scripts/weapons/packages.json`. Each entry supplies a
stable package name and the virtual-filesystem path to that package's manifest.
The base SDK includes `scripts/weapons/package_goldsrc.json`, which lists the
Glock definition.

A third-party package can keep its manifest and definitions inside its own
PK3. To make the package visible to the framework, add an entry to the root
catalogue whose `manifest` path points to that file. The package manifest
declares its own package name and lists weapon stable names with definition
file paths. Each listed name must match the name inside the referenced weapon
JSON.

For example, a package manifest can point to a definition under
`addons/sample_pack/weapons/pistol.json`. The path is resolved by the game
virtual filesystem, so the file can come from a mounted PK3 rather than a loose
file on disk. The current system deliberately uses an explicit catalogue; it
does not scan arbitrary PK3 directories.

Package names are sorted lexically first. Weapon names are then sorted
lexically within each package. The same package catalogue on client and server
therefore assigns add-on IDs in the same order, regardless of the order of
entries in the JSON files. Duplicate package names/paths, duplicate weapon
names/paths, duplicate entity classnames, invalid paths, and unsupported JSON
fields are rejected.

If the catalogue, a package manifest, or any referenced weapon file is missing
or invalid, the entire staged catalogue is discarded. Both DLLs then register
the same built-in Glock fallback. This is intentionally strict: partial
client/server catalogues could assign different numeric IDs and break
prediction or inventory messages.

The schemas for the three JSON layers are:

- `schema/package_catalog.schema.json`
- `schema/package_manifest.schema.json`
- `schema/weapon.schema.json`

## Naming

A stable weapon name can look like `sample:weapon/pistol`; its GoldSrc entity
classname can be `weapon_sample_pistol`. Both names must be unique and fit in
63 characters. Package names use the same namespaced format.

## Weapon definition contract (version 1)

The example in `examples/weapon_glock.json` records the metadata currently
returned by `CGlock::GetItemInfo()` and the existing deploy model paths. Its
runtime copy is `scripts/weapons/weapon_glock.json`.

The loader rejects unsupported versions, unknown/duplicate fields, invalid
value types, invalid model paths, and values outside the schema's bounds.
When a `behavior` object is present, the native adapter executes the declared
behavior parameters. The initial `hitscan` behavior selects a supported bullet
family, damage, pellets, range, spread, fire interval, reload duration, input
mode, sound, and animation indices. No script interpreter is required.

## Metadata used by the reference weapon

The Glock is still implemented by its original native class, but its item
metadata (slot, position, weight, flags, clip size, ammo types/capacities),
starting ammo, pickup amount, and model paths are supplied through the shared
registry. The map ammo pickup grants the configured ammo type, amount, and carry
limit. Clip size is used by the native reload path, not merely displayed to the
HUD.

The C++ built-in definition remains only as a fallback when the package
catalogue or one of its files is absent or fails validation.

## Runtime file loading

The server reads catalogue and package files through the GoldSrc
`LOAD_FILE_FOR_ME` callback. The client uses its `COM_LoadFile` callback.
Both call the same allocation-free parser and release each engine-owned file
buffer after parsing. The package loader builds a temporary registry and only
replaces the live registry when every package has loaded successfully.

The root build scripts install the JSON files in `scripts/weapons/` into the
selected game directory. Third-party packages can distribute their own JSON
files in PK3s, provided their manifest paths are listed in the root catalogue.


## Focused tests

The shared parser and package registry have a standalone test target that does
not require the engine or a 32-bit SDK build. With CMake and a C++ compiler
installed, run:

\`\`\`sh
cmake -S game_shared/weapon_framework/tests -B build-weapon-framework-tests
cmake --build build-weapon-framework-tests
ctest --test-dir build-weapon-framework-tests --output-on-failure
\`\`\`

The tests cover valid and invalid weapon definitions, duplicate identity
rejection, deterministic add-on IDs when package and weapon arrays are
reordered, and preservation of the last valid registry when a catalogue load
fails. They validate the metadata layer only; they do not exercise GoldSrc
entity spawning, firing, or client prediction.


## Native add-on weapon execution (v1)

A package definition may include a `behavior` object with `type: "hitscan"`.
GoldSrc has one engine-registered factory classname, `weapon_framework`; map
entities use the `weapon_name` key to select a stable package weapon name:

```
"classname" "weapon_framework"
"weapon_name" "sample:weapon/pistol"
```

The definition's `entity_classname` (for example `weapon_sample_pistol`)
is the public name for the weapon list, console selection and `GiveNamedItem`.
It is not a separately registered engine classname.

The first native behavior exposes bullet family (9mm, MP5, .357, buckshot),
damage, pellet count, range, spread, fire interval, reload duration, automatic
or semi-automatic input, fire sound, and draw/fire/reload/idle animation
indices. It uses GoldSrc's existing `CBasePlayerWeapon`, seeded
`FireBulletsPlayer`, weapon data slots, and client prediction path. During
client weapon initialization, each prediction object also copies its item
metadata into the shared GoldSrc item-info table used by reload and inventory
logic. Built-in weapons keep their original C++ implementations and IDs.

Metadata-only add-ons remain valid in the catalogue, but the generic
`weapon_framework` entity rejects them until they declare a supported
behavior. The framework also carries an add-on's numeric ID when GoldSrc
recreates a picked-up weapon for its respawn timer. This keeps the replacement
entity attached to the same package definition. Projectile, melee, charge,
custom-input, and script-driven behaviors are future work.


## New runtime and behaviour contracts

The first Source 1-style runtime contracts are now present:

- `weapon_runtime.h`: frame input snapshots and per-owned-weapon lifecycle,
  reload, loaded-ammo, timer and action-sequence state.
- `weapon_behavior.h/.cpp`: the native behaviour callback interface, narrow
  engine-action host, keyed save/restore archive interfaces, and a bounded
  registry that resolves stable behaviour IDs.
- `WeaponDefinition::GetBehaviorName()`: returns the parsed behaviour key.
  The current JSON `hitscan` entry maps to `firearm.hitscan`.

These are foundations, not a complete replacement. The GoldSrc adapter does
not yet create runtime instances or dispatch attacks through
`WeaponBehaviorRegistry`. The first implementation milestone is to register
and exercise one shared semi-automatic behaviour through the new lifecycle
without changing the visible weapon behaviour.


## Overheating profiles

A weapon definition may include an optional `overheating` object. Omitting it
leaves overheating disabled. The object accepts:

- `heat_per_shot`: heat added by each successful shot (0-100).
- `heat_per_second`: heat added while a continuous weapon is firing (0-1000).
- `cooling_rate`: heat removed per second when not firing (0-100).
- `restart_threshold`: heat level at which an overheated weapon can fire again (0-99.9).

At least one heat-generation value must be greater than zero. Both can be
non-zero for weapons that combine discrete shots and sustained firing. Heat is
clamped to 100; reaching 100 locks primary and secondary fire until the heat
falls to the configured restart threshold. Reloading and passive cooling
remain available during the lockout.

For example, a continuous beam weapon can use:

```json
"overheating": {
  "heat_per_shot": 0,
  "heat_per_second": 42,
  "cooling_rate": 18,
  "restart_threshold": 30
}
```

The profile is shared by native and framework weapons, and the per-instance
heat/lockout state is included in save/restore and weapon-data synchronization.
