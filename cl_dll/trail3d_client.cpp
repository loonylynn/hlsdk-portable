/*
 * Client-side integration for the Xash3D FWGS Trail3D EFX extension.
 *
 * This file deliberately leaves GoldSrc's BEAM/TEMPENTITY effects alone.
 * Trail3D calls are guarded by Xash-specific interface markers because
 * GoldSrc-compatible engines may expose a shorter EFX function table.
 */

#include "hud.h"
#include "cl_util.h"
#include "trail3d_client.h"

#include "r_efx.h"
#include "event_api.h"
#include "event_args.h"
#include "pm_defs.h"
#include "pmtrace.h"
#include "com_model.h"
#include "xash_render_api.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

extern xash_render_api_v37_t *gXashRenderAPI;

static int s_trail3dSpriteIndex;
static TRAIL3D *s_npcTestTrail;

#define TRAIL3D_MAX_BULLET_PROJECTILES 32

typedef struct trail3d_bullet_projectile_s
{
	TRAIL3D *trail;
	int active;
	int slot;
	float start[3];
	float end[3];
	float direction[3];
	float pathLength;
	float startTime;
	float duration;
} trail3d_bullet_projectile_t;

static trail3d_bullet_projectile_t s_bulletProjectiles[TRAIL3D_MAX_BULLET_PROJECTILES];

static bool Trail3D_ApiAvailable( void )
{
	if( (!gMobileEngfuncs && !gXashRenderAPI) || !gEngfuncs.pEfxAPI || !gEngfuncs.pEventAPI )
		return false;

	return gEngfuncs.pEfxAPI->R_Trail3DCreate &&
		gEngfuncs.pEfxAPI->R_Trail3DAddPoint &&
		gEngfuncs.pEfxAPI->R_Trail3DClear &&
		gEngfuncs.pEfxAPI->R_Trail3DSetEmitting &&
		gEngfuncs.pEfxAPI->R_Trail3DDestroy;
}

static int Trail3D_GetSpriteIndex( void )
{
	if( !Trail3D_ApiAvailable() )
		return 0;

	if( s_trail3dSpriteIndex <= 0 &&
		gEngfuncs.pEventAPI->EV_FindModelIndex )
	{
		s_trail3dSpriteIndex =
			gEngfuncs.pEventAPI->EV_FindModelIndex( "sprites/xbeam1.spr" );
	}

	return s_trail3dSpriteIndex;
}

static TRAIL3D *Trail3D_CreateExplicit( int flags, float width,
	float lifetime, float minSectionLength, float tilingMultiplier,
	const float *color )
{
	trail3d_params_t params;
	memset( &params, 0, sizeof( params ) );

	params.modelIndex = Trail3D_GetSpriteIndex();
	if( params.modelIndex <= 0 )
		return NULL;

	params.flags = flags;
	params.width = width;
	params.lifetime = lifetime;
	params.min_section_length = minSectionLength;
	params.tiling_multiplier = tilingMultiplier;
	for( int i = 0; i < 4; ++i )
		params.color[i] = color[i];

	return gEngfuncs.pEfxAPI->R_Trail3DCreate( &params );
}

