# env_fire

`env_fire` is a GoldSrc/Xash3D game-DLL point entity. Its gameplay model follows the documented Source SDK `env_fire` contract: fuel duration, heat growth, ignition threshold, heat transfer between fire entities, periodic damage, and extinguishing. It does not depend on Source's particle system.

## Sprite

The default sprite path is **`sprites/fire.spr`**. The entity uses the native `CSprite` class, sets its animation rate to 10 frames per second, and scales the sprite with the fire's heat. Supply an animated sprite at that exact path in the game directory to replace the default appearance.

The flame remains a native animated `CSprite` using `sprites/fire.spr`. Active natural fires also receive a restrained warm dynamic light as a lightweight GoldSrc substitute for Source's glow overlay; `No glow` disables it. Lights are limited to the nearest 32 active fires within 512 units to respect GoldSrc's small dynamic-light pool. The `Visible from above` flag adds a separate camera-facing `fire.spr` layer. The primary GoldSrc flame sprite fades out at Source's steep viewing angles through `HUD_AddEntity`, while the supplemental sprite fades in using Source's complementary up/down angle bands. Both layers retain the original sprite art, and the supplemental sprite's size follows the fire's heat fraction. Natural fires also drive a client-side 3-D smoke simulation; the smoke renderer loads `sprites/steam1.spr` and falls back to `sprites/steam.spr`. `firetype=1` uses energy-beam damage and a cooler smoke tint, but still uses the same flame sprite rather than Source's plasma particle effect.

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

The implementation uses Source SDK tuning defaults for heat absorption, incoming heat attenuation, heat growth, and damage cadence. Outgoing heat is calculated after self-growth using Source's fixed 64-unit heat scale; the damage/spread bounds still use the size-derived maximum heat. Extinguishing also moves the attack time toward Source's normal 20-second value. These values are kept local to `env_fire` rather than registering global cvars.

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


## Smoke simulation

Smoke emission is controlled by the server-side fire state, while each client runs its own visual simulation. The 3-D Stable Fluids approach is an independent design choice of this GoldSrc/Xash3D port; it is not a feature taken from Valve's Source fire implementation. The solver follows Jos Stam's published 1999 method: external forces, semi-Lagrangian advection, implicit diffusion, and pressure projection. Smoke density is a separate scalar field that is advected, diffused, and dissipated. Buoyancy and weak changing ambient forcing provide upward motion and drift. The solver deliberately does not use the later vorticity-confinement extension.

The server sends position, fire size, heat fraction (normalized to Source's 64-unit heat scale), fire type, visual flags, and a generation token when an emitter starts, then refreshes its state with a low-frequency heartbeat. A stop message carries the same token. The client identifies each plume by both entity index and generation, so an extinguished fire's smoke tail can remain alive even if GoldSrc reuses that entity index for a new fire. Late-joining clients receive the current active states. Extinguishing stops new smoke injection; existing smoke remains in the simulation and dissipates naturally.

The client no longer has a fixed six-emitter array. Emitters are allocated dynamically, each with its own velocity, density, pressure, and obstacle state. A shared 20 MiB simulation-state budget controls memory use. New emitters use progressively smaller grids as the active emitter count rises: 12 x 12 x 20, 8 x 8 x 14, 6 x 6 x 10, then 4 x 4 x 8. If allocation pressure remains, the oldest stopped smoke tail can be reclaimed before a new fire is denied a state. A round-robin work budget shares solver time between emitters. The nominal simulation interval is 0.05 seconds; under heavy load, accumulated time can be combined into a step of up to 0.15 seconds, and emitters may update less frequently rather than consuming unbounded frame time.

World collision is approximated using the client engine's BSP point-contents query. When an emitter is created or moves enough to invalidate its occupancy cache, the client samples the center and six offset points around each fluid cell to build a solid-cell mask. Solid cells block injection and rendering, stop semi-Lagrangian backtraces, and participate in the diffusion and pressure-projection boundary conditions so smoke does not simply pass through a wall and get hidden at draw time. This is a grid-resolution approximation, not continuous surface collision; very thin geometry can still be under-resolved at the lowest grid tier. Moving brush entities are not included in the cached static-world mask.

Rendering is bounded independently of simulation: at most 384 density samples are drawn per frame, with up to 26 samples per emitter and a per-emitter quota that decreases as more fires are present. When more than 384 emitters need representation, the renderer rotates through batches so emitters later in the registry are not permanently starved. The samples are sorted far-to-near and drawn as camera-facing translucent quads through the GoldSrc client Triangle API.

Natural fire respects the Smokeless spawnflag; the Source plasma path enables smoke regardless of that flag. Smokeless fires still send a client visual state so their dynamic light and optional above-view sprite work normally. The smoke renderer loads sprites/steam1.spr first and falls back to sprites/steam.spr; the simulation can still run without visible smoke if neither asset exists.

Smoke does not respond to scene lighting and does not cast or receive volumetric shadows. The fire glow is a conventional short-lived GoldSrc dynamic light, not a volumetric lighting effect. The above-view treatment is a single supplemental camera-facing sprite layer using Source's angle thresholds. The solver and dynamic lights update from the existing `HUD_Frame` callback; sprite handles are loaded by `HUD_VidInit`, and emitter state is cleared by the existing HUD initialization/reset callbacks. Dynamic brush collision and true density-dependent smoke shadows remain outside this milestone.
