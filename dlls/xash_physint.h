/*
 * Xash3D FWGS server physics callback ABI.
 *
 * Keep this table in lockstep with engine/physint.h. SV_PHYSICS_INTERFACE_VERSION
 * is frozen at 6; the callback structure only uses pointer-sized slots except
 * for its leading version integer.
 */
#pragma once

#include "extdll.h"
#include <stdint.h>

#define XASH_SERVER_PHYSICS_INTERFACE_VERSION 6
#define XASH_WORLD_COLLISION_MESH_API_VERSION 1

typedef int (*xash_sv_create_entity_fn)( edict_t *ent, const char *classname );
typedef int (*xash_sv_physics_entity_fn)( edict_t *ent );
typedef void (*xash_physics_callback_fn)( void );

struct xash_trace_s;
struct physent_s;
struct pmtrace_s;
struct playermove_s;

typedef void (*xash_sv_update_player_base_velocity_fn)( edict_t *ent );
typedef void (*xash_pm_player_touch_fn)(
	struct playermove_s *pmove,
	edict_t *client
);

typedef void (*xash_sv_clip_move_entity_fn)(
	edict_t *ent,
	const float *start,
	float *mins,
	float *maxs,
	const float *end,
	struct xash_trace_s *trace
);

typedef void (*xash_sv_clip_pmove_entity_fn)(
	struct physent_s *pe,
	const float *start,
	float *mins,
	float *maxs,
	const float *end,
	struct pmtrace_s *trace
);

struct xash_physics_interface_s
{
	int version;
	xash_sv_create_entity_fn SV_CreateEntity;
	xash_sv_physics_entity_fn SV_PhysicsEntity;
	xash_physics_callback_fn SV_LoadEntities;
	xash_sv_update_player_base_velocity_fn SV_UpdatePlayerBaseVelocity;
	xash_physics_callback_fn SV_AllowSaveGame;
	xash_physics_callback_fn SV_TriggerTouch;
	xash_physics_callback_fn SV_CheckFeatures;
	xash_physics_callback_fn DrawDebugTriangles;
	xash_physics_callback_fn DrawNormalTriangles;
	xash_physics_callback_fn DrawOrthoTriangles;
	xash_sv_clip_move_entity_fn ClipMoveToEntity;
	xash_sv_clip_pmove_entity_fn ClipPMoveToEntity;
	xash_physics_callback_fn SV_EndFrame;
	xash_physics_callback_fn pfnPrepWorldFrame;
	xash_physics_callback_fn pfnCreateEntitiesInRestoreList;
	xash_physics_callback_fn pfnAllocString;
	xash_physics_callback_fn pfnMakeString;
	xash_physics_callback_fn pfnGetString;
	xash_physics_callback_fn pfnRestoreDecal;
	xash_pm_player_touch_fn PM_PlayerTouch;
	xash_physics_callback_fn Mod_ProcessUserData;
	xash_physics_callback_fn SV_HullForBsp;
	xash_physics_callback_fn SV_PlayerThink;
	xash_physics_callback_fn pfnVoiceData;
};

/*
 * server_physics_api_t begins with 21 pointer-sized callbacks/data fields,
 * followed by pfnTrace and pfnTraceNoEnts. The tail mirrors the remaining
 * eight pointer slots and pfnGetNativeObject in engine/physint.h.
 */
typedef void (*xash_server_api_reserved_fn)( void );
typedef void *(*xash_get_native_object_fn)( const char *object );
typedef int (*xash_server_check_lump_fn)( const char *filename, int lump, int *lumpSize );
typedef int (*xash_server_read_lump_fn)( const char *filename, int lump, void **lumpData, int *lumpSize );
typedef int (*xash_server_save_lump_fn)( const char *filename, int lump, void *lumpData, int lumpSize );
typedef int (*xash_server_save_file_fn)( const char *filename, const void *data, int length );

struct xash_trace_plane_s
{
	float normal[3];
	float dist;
};

struct xash_trace_s
{
	int allsolid;
	int startsolid;
	int inopen;
	int inwater;
	float fraction;
	float endpos[3];
	xash_trace_plane_s plane;
	edict_t *ent;
	int hitgroup;
};

typedef xash_trace_s (*xash_trace_fn)(
	const float *start,
	float *mins,
	float *maxs,
	const float *end,
	int traceType,
	edict_t *ignore
);