static void Trail3D_GetBulletMuzzle( int shooterIndex, const float *gunPosition,
	const float *forward, const float *right, const float *up, float *muzzle )
{
	cl_entity_t *player;
	cl_entity_t *viewmodel;
	float candidateDistanceSq = 0.0f;
	float candidateForwardDistance = 0.0f;

	// Fallback for remote shooters and viewmodels without a usable muzzle
	// attachment. This is the same forward/right/down offset used by the
	// stock GoldSrc tracer origin adjustment.
	for( int axis = 0; axis < 3; ++axis )
		muzzle[axis] = gunPosition[axis] + forward[axis] * 16.0f +
			right[axis] * 2.0f - up[axis] * 4.0f;

	if( !gEngfuncs.GetLocalPlayer || !gEngfuncs.GetViewModel )
		return;

	player = gEngfuncs.GetLocalPlayer();
	if( !player || player->index != shooterIndex )
		return;

	viewmodel = gEngfuncs.GetViewModel();
	if( !viewmodel || !viewmodel->model || viewmodel->model->type != mod_studio )
		return;

	// Viewmodel attachment 0 is the weapon muzzle/flash attachment. Reject
	// uninitialized, non-finite, or implausibly distant coordinates so models
	// without a valid muzzle attachment use the deterministic fallback above.
	for( int axis = 0; axis < 3; ++axis )
	{
		const float value = viewmodel->attachment[0][axis];
		const float delta = value - gunPosition[axis];

		if( value != value || fabsf( value ) > 32768.0f )
			return;

		candidateDistanceSq += delta * delta;
		candidateForwardDistance += delta * forward[axis];
	}

	if( candidateDistanceSq < 4.0f || candidateDistanceSq > 128.0f * 128.0f ||
		candidateForwardDistance < 1.0f || candidateForwardDistance > 96.0f )
		return;

	for( int axis = 0; axis < 3; ++axis )
		muzzle[axis] = viewmodel->attachment[0][axis];
}


static void Trail3D_ConfigureBulletRibbon( TRAIL3D *trail )
{
	static const trail3d_curve_key_t widthKeys[] =
	{
		{ 0.00f, 1.00f },
		{ 0.72f, 0.82f },
		{ 1.00f, 0.28f }
	};
	static const trail3d_color_key_t colorKeys[] =
	{
		// Trail3D's normalized distance is 0 at the newest point/head
		// and 1 at the oldest point/tail.
		{ 0.00f, { 1.00f, 0.98f, 0.91f, 1.00f } },
		{ 0.22f, { 1.00f, 0.88f, 0.66f, 0.98f } },
		{ 0.62f, { 1.00f, 0.58f, 0.27f, 0.86f } },
		{ 1.00f, { 1.00f, 0.30f, 0.08f, 0.16f } }
	};

	if( !trail || !gEngfuncs.pEfxAPI )
		return;

	if( gEngfuncs.pEfxAPI->R_Trail3DSetWidthCurve )
		gEngfuncs.pEfxAPI->R_Trail3DSetWidthCurve(
			trail, widthKeys, sizeof( widthKeys ) / sizeof( widthKeys[0] ) );

	if( gEngfuncs.pEfxAPI->R_Trail3DSetColorGradient )
		gEngfuncs.pEfxAPI->R_Trail3DSetColorGradient(
			trail, colorKeys, sizeof( colorKeys ) / sizeof( colorKeys[0] ) );
}

static void Trail3D_UpdateBlasterLight(
	int slot,
	const float *origin,
	float currentTime )
{
	dlight_t *light;
	float radius;

	if( !gEngfuncs.pEfxAPI || !gEngfuncs.pEfxAPI->CL_AllocDlight )
		return;

	light = gEngfuncs.pEfxAPI->CL_AllocDlight( 0x54520000 + slot );
	if( !light )
		return;

	radius = CVAR_GET_FLOAT( "cl_trail3d_bullet_light_radius" );
	if( radius != radius || radius < 0.0f )
		radius = 48.0f;
	if( radius > 128.0f )
		radius = 128.0f;

	for( int axis = 0; axis < 3; ++axis )
		light->origin[axis] = origin[axis];

	// Deliberately subdued amber light: lower radius and lower RGB intensity
	// than the previous broad, saturated yellow light.
	light->radius = radius;
	light->color.r = 176;
	light->color.g = 76;
	light->color.b = 24;
	light->die = currentTime + 0.025f;
	light->decay = 0.0f;
	light->minlight = 0.0f;
	light->dark = false;
}

