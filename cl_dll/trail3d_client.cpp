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
static TRAIL3D *s_meleeTrail;
#define TRAIL3D_MAX_CAPTURE_BONES 128

static bool s_meleeCaptureActive;
static bool s_meleeCaptureLogged;
static bool s_meleeHasLastPose;
static bool s_meleePoseMoved;
static float s_meleeLastBase[3];
static float s_meleeLastTip[3];
static float s_meleeLastBoneTransforms[TRAIL3D_MAX_CAPTURE_BONES][3][4];
static int s_meleeLastBoneCount;
static int s_meleeSampleCount;
static int s_meleeMovingBoneSamples;
static int s_meleeSequence = -1;
static int s_meleeExpectedSequence = -1;
static bool s_meleeSequenceStarted;
static int s_meleeModelIndex;
static int s_meleeLastFrame = -1;
static float s_meleeStartTime;
static float s_meleeStopTime;

static TRAIL3D *Trail3D_CreateMeleeSweep( void );
static bool Trail3D_EmitProceduralMeleeSlash( void );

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

static bool Trail3D_MeleeApiAvailable( void )
{
	// The appended EFX function pointer is the capability check. Do not query
	// RenderGetParm(41): stock Xash renderers do not define that parameter and
	// return zero for unknown values, which would reject every melee sweep.
	if( !Trail3D_ApiAvailable() )
		return false;

	return gEngfuncs.pEfxAPI->R_Trail3DAddSegment != NULL;
}

static void Trail3D_StopMeleeCapture( void )
{
	if( s_meleeTrail && Trail3D_MeleeApiAvailable() )
		gEngfuncs.pEfxAPI->R_Trail3DSetEmitting( s_meleeTrail, 0 );

	s_meleeTrail = NULL;
	s_meleeCaptureActive = false;
	s_meleeCaptureLogged = false;
	s_meleeHasLastPose = false;
	s_meleePoseMoved = false;
	memset( s_meleeLastBase, 0, sizeof( s_meleeLastBase ) );
	memset( s_meleeLastTip, 0, sizeof( s_meleeLastTip ) );
	memset( s_meleeLastBoneTransforms, 0, sizeof( s_meleeLastBoneTransforms ) );
	s_meleeLastBoneCount = 0;
	s_meleeSampleCount = 0;
	s_meleeMovingBoneSamples = 0;
	s_meleeSequence = -1;
	s_meleeExpectedSequence = -1;
	s_meleeSequenceStarted = false;
	s_meleeModelIndex = 0;
	s_meleeLastFrame = -1;
}

