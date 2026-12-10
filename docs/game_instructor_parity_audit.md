# Game Instructor parity audit

**Audited revision:** `16a16b63c8256322256997330f8daef114c1c2bc` of `loonylynn/hlsdk-portable`  
**Reference:** the publicly accessible Valve Source code in [InfoSmart/InSource](https://github.com/InfoSmart/InSource), especially [`c_gameinstructor.cpp`](https://github.com/InfoSmart/InSource/blob/master/game/client/c_gameinstructor.cpp), [`c_baselesson.cpp`](https://github.com/InfoSmart/InSource/blob/master/game/client/c_baselesson.cpp), [`hud_locator_target.h`](https://github.com/InfoSmart/InSource/blob/master/game/client/hud_locator_target.h), and [`env_instructor_hint.cpp`](https://github.com/InfoSmart/InSource/blob/master/game/server/env_instructor_hint.cpp).

This is a comparison against the shared Source Game Instructor architecture used by the Portal 2 / Left 4 Dead generation, not a claim that one public source snapshot contains every retail-game-specific lesson or customization. L4D/Portal 2 also supply their own lesson scripts, event schemas, UI resources, and mod-specific action handlers.

## Status at the audited revision

The project already has a working-shaped end-to-end implementation. The Game Instructor client sources are included by both the CMake source list and the Waf client's `**/*.cpp` source glob. Server code registers the two usermessages, emits instructor events, and implements `env_instructor_hint`; the HUD receives the messages, updates the locator pool, and runs the scripted lesson manager from its redraw loop.

| Area | Status | What is actually present |
|---|---|---|
| Lesson manager | **Implemented** | Script loading, definitions/opportunities, prerequisites, open/close/success events, instance policies, priority arbitration, timeout/lock handling, display/success limits, group toggles, active/inactive updates. |
| Lesson script parser | **Implemented, partial language** | Nested KeyValues-style parsing; `open`, `close`, `success`, `onopen`, and `update` blocks; typed values and a subset of Source lesson expressions/actions. |
| Locator presentation | **Implemented, GoldSrc renderer** | Shared 10-target pool, on/off-screen sprites, edge arrows, captions/bindings, decluttering, range/visibility/occlusion handling, pulse/alpha/shake effects, fades, and managed lesson targets. |
| Map hint entity | **Implemented, single-player adaptation** | `env_instructor_hint`, `info_target_instructor_hint`, target following, Use activation, timeout, range, icon/caption/binding/color/effects, replacement key, and target updates. |
| Event bridge | **Implemented, limited schema** | GoldSrc usermessage bridge for the events listed below. It is not Source's general `IGameEvent` bus. |
| FGD authoring | **Fixed in this change** | The two implemented map entities are now exposed in `mapping/halflife.fgd`. |
| Retail lesson content | **Not implemented** | The base lesson file contains only the version marker. The mod lesson file contains two small demonstration lessons, not the Portal 2/L4D tutorial catalogue. |

## Script language implemented

The current `CScriptedIconLesson::ProcessElements` handles:

- Control/actions: `scope in`, `scope out`, `close`, `success`, `lock`, `present start`, `present end`, `present complete`, and `reference open`.
- Variable operations and tests: `set`, `add`, `subtract`, `multiply`, `is`, `less than`, `has prefix`, `has bit`, `bit count is`, and `bit count less than`.
- Entity tests/queries: `classname is`, `modelname is`, `get distance`, `get angular distance`, `get use target`, and `use target is`.
- Script sections: `open`, `close`, `success`, `onopen`, and `update`.

The client lesson manager also understands prerequisites, instance types, replacement keys, display/success limits, priority, timeouts, lock duration, visibility, fixed HUD position, captions, start sounds, and group/convar disabling.

## Runtime events emitted by this project

The audited code emits these event names to the local client:

- `player_spawn`, `player_death`, `player_jump`, and `player_use`.
- `item_pickup`, `weapon_pickup`, and `weapon_fire`.
- `use_primaryattack`, `use_secondaryattack`, `use_reload`, and the current `instructor_primaryattack` pickup-side event.

The current event payload is deliberately compact: local-player identity plus entity index/classname/targetname, one named field, a string, an integer, and a float. This is enough for the included example scripts, but it is not a drop-in replacement for Source's arbitrary named `IGameEvent` fields.

## Exact gaps versus the Source reference

### Lesson VM and filters

The reference `CBaseLesson` / `CScriptedIconLesson` has a larger action surface than this GoldSrc port. The following Source-reference operations are not implemented by the current `ProcessElements`:

- Player/game-state queries such as `get player display name`, `team is`, `health less than`, and `health percentage less than`.
- Weapon-state helpers such as `get active weapon`, `weapon is`, `weapon has`, `get active weapon slot`, `get weapon slot`, `get weapon in slot`, `clip percentage less than`, `weapon ammo low`, `weapon ammo full`, `weapon ammo empty`, and `weapon can use`.
- `get potential use target`.

Some of these are mod-specific Source handlers rather than portable engine primitives. They should be added only with a meaningful GoldSrc data source and tests, not as FGD-only promises.

The Source scripts also support team and input-device filtering (`team`, `only_keyboard`, and `only_gamepad`). The current port does not implement those filters. It parses and stores `gamepad_binding`, but the managed lesson presentation currently sends the ordinary `binding`; there is no complete active-device selection path.

The Source default-holder mechanism is also not ported: the GoldSrc lesson class reports `IsDefaultHolder() == false`, and it does not provide the original mutable default-lesson holder used to seed each opportunity's variables.

### UI and locator differences

The Source locator can anchor to VGUI panels and lookup targets by name/edge. This port parses and stores the `vgui_target_name`, `vgui_target_lookup`, and `vgui_target_edge` lesson fields, but does not implement Source VGUI target anchoring. The renderer uses GoldSrc sprites and the project's existing HUD drawing facilities rather than Source VGUI panels, texture materials, and retail fonts.

The port's locator pool is fixed at 10 targets, matching the Source header's `MAX_LOCATOR_TARGETS`, but its drawing/layout and text sizing are a GoldSrc adaptation, not pixel-identical Portal 2/L4D presentation.

### Lifecycle, saving, and control

- Source listens for game-instructor draw/no-draw, round start/end, player team/disconnect, map-transition/new-map, and group-enabled events. The GoldSrc port handles player death/spawn and its own group/convar path; it does not provide the complete Source event-listener lifecycle.
- Source persists lesson counts to `save/game_instructor_counts.txt`. This port persists per-lesson counts through archived cvars instead.
- Source has game-side UI hide detection and stops lessons while other UI elements own the screen. The current GoldSrc manager sets `m_bHiddenDueToOtherElements` to false; the actual HUD draw gate prevents the locator from being drawn when the HUD is hidden, but the manager does not fully reproduce Source's pause/stop-on-other-UI behavior.
- `gameinstructor_find_errors` is registered in the GoldSrc manager but is not consumed. It does not yet perform Source's scripted-command error sweep.
- Start-sound cooldown is hard-coded to four seconds instead of being exposed as Source's `gameinstructor_start_sound_cooldown` convar.
- The map entity is activated through GoldSrc `Use` modes (On/Off/Set/Toggle). Source exposes named `ShowHint` and `EndHint` inputs through its input system. The behavior is close for ordinary map logic, but the authoring interface is not identical.
- `hint_local_player_only` is retained as a compatibility key. In this single-player implementation it cannot filter among multiple players.

## Map authoring

This change adds:

- `env_instructor_hint`: a named point entity exposing the keyvalues actually consumed by `CEnvInstructorHint` in `dlls/player.cpp`. Activate it through its targetname using GoldSrc `Use` behavior.
- `info_target_instructor_hint`: a named point target for the hint's `hint_target` field.

The FGD intentionally does not advertise Source-only fields or inputs that have no implementation in this game.

## Lesson content currently shipped

- `scripts/instructor_lessons.txt`: version marker only; no built-in tutorial catalogue.
- `scripts/mod_lessons.txt`: two sample lessons, “Basic weapon use” and “Basic jumping”.

This is enough to exercise weapon-fire and jump success paths. It is not remotely the volume or scenario coverage of Portal 2/L4D tutorial content. Those games' lesson text, images, localization, scripted triggers, and game-specific action handlers still need to be authored/ported.

## Recommended completion order

1. Keep the FGD and runtime contract aligned; test the two map entities in a small map and verify all keyvalues and Use modes.
2. Implement a real `gameinstructor_find_errors` validator and add script tests covering every supported operator, scope behavior, prerequisites, replacement, timeout, and priority arbitration.
3. Add high-value portable VM actions with GoldSrc data sources: health thresholds, weapon/clip/ammo state, and active/potential use-target queries.
4. Implement actual keyboard/controller binding selection and either implement or remove the currently inert VGUI-target fields.
5. Add the missing lifecycle controls and a save-file persistence layer if this system will be used across multiple maps.
6. Author a coherent single-player tutorial set and test it in-game; only then compare content coverage with Portal 2/L4D at a feature/content level.

**Bottom line:** the framework and the basic map-hint loop are substantial and integrated, but the current state is best described as a functioning partial port—not full Portal 2/Left 4 Dead parity.