static void Trail3D_CreateBulletProjectile( int shooterIndex, const float *gunPosition,
	const float *end, const float *forward, const float *right, const float *up )
{
	trail3d_bullet_projectile_t *projectile = NULL;
	trail3d_params_t params;
	float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	float muzzle[3];
	float delta[3];
	float pathLength;
	float speed;
	float elapsed;
	float currentTime;
	float width;
	float lifetime;
	int slot = -1;
	float oldestTime = 1.0e30f;

	if( !Trail3D_ApiAvailable() || !gunPosition || !end ||
		!forward || !right || !up )
		return;

	Trail3D_GetBulletMuzzle( shooterIndex, gunPosition, forward, right, up, muzzle );

	for( int axis = 0; axis < 3; ++axis )
		delta[axis] = end[axis] - muzzle[axis];

	pathLength = sqrtf( delta[0] * delta[0] +
		delta[1] * delta[1] + delta[2] * delta[2] );
	if( pathLength != pathLength || pathLength < 1.0f || pathLength > 32768.0f )
		return;

	// Visual-only travel. Damage and hit registration remain instantaneous.
	speed = CVAR_GET_FLOAT( "cl_trail3d_bullet_speed" );
	if( speed != speed || speed < 1000.0f )
		speed = 1000.0f;

	elapsed = pathLength / speed;
	if( elapsed < 0.035f ) elapsed = 0.035f;
	if( elapsed > 2.0f ) elapsed = 2.0f;

	for( int i = 0; i < TRAIL3D_MAX_BULLET_PROJECTILES; ++i )
	{
		if( !s_bulletProjectiles[i].active )
		{
			slot = i;
			break;
		}
		if( s_bulletProjectiles[i].startTime < oldestTime )
		{
			oldestTime = s_bulletProjectiles[i].startTime;
			slot = i;
		}
	}

	if( slot < 0 )
		return;

	projectile = &s_bulletProjectiles[slot];
	if( projectile->trail )
		gEngfuncs.pEfxAPI->R_Trail3DSetEmitting( projectile->trail, 0 );
	memset( projectile, 0, sizeof( *projectile ) );

	width = CVAR_GET_FLOAT( "cl_trail3d_bullet_width" );
	if( width != width || width < 0.2f )
		width = 1.45f;
	if( width > 4.0f )
		width = 4.0f;

	lifetime = CVAR_GET_FLOAT( "cl_trail3d_bullet_trail_life" );
	if( lifetime != lifetime || lifetime < 0.04f )
		lifetime = 0.14f;
	if( lifetime > 0.35f )
		lifetime = 0.35f;

	memset( &params, 0, sizeof( params ) );
	params.modelIndex = Trail3D_GetSpriteIndex();
	if( params.modelIndex <= 0 )
		return;

	// A short, camera-facing ribbon like the textured beam strip used by
	// Project Midas: white-hot near the moving head, amber/orange toward tail.
	params.flags = TRAIL3D_F_ADDITIVE | TRAIL3D_F_TILE | TRAIL3D_F_PIN_UV;
	params.width = width;
	params.lifetime = lifetime;
	params.min_section_length = 0.25f;
	params.tiling_multiplier = 0.055f;
	for( int i = 0; i < 4; ++i )
		params.color[i] = color[i];

	projectile->trail = gEngfuncs.pEfxAPI->R_Trail3DCreate( &params );
	if( !projectile->trail )
		return;

	Trail3D_ConfigureBulletRibbon( projectile->trail );

	currentTime = gEngfuncs.GetClientTime ?
		gEngfuncs.GetClientTime() : 0.0f;

	projectile->active = 1;
	projectile->slot = slot;

	for( int axis = 0; axis < 3; ++axis )
	{
		projectile->start[axis] = muzzle[axis];
		projectile->end[axis] = end[axis];
		projectile->direction[axis] = delta[axis] / pathLength;
	}

	projectile->pathLength = pathLength;
	projectile->startTime = currentTime;
	projectile->duration = elapsed;

	// Seed the ribbon at the muzzle; ClientUpdate appends the moving head.
	gEngfuncs.pEfxAPI->R_Trail3DAddPoint( projectile->trail, muzzle, NULL );
}

void Trail3D_AddBulletSegment( int shooterIndex, const float *gunPosition,
	const float *end, const float *forward, const float *right, const float *up )
{
	if( CVAR_GET_FLOAT( "cl_trail3d_bullets" ) < 0.5f )
		return;

	Trail3D_CreateBulletProjectile( shooterIndex, gunPosition, end,
		forward, right, up );
}

