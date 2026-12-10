# Native weapon overheating

This implementation is independent of the experimental weapon-definition framework.

## Runtime model

- Heat is stored per weapon instance on `CBasePlayerWeapon`, clamped to 0–100.
- Profiles are a compile-time table keyed by stock GoldSrc weapon IDs in `dlls/weapons.cpp`.
- Successful shots add heat in native firing paths. The Egon accumulates heat per second while its beam is active.
- Weapons cool using elapsed game time; holstered weapons accrue cooling and are updated when selected again.
- At 100 heat, primary and secondary fire are locked out. Firing resumes at the profile's restart threshold; reloading and passive cooling remain available.
- Heat, last-update time, and lockout state are saved/restored.
- Client prediction uses existing weapon-data fields. Only configured weapons repurpose `fuser2/iuser4`; other weapons retain their existing meanings.
- The active viewmodel receives normalized heat and restart threshold using the `HT` marker in `curstate.iuser1/fuser1/fuser2`, matching the separate Xash renderer overlay.

## Native profiles

| Weapon | Heat per shot | Heat per second | Cooling per second | Resume heat |
|---|---:|---:|---:|---:|
| Glock | 8 | — | 20 | 30 |
| Python | 28 | — | 12 | 30 |
| MP5 primary | 7 | — | 20 | 30 |
| Shotgun primary | 28 | — | 10 | 30 |
| Gauss | 16 | — | 20 | 30 |
| Egon | — | 42 | 18 | 30 |
| Hornetgun | 18 | — | 10 | 30 |

Shotgun secondary fire adds twice its per-shot value. Gauss secondary heat scales with charge.

## Scope

No `WeaponDefinition`, registry, JSON weapon profile, schema, package loader, or framework test pistol is used.

## Validation status

The implementation is authored against the clean SDK master baseline. Compilation, save/restore, prediction with `cl_lw 1` and `cl_lw 0`, and in-game renderer testing remain required.
