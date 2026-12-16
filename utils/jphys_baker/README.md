# Xash Jolt brush-model collision assets

The Jolt physbox system uses one shared GoldSrc BSP30 collision builder in both
the offline baker and game DLLs. Mappers do not need to run a separate tool or
modify their maps to use `func_physbox`.

## Runtime behavior

When a server or client first needs collision data for a map, it:

1. Reads the active `maps/<mapname>.bsp` and computes its byte size and CRC32.
2. Tries a packaged `maps/<mapname>.jphys` asset.
3. Tries the writable runtime cache at `cache/maps/<mapname>.jphys`.
4. If neither is valid, runs the shared, bounded BSP30-to-convex builder in
   memory. It creates the same multiple convex cells used by the offline
   baker; it does not reduce a concave model to one large approximate hull.
5. The server saves successful output to `cache/maps/<mapname>.jphys` through
   the existing Xash filesystem callback. The client can reuse that cache in
   local games; otherwise it generates the same asset in memory.

Packaged sidecars take precedence over the writable cache. A cache is accepted
only when its format/builder revision, BSP byte size, and BSP CRC match the
active map. Missing, stale, or older-format files are regenerated
automatically. If the BSP is malformed or the bounded decomposition reaches a
safety limit, only then does Jolt physbox creation use its existing GoldSrc
fallback.

The client performs the same build when it needs continuous SAT prediction and
no valid sidecar/cache is present. Multiplayer clients do not depend on
receiving a server's private cache file; each side derives the same collision
asset from its local BSP.

## Optional offline baker

The baker remains useful for map packages and dedicated servers that want to
ship precomputed collision assets. It is not a runtime requirement.

Build from the SDK repository root:

```sh
cmake -S . -B build-jphys-baker -G Ninja \
  -DBUILD_CLIENT=OFF \
  -DBUILD_SERVER=OFF \
  -DBUILD_JPHYS_BAKER=ON

cmake --build build-jphys-baker --target xash_jphys_baker
```

Bake a map:

```sh
build-jphys-baker/utils/jphys_baker/xash_jphys_baker \
  /path/to/valve/maps/c1a0.bsp \
  /path/to/valve/maps/c1a0.jphys
```

The offline tool and both game DLLs call the same implementation in
`common/xash_jphys_builder.cpp`; there is no separate geometry algorithm to
keep synchronized.

## Compatibility and validation

- Input is GoldSrc BSP30 (version 30).
- The little-endian `.jphys` format stores model metadata and convex point/face
  topology, not a Jolt-version-specific cooked binary.
- The header binds the asset to the exact BSP byte size and CRC32.
- The format/builder revision is bumped when the serialized layout or
  decomposition semantics change, forcing old caches to regenerate.
- BSP traversal, intersections, model counts, geometry and output size are
  bounded; the builder aborts instead of emitting partial collision data.

No SDHLT fork is needed. An SDHLT post-compile hook may optionally invoke the
offline baker for map packages, but automatic runtime generation is separate
from the map compiler.