void Trail3D_ClientUpdate( float fallbackTime )
{
	float currentTime = gEngfuncs.GetClientTime ?
		gEngfuncs.GetClientTime() : fallbackTime;

	if( !Trail3D_ApiAvailable() )
		return;

	for( int i = 0; i < TRAIL3D_MAX_BULLET_PROJECTILES; ++i )
	{
		trail3d_bullet_projectile_t *projectile = &s_bulletProjectiles[i];
		float progress;
		float travelled;
		float head[3];

		if( !projectile->active || !projectile->trail )
			continue;

		progress = ( currentTime - projectile->startTime ) / projectile->duration;
		if( progress < 0.0f ) progress = 0.0f;
		if( progress > 1.0f ) progress = 1.0f;

		travelled = projectile->pathLength * progress;
		for( int axis = 0; axis < 3; ++axis )
			head[axis] = projectile->start[axis] +
				projectile->direction[axis] * travelled;

		// Keep the full recent path. Engine-side Trail3D lifetime trimming
		// removes the old samples, preserving a smooth moving ribbon.
		gEngfuncs.pEfxAPI->R_Trail3DAddPoint( projectile->trail, head, NULL );
		Trail3D_UpdateBlasterLight( projectile->slot, head, currentTime );

		if( progress >= 1.0f )
		{
			// Stop adding points; the short ribbon then expires naturally.
			gEngfuncs.pEfxAPI->R_Trail3DSetEmitting( projectile->trail, 0 );
			projectile->trail = NULL;
			projectile->active = 0;
		}
	}
}

static void Trail3D_CreateCrowbarArc( const float *origin, const float *angles )
{
	static const float color[4] = { 0.78f, 0.90f, 1.0f, 0.88f };
	float forward[3], right[3], up[3];
	float viewHeight[3] = { 0.0f, 0.0f, 28.0f };
	float base[3];
	TRAIL3D *trail;

	if( !Trail3D_ApiAvailable() || !origin || !angles )
		return;

	if( gEngfuncs.pEventAPI->EV_LocalPlayerViewheight )
		gEngfuncs.pEventAPI->EV_LocalPlayerViewheight( viewHeight );

	gEngfuncs.pfnAngleVectors( angles, forward, right, up );
	for( int i = 0; i < 3; ++i )
		base[i] = origin[i] + viewHeight[i];

	trail = Trail3D_CreateExplicit(
		TRAIL3D_F_ADDITIVE | TRAIL3D_F_TILE | TRAIL3D_F_PIN_UV,
		1.7f, 0.19f, 0.5f, 0.045f, color );
	if( !trail )
		return;

	// A short swept arc approximates the crowbar's striking end. It is a
	// transient client effect; hit detection and damage remain server-owned.
	for( int sample = 0; sample <= 16; ++sample )
	{
		float t = (float)sample / 16.0f;
		float angle = ( t - 0.5f ) * 1.85f;
		float side = sinf( angle ) * 43.0f;
		float depth = 24.0f + cosf( angle ) * 13.0f;
		float height = 8.0f * sinf( angle * 0.75f );
		float point[3];

		for( int axis = 0; axis < 3; ++axis )
			point[axis] = base[axis] + forward[axis] * depth +
				right[axis] * side + up[axis] * height;

		gEngfuncs.pEfxAPI->R_Trail3DAddPoint( trail, point, up );
	}

	gEngfuncs.pEfxAPI->R_Trail3DSetEmitting( trail, 0 );
}

void Trail3D_StartCrowbarSwing( const float *origin, const float *angles )
{
	cl_entity_t *player;
	float currentAngles[3];

	if( CVAR_GET_FLOAT( "cl_trail3d_melee" ) < 0.5f )
		return;

	// The stock crowbar event supplies zero origin/angles. Prefer the actual
	// local player transform rather than placing the arc at world zero.
	player = gEngfuncs.GetLocalPlayer ? gEngfuncs.GetLocalPlayer() : NULL;
	if( player && gEngfuncs.GetViewAngles )
	{
		gEngfuncs.GetViewAngles( currentAngles );
		Trail3D_CreateCrowbarArc( player->origin, currentAngles );
	}
	else
	{
		Trail3D_CreateCrowbarArc( origin, angles );
	}
}

