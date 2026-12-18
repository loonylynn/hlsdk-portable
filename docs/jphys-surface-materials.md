# JPhys BSP surface materials

JPhys reads the original BSP face texture name from Xash and attaches a Jolt PhysicsMaterial to each collision triangle in the world mesh and inline BSP brush meshes. The texture name is preserved alongside each emitted triangle by the Xash material-aware native collision mesh API v2. The v1 API remains available for older engine builds.

## Runtime configuration

Copy `jphys_surfaceprops.example.txt` to the active game's `scripts/jphys_surfaceprops.txt` path (for example, `valve/scripts/jphys_surfaceprops.txt`) and edit its rules.

Each non-comment line has this format:

```text
texture_prefix friction elasticity material_name
```

`friction` and `elasticity` must be finite values from 0 to 1. Texture matching is case-insensitive and uses the longest matching prefix. The `*` rule is the fallback. The built-in first-character rules follow GoldSrc's legacy material categories (`C M D V G T S W P Y F N`); the file can override those rules or add more specific texture names.

Jolt stores a 5-bit material index per mesh triangle, so one mesh can use at most 32 distinct material entries, including the fallback. Excess new entries are ignored with a console warning. Repeating an existing prefix updates its entry instead of consuming another slot.

## Contact combination

The contact listener explicitly uses the Source/IVP material-manager rule: `contact_friction = friction_1 * friction_2` and `contact_elasticity = elasticity_1 * elasticity_2`.

This overrides Jolt's default geometric-mean friction and maximum-restitution combination. Bodies without a JPhys surface material continue to use their body-level friction and restitution as their individual coefficients. Material-aware BSP bodies also disable Jolt manifold reduction so contacts from adjacent coplanar triangles keep their individual subshape IDs; otherwise Jolt can merge different triangle contacts and retain only one ID. This preserves friction across texture boundaries at some contact-generation and solver-performance cost. Legacy v1 meshes retain manifold reduction.

## Current coverage and limitation

Per-face material metadata currently applies to the static world BSP mesh and inline BSP brush collision meshes, including moving BSP brushes.

Dynamic `func_physbox` shapes are built from convex sidecar decomposition. That process does not yet preserve original BSP face identity, so those convex pieces still use their body-level friction and restitution. Ragdoll bodies and other convex props also retain their authored/body-level material values. This limitation is deliberate rather than assigning arbitrary BSP materials to convex hull faces.

The values in the example are tunable GoldSrc fallback values; GoldSrc's texture category character does not encode numeric friction or elasticity. They should not be mistaken for Valve's Source surface-property database.