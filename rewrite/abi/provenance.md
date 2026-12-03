# ABI declaration provenance

## Xash3D engine callback name/index manifest

File: xash_engine_slots_e4c85f3.hpp

The slot names and their zero-based ordering were recorded from the public API layout in:

- Repository: loonylynn/xash3d-fwgs
- Branch at audit: feature/shallow-water-ripples-step1
- Commit: e4c85f34cbfabaecefe7b8564015621b4decd001
- Reference location: engine/eiface.h, the enginefuncs_t field sequence

The reference header carries a Valve restrictive-use notice. The rewrite file is a newly authored numeric/name manifest: it contains only callback identifiers and their observed positions. It does not include the reference header, reproduce callback prototypes, comments, structure definitions, inline code, or implementation.

This provenance record is a technical source record, not legal advice or a conclusion that any particular reuse is permitted. Keep the manifest isolated from copied source. Every future ABI type declaration and implementation must have its own provenance record and review.

## Scope and limitations

- Indices are zero-based.
- The manifest is pinned to the commit above; it is not a promise of compatibility with another Xash3D revision.
- It records names and order only. It does not validate parameter types, return types, calling conventions, pointed-to structures, ownership rules, or runtime semantics.
- The current i386 layout probe validates the table's 159 pointer slots and the two critical tail offsets. It does not validate each callback's callable type.
- CheckParm is slot 157 and PEntityOfEntIndexAllEntities is slot 158 in this pinned revision.