static bool Trail3D_GetAimTrace( pmtrace_t *trace, float *start, float *end )
{
	cl_entity_t *player;
	float angles[3], forward[3], right[3], up[3];
	float viewHeight[3] = { 0.0f, 0.0f, 28.0f };
	const float *playerOrigin;
	const float *traceEnd;

	if( !trace || !start || !end || !gEngfuncs.pEventAPI ||
		!gEngfuncs.GetLocalPlayer || !gEngfuncs.GetViewAngles )
		return false;

	player = gEngfuncs.GetLocalPlayer();
	if( !player )
		return false;

	playerOrigin = player->origin;
	gEngfuncs.GetViewAngles( angles );
	gEngfuncs.pfnAngleVectors( angles, forward, right, up );
	(void)right;
	(void)up;

	if( gEngfuncs.pEventAPI->EV_LocalPlayerViewheight )
		gEngfuncs.pEventAPI->EV_LocalPlayerViewheight( viewHeight );

	for( int i = 0; i < 3; ++i )
		start[i] = playerOrigin[i] + viewHeight[i];
	for( int i = 0; i < 3; ++i )
		end[i] = start[i] + forward[i] * 2048.0f;

	gEngfuncs.pEventAPI->EV_SetUpPlayerPrediction( false, true );
	gEngfuncs.pEventAPI->EV_PushPMStates();
	gEngfuncs.pEventAPI->EV_SetSolidPlayers( player->index - 1 );
	gEngfuncs.pEventAPI->EV_SetTraceHull( 2 );
	gEngfuncs.pEventAPI->EV_PlayerTrace( start, end, PM_NORMAL, -1, trace );
	gEngfuncs.pEventAPI->EV_PopPMStates();

	if( trace->fraction < 1.0f )
	{
		traceEnd = trace->endpos;
		for( int i = 0; i < 3; ++i )
			end[i] = traceEnd[i];
	}

	return true;
}

static void Trail3D_TestNpc_f( void )
{
	pmtrace_t trace;
	float start[3], end[3];
	int attachment = 0;
	int entityIndex;
	cl_entity_t *entity;
	trail3d_params_t params;
	static const float color[4] = { 0.42f, 0.95f, 1.0f, 0.95f };

	if( !Trail3D_ApiAvailable() )
	{
		gEngfuncs.Con_Printf( "[Trail3D] This command requires the Xash3D FWGS Trail3D engine extension.\n" );
		return;
	}

	if( gEngfuncs.Cmd_Argc() > 1 )
		attachment = atoi( gEngfuncs.Cmd_Argv( 1 ) );
	if( attachment < 0 || attachment > 4 )
	{
		gEngfuncs.Con_Printf( "Usage: cl_trail3d_test_npc [attachment 0-4]\n" );
		return;
	}

	if( !Trail3D_GetAimTrace( &trace, start, end ) || trace.fraction >= 1.0f )
	{
		gEngfuncs.Con_Printf( "[Trail3D] Aim at an entity first.\n" );
		return;
	}

	entityIndex = gEngfuncs.pEventAPI->EV_IndexFromTrace( &trace );
	entity = entityIndex > 0 && gEngfuncs.GetEntityByIndex ?
		gEngfuncs.GetEntityByIndex( entityIndex ) : NULL;
	if( !entity || !entity->model )
	{
		gEngfuncs.Con_Printf( "[Trail3D] The trace did not hit a client entity.\n" );
		return;
	}
	if( attachment > 0 && entity->model->type != mod_studio )
	{
		gEngfuncs.Con_Printf( "[Trail3D] Attachments require a Studio-model entity. Try attachment 0.\n" );
		return;
	}

	if( s_npcTestTrail )
	{
		gEngfuncs.pEfxAPI->R_Trail3DDestroy( s_npcTestTrail );
		s_npcTestTrail = NULL;
	}

	memset( &params, 0, sizeof( params ) );
	params.entityIndex = entityIndex;
	params.attachment = attachment;
	params.modelIndex = Trail3D_GetSpriteIndex();
	params.flags = TRAIL3D_F_ADDITIVE | TRAIL3D_F_TILE;
	params.width = 1.8f;
	params.lifetime = 0.16f;
	params.min_section_length = 1.5f;
	params.tiling_multiplier = 0.055f;
	for( int i = 0; i < 4; ++i )
		params.color[i] = color[i];

	if( params.modelIndex <= 0 )
	{
		gEngfuncs.Con_Printf( "[Trail3D] sprites/xbeam1.spr is not precached.\n" );
		return;
	}

	s_npcTestTrail = gEngfuncs.pEfxAPI->R_Trail3DCreate( &params );
	if( !s_npcTestTrail )
	{
		gEngfuncs.Con_Printf( "[Trail3D] Could not allocate a trail (pool may be full).\n" );
		return;
	}

	gEngfuncs.Con_Printf(
		"[Trail3D] Following entity %d, attachment %d. Use cl_trail3d_test_npc_stop to stop.\n",
		entityIndex, attachment );
}

