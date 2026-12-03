# ABI validation plan

The first validation pass is intentionally observational. It does not patch, load, or overwrite the currently installed modules.

## Pass A — module exports

Use `check_exports.py` on the existing built DLLs to record the exported entry points. Run it against both the old SDK and, later, the replacement modules.

Example using the project's deployment layout:

```bash
python3 rewrite/abi/check_exports.py \
  --server "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/dlls/hl.so" \
  --client "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/cl_dlls/client.so"
```

The script checks symbol presence only. It does not prove that a function has the correct signature or that callback tables have the correct layout.

## Pass B — layout and call verification

Before writing ABI structures, produce a versioned layout specification for the selected engine revision. Verification must cover:

- Target architecture, pointer width, integer widths, alignment and calling conventions.
- Sizes, alignments and important offsets of each structure that crosses the module boundary.
- Every callback slot's order and signature in each function table.
- Exported symbol names and module initialization order.
- Engine-owned entity lifetime and private-data ownership.
- The Xash-specific extensions actually used by the project.

Any layout result must be captured as a checked-in test fixture generated from an independently specified ABI description. It must not depend on including the legacy Valve-restricted headers in the replacement build.

## Pass C — isolated load test

Build a separate replacement server module and client module. Do not change the existing `server` or `client` targets.

Load the new modules only in a disposable copy of the game install. Verify startup, map load, entity dispatch and clean shutdown before migrating gameplay. A failed test must leave the currently working game install untouched.

## Pass D — behavioural regression

Migrate one small entity family at a time and compare old/new behaviour on the same maps. Record expected behaviour before changing implementation. Existing project-specific effects are regression requirements, not optional cleanup.


## Pass A.1 — compile-only i386 layout probe

A standalone CMake project now exists under `rewrite/`. It does not link to the legacy SDK, does not use Valve-restricted headers, and does not modify the active game modules.

Configure it explicitly for i386 and build outside the worktree:

```bash
cmake -S rewrite -B /tmp/hlsdk-rewrite-abi-i386 \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS=-m32

cmake --build /tmp/hlsdk-rewrite-abi-i386 --verbose
```

The target contains compile-time checks for 32-bit pointers, the 159-slot Xash3D engine-function table, the 50-slot server callback table, the 5-slot new-server callback table, and the two final engine-function slot offsets.

A successful build validates those compile-time assumptions only. It does not load a module, call the engine, prove every callback signature, or validate the full entity/global/network structure layouts.

Before running the compile-only probe, record the architecture of the installed reference modules:

```bash
file \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/dlls/hl.so" \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/cl_dlls/client.so"

readelf -h \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/dlls/hl.so" \
  | grep -E 'Class:|Machine:'

readelf -h \
  "/media/lucasg/wii_gamecube hdd/HALF-LIFE PROJECT/xash3d-fwgs-linux-i386/valve/cl_dlls/client.so" \
  | grep -E 'Class:|Machine:'
```


## Pass A.2 — isolated server entry-point smoke test

The rewrite tree contains an ABI-only shared module and a small dynamic-loader host:

- `abi/server_entrypoints.cpp` exports `GiveFnptrsToDll`, `GetEntityAPI`, and `GetEntityAPI2`.
- `abi/loader_smoke_test.cpp` opens that test module with `dlopen`, resolves the three names, tests version-140 negotiation, and checks that all 50 callback slots are initialized.
- The module deliberately returns an all-null callback table. It contains no gameplay and is **not a functioning game DLL**.

Build and run it in the isolated build directory:

```bash
cmake -S rewrite -B /tmp/hlsdk-rewrite-abi-i386 \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS=-m32

cmake --build /tmp/hlsdk-rewrite-abi-i386 --verbose

ctest --test-dir /tmp/hlsdk-rewrite-abi-i386 --output-on-failure
```

Expected test name: `hlsdk_rewrite_server_module_entrypoints`.

Do not copy `hlsdk_server_abi_probe.so` into the active game directory or rename it to `hl.so`. Its only purpose is to exercise the exported entry points and version negotiation in a local test process.

A passing test still does not prove the engine callback function signatures, the 159 individual engine-function types, or in-engine entity lifecycle behaviour. Those are later validation phases.