static int Trail3D_GetSpriteIndex( void )
{
	if( !Trail3D_ApiAvailable() )
		return 0;

	if( s_trail3dSpriteIndex <= 0 &&
		gEngfuncs.pEventAPI->EV_FindModelIndex )
	{
		s_trail3dSpriteIndex =
			gEngfuncs.pEventAPI->EV_FindModelIndex( "sprites/laserbeam.spr" );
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
	const float *forward, const float *right, float *muzzle )
{
	// Match EV_HLDM_CheckTracer exactly. Its muzzle offset is calculated from
	// the firing event's source and axes, not the viewmodel's last rendered
	// attachment pose. The latter can lag behind during continuous movement.
	if( shooterIndex >= 1 && gEngfuncs.GetMaxClients &&
		shooterIndex <= gEngfuncs.GetMaxClients() )
	{
		for( int axis = 0; axis < 3; ++axis )
			muzzle[axis] = gunPosition[axis] + forward[axis] * 16.0f +
				right[axis] * 2.0f;

		// GoldSrc uses a world-Z offset here, not -view-up * 4.
		muzzle[2] -= 4.0f;
	}
	else
	{
		// Monster tracers start directly at the event source.
		for( int axis = 0; axis < 3; ++axis )
			muzzle[axis] = gunPosition[axis];
	}
}


static void Trail3D_ConfigureBulletRibbon( TRAIL3D *trail )
{
	static const trail3d_curve_key_t widthKeys[] =
	{
		{ 0.00f, 1.00f },
		{ 0.72f, 0.82f },
		{ 0.90f, 0.30f },
		{ 1.00f, 0.00f }
	};
	static const trail3d_color_key_t colorKeys[] =
	{
		// 0 is the moving head; 1 is the oldest point at the ribbon tail.
		// Fade both width and opacity to zero to avoid a hard cut/seam.
		{ 0.00f, { 1.00f, 0.98f, 0.91f, 1.00f } },
		{ 0.22f, { 1.00f, 0.88f, 0.66f, 0.98f } },
		{ 0.62f, { 1.00f, 0.58f, 0.27f, 0.72f } },
		{ 0.90f, { 1.00f, 0.30f, 0.08f, 0.18f } },
		{ 1.00f, { 1.00f, 0.30f, 0.08f, 0.00f } }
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

	Trail3D_GetBulletMuzzle( shooterIndex, gunPosition, forward, right, muzzle );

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
	// White-hot near the moving head, amber/orange toward the fading tail.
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


	// A crowbar attack is driven exclusively by captured, skinned Studio mesh
	// samples. Never substitute the synthetic test arc for a live attack.
	if( s_meleeCaptureActive &&
		( CVAR_GET_FLOAT( "cl_trail3d_melee" ) < 0.5f ||
			currentTime > s_meleeStopTime ) )
	{
		if( currentTime > s_meleeStopTime &&
			CVAR_GET_FLOAT( "cl_trail3d_melee" ) >= 0.5f )
		{
			if( s_meleeSampleCount == 0 )
				gEngfuncs.Con_Printf(
					"[Trail3D] No Studio samples received for crowbar model %d / requested sequence %d.\n",
					s_meleeModelIndex, s_meleeExpectedSequence );
			else
				gEngfuncs.Con_Printf(
					"[Trail3D] Crowbar sweep captured %d mesh sections from sequence %d; %d bone-motion samples.\n",
					s_meleeSampleCount, s_meleeSequence, s_meleeMovingBoneSamples );
		}
		Trail3D_StopMeleeCapture();
	}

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

static TRAIL3D *Trail3D_CreateMeleeSweep( void )
{
	static const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	static const trail3d_color_key_t fadeKeys[3] =
	{
		{ 0.00f, { 1.00f, 1.00f, 1.00f, 1.00f } },
		{ 0.48f, { 1.00f, 1.00f, 1.00f, 0.58f } },
		{ 1.00f, { 1.00f, 1.00f, 1.00f, 0.00f } }
	};
	trail3d_params_t params;
	TRAIL3D *trail;
	float lifetime = CVAR_GET_FLOAT( "cl_trail3d_melee_lifetime" );
	float minimumSection = CVAR_GET_FLOAT( "cl_trail3d_melee_min_section" );

	if( !Trail3D_MeleeApiAvailable() )
		return NULL;

	if( lifetime < 0.08f ) lifetime = 0.08f;
	if( lifetime > 0.65f ) lifetime = 0.65f;
	if( minimumSection < 0.01f ) minimumSection = 0.01f;
	if( minimumSection > 4.0f ) minimumSection = 4.0f;

	memset( &params, 0, sizeof( params ) );
	// A blade sweep is pure vertex geometry; it has no sprite/model material.
	params.modelIndex = 0;
	params.flags = TRAIL3D_F_ADDITIVE | TRAIL3D_F_BLADE_SWEEP;
	params.width = 1.0f;
	params.lifetime = lifetime;
	params.min_section_length = minimumSection;
	for( int i = 0; i < 4; ++i )
		params.color[i] = white[i];

	trail = gEngfuncs.pEfxAPI->R_Trail3DCreate( &params );
	if( !trail )
	{
		gEngfuncs.Con_Printf( "[Trail3D] Could not allocate a procedural melee sweep.\n" );
		return NULL;
	}

	if( gEngfuncs.pEfxAPI->R_Trail3DSetColorGradient )
		gEngfuncs.pEfxAPI->R_Trail3DSetColorGradient(
			trail, fadeKeys, sizeof( fadeKeys ) / sizeof( fadeKeys[0] ) );

	return trail;
}

bool Trail3D_CrowbarCapturePending( void )
{
	return s_meleeCaptureActive && CVAR_GET_FLOAT( "cl_trail3d_melee" ) >= 0.5f;
}


int Trail3D_CrowbarCaptureModelIndex( void )
{
	return s_meleeCaptureActive ? s_meleeModelIndex : 0;
}

void Trail3D_CaptureCrowbarPose(
	const float *base,
	const float *tip,
	int sequence,
	float sequenceDuration,
	int renderFrame,
	int modelIndex,
	int boneCount,
	const float *boneTransforms )
{
	float currentTime;

	if( !base || !tip || !boneTransforms ||
		boneCount <= 0 || boneCount > TRAIL3D_MAX_CAPTURE_BONES ||
		!Trail3D_CrowbarCapturePending() ||
		!Trail3D_MeleeApiAvailable() )
		return;

	currentTime = gEngfuncs.GetClientTime ?
		gEngfuncs.GetClientTime() : s_meleeStartTime;
	if( currentTime > s_meleeStopTime )
		return;

	/*
	 * The event's requested sequence is authoritative. GetViewModel() can
	 * still expose the previous frame's sequence immediately after
	 * EV_WeaponAnimation(), so wait until Studio actually builds the requested
	 * animation before starting the sweep.
	 */
	if( !s_meleeSequenceStarted )
	{
		if( s_meleeExpectedSequence >= 0 &&
			sequence != s_meleeExpectedSequence )
			return;

		if( s_meleeExpectedSequence < 0 )
			s_meleeExpectedSequence = sequence;

		if( sequenceDuration != sequenceDuration ||
			sequenceDuration < 0.08f )
			sequenceDuration = 0.60f;
		if( sequenceDuration < 0.12f )
			sequenceDuration = 0.12f;
		if( sequenceDuration > 1.20f )
			sequenceDuration = 1.20f;

		s_meleeSequenceStarted = true;
		s_meleeSequence = sequence;
		s_meleeStopTime = currentTime + sequenceDuration;
		gEngfuncs.Con_Printf(
			"[Trail3D] Studio renderer matched crowbar sequence %d; capture window %.3f seconds.\n",
			sequence, sequenceDuration );
	}
	else if( sequence != s_meleeExpectedSequence )
	{
		// The attack animation ended or the weapon changed sequence. Preserve
		// the already captured sweep and let ClientUpdate finalize its stats.
		s_meleeStopTime = currentTime - 0.001f;
		return;
	}

	// Studio can submit the same model more than once in one video frame.
	if( renderFrame == s_meleeLastFrame )
		return;
	s_meleeLastFrame = renderFrame;

	if( s_meleeHasLastPose )
	{
		float baseDelta[3], tipDelta[3];
		float baseMotion, tipMotion;
		int bone;
		int comparedBones = boneCount < s_meleeLastBoneCount ?
			boneCount : s_meleeLastBoneCount;

		for( int axis = 0; axis < 3; ++axis )
		{
			baseDelta[axis] = base[axis] - s_meleeLastBase[axis];
			tipDelta[axis] = tip[axis] - s_meleeLastTip[axis];
		}

		baseMotion = sqrtf( baseDelta[0] * baseDelta[0] +
			baseDelta[1] * baseDelta[1] + baseDelta[2] * baseDelta[2] );
		tipMotion = sqrtf( tipDelta[0] * tipDelta[0] +
			tipDelta[1] * tipDelta[1] + tipDelta[2] * tipDelta[2] );

		if( baseMotion > 0.10f || tipMotion > 0.10f )
			s_meleePoseMoved = true;

		// Compare every bone matrix, not only the root or a guessed bone.
		for( bone = 0; bone < comparedBones; ++bone )
		{
			float maximumDelta = 0.0f;
			int row, column;

			for( row = 0; row < 3; ++row )
			{
				for( column = 0; column < 4; ++column )
				{
					float delta = fabsf(
						boneTransforms[bone * 12 + row * 4 + column] -
						s_meleeLastBoneTransforms[bone][row][column] );
					if( delta > maximumDelta )
						maximumDelta = delta;
				}
			}

			if( maximumDelta > 0.01f )
			{
				s_meleePoseMoved = true;
				++s_meleeMovingBoneSamples;
			}
		}
	}

	for( int axis = 0; axis < 3; ++axis )
	{
		s_meleeLastBase[axis] = base[axis];
		s_meleeLastTip[axis] = tip[axis];
	}

	memcpy( s_meleeLastBoneTransforms, boneTransforms,
		(size_t)boneCount * 12 * sizeof( float ) );
	s_meleeLastBoneCount = boneCount;
	s_meleeHasLastPose = true;

	if( !s_meleeTrail )
	{
		s_meleeTrail = Trail3D_CreateMeleeSweep();
		if( !s_meleeTrail )
		{
			Trail3D_StopMeleeCapture();
			return;
		}
	}

	s_meleeSequence = sequence;
	s_meleeModelIndex = modelIndex;
	gEngfuncs.pEfxAPI->R_Trail3DAddSegment( s_meleeTrail, base, tip );
	++s_meleeSampleCount;

	if( !s_meleeCaptureLogged )
	{
		s_meleeCaptureLogged = true;
		gEngfuncs.Con_Printf(
			"[Trail3D] Capturing crowbar model %d, requested/rendered sequence %d: %d bones; mesh blade section (%.1f %.1f %.1f) -> (%.1f %.1f %.1f).\n",
			modelIndex, sequence, boneCount,
			base[0], base[1], base[2], tip[0], tip[1], tip[2] );
	}
}

void Trail3D_StartCrowbarSwing( const float *origin, const float *angles, int expectedSequence )
{
	float currentTime;
	cl_entity_t *viewmodel;

	(void)origin;
	(void)angles;

	if( CVAR_GET_FLOAT( "cl_trail3d_melee" ) < 0.5f )
		return;

	if( !Trail3D_MeleeApiAvailable() )
	{
		gEngfuncs.Con_Printf( "[Trail3D] Melee pose trails require the matching Trail3D engine build.\n" );
		return;
	}

	Trail3D_StopMeleeCapture();
	currentTime = gEngfuncs.GetClientTime ? gEngfuncs.GetClientTime() : 0.0f;
	viewmodel = gEngfuncs.GetViewModel ? gEngfuncs.GetViewModel() : NULL;

	s_meleeCaptureActive = true;
	s_meleeCaptureLogged = false;
	s_meleeHasLastPose = false;
	s_meleePoseMoved = false;
	s_meleeLastBoneCount = 0;
	s_meleeSampleCount = 0;
	s_meleeMovingBoneSamples = 0;
	s_meleeSequence = -1;
	s_meleeExpectedSequence = expectedSequence;
	s_meleeSequenceStarted = false;
	s_meleeLastFrame = -1;
	s_meleeStartTime = currentTime;
	s_meleeStopTime = currentTime + 0.40f;
	s_meleeModelIndex = viewmodel ? viewmodel->curstate.modelindex : 0;

	gEngfuncs.Con_Printf(
		"[Trail3D] Crowbar swing event received; tracking viewmodel model %d / requested sequence %d.\n",
		s_meleeModelIndex, s_meleeExpectedSequence );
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
		gEngfuncs.Con_Printf( "[Trail3D] sprites/laserbeam.spr is not precached.\n" );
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

static bool Trail3D_EmitProceduralMeleeSlash( void )
{
	cl_entity_t *player;
	float angles[3], forward[3], right[3], up[3];
	float viewHeight[3] = { 0.0f, 0.0f, 28.0f };
	float base[3], tip[3];
	const int sections = 24;
	TRAIL3D *trail;

	if( !Trail3D_MeleeApiAvailable() ||
		!gEngfuncs.GetLocalPlayer || !gEngfuncs.GetViewAngles ||
		!gEngfuncs.pfnAngleVectors )
		return false;

	player = gEngfuncs.GetLocalPlayer();
	if( !player )
		return false;

	gEngfuncs.GetViewAngles( angles );
	gEngfuncs.pfnAngleVectors( angles, forward, right, up );
	if( gEngfuncs.pEventAPI && gEngfuncs.pEventAPI->EV_LocalPlayerViewheight )
		gEngfuncs.pEventAPI->EV_LocalPlayerViewheight( viewHeight );

	for( int axis = 0; axis < 3; ++axis )
		base[axis] = player->origin[axis] + viewHeight[axis] +
			forward[axis] * 48.0f + up[axis] * -5.0f + right[axis] * 4.0f;

	trail = Trail3D_CreateMeleeSweep();
	if( !trail )
		return false;

	for( int i = 0; i <= sections; ++i )
	{
		float f = (float)i / (float)sections;
		float angle = -1.15f + 2.30f * f;
		float axisRight = cosf( angle );
		float axisUp = sinf( angle );

		for( int axis = 0; axis < 3; ++axis )
			tip[axis] = base[axis] +
				( right[axis] * axisRight + up[axis] * axisUp ) * 34.0f;

		gEngfuncs.pEfxAPI->R_Trail3DAddSegment( trail, base, tip );
	}

	gEngfuncs.pEfxAPI->R_Trail3DSetEmitting( trail, 0 );
	return true;
}

static void Trail3D_TestSwing_f( void )
{
	if( Trail3D_EmitProceduralMeleeSlash() )
		gEngfuncs.Con_Printf(
			"[Trail3D] Emitted a 24-section procedural white slash.\n" );
	else
		gEngfuncs.Con_Printf(
			"[Trail3D] Procedural slash test could not create a trail.\n" );
}

void Trail3D_ClientInit( void )
{
	CVAR_CREATE( "cl_trail3d_bullets", "0", 0 );
	CVAR_CREATE( "cl_trail3d_melee", "0", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_speed", "1000", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_width", "1.45", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_trail_life", "0.14", 0 );
	CVAR_CREATE( "cl_trail3d_bullet_light_radius", "48", 0 );
	CVAR_CREATE( "cl_trail3d_melee_lifetime", "0.30", 0 );
	CVAR_CREATE( "cl_trail3d_melee_min_section", "0.05", 0 );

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
	s_meleeTrail = NULL;
	s_meleeCaptureActive = false;
	s_meleeCaptureLogged = false;
	s_meleeHasLastPose = false;
	s_meleePoseMoved = false;
	memset( s_meleeLastBase, 0, sizeof( s_meleeLastBase ) );
	memset( s_meleeLastTip, 0, sizeof( s_meleeLastTip ) );
	memset( s_meleeLastBoneTransforms, 0, sizeof( s_meleeLastBoneTransforms ) );
	s_meleeLastBoneCount = 0;
	s_meleeSampleCount = 0;
	s_meleeMovingBoneSamples = 0;
	s_meleeSequence = -1;
	s_meleeExpectedSequence = -1;
	s_meleeSequenceStarted = false;
	s_meleeModelIndex = 0;
	s_meleeLastFrame = -1;
	s_meleeStartTime = s_meleeStopTime = 0.0f;
	memset( s_bulletProjectiles, 0, sizeof( s_bulletProjectiles ) );
	s_trail3dSpriteIndex = 0;
}