static void Trail3D_TestNpcStop_f( void )
{
	if( s_npcTestTrail && Trail3D_ApiAvailable() )
		gEngfuncs.pEfxAPI->R_Trail3DDestroy( s_npcTestTrail );

	s_npcTestTrail = NULL;
	gEngfuncs.Con_Printf( "[Trail3D] NPC attachment test stopped.\n" );
}

static void Trail3D_TestBullet_f( void )
{
	pmtrace_t trace;
	float start[3], end[3];

	if( !Trail3D_ApiAvailable() )
	{
		gEngfuncs.Con_Printf( "[Trail3D] Trail3D engine extension is unavailable.\n" );
		return;
	}
	if( !Trail3D_GetAimTrace( &trace, start, end ) )
		return;

	cl_entity_t *player;
	float angles[3], forward[3], right[3], up[3];

	player = gEngfuncs.GetLocalPlayer ? gEngfuncs.GetLocalPlayer() : NULL;
	if( !player || !gEngfuncs.GetViewAngles || !gEngfuncs.pfnAngleVectors )
		return;

	gEngfuncs.GetViewAngles( angles );
	gEngfuncs.pfnAngleVectors( angles, forward, right, up );
	Trail3D_CreateBulletProjectile( player->index, start, end,
		forward, right, up );
}

static void Trail3D_TestSwing_f( void )
{
	cl_entity_t *player;
	float angles[3];

	if( !Trail3D_ApiAvailable() || !gEngfuncs.GetLocalPlayer ||
		!gEngfuncs.GetViewAngles )
	{
		gEngfuncs.Con_Printf( "[Trail3D] Trail3D engine extension is unavailable.\n" );
		return;
	}

	player = gEngfuncs.GetLocalPlayer();
	if( !player )
		return;

	gEngfuncs.GetViewAngles( angles );
	Trail3D_CreateCrowbarArc( player->origin, angles );
}

void Trail3D_ClientInit( void )
{
	CVAR_CREATE( "cl_trail3d_bullets", "0", 0 );
	CVAR_CREATE( "cl_trail3d_melee", "0", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_speed", "1000", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_width", "1.45", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_trail_life", "0.14", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_light_radius", "48", 0 );

	gEngfuncs.pfnAddCommand( "cl_trail3d_test_npc", Trail3D_TestNpc_f );
	gEngfuncs.pfnAddCommand( "cl_trail3d_test_npc_stop", Trail3D_TestNpcStop_f );
	gEngfuncs.pfnAddCommand( "cl_trail3d_test_bullet", Trail3D_TestBullet_f );
	gEngfuncs.pfnAddCommand( "cl_trail3d_test_swing", Trail3D_TestSwing_f );
}

void Trail3D_ClientReset( void )
{
	// The engine clears client effects on map/demo resets. Do not destroy
	// handles here: they may already belong to the freshly reset trail pool.
	s_npcTestTrail = NULL;
	memset( s_bulletProjectiles, 0, sizeof( s_bulletProjectiles ) );
	s_trail3dSpriteIndex = 0;
}