struct xash_server_physics_api_s
{
	xash_server_api_reserved_fn reserved[21];
	xash_trace_fn pfnTrace;
	xash_trace_fn pfnTraceNoEnts;
	/* Slots 23-24: pfnBoxInPVS and pfnWriteBytes. */
	xash_server_api_reserved_fn reservedBeforeFileIO[2];
	/* Slots 25-28 mirror server_physics_api_t in engine/physint.h. */
	xash_server_check_lump_fn pfnCheckLump;
	xash_server_read_lump_fn pfnReadLump;
	xash_server_save_lump_fn pfnSaveLump;
	xash_server_save_file_fn pfnSaveFile;
	/* Slots 29-30: pfnLoadImagePixels and pfnGetModelName. */
	xash_server_api_reserved_fn reservedAfterFileIO[2];
	xash_get_native_object_fn pfnGetNativeObject;
};

#define XASH_BRUSH_COLLISION_MESH_API_VERSION 1

struct xash_brush_collision_entity_s
{
	int entityIndex;
	int modelIndex;
	float origin[3];
	float angles[3];
};

struct xash_brush_collision_mesh_api_s
{
	int version;
	int (*GetEntityCount)( void );
	int (*GetEntityInfo)( int ordinal, xash_brush_collision_entity_s *info );
	int (*GetMeshInfo)( int modelIndex, uint32_t *vertexCount, uint32_t *indexCount );
	int (*GetMeshData)(
		int modelIndex,
		float *vertices,
		uint32_t vertexCapacity,
		uint32_t *indices,
		uint32_t indexCapacity
	);
};



struct xash_world_collision_mesh_api_s
{
	int version;
	int (*GetMeshInfo)( uint32_t *vertexCount, uint32_t *indexCount );
	int (*GetMeshData)(
		float *vertices,
		uint32_t vertexCapacity,
		uint32_t *indices,
		uint32_t indexCapacity
	);
};

#if defined(__cplusplus)
static_assert(
	offsetof( xash_server_physics_api_s, pfnTrace ) == sizeof(void *) * 21,
	"Xash server physics API trace callback offset mismatch"
);
static_assert(
	offsetof( xash_server_physics_api_s, pfnTraceNoEnts ) == sizeof(void *) * 22,
	"Xash server physics API trace-no-entities callback offset mismatch"
);
static_assert(
	offsetof( xash_server_physics_api_s, pfnSaveFile ) == sizeof(void *) * 28,
	"Xash server physics API save-file callback offset mismatch"
);
static_assert(
	offsetof( xash_server_physics_api_s, pfnGetNativeObject ) == sizeof(void *) * 31,
	"Xash server physics API native-object callback offset mismatch"
);
#endif

typedef xash_trace_s xash_trace_t;

int JPhys_CreateDynamicProp(
	edict_t *ent,
	float mass,
	float density,
	float friction,
	float restitution,
	float linearDamping,
	float angularDamping
);
/* Map-authored constraint description passed from hl.so to the Jolt module.
 * The numeric kind values intentionally match ConstraintKind in the module.
 */
enum
{
	XASH_JPHYS_CONSTRAINT_FIXED = 0,
	XASH_JPHYS_CONSTRAINT_POINT = 1,
	XASH_JPHYS_CONSTRAINT_HINGE = 2,
	XASH_JPHYS_CONSTRAINT_SLIDER = 3,
	XASH_JPHYS_CONSTRAINT_DISTANCE = 4,
	XASH_JPHYS_CONSTRAINT_PULLEY = 5,
	XASH_JPHYS_CONSTRAINT_SIXDOF = 6
};

enum
{
	XASH_JPHYS_CONSTRAINT_AUTODETECT_POINT = 1,
	XASH_JPHYS_CONSTRAINT_DISABLE_COLLISION = 2,
	XASH_JPHYS_CONSTRAINT_ENABLED = 4,
	XASH_JPHYS_CONSTRAINT_FREE_TRANSLATION = 8,
	XASH_JPHYS_CONSTRAINT_RIGID = 16
};

