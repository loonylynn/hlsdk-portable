# SDK Rewrite

This directory is the parallel foundation for replacing the Valve-derived Half-Life SDK gameplay implementation with an independently authored C++ game module for Xash3D FWGS.

## Project boundary

- Keep Xash3D FWGS as the engine. This work does not replace its renderer, BSP/model/audio systems, networking implementation, or asset formats.
- Preserve compatibility with existing Half-Life maps, models, sounds, entity classnames, and the GoldSrc game-module loading contract.
- Replace the original SDK gameplay/runtime implementation rather than carrying it forward under new names.
- Treat the existing `dlls/`, `cl_dll/`, and `pm_shared/` implementations as behavioural regression references only. They are not source material for the replacement.
- Do not copy Valve/Id-restricted headers or implementation files into this directory. Interface compatibility must be specified and implemented independently, with a separate licensing review before importing any third-party code.

## Migration strategy

The legacy SDK remains buildable while the replacement is developed beside it. No existing target or gameplay feature is removed during the first phases.

1. **ABI contract and verification** — identify the externally observable engine/module contract and define layout/calling-convention tests for the target platforms.
2. **Game-module bridge** — provide independently authored module entry points and a narrow adapter to Xash3D's engine services.
3. **Entity runtime** — add entity registration, creation, map key/value parsing, lifecycle dispatch, targets, and save/restore behind the bridge.
4. **Gameplay slices** — migrate small, testable groups of entities and systems.
5. **Client module** — replace client-side SDK dependencies while preserving prediction, HUD, camera, events, and presentation behaviour.

## First target

The initial supported validation target is the project's current Linux i386 Xash3D deployment. The ABI must be verified against the exact engine revision used by the local project before any replacement DLL is installed. Other architectures/platforms are follow-up targets.

## Non-goals for this phase

- No edits to the existing player movement, camera-only bob/sway, or viewmodel bob.
- No changes to injury, blood-loss, bleeding, temporal feedback, or ragdoll behaviour.
- No weapon, NPC, HUD, Game Instructor, water, renderer, or engine changes.
- No replacement of the current `server` or `client` build targets yet.

See [ABI contract](abi/contract.md), [validation plan](abi/validation.md),
and the [entity lifecycle bridge contract](abi/entity_lifecycle_contract.md),
[entity class registration contract](abi/entity_class_registration_contract.md),
[entity KeyValue contract](abi/entity_keyvalue_contract.md), including
[typed class properties](abi/entity_keyvalue_contract.md#typed-class-properties-pass-b14),
and the [entity target relationship contract](abi/entity_targets_contract.md).
