# Native MP5 overheating

This implementation adds overheating only to the MP5's primary firearm.

## Runtime model

- Heat is stored per MP5 instance on `CBasePlayerWeapon`, clamped to 0–100.
- The profile is a compile-time entry keyed only to the stock `WEAPON_MP5` ID.
- Each successful MP5 primary shot adds 7 heat.
- The MP5 cools at 20 heat units per second.
- At 100 heat, MP5 primary fire is locked out. It resumes when heat cools to 30.
- The MP5's secondary teleport-grenade launch does not add heat and remains unchanged.
- Heat, last-update time, and lockout state are saved/restored.
- Client prediction and server-authoritative weapon-data synchronization carry the MP5 heat state.
- The active first-person MP5 viewmodel receives normalized heat and restart threshold using the `HT` marker in `curstate.iuser1/fuser1/fuser2`, matching the independent Xash renderer overlay.

## Scope

No other weapon has a heat profile or a firing hook. Glock, Python, shotgun, Gauss, Egon, and Hornetgun use their original firing code without overheating. There are no `WeaponDefinition`, registry, JSON weapon profile, schema, package loader, or framework test-pistol dependencies.

## Validation status

The implementation is based on the clean SDK master baseline. Compilation, save/restore, prediction with `cl_lw 1` and `cl_lw 0`, and in-game renderer testing remain required.
