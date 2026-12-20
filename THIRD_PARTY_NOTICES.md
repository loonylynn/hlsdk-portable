# Third-party notices and attribution

## Half-Life Featureful SDK — FreeSlave

Repository: https://github.com/FreeSlave/halflife-featureful
Reference branch inspected: `featureful` (December 5, 2026)

This SDK integration ports/adapts the following material from Half-Life Featureful SDK:

- `dlls/locus.cpp` and `dlls/locus.h`: Locus value resolution, `calc_*` entities, `locus_variable`, and `locus_beam`.
- `dlls/map_logic.cpp`: `trigger_compare` and `trigger_entity_iterator`, extracted from Featureful's `dlls/triggers.cpp` and placed in a separate source file in this SDK.
- `mapping/halflife.fgd`: the unified mapper FGD, including Featureful's copied/adapted advanced map-logic definitions.

Credit: **FreeSlave**, author of the Half-Life Featureful SDK. Featureful's own Locus documentation attributes the underlying Locus concept to **Spirit of Half-Life**. The original Featureful entity descriptions are retained in the unified FGD and should remain attributed if the definitions are redistributed.

This is a direct source port/adaptation, not a clean-room reimplementation. The repository's existing `LICENSE` file remains present and unmodified. Featureful's root license is the Half-Life 1 SDK license and includes the free-of-charge distribution restriction and requirement to include the Valve license. Preserve all original copyright and license notices in redistributed source.

Upstream source references:
- Locus documentation: https://github.com/FreeSlave/halflife-featureful/blob/featureful/documentation/content/docs/entity-guide/locus-system.md
- Locus implementation: https://github.com/FreeSlave/halflife-featureful/blob/featureful/dlls/locus.cpp
- Logic entity implementations: https://github.com/FreeSlave/halflife-featureful/blob/featureful/dlls/triggers.cpp
- Mapper definitions: https://github.com/FreeSlave/halflife-featureful/blob/featureful/fgd/halflife.fgd
- Upstream license: https://github.com/FreeSlave/halflife-featureful/blob/featureful/LICENSE
## Half-Life base FGD

`mapping/halflife.fgd` includes the standard Half-Life 3.0.0.1 game definitions mirrored at https://github.com/valvhammer/hl-fgds. The original base-file header and version comments are retained.

The unified FGD also includes this project's `env_fog` definition and the Featureful advanced map-logic definitions described above. It is the only FGD in `mapping/` and should be loaded as the editor's Half-Life game definition.


## Source SDK env_fire behavioural reference — Valve Corporation

Repository: https://github.com/ValveSoftware/source-sdk-2013
Reference files: `src/game/server/fire.cpp`, `src/game/server/fire.h`, and `src/game/server/fire_smoke.h`.

The GoldSrc `env_fire` implementation uses the Source SDK entity's documented key names, spawnflag values, and gameplay behaviour as a compatibility reference. The implementation is written against GoldSrc/Xash3D entity, trace, save/restore, and `CSprite` APIs; it does not link Source SDK runtime classes or the Source particle system. The original Source SDK repository and its license remain Valve's property.


## Source SDK fire/smoke behavioural reference — Valve Corporation

Repository: https://github.com/ValveSoftware/source-sdk-2013
Reference files: `src/game/server/fire.cpp`, `src/game/server/fire_smoke.cpp`, `src/game/server/fire_smoke.h`, and `src/game/client/c_fire_smoke.cpp`.

The fire/smoke lifecycle, including the server-controlled smoke enable/disable state, scale transitions, and client-owned effect lifetime, was inspected as a behavioural reference. No Source particle-system implementation is copied or linked.

## Stable Fluids — Jos Stam (1999)

Jos Stam, “Stable Fluids,” Proceedings of the 26th Annual Conference on Computer Graphics and Interactive Techniques (SIGGRAPH 1999), pp. 121–128. DOI: https://doi.org/10.1145/311535.311548

The client-side 3-D fluid solver is an independent implementation of the published Stable Fluids algorithm: external-force application, semi-Lagrangian advection, implicit diffusion, and pressure projection. No third-party solver source code is bundled.
