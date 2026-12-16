# Xash Jolt physbox collision baker

`xash_jphys_baker` is an offline asset-preprocessing tool for `func_physbox`.
It reads a GoldSrc BSP30 map and writes one `maps/<mapname>.jphys` sidecar.
The game DLLs load that prebuilt description at runtime; they do not walk the
BSP tree or perform convex decomposition when a physbox spawns.

## Build the baker

From the SDK repository root:

```sh
cmake -S . -B build-jphys-baker -G Ninja \
  -DBUILD_CLIENT=OFF \
  -DBUILD_SERVER=OFF \
  -DBUILD_JPHYS_BAKER=ON

cmake --build build-jphys-baker --target xash_jphys_baker
```

The executable is at `build-jphys-baker/utils/jphys_baker/xash_jphys_baker`.

## Bake one map

Pass the compiled BSP and an output path. When the second argument is omitted,
the utility replaces `.bsp` with `.jphys`.

```sh
build-jphys-baker/utils/jphys_baker/xash_jphys_baker \
  /path/to/valve/maps/c1a0.bsp \
  /path/to/valve/maps/c1a0.jphys
```

To bake every map in a game directory:

```sh
MAPDIR="/path/to/valve/maps"
BAKER="/path/to/hlsdk-portable/build-jphys-baker/utils/jphys_baker/xash_jphys_baker"

find "$MAPDIR" -maxdepth 1 -type f -name '*.bsp' -print0 |
while IFS= read -r -d '' bsp; do
  "$BAKER" "$bsp" || exit 1
done
```

Keep each `.jphys` beside its matching `.bsp` in the game's `maps` search path.
Ship the sidecars to both the server and clients. A missing or stale sidecar
does not invalidate the map: client prediction falls back to its conservative
AABB path, while the server refuses to create a Jolt dynamic physbox and uses
the entity's existing fallback behavior.

## Compatibility and validation

- Current baker input format is GoldSrc BSP30 (`version 30`).
- The sidecar has a versioned, little-endian format and includes the BSP byte
  size and CRC32. Runtime loading rejects sidecars that do not match the map.
- Each inline model `*N` stores prebuilt convex pieces with vertex and face
  topology. The server builds and caches a Jolt compound shape from those
  pieces. The client uses the same pieces for continuous swept SAT queries.
- Empty/non-solid inline models may have zero convex pieces.
- The baker applies bounded traversal and geometry limits; it aborts rather
  than writing a partial collision asset when a limit or validation fails.

This is an Xash-specific preprocessing pipeline inspired by the compiled
collision-asset architecture used by Source VPhysics. It is **not** a VCollide
file reader or a byte-for-byte reproduction of Source's physics builder.
