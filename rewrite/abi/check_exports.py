#!/usr/bin/env python3
"""Check exported GoldSrc/Xash3D module entry points without loading the DLL."""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

SERVER_REQUIRED = {
    "GiveFnptrsToDll",
    "GetEntityAPI2",
}

SERVER_OPTIONAL = {
    "GetEntityAPI",
    "Server_GetPhysicsInterface",
}

CLIENT_REQUIRED = {
    "Initialize",
    "HUD_VidInit",
    "HUD_Init",
    "HUD_Redraw",
    "HUD_UpdateClientData",
    "HUD_Reset",
    "HUD_PlayerMove",
    "HUD_PlayerMoveInit",
    "HUD_PlayerMoveTexture",
    "HUD_ConnectionlessPacket",
    "HUD_GetHullBounds",
    "HUD_Frame",
    "HUD_VoiceStatus",
    "HUD_DirectorMessage",
    "HUD_GetRenderInterface",
}

CLIENT_OPTIONAL = {
    "HUD_MobilityInterface",
}


def read_exports(library: Path) -> set[str]:
    if not library.is_file():
        raise FileNotFoundError(f"module does not exist: {library}")

    result = subprocess.run(
        ["nm", "-D", "--defined-only", str(library)],
        check=False,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        detail = result.stderr.strip() or result.stdout.strip()
        raise RuntimeError(f"nm failed for {library}: {detail}")

    symbols: set[str] = set()
    for line in result.stdout.splitlines():
        fields = line.split()
        if not fields:
            continue
        symbol = fields[-1].split("@", 1)[0]
        if symbol.startswith("_") and not symbol.startswith("__"):
            symbol = symbol[1:]
        symbols.add(symbol)
    return symbols


def check_module(label: str, path: Path, required: set[str],
                 optional: set[str] | None = None) -> bool:
    optional = optional or set()
    print(f"\n[{label}] {path}")

    try:
        symbols = read_exports(path)
    except (FileNotFoundError, RuntimeError) as exc:
        print(f"ERROR: {exc}")
        return False

    missing = sorted(required - symbols)
    missing_optional = sorted(optional - symbols)
    present = sorted(required & symbols)

    print(f"Required exports present: {len(present)}/{len(required)}")
    for name in present:
        print(f"  OK       {name}")
    for name in missing:
        print(f"  MISSING  {name}")
    for name in missing_optional:
        print(f"  OPTIONAL {name} (not exported)")

    return not missing


def main() -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Inspect exported symbols in a GoldSrc/Xash3D server or client "
            "module. This checks names only; it does not validate ABI layouts "
            "or function signatures."
        )
    )
    parser.add_argument("--server", type=Path, help="server game module (.so)")
    parser.add_argument("--client", type=Path, help="client game module (.so)")
    args = parser.parse_args()

    if not args.server and not args.client:
        parser.error("provide --server, --client, or both")

    ok = True
    if args.server:
        ok = check_module(
            "SERVER", args.server, SERVER_REQUIRED, SERVER_OPTIONAL
        ) and ok
    if args.client:
        ok = check_module(
            "CLIENT", args.client, CLIENT_REQUIRED, CLIENT_OPTIONAL
        ) and ok

    if ok:
        print("\nExport-name check passed. This is not proof of ABI compatibility.")
        return 0

    print("\nExport-name check failed.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
