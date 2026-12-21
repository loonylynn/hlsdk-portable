# Trail3D client effects

This SDK integration targets the Xash3D FWGS Trail3D extension on the
`feature/trail3d` engine branch. It is optional and does not replace or modify
GoldSrc BEAM, TE_BEAMFOLLOW, or TEMPENTITY effects.

## Enable effects

The effects are disabled by default:

```
cl_trail3d_bullets 1
cl_trail3d_melee 1
```

- `cl_trail3d_bullets`: draws a short, textured, camera-facing ribbon
  from the firing weapon's muzzle to the predicted impact point for supported
  single-projectile hitscan traces (9mm, MP5, .357, and monster bullet types).
  Shotgun pellets are intentionally excluded. Damage and hit registration
  remain instantaneous.
- `cl_trail3d_bullet_speed` (default `1000`): visual projectile travel speed
  in GoldSrc units per second. The visual projectile expires after at most
  two seconds.
- `cl_trail3d_bullet_width` (default `1.45`): base ribbon width in world units.
- `cl_trail3d_bullet_trail_life` (default `0.14`): seconds that each section
  remains in the moving ribbon before fading out.
- `cl_trail3d_bullet_light_radius` (default `48`): subdued orange dynamic-light
  radius around the moving visual projectile head.
  The local first-person player uses viewmodel attachment 0 as the muzzle when
  it is valid; otherwise the effect uses a conventional forward/right/down
  muzzle offset. Remote shooters use the offset fallback.
- `cl_trail3d_melee`: draws a brief swept ribbon arc for the local player's
  crowbar attack event.

The Trail3D engine extension is required for these effects.
`sprites/laserbeam.spr` is used by the textured bullet and NPC attachment
ribbons; the procedural melee blade sweep does not need a sprite. The stock
Half-Life weapon precache already loads this sprite; worldspawn also precaches
it for consistency.

## Test commands

Aim at a Studio-model NPC and run:

```
cl_trail3d_test_npc 1
```

The argument selects attachment 0..4. Attachment 0 follows entity origin;
1..4 use the model's Studio attachments. The effect follows the selected
entity until stopped:

```
cl_trail3d_test_npc_stop
```

Other isolated tests:

```
cl_trail3d_test_bullet
cl_trail3d_test_swing
```

The bullet command creates a one-shot gradient projectile ribbon;
the swing command creates a one-shot ribbon. Both bypass their respective
opt-in cvars.

## Implementation notes

- All Trail3D effects currently use the same stock `sprites/laserbeam.spr`
  material. This is a shared default, not a permanent restriction; individual
  effects can be assigned different materials later.
- Trail3D EFX entries are appended to the end of the SDK EFX table. Existing
  EFX members keep their offsets.
- The SDK only dereferences the appended function pointers when an
  Xash-specific mobile or render-interface marker is present, avoiding reads
   past the shorter GoldSrc EFX table.
- Bullet effects are generated in client event code after the predicted
  trace; they do not change damage, hit registration, or server weapon code.
- Crowbar ribbons are visual-only client effects. Server hit detection and
  damage remain authoritative.
- NPC testing is manual and opt-in; no trails are added automatically to
  every NPC or every model attachment.
- Engine Trail3D storage is bounded (96 trails, 64 samples per trail). The
  test command destroys its previous attachment trail before creating
  another one.

## Moving projectile ribbon

The optional hitscan visual (`cl_trail3d_bullets 1`) uses a continuous,
short-lived Trail3D ribbon. Its gradient is nearly white at the moving head,
transitions through warm gold, and becomes orange toward the fading tail.
The width tapers toward the oldest samples. A smaller, dimmer orange dynamic
light follows the moving head. Speed, width, trail lifetime, and light radius
are controlled by:

- `cl_trail3d_bullet_speed` (default `1000`)
- `cl_trail3d_bullet_width` (default `1.45`)
- `cl_trail3d_bullet_trail_life` (default `0.14`)
- `cl_trail3d_bullet_light_radius` (default `48`)

This is a presentation-only moving tracer. GoldSrc hit registration and
impact handling remain unchanged; only the client-side visual travels.

## Animated melee blade sweeps

When `cl_trail3d_melee 1` is enabled, the local crowbar swing event arms
pose capture. After the viewmodel's Studio bones are evaluated, the SDK reads
the active GoldSrc MDL geometry and derives a blade span automatically:

- It decodes the active bodygroup/submodel's triangle-strip and triangle-fan
  command lists.
- Connected mesh islands are identified from the actual triangle indices.
- The most elongated, blade-like component is selected, with a preference
  for components influenced by fewer bones than the hand/arm geometry.
- Two points along that selected component are transformed through each
  vertex's assigned, live Studio bone matrix. The sampled points are then
  submitted to the engine as paired blade sections.

This does not depend on a particular sequence name, bone name, or attachment
index. Capture duration is derived from the active sequence's frame count and
FPS (bounded to 0.12–1.20 seconds) rather than assuming the stock crowbar
timing. It reads the evaluated pose and does not modify hand/arm animation,
weapon animation, hit detection, or damage. The effect is client-side and
visual-only.

The component selection is geometry-driven rather than guaranteed for every
possible custom MDL. Replacement models work best when the weapon is a
separate connected mesh island from the hands. If the weapon and hand geometry
are welded into a single connected surface, or the model has an unusual
topology, the automatic blade candidate may be ambiguous. The console reports
whether it isolated weapon geometry and how many sections were captured.

The melee sweep is procedural vertex geometry and does not use
`sprites/laserbeam.spr`. It is rendered by the engine's
`TRAIL3D_F_BLADE_SWEEP` path, with additive white geometry and an age fade.
The trail history is smoothed between successive sampled poses.

Relevant controls:

- `cl_trail3d_melee` (default `0`): enable capture for the local crowbar.
- `cl_trail3d_melee_min_section` (default `0.05`): minimum distance between
  accepted blade sections.
- `cl_trail3d_melee_lifetime` (default `0.30`): lifetime of the rendered
  sweep history.

The capture is limited to the local first-person viewmodel. Third-person
players and NPC melee are not sampled by this hook.
