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
