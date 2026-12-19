# env_fire

`env_fire` is a GoldSrc/Xash3D game-DLL point entity. Its gameplay model follows the documented Source SDK `env_fire` contract: fuel duration, heat growth, ignition threshold, heat transfer between fire entities, periodic damage, and extinguishing. It does not depend on Source's particle system.

## Sprite

The default sprite path is **`sprites/fire.spr`**. The entity uses the native `CSprite` class, sets its animation rate to 10 frames per second, and scales the sprite with the fire's heat. Supply an animated sprite at that exact path in the game directory to replace the default appearance.

The current renderer is intentionally sprite-only. The `Smokeless`, `No glow`, and `Visible from above` flags are accepted to preserve Source map compatibility, but there are no separate smoke or glow layers in this implementation. `firetype=1` uses energy-beam damage while retaining the same flame sprite; it does not create Source's plasma particle effect.

## Keyvalues

| Key | Default | Meaning |
|---|---:|---|
| `health` | 30 | Fuel duration in seconds. Set to 0 for no timed fuel. |
| `firesize` | 64 | Fire height/size in world units; also scales the flame sprite and damage volume. |
| `fireattack` | 4 | Time in seconds to grow to full heat. A value of 0 uses immediate growth. |
| `firetype` | 0 | 0 = natural fire; 1 = energy-beam damage. |
| `ignitionpoint` | 32 | Initial heat-absorption reserve before the entity ignites. |
| `damagescale` | 1.0 | Multiplier applied to the periodic fire damage calculation. |
| `StartDisabled` | 0 | Prevents automatic ignition and heat reception until enabled. |
| `OnIgnited` | empty | Targetname(s) fired when the flame is created. |
| `OnExtinguished` | empty | Targetname(s) fired when the flame goes out. |

Source spawnflag bit values are retained: 1 infinite duration, 2 smokeless, 4 start on, 8 start full, 16 don't drop to floor, 32 no glow, 128 delete when out, and 256 visible from above. A positive finite fuel value also makes the fire delete itself after burning out, matching the Source SDK fuel lifecycle. The `Infinite duration` flag overrides `health`.

## Simulation

The fire grows its heat toward a size-derived maximum according to `fireattack`. Burning fires transfer heat to nearby `env_fire` entities; incoming heat is attenuated for an entity that is already burning. A recipient must overcome its ignition-point absorption reserve before its flame starts. Nearby damageable entities are checked against the active fire bounds, and an unobstructed trace is required before periodic burn damage is applied. Natural fire uses `DMG_BURN`; plasma mode uses GoldSrc's `DMG_ENERGYBEAM`.

The implementation uses the Source SDK tuning defaults for heat absorption, incoming heat attenuation, heat growth, and damage cadence. These are kept local to `env_fire` rather than registering global cvars.

## Use and outputs

GoldSrc provides a generic `Use` callback rather than Source's named input system. This entity maps it as follows:

| Use type | Behaviour |
|---|---|
| `USE_ON` | Enable and start the fire. |
| `USE_OFF` | Disable and immediately extinguish it. |
| `USE_TOGGLE` | Toggle enabled state; turning it on starts the fire. |
| `USE_SET` with value > 0 | Apply that value as extinguishing heat. |
| `USE_SET` with value < 0 | Begin a timed extinguish; the absolute value is the fade duration in seconds. |
| `USE_SET` with value = 0 | Enable and start the fire. |

`OnIgnited` and `OnExtinguished` use Source-style newline-separated output records (`targetname,input,parameter,delay,maxfires`). For `env_fire` targets, the bridge dispatches `StartFire`, `Enable`, `Disable`, `Extinguish`, and `ExtinguishTemporary` directly with their Source meanings. The first three record fields are interpreted; delay and fire-count fields are retained in the map data but are not scheduled/enforced by this GoldSrc output bridge.
