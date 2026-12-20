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

The Trail3D extension and `sprites/xbeam1.spr` are required for the
bullet, crowbar, and NPC ribbon effects. The bullet's subdued orange head
light uses Xash's standard dynamic-light interface. The stock Half-Life
world precache includes the sprite.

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

The optional hitscan visual (`cl_trail3d_bullets 1`) uses a continuous, short-lived Trail3D ribbon inspired by the textured bullet-beam strip in Project Midas. Its gradient is nearly white at the moving head, transitions through warm gold, and becomes orange toward the fading tail. The width tapers toward the oldest samples. A smaller, dimmer orange dynamic light follows the moving head. The speed, width, trail lifetime, and light radius are controlled by:

- `cl_trail3d_bullet_speed` (default `1000`)
- `cl_trail3d_bullet_width` (default `1.45`)
- `cl_trail3d_bullet_trail_life` (default `0.14`)
- `cl_trail3d_bullet_light_radius` (default `48`)

This is a presentation-only interpretation of the textured, view-facing bullet beam used by Project Midas, implemented with Xash's existing Trail3D gradient and width-curve APIs. The gradient runs from a pale white head through gold to a dim orange tail. GoldSrc hit registration and impact handling remain unchanged; only the client-side visual travels.


## Animated melee blade sweeps

When `cl_trail3d_melee 1` is enabled, the local crowbar attack event arms pose capture. The client renderer records a blade base and tip after the viewmodel's Studio bones have been evaluated; the engine connects those paired poses into a textured strip. This replaces the former view-angle approximation. Hit detection and damage remain server-authoritative.

The trail retains the existing `sprites/xbeam1.spr` material path. Its geometry is procedural; the sprite is still used as the strip texture. OpenGL and software renderers support the paired-pose path. Mild turns use Catmull-Rom interpolation, while turns above the corner threshold retain their sampled pose corners. Per-sample alpha decays by age and the trail continues to expire after pose capture stops.

The viewmodel can supply two Studio attachments for the blade base and tip. Attachment indices are one-based; both default to `0`, which disables attachment selection until the model's metadata has been inspected. If a configured pair is valid, it is used; otherwise the renderer falls back to configurable bone-local points. On the first fallback for a model, the console lists the viewmodel's bone and attachment names/indices so the correct points can be configured:

- `cl_trail3d_melee_base_attachment`, `cl_trail3d_melee_tip_attachment`
- `cl_trail3d_melee_bone` (zero-based)
- `cl_trail3d_melee_base_x/y/z`, `cl_trail3d_melee_tip_x/y/z`

The fallback defaults are bone 0, base (0, 0, 0), tip (32, 0, 0). The renderer prints a diagnostic when it uses that fallback. These values are generic starting points rather than verified coordinates for every custom viewmodel. Trail shape/lifetime are controlled by `cl_trail3d_melee_min_section` (default `0.05`) and `cl_trail3d_melee_lifetime`. The first phase captures only the local first-person viewmodel; third-person players and NPC melee are intentionally not sampled by this hook yet.