typedef struct xash_jphys_constraint_params_s
{
	int kind;
	unsigned int flags;
	float point1[3];
	float point2[3];
	float fixedPoint1[3];
	float fixedPoint2[3];
	float axisX1[3];
	float axisY1[3];
	float axisX2[3];
	float axisY2[3];
	float rotationMin[3];
	float rotationMax[3];
	float rotationFriction[3];
	float limitMin;
	float limitMax;
	float minDistance;
	float maxDistance;
	float friction;
	float ratio;
	float breakForce;
	float breakTorque;
	int velocitySteps;
	int positionSteps;
} xash_jphys_constraint_params_t;

int JPhys_CreateConstraint(
	edict_t *constraintEntity,
	edict_t *firstEntity,
	edict_t *secondEntity,
	const xash_jphys_constraint_params_t *params,
	int firstAttachment,
	int secondAttachment,
	const char *firstBoneName,
	const char *secondBoneName );
int JPhys_SetConstraintEnabled( edict_t *constraintEntity, int enabled );
int JPhys_IsConstraintAlive( edict_t *constraintEntity );
int JPhys_IsConstraintBroken( edict_t *constraintEntity );
void JPhys_DestroyConstraint( edict_t *constraintEntity );

int JPhys_CreateFixedConstraint(
	edict_t *constraintEntity,
	edict_t *firstEntity,
	edict_t *secondEntity );
int JPhys_SetFixedConstraintEnabled( edict_t *constraintEntity, int enabled );
void JPhys_DestroyFixedConstraint( edict_t *constraintEntity );
int JPhys_ApplyImpulseToDynamicProp(
	edict_t *targetEntity,
	const float *impactPosition,
	const float *impulse
);
int JPhys_ToggleGrabDynamicProp( edict_t *targetEntity, edict_t *player );
int JPhys_HandlePlayerUse( edict_t *player );
int JPhys_HandlePlayerGrabInput(
	edict_t *player,
	int pressedButtons,
	int currentButtons
);
int JPhys_GetInterface( int version, void *serverAPI, void *callbacks );
int NPCPhysics_HasRagdollDefinition( edict_t *ent );
int NPCPhysics_TryCreateRagdoll( edict_t *ent );
int NPCPhysics_RestorePersistentRagdoll( edict_t *ent );
void NPCPhysics_SaveRagdollState( edict_t *ent );
int NPCPhysics_IsRagdollEntity( edict_t *ent );
int NPCPhysics_ApplyPushableRagdollPush( edict_t *pushable, const float *velocity );
int NPCPhysics_ApplyBlastImpulse(
	edict_t *targetEntity,
	const float *origin,
	const float *targetPoint,
	float radius,
	float blastDamage
);
int NPCPhysics_TraceAndApplyImpact(
	const float *start,
	const float *end,
	float maxFraction,
	float impulseMagnitude,
	float *hitFraction,
	float *hitPosition,
	edict_t **hitEntity,
	edict_t *ignoredEntity = NULL
);
int NPCPhysics_TraceRagdollImpact(
	const float *start,
	const float *end,
	float maxFraction,
	float *hitFraction,
	float *hitPosition,
	edict_t **hitEntity,
	edict_t *ignoredEntity = NULL
);
int NPCPhysics_TraceTargetAndApplyImpact(
	edict_t *targetEntity,
	const float *start,
	const float *end,
	float maxFraction,
	float impulseMagnitude
);
int NPCPhysics_TriggerHornetProjectileImpact(
	edict_t *projectile,
	edict_t *target,
	const float *start,
	const float *end,
	float maxFraction
);
int NPCPhysics_SendRagdollImpactMark(
	edict_t *targetEntity,
	const float *start,
	const float *end,
	float maxFraction
);
int NPCPhysics_IsExplosiveProjectile( edict_t *projectile );
int NPCPhysics_TriggerExplosiveProjectileImpact(
	edict_t *projectile,
	edict_t *target,
	const float *start,
	const float *end,
	float hitFraction,
	const float *hitPosition
);
// Source SDK ammo-force conversion: grains + ft/s -> kg*inch/s.
float NPCPhysics_CalculateSourceBulletImpulse( float grains, float feetPerSecond );
int NPCPhysics_ApplyImpactImpulseToRagdoll(
	edict_t *targetEntity,
	const float *impactPosition,
	const float *direction,
	float impulseMagnitude,
	const char *impactName
);
int NPCPhysics_ApplyBulletImpulseToRagdoll(
	edict_t *targetEntity,
	const float *impactPosition,
	const float *direction,
	float impulseMagnitude
);
void JPhys_ResetMap( void );
void JPhys_Shutdown( void );
