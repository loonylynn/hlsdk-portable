# Jolt Physics Console Variables

The controls below are registered by the server game DLL. They apply to the Jolt-backed physics integration, not to GoldSrc's legacy movement or trace systems.

## Core simulation

| Variable | Default | Description |
|---|---:|---|
| `sv_jphys_gameplay_enabled` | `1` | Enables the game-layer features integrated with Jolt: NPC ragdoll creation/state, ragdoll impact processing, and player prop grabbing. It does **not** disable the Jolt simulation or turn `func_physbox` back into a GoldSrc physics body. |
| `sv_jphys_timescale` | `1.0` | Scales the time accumulated by the Jolt fixed-step simulation. Values are clamped to 0–4. Set to `0` to pause Jolt stepping. |
| `sv_jphys_max_substeps` | `8` | Maximum fixed simulation steps per server frame. Clamped to 1–16. Increasing this can reduce dropped simulation time under load, at the cost of more server-frame work. |
| `sv_jphys_position_steps` | `8` | Jolt position-solver iterations. Clamped to 1–16 and applied live. Rag-doll joint constraints inherit this value. |
| `sv_jphys_velocity_steps` | `10` | Jolt velocity-solver iterations. Clamped to 2–20 and applied live. |
| `sv_jphys_sleep` | `1` | Enables Jolt sleeping and the integration's coordinated ragdoll sleep policy. Turning it off wakes existing dynamic props and ragdoll bodies. |
| `sv_jphys_ragdoll_sleep_after_time` | `5.0` | Time a ragdoll must remain settled before the integration sleeps the articulated ragdoll as a group. |

## Force and gameplay tuning

| Variable | Default | Description |
|---|---:|---|
| `sv_jphys_push_scale` | `1.0` | Source `phys_pushscale` analogue: multiplies damage/weapon impulse applied to Jolt-owned `func_physbox` props. Clamped to 0–4; `0` suppresses those impulses. It does not change player-controller push limits. |
| `sv_jphys_ragdoll_impact_scale` | `1.0` | Global multiplier on externally applied ragdoll weapon, trace, direct-hit, and blast impulses. Clamped to 0–4 and multiplied by the weapon-specific or blast-specific scale. |
| `sv_jphys_player_push_mass` | `350` | Maximum dynamic-body mass eligible for the player-controller push response. |
| `sv_jphys_player_push_speed` | `50` | Base speed threshold/limit used by the player-controller push response. |
| `sv_jphys_player_throw_force` | `1000` | Force applied when a player throws a held prop. |
| `sv_jphys_ragdoll_mass` | `0` | Optional total ragdoll mass override; `0` keeps the mass from the ragdoll definition. |
| `sv_jphys_bullet_scale` | `1.0` | Bullet impulse multiplier for ragdolls. |
| `sv_jphys_crowbar_scale` | `1.0` | Crowbar impulse multiplier for ragdolls. |
| `sv_jphys_crossbow_scale` | `1.0` | Crossbow impulse multiplier for ragdolls. |
| `sv_jphys_blast_scale` | `1.0` | Blast impulse multiplier for ragdolls. |
| `sv_jphys_impact_damage_scale` | `0.25` | Scale used by the ragdoll collision-damage calculation. |
| `sv_jphys_max_ragdolls` | `8` | Maximum ordinary ragdoll count. |
| `sv_jphys_max_important_ragdolls` | `2` | Separate limit for important NPC ragdolls. |
| `sv_jphys_fade_on_retire` | `1` | Fade a ragdoll when it is retired to satisfy ragdoll limits. |
| `sv_jphys_fade_time` | `2.0` | Duration of the retirement fade. |
| `sv_jphys_low_violence` | `0` | Low-violence behavior for ragdoll impact/decal effects. |

## Diagnostics

