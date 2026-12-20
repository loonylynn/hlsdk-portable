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

- `cl_trail3d_bullets`: animates a Quake II-style warm particle trail
  from the firing weapon's muzzle to the predicted impact point for supported
  single-projectile hitscan traces (9mm, MP5, .357, and monster bullet types).
  Shotgun pellets are intentionally excluded. Damage and hit registration
  remain instantaneous.
- `cl_trail3d_bullet_speed` (default `1000`): visual projectile travel speed
  in GoldSrc units per second. This matches the standard Quake II player and
  common monster blaster speed; the visual bolt expires after at most two
  seconds, matching Quake II's projectile lifetime.
- `cl_trail3d_bullet_spacing` (default `5`): approximate particle spacing in
  world units. Long paths adapt this spacing to cap each shot at 128 particles.
- `cl_trail3d_bullet_particle_life` (default `0.4`): midpoint, in seconds, of
  the randomized particle lifetime (default range 0.3-0.5 seconds).
- `cl_trail3d_bullet_light_radius` (default `200`): yellow dynamic-light
  radius around the moving visual projectile head.
  The local first-person player uses viewmodel attachment 0 as the muzzle when
  it is valid; otherwise the effect uses a conventional forward/right/down
  muzzle offset. Remote shooters use the offset fallback.
- `cl_trail3d_melee`: draws a brief swept ribbon arc for the local player's
  crowbar attack event.

The Trail3D extension and `sprites/xbeam1.spr` are required for the
crowbar and NPC ribbon effects. The bullet particle trail uses the standard
Xash EFX particle and dynamic-light interfaces. The stock Half-Life world
precache includes the sprite.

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

The bullet command creates a one-shot blaster-style particle trail;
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


## Quake II-style moving bullet trail

The optional hitscan visual (`cl_trail3d_bullets 1`) uses Xash's native particle and dynamic-light APIs rather than a continuous Trail3D ribbon. It emits small warm yellow-orange particles along the simulated visual projectile path, with approximately five-unit spacing on ordinary paths, subtle drift, and a randomized 0.3-0.5 second lifetime. A yellow dynamic light follows the moving head. The speed, particle spacing, lifetime midpoint, and light radius are controlled by:

- `cl_trail3d_bullet_speed` (default `1000`)
- `cl_trail3d_bullet_spacing` (default `5`)
- `cl_trail3d_bullet_particle_life` (default `0.4`)
- `cl_trail3d_bullet_light_radius` (default `200`)

This reproduces the standard Quake II blaster trail's particle/light behaviour conceptually, using the Xash/GoldSrc particle palette rather than importing Quake II's palette index or GPL assets. GoldSrc hit registration and impact handling remain unchanged; only the client-side visual travels.