| Variable | Default | Description |
|---|---:|---|
| `sv_jphys_debug` | `0` | General ragdoll, impact, restore, and gameplay diagnostic messages. |
| `sv_jphys_debug_contacts` | `0` | Enables the integration's ragdoll contact-event capture and corresponding console diagnostics. This is not a visual contact overlay and does not currently dump every ordinary prop-to-prop contact. |
| `sv_jphys_debug_grabs` | `0` | Logs held-prop target error, contact count, carry pivot, and commanded linear/angular velocity. |
| `sv_jphys_debug_players` | `0` | Logs player shadow-controller/support state used to diagnose moving-platform and player/prop interaction issues. |
| `sv_jphys_debug_constraints` | `0` | Prints each registered Jolt environment constraint once per second, including enabled state and both endpoint entity/serial/body IDs. The current game adapter does not yet create environment constraints, so expect a “no constraints registered” message until a game feature uses that API. |
| `sv_jphys_show_active` | `0` | Prints a once-per-second count of active/tracked Jolt bodies, ragdoll bodies, props, player/actor proxies, brush colliders, grabs, and registered environment constraints. |
| `sv_jphys_speeds` | `0` | Prints once-per-second fixed-step and timing data. The reported milliseconds measure the Jolt `PhysicsSystem::Update` calls, not the whole game-side integration frame. |

## Useful debugging presets

Enable the main telemetry while investigating physics interactions:

```cfg
sv_jphys_debug 1
sv_jphys_debug_contacts 1
sv_jphys_debug_grabs 1
sv_jphys_debug_players 1
sv_jphys_debug_constraints 1
sv_jphys_show_active 1
sv_jphys_speeds 1
```

To investigate solver stability, change one setting at a time:

```cfg
sv_jphys_position_steps 12
sv_jphys_velocity_steps 12
sv_jphys_max_substeps 12
```

Restore defaults after a test:

```cfg
sv_jphys_position_steps 8
sv_jphys_velocity_steps 10
sv_jphys_max_substeps 8
sv_jphys_timescale 1
sv_jphys_sleep 1
```


## Source controls intentionally not mirrored

The Jolt controls use a separate `sv_jphys_*` namespace. Some Source VPhysics variables are not exposed because this integration does not yet have the same underlying feature to control:

- Source's `phys_impactforcescale` and `phys_upimpactforcescale` are used by its character shadow-collision damage path, including vehicle/passenger impact handling. The current Jolt adapter does not implement that equivalent VPhysics shadow-collision damage callback, so these names are not presented as direct equivalents. `sv_jphys_ragdoll_impact_scale` is a separate control for the external impulses listed above.
- Source's visual contact/constraint draw tools require a physics debug-overlay renderer. The current server-side Jolt module exposes textual contact and constraint telemetry, not a visual overlay. The shared environment can register fixed constraints, but the game adapter currently has no callsite that creates one; `sv_jphys_debug_constraints` will report an empty registry until a game feature starts using that API.

## Renamed legacy controls

The old `sv_npc_vphysics_*` names were removed from the implementation and replaced as follows. Existing local configs using the old names need to be updated; there are no deprecated aliases registered.

| Old name | Replacement |
|---|---|
| `sv_npc_vphysics` | `sv_jphys_gameplay_enabled` |
| `sv_npc_vphysics_mass` | `sv_jphys_ragdoll_mass` |
| `sv_npc_vphysics_bullet_scale` | `sv_jphys_bullet_scale` |
| `sv_npc_vphysics_crowbar_scale` | `sv_jphys_crowbar_scale` |
| `sv_npc_vphysics_crossbow_scale` | `sv_jphys_crossbow_scale` |
| `sv_npc_vphysics_blast_scale` | `sv_jphys_blast_scale` |
| `sv_npc_vphysics_impact_damage_scale` | `sv_jphys_impact_damage_scale` |
| `sv_npc_vphysics_player_push_mass` | `sv_jphys_player_push_mass` |
| `sv_npc_vphysics_player_push_speed` | `sv_jphys_player_push_speed` |
| `sv_npc_vphysics_player_throw_force` | `sv_jphys_player_throw_force` |
| `sv_npc_vphysics_sleep_after_time` | `sv_jphys_ragdoll_sleep_after_time` |
| `sv_npc_vphysics_max_ragdolls` | `sv_jphys_max_ragdolls` |
| `sv_npc_vphysics_max_important_ragdolls` | `sv_jphys_max_important_ragdolls` |
| `sv_npc_vphysics_fade_on_retire` | `sv_jphys_fade_on_retire` |
| `sv_npc_vphysics_low_violence` | `sv_jphys_low_violence` |
| `sv_npc_vphysics_fade_time` | `sv_jphys_fade_time` |
| `sv_npc_vphysics_debug` | `sv_jphys_debug` |

The variable names are intentionally namespaced rather than reusing Source's global `phys_*` names, so this backend's behavior cannot be confused with a native VPhysics implementation.
