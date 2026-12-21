//========= Copyright (c) 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

// studio_model.cpp
// routines for setting up to draw 3DStudio models

#include "hud.h"
#include "cl_util.h"
#include "const.h"
#include "com_model.h"
#include "studio.h"
#include "entity_state.h"
#include "cl_entity.h"
#include "dlight.h"
#include "triangleapi.h"
#include "byteswap.h"
#include "pm_defs.h"
#include "event_api.h"
#include "xash_render_api.h"

#include <math.h>

#include <stdio.h>
#include <string.h>

#include "studio_util.h"
#include "r_studioint.h"

#include "StudioModelRenderer.h"
#include "GameStudioModelRenderer.h"
#include "trail3d_client.h"
#include "ragdoll.h"

// Global engine <-> studio model rendering code interface
engine_studio_api_t IEngineStudio;

static vec3_t g_BlobShadowStudioOrigin = { 0.0f, 0.0f, 0.0f };
static int g_BlobShadowStudioEntity = -1;

static cvar_t *cl_blobshadows = NULL;
static cvar_t *cl_blobshadows_opacity = NULL;
static cvar_t *cl_ragdoll_bloodmarks = NULL;
static cvar_t *cl_ragdoll_bloodmarks_debug = NULL;
static cvar_t *cl_ragdoll_studio_pose = NULL;
static int g_RagdollDebugLastMarkCount[2048];
static int g_RagdollDebugLastID[2048];
static model_t *cl_blobshadow_sprite = NULL;

// Minimal Xash sprite metadata mirrors. We temporarily substitute the frame's
// texture index so TriAPI can bind our generated alpha-mask texture.
typedef struct xash_mspriteframe_v37_s
{
	int width;
	int height;
	float up, down, left, right;
	int gl_texturenum;
} xash_mspriteframe_v37_t;

typedef struct xash_mspriteframedesc_v37_s
{
	int type;
	xash_mspriteframe_v37_t *frameptr;
} xash_mspriteframedesc_v37_t;

typedef struct xash_msprite_v37_s
{
	short type;
	short texFormat;
	int maxwidth;
	int maxheight;
	int numframes;
	int radius;
	int facecull;
	int synctype;
	xash_mspriteframedesc_v37_t frames[1];
} xash_msprite_v37_t;

/*
====================
StudioGetBlobShadowTexture

Create a small white RGBA texture whose alpha is a radial falloff. glow01.spr
is an additive glow sprite with a black background, so it cannot be used as
an ordinary alpha-blended shadow mask.
====================
*/
static int StudioGetBlobShadowTexture( void )
{
	static const char textureName[] = "cl_blobshadow_radial_v1";
	static byte pixels[64 * 64 * 4];
	static qboolean pixelsBuilt = false;
	int texture;
	int x, y;

	if( !gXashRenderAPI || !gXashRenderAPI->GL_FindTexture ||
		!gXashRenderAPI->GL_CreateTexture )
		return 0;

	// Texture indices belong to the active renderer resource table and can
	// change when a map tears down/reloads resources. Always resolve by name.
	texture = gXashRenderAPI->GL_FindTexture( textureName );
	if( texture > 0 )
		return texture;

	if( !pixelsBuilt )
	{
		for( y = 0; y < 64; y++ )
		{
			for( x = 0; x < 64; x++ )
			{
				float nx = ((float)x + 0.5f - 32.0f) / 32.0f;
				float ny = ((float)y + 0.5f - 32.0f) / 32.0f;
				float radius = sqrtf( nx * nx + ny * ny );
				float fade = 0.0f;
				int alpha;
				int offset = ( y * 64 + x ) * 4;

				if( radius < 1.0f )
				{
					float edge = 1.0f - radius;
					fade = edge * edge * ( 3.0f - 2.0f * edge );
				}

				alpha = (int)( fade * 255.0f + 0.5f );
				pixels[offset + 0] = 255;
				pixels[offset + 1] = 255;
				pixels[offset + 2] = 255;
				pixels[offset + 3] = (byte)alpha;
			}
		}
		pixelsBuilt = true;
	}

	// TF_CLAMP | TF_NOMIPMAP | TF_HAS_ALPHA from Xash render_api.h.
	texture = gXashRenderAPI->GL_CreateTexture(
		textureName, 64, 64, pixels, ( 1 << 11 ) | ( 1 << 12 ) | ( 1 << 16 )
	);

	return texture;
}

/*
====================
StudioBindBlobShadowTexture

TriAPI's SpriteTexture accepts a model rather than a raw GL texture ID.
The studio API's Mod_Extradata is studio-only in Xash, so access the sprite's
generic model cache directly and temporarily replace frame zero's texture.
====================
*/
static qboolean StudioBindBlobShadowTexture( triangleapi_t *tri, int texture )
{
	xash_msprite_v37_t *sprite;
	xash_mspriteframe_v37_t *frame;
	int originalTexture;
	int result;

	if( !tri || !tri->SpriteTexture || !cl_blobshadow_sprite ||
		!cl_blobshadow_sprite->cache.data )
		return false;

	sprite = (xash_msprite_v37_t *)cl_blobshadow_sprite->cache.data;
	if( sprite->numframes < 1 || sprite->frames[0].type != 0 )
		return false;

	frame = sprite->frames[0].frameptr;
	if( !frame )
		return false;

	originalTexture = frame->gl_texturenum;
	frame->gl_texturenum = texture;
	result = tri->SpriteTexture( cl_blobshadow_sprite, 0 );
	frame->gl_texturenum = originalTexture;

	return result ? true : false;
}

/*
====================
StudioPrepareRagdollImpactMarks

The client DLL forwards authoritative Jolt impact data to the engine. The
OpenGL studio renderer performs projection and drawing against its own
currently skinned mesh, so this code never reads MDL vertex arrays.
====================
*/
static void StudioPrepareRagdollImpactMarks( CStudioModelRenderer *renderer )
{
	cl_entity_t *entity = renderer ? renderer->m_pCurrentEntity : NULL;
	if( !entity || entity->index <= 0 )
		return;

	if( !cl_ragdoll_bloodmarks || cl_ragdoll_bloodmarks->value <= 0.0f )
	{
		// Do not clear ordinary studio impacts from living NPCs. This toggle
		// owns only entities with an active client-side ragdoll pose.
		if( Ragdoll_HasFreshPose( entity->index ) &&
			IEngineStudio.StudioClearDecals )
			IEngineStudio.StudioClearDecals( entity->index );
		return;
	}
	if( !IEngineStudio.StudioDecalProject )
		return;

	const int markCount = Ragdoll_GetImpactMarkCount( entity->index );
	for( int markIndex = 0; markIndex < markCount; ++markIndex )
	{
		int ragdollID = 0;
		int boneIndex = -1;
		float rayStart[3];
		float worldPosition[3];
		float sourceRadius = 0.0f;
		int bloodColor = 0;
		int textureIndex = 0;
		if( !Ragdoll_GetImpactMark(
				entity->index, markIndex, &boneIndex,
				rayStart, worldPosition, &sourceRadius, &bloodColor,
				&ragdollID, &textureIndex ) || textureIndex <= 0 )
			continue;

		// Use the same stock decal texture and unit scale as brush impacts.
		// Renderer-owned barycentric fragments keep it attached to the pose.
		const int submitted = IEngineStudio.StudioDecalProject(
			entity->index, rayStart, worldPosition,
			textureIndex, 0, 1.0f );
		if( cl_ragdoll_bloodmarks_debug && cl_ragdoll_bloodmarks_debug->value > 0.0f &&
			gEngfuncs.Con_Printf &&
			( ragdollID != g_RagdollDebugLastID[entity->index] ||
			  markIndex >= g_RagdollDebugLastMarkCount[entity->index] ) )
		{
			gEngfuncs.Con_Printf(
				"[Ragdoll decals] Client submit: ent=%d id=%d bone=%d tex=%d radius=%.2f accepted=%d.\n",
				entity->index, ragdollID, boneIndex, textureIndex, sourceRadius, submitted );
		}
		if( markIndex == markCount - 1 )
		{
			g_RagdollDebugLastID[entity->index] = ragdollID;
			g_RagdollDebugLastMarkCount[entity->index] = markCount;
		}
	}
}

/*
====================
StudioDrawBlobShadow

Adapt Quake III's cg_shadows 1 path:
- trace down 128 units from the entity's feet;
- use FWGS custom trace bounds for the exact 30 x 30 x 2 box sweep;
- use 1 - trace.fraction for mark opacity;
- clip the 48-unit radial mark against nearby BSP faces via Xash RenderAPI.

The radial mark does not need yaw rotation. Point traces are used only
to discover neighboring BSP faces for clipping.
====================
*/
static void StudioDrawBlobShadow( cl_entity_t *entity, const vec3_t modelOrigin )
{
	static const float sampleOffsets[5] = { -24.0f, -15.0f, 0.0f, 15.0f, 24.0f };
	static const float q3TraceMins[3] = { -15.0f, -15.0f, 0.0f };
	static const float q3TraceMaxs[3] = {  15.0f,  15.0f, 2.0f };
	static qboolean warnedTexture = false;

	pmtrace_t trace, bestTrace;
	vec3_t traceStart, traceEnd;
	vec3_t normal, center, shadowOrigin;
	vec3_t surfacePoints[25];
	vec3_t surfaceNormals[25];
	msurface_t *surfaces[25];
	xash_decal_v37_t decal;
	float *verts;
	float alpha, strength, opacity, planeZ, depth, length;
	float gridX, gridY;
	int texture, textureWidth, textureHeight;
	int surfaceCount = 0;
	int numVerts;
	int i, j, k, n;
	triangleapi_t *tri = gEngfuncs.pTriAPI;

	if( !cl_blobshadows || cl_blobshadows->value <= 0.0f )
		return;

	if( !entity || !entity->model || !tri || !gEngfuncs.pEventAPI ||
		!gXashRenderAPI || !gXashRenderAPI->RenderGetParm ||
		!gXashRenderAPI->GL_FindTexture || !gXashRenderAPI->GL_CreateTexture ||
		!gXashRenderAPI->R_DecalSetupVerts )
		return;

	if( entity->index == 0 || ( gEngfuncs.GetViewModel && entity == gEngfuncs.GetViewModel() ))
		return;

	if( entity->curstate.rendermode != kRenderNormal ||
		entity->curstate.renderfx != kRenderFxNone ||
		( entity->curstate.effects & ( EF_NOSHADOW | EF_NODRAW )))
		return;

	if( !gEngfuncs.pEventAPI->EV_SetUpPlayerPrediction ||
		!gEngfuncs.pEventAPI->EV_PushPMStates ||
		!gEngfuncs.pEventAPI->EV_SetTraceHull ||
		!gEngfuncs.pEventAPI->EV_PlayerTrace ||
		!gEngfuncs.pEventAPI->EV_TraceSurface ||
		!gEngfuncs.pEventAPI->EV_PushTraceBounds ||
		!gEngfuncs.pEventAPI->EV_PopTraceBounds ||
		!gEngfuncs.pEventAPI->EV_PopPMStates ||
		!IEngineStudio.Mod_ForName )
		return;

	// Mod_ForName resolves the current model-cache entry. Do not retain a
	// model_t pointer across level changes, when the previous cache can be freed.
	cl_blobshadow_sprite = IEngineStudio.Mod_ForName( "sprites/glow01.spr", false );

	if( !cl_blobshadow_sprite || cl_blobshadow_sprite->type != mod_sprite ||
		!cl_blobshadow_sprite->cache.data || !tri->SpriteTexture )
		return;

	// Build a real alpha-mask texture; the stock glow sprite has a black
	// background and produces opaque black quads with kRenderTransAlpha.
	texture = StudioGetBlobShadowTexture();
	if( texture <= 0 )
	{
		if( !warnedTexture && gEngfuncs.Con_Printf )
		{
			gEngfuncs.Con_Printf( "[Blob shadows] Could not create radial alpha texture\n" );
			warnedTexture = true;
		}
		return;
	}

	textureWidth = (int)gXashRenderAPI->RenderGetParm( XASH_RENDER_PARM_TEX_WIDTH, texture );
	textureHeight = (int)gXashRenderAPI->RenderGetParm( XASH_RENDER_PARM_TEX_HEIGHT, texture );
	if( textureWidth <= 0 || textureHeight <= 0 )
		return;

	memset( &decal, 0, sizeof( decal ));
	decal.texture = (short)texture;
	decal.scale = (float)textureWidth / 48.0f; // 48 world units, matching Q3's radius-24 mark.

	memset( &bestTrace, 0, sizeof( bestTrace ));

	// Use the exact world-space origin saved by StudioSetUpTransform().
	if( modelOrigin )
	{
		VectorCopy( modelOrigin, shadowOrigin );
	}
	else
	{
		VectorCopy( entity->origin, shadowOrigin );
	}

	/*
	 * Match Quake III CG_PlayerShadow exactly: sweep a 30 x 30 x 2 box
	 * down 128 units from the entity origin. FWGS exposes custom trace
	 * bounds, so this no longer needs a point-trace approximation.
	 */
	gEngfuncs.pEventAPI->EV_SetUpPlayerPrediction( false, true );
	gEngfuncs.pEventAPI->EV_PushPMStates();
	gEngfuncs.pEventAPI->EV_SetTraceHull( 2 );
	gEngfuncs.pEventAPI->EV_PushTraceBounds( 2, q3TraceMins, q3TraceMaxs );

	VectorCopy( shadowOrigin, traceStart );
	VectorCopy( shadowOrigin, traceEnd );
	traceEnd[2] -= 128.0f;

	memset( &bestTrace, 0, sizeof( bestTrace ));
	gEngfuncs.pEventAPI->EV_PlayerTrace(
		traceStart, traceEnd, PM_WORLD_ONLY, -1, &bestTrace
	);
	gEngfuncs.pEventAPI->EV_PopTraceBounds();

	if( bestTrace.fraction >= 1.0f || bestTrace.startsolid ||
		bestTrace.allsolid || bestTrace.inwater ||
		bestTrace.plane.normal[2] < 0.5f )
	{
		// If the renderer transform cannot be traced (e.g. interpolation
		// extrapolated beyond the current floor), retry from the network origin.
		VectorCopy( entity->origin, shadowOrigin );
		VectorCopy( shadowOrigin, traceStart );
		VectorCopy( shadowOrigin, traceEnd );
		traceEnd[2] -= 128.0f;

		gEngfuncs.pEventAPI->EV_PushTraceBounds( 2, q3TraceMins, q3TraceMaxs );
		memset( &bestTrace, 0, sizeof( bestTrace ));
		gEngfuncs.pEventAPI->EV_PlayerTrace(
			traceStart, traceEnd, PM_WORLD_ONLY, -1, &bestTrace
		);
		gEngfuncs.pEventAPI->EV_PopTraceBounds();

		if( bestTrace.fraction >= 1.0f || bestTrace.startsolid ||
			bestTrace.allsolid || bestTrace.inwater ||
			bestTrace.plane.normal[2] < 0.5f )
		{
			gEngfuncs.pEventAPI->EV_PopPMStates();
			return;
		}
	}

	/*
	 * Sample the mark footprint with point traces to discover every nearby
	 * BSP face for clipping. The center/radius samples are not used to
	 * calculate the Q3 trace fraction; that now comes from the exact box trace.
	 */
	gEngfuncs.pEventAPI->EV_SetTraceHull( 2 );

	for( i = 0; i < 5; i++ )
	{
		for( j = 0; j < 5; j++ )
		{
			gridX = sampleOffsets[i];
			gridY = sampleOffsets[j];

			traceStart[0] = shadowOrigin[0] + gridX;
			traceStart[1] = shadowOrigin[1] + gridY;
			traceStart[2] = shadowOrigin[2] + 1.0f;

			traceEnd[0] = traceStart[0];
			traceEnd[1] = traceStart[1];
			traceEnd[2] = traceStart[2] - 128.0f;

			memset( &trace, 0, sizeof( trace ));
			gEngfuncs.pEventAPI->EV_PlayerTrace(
				traceStart, traceEnd, PM_WORLD_ONLY, -1, &trace
			);

			if( trace.fraction >= 1.0f || trace.startsolid || trace.allsolid ||
				trace.inwater || trace.plane.normal[2] < 0.5f )
				continue;

			// EV_TraceSurface resolves the actual BSP face for this hit physent.
			if( trace.ent < 0 )
				continue;

			{
				msurface_t *surface = gEngfuncs.pEventAPI->EV_TraceSurface(
					trace.ent, traceStart, traceEnd
				);
				int alreadyAdded = 0;

				if( !surface )
					continue;

				for( k = 0; k < surfaceCount; k++ )
				{
					if( surfaces[k] == surface )
					{
						alreadyAdded = 1;
						break;
					}
				}

				if( alreadyAdded || surfaceCount >= 25 )
					continue;

				surfaces[surfaceCount] = surface;
				VectorCopy( trace.endpos, surfacePoints[surfaceCount] );
				VectorCopy( trace.plane.normal, surfaceNormals[surfaceCount] );

				length = sqrtf( DotProduct( surfaceNormals[surfaceCount], surfaceNormals[surfaceCount] ));
				if( length > 0.001f )
				{
					surfaceNormals[surfaceCount][0] /= length;
					surfaceNormals[surfaceCount][1] /= length;
					surfaceNormals[surfaceCount][2] /= length;
				}

				surfaceCount++;
			}
		}
	}

	gEngfuncs.pEventAPI->EV_PopPMStates();

	if( surfaceCount == 0 )
		return;

	// Q3 cg_shadows 1 uses alpha = 1 - swept-box trace fraction.
	// A modest default boost makes the shadow easier to read in bright rooms.
	alpha = 1.0f - bestTrace.fraction;
	strength = cl_blobshadows->value;
	if( strength > 1.0f ) strength = 1.0f;
	if( strength < 0.0f ) strength = 0.0f;

	opacity = cl_blobshadows_opacity ? cl_blobshadows_opacity->value : 0.53f;
	if( opacity < 0.0f ) opacity = 0.0f;
	if( opacity > 2.0f ) opacity = 2.0f;
	alpha *= strength * opacity;
	if( alpha > 1.0f ) alpha = 1.0f;
	if( alpha <= 0.0f )
		return;

	VectorCopy( bestTrace.plane.normal, normal );
	length = sqrtf( DotProduct( normal, normal ));
	if( length <= 0.001f || normal[2] < 0.5f )
		return;

	normal[0] /= length;
	normal[1] /= length;
	normal[2] /= length;

	// Reconstruct the impact point at the entity center from the hit plane.
	planeZ = ( bestTrace.plane.dist -
		normal[0] * shadowOrigin[0] -
		normal[1] * shadowOrigin[1] ) / normal[2];

	center[0] = shadowOrigin[0] + normal[0];
	center[1] = shadowOrigin[1] + normal[1];
	center[2] = planeZ + normal[2];

	VectorCopy( center, decal.position );

	if( !StudioBindBlobShadowTexture( tri, texture ))
		return;

	tri->CullFace( TRI_NONE );
	tri->RenderMode( kRenderTransAlpha );
	// StudioBindBlobShadowTexture already bound the generated radial mask.
	tri->Color4f( 0.0f, 0.0f, 0.0f, alpha );

	for( n = 0; n < surfaceCount; n++ )
	{
		// Q3's CG_ImpactMark projects fragments 20 units along -normal.
		// Keep faces inside that projection depth and reject floors above it.
		depth =
			( center[0] - surfacePoints[n][0] ) * normal[0] +
			( center[1] - surfacePoints[n][1] ) * normal[1] +
			( center[2] - surfacePoints[n][2] ) * normal[2];

		if( depth < -0.5f || depth > 21.0f )
			continue;

		verts = gXashRenderAPI->R_DecalSetupVerts(
			&decal, surfaces[n], texture, &numVerts
		);
		if( !verts || numVerts < 3 )
			continue;

		tri->Begin( TRI_POLYGON );
		for( k = 0; k < numVerts; k++, verts += 7 )
		{
			vec3_t vertex;

			// Small normal bias prevents depth fighting with the BSP face.
			vertex[0] = verts[0] + surfaceNormals[n][0] * 0.5f;
			vertex[1] = verts[1] + surfaceNormals[n][1] * 0.5f;
			vertex[2] = verts[2] + surfaceNormals[n][2] * 0.5f;

			tri->TexCoord2f( verts[3], verts[4] );
			tri->Vertex3fv( vertex );
		}
		tri->End();
	}

	tri->Color4f( 1.0f, 1.0f, 1.0f, 1.0f );
	tri->RenderMode( kRenderNormal );
	tri->CullFace( TRI_FRONT );
}

/////////////////////
// Implementation of CStudioModelRenderer.h
#define LEGS_BONES_COUNT	8

// enumerate all the bones that used for gait animation
const char *legs_bones[] =
{
	"Bip01",
	"Bip01 Pelvis",
	"Bip01 L Leg",
	"Bip01 L Leg1",
	"Bip01 L Foot",
	"Bip01 R Leg",
	"Bip01 R Leg1",
	"Bip01 R Foot" 
};


/*
 * Trail3D melee weapon geometry sampling.
 *
 * GoldSrc MDLs store vertex/mesh/triangle-command offsets relative to the
 * studio header. The sampler parses the active bodygroup's triangle strips
 * and fans, splits the mesh into connected components, then selects the most
 * weapon-like component (long, narrow, and attached to relatively few bones).
 *
 * No bone names, sequence names, sockets, or animation edits are required.
 * The selected component's vertices are transformed through their own live
 * Studio bone matrices every rendered frame.
 */
#define TRAIL3D_CROWBAR_MAX_VERTS MAXSTUDIOVERTS

static vec3_t s_trail3dCrowbarVerts[TRAIL3D_CROWBAR_MAX_VERTS];
static byte s_trail3dCrowbarVertBones[TRAIL3D_CROWBAR_MAX_VERTS];
static int s_trail3dCrowbarVertCount;
static model_t *s_trail3dCrowbarGeometryModel;
static studiohdr_t *s_trail3dCrowbarGeometryHeader;
static int s_trail3dCrowbarGeometryModelIndex = -1;
static int s_trail3dCrowbarGeometryBody = -1;
static qboolean s_trail3dCrowbarGeometryAttempted;
static qboolean s_trail3dCrowbarGeometryReady;
static float s_trail3dCrowbarAxis[3];
static float s_trail3dCrowbarBaseProjection;
static float s_trail3dCrowbarTipProjection;
static float s_trail3dCrowbarSliceWidth;

/* Scratch storage is static to avoid large per-frame stack allocations. */
static int s_trail3dCrowbarParents[MAXSTUDIOVERTS];
static byte s_trail3dCrowbarRanks[MAXSTUDIOVERTS];
static byte s_trail3dCrowbarReferenced[MAXSTUDIOVERTS];
static int s_trail3dCrowbarComponentCounts[MAXSTUDIOVERTS];
static byte s_trail3dCrowbarRootProcessed[MAXSTUDIOVERTS];
static double s_trail3dCrowbarComponentSums[MAXSTUDIOVERTS][3];
static unsigned int s_trail3dCrowbarComponentBones[MAXSTUDIOVERTS][4];

static qboolean StudioCrowbarHeaderRangeValid(
	const studiohdr_t *header, int offset, unsigned int bytes )
{
	if( !header || header->length <= 0 || offset <= 0 ||
		offset > header->length )
		return false;

	return bytes <= (unsigned int)( header->length - offset );
}

static int StudioCrowbarFindRoot( int *parents, int vertex )
{
	int root = vertex;

	while( parents[root] != root )
		root = parents[root];

	while( parents[vertex] != vertex )
	{
		int next = parents[vertex];
		parents[vertex] = root;
		vertex = next;
	}

	return root;
}

static void StudioCrowbarUnion(
	int *parents, byte *ranks, int first, int second )
{
	int rootFirst = StudioCrowbarFindRoot( parents, first );
	int rootSecond = StudioCrowbarFindRoot( parents, second );

	if( rootFirst == rootSecond )
		return;

	if( ranks[rootFirst] < ranks[rootSecond] )
		parents[rootFirst] = rootSecond;
	else if( ranks[rootFirst] > ranks[rootSecond] )
		parents[rootSecond] = rootFirst;
	else
	{
		parents[rootSecond] = rootFirst;
		++ranks[rootFirst];
	}
}

/*
 * GoldSrc triangle commands are signed counts followed by
 * mstudiotrivert_t entries and a zero terminator. Positive counts are strips;
 * negative counts are fans. All vertices in one primitive belong to the same
 * connected surface component, so joining them to the first index is enough
 * to recover connectivity without rebuilding triangle winding.
 */
static qboolean StudioCrowbarConnectMesh(
	const studiohdr_t *header,
	const mstudiomesh_t *mesh,
	int vertexCount,
	int *parents,
	byte *ranks,
	byte *referenced )
{
	const byte *headerBytes;
	int offset;
	int triangleCount = 0;
	int commandCount = 0;

	if( !header || !mesh || vertexCount <= 0 ||
		mesh->numtris <= 0 || mesh->numtris > MAXSTUDIOTRIANGLES ||
		mesh->triindex <= 0 )
		return false;

	headerBytes = (const byte *)header;
	offset = mesh->triindex;

	for( ;; )
	{
		short signedCount;
		int primitiveVertexCount;
		int firstVertex;
		int vertex;
		unsigned int primitiveBytes;
		const mstudiotrivert_t *triangleVertices;

		if( !StudioCrowbarHeaderRangeValid(
				header, offset, sizeof( short ) ) )
			return false;

		memcpy( &signedCount, headerBytes + offset, sizeof( signedCount ) );
		offset += sizeof( short );

		if( signedCount == 0 )
			break;

		primitiveVertexCount = signedCount < 0 ?
			-(int)signedCount : (int)signedCount;

		if( primitiveVertexCount < 3 ||
			primitiveVertexCount > MAXSTUDIOTRIANGLES * 3 )
			return false;

		primitiveBytes = (unsigned int)primitiveVertexCount *
			(unsigned int)sizeof( mstudiotrivert_t );
		if( !StudioCrowbarHeaderRangeValid(
				header, offset, primitiveBytes ) )
			return false;

		triangleVertices = (const mstudiotrivert_t *)( headerBytes + offset );
		firstVertex = triangleVertices[0].vertindex;
		if( firstVertex < 0 || firstVertex >= vertexCount )
			return false;

		for( vertex = 0; vertex < primitiveVertexCount; ++vertex )
		{
			int vertexIndex = triangleVertices[vertex].vertindex;

			if( vertexIndex < 0 || vertexIndex >= vertexCount )
				return false;

			referenced[vertexIndex] = 1;
			if( vertex != 0 )
				StudioCrowbarUnion(
					parents, ranks, firstVertex, vertexIndex );
		}

		triangleCount += primitiveVertexCount - 2;
		if( triangleCount > mesh->numtris )
			return false;

		offset += (int)primitiveBytes;
		++commandCount;
		if( commandCount > MAXSTUDIOTRIANGLES )
			return false;
	}

	return triangleCount == mesh->numtris;
}

static int StudioCrowbarCountBones( const unsigned int mask[4] )
{
	int count = 0;
	int word;

	for( word = 0; word < 4; ++word )
	{
		unsigned int bits = mask[word];
		while( bits )
		{
			bits &= bits - 1;
			++count;
		}
	}

	return count;
}

static qboolean StudioCrowbarBuildGeometry( CStudioModelRenderer *renderer )
{
	studiohdr_t *header;
	const byte *headerBytes;
	int bodypart;
	int bodyValue;
	float bestScore = -1.0f;

	if( !renderer || !renderer->m_pStudioHeader ||
		!renderer->m_pRenderModel || !renderer->m_pCurrentEntity ||
		!renderer->m_plighttransform || !IEngineStudio.StudioSetupModel )
		return false;

	header = renderer->m_pStudioHeader;
	headerBytes = (const byte *)header;
	bodyValue = renderer->m_pCurrentEntity->curstate.body;

	s_trail3dCrowbarGeometryAttempted = true;
	s_trail3dCrowbarGeometryReady = false;
	s_trail3dCrowbarVertCount = 0;
	s_trail3dCrowbarGeometryModel = renderer->m_pRenderModel;
	s_trail3dCrowbarGeometryHeader = header;
	s_trail3dCrowbarGeometryModelIndex =
		renderer->m_pCurrentEntity->curstate.modelindex;
	s_trail3dCrowbarGeometryBody = bodyValue;

	if( header->numbones <= 0 || header->numbones > MAXSTUDIOBONES ||
		header->numbodyparts <= 0 ||
		header->numbodyparts > MAXSTUDIOBODYPARTS ||
		!StudioCrowbarHeaderRangeValid(
			header, header->bodypartindex,
			(unsigned int)header->numbodyparts *
				(unsigned int)sizeof( mstudiobodyparts_t ) ) )
		return false;

	for( bodypart = 0; bodypart < header->numbodyparts; ++bodypart )
	{
		mstudiomodel_t *submodel = NULL;
		mstudiobodyparts_t *body = NULL;
		const vec3_t *vertices;
		const byte *vertexBones;
		mstudiomesh_t *meshes;
		const byte *bodypartsBytes = headerBytes + header->bodypartindex;
		long bodyOffset;
		long modelArrayOffset;
		long submodelOffset;
		unsigned int vertexBytes;
		int vertex;
		int mesh;
		int totalReferenced = 0;
		double totalSum[3] = { 0.0, 0.0, 0.0 };

		IEngineStudio.StudioSetupModel(
			bodypart, (void **)&body, (void **)&submodel );

		if( !body || !submodel )
			continue;

		bodyOffset = (long)((const byte *)body - bodypartsBytes);
		if( bodyOffset < 0 ||
			(unsigned long)bodyOffset >=
				(unsigned long)header->numbodyparts *
					sizeof( mstudiobodyparts_t ) )
			continue;

		if( body->nummodels <= 0 ||
			body->nummodels > MAXSTUDIOMODELS ||
			body->modelindex <= 0 ||
			!StudioCrowbarHeaderRangeValid(
				header, body->modelindex,
				(unsigned int)body->nummodels *
					(unsigned int)sizeof( mstudiomodel_t ) ) )
			continue;

		modelArrayOffset = (long)body->modelindex;
		submodelOffset = (long)((const byte *)submodel - headerBytes);
		if( submodelOffset < modelArrayOffset ||
			submodelOffset >= modelArrayOffset +
				(long)body->nummodels * (long)sizeof( mstudiomodel_t ) ||
			( submodelOffset - modelArrayOffset ) %
				(long)sizeof( mstudiomodel_t ) != 0 )
			continue;

		if( submodel->numverts < 8 ||
			submodel->numverts > TRAIL3D_CROWBAR_MAX_VERTS ||
			submodel->nummesh <= 0 ||
			submodel->nummesh > MAXSTUDIOMESHES )
			continue;

		vertexBytes = (unsigned int)submodel->numverts *
			(unsigned int)sizeof( vec3_t );
		if( !StudioCrowbarHeaderRangeValid(
				header, submodel->vertindex, vertexBytes ) ||
			!StudioCrowbarHeaderRangeValid(
				header, submodel->vertinfoindex,
				(unsigned int)submodel->numverts *
					(unsigned int)sizeof( byte ) ) ||
			!StudioCrowbarHeaderRangeValid(
				header, submodel->meshindex,
				(unsigned int)submodel->nummesh *
					(unsigned int)sizeof( mstudiomesh_t ) ) )
			continue;

		vertices = (const vec3_t *)( headerBytes + submodel->vertindex );
		vertexBones = (const byte *)( headerBytes + submodel->vertinfoindex );
		meshes = (mstudiomesh_t *)( headerBytes + submodel->meshindex );

		memset( s_trail3dCrowbarComponentCounts, 0,
			sizeof( s_trail3dCrowbarComponentCounts ) );
		memset( s_trail3dCrowbarRootProcessed, 0,
			sizeof( s_trail3dCrowbarRootProcessed ) );
		memset( s_trail3dCrowbarComponentSums, 0,
			sizeof( s_trail3dCrowbarComponentSums ) );
		memset( s_trail3dCrowbarComponentBones, 0,
			sizeof( s_trail3dCrowbarComponentBones ) );

		for( vertex = 0; vertex < submodel->numverts; ++vertex )
		{
			if( vertexBones[vertex] >= header->numbones )
				break;

			s_trail3dCrowbarParents[vertex] = vertex;
			s_trail3dCrowbarRanks[vertex] = 0;
			s_trail3dCrowbarReferenced[vertex] = 0;
		}
		if( vertex != submodel->numverts )
			continue;

		for( mesh = 0; mesh < submodel->nummesh; ++mesh )
		{
			if( meshes[mesh].numtris <= 0 )
				continue;

			if( !StudioCrowbarConnectMesh(
					header, &meshes[mesh], submodel->numverts,
					s_trail3dCrowbarParents, s_trail3dCrowbarRanks,
					s_trail3dCrowbarReferenced ) )
			{
				// Do not build a trail from partially decoded topology.
				totalReferenced = 0;
				break;
			}
		}
		if( mesh < submodel->nummesh )
			continue;

		/*
		 * Build component statistics. Vertices not referenced by triangles
		 * are ignored, so loose exporter/helper points cannot become a blade.
		 */
		for( vertex = 0; vertex < submodel->numverts; ++vertex )
		{
			int root;
			int bone;

			if( !s_trail3dCrowbarReferenced[vertex] )
				continue;

			root = StudioCrowbarFindRoot(
				s_trail3dCrowbarParents, vertex );
			bone = vertexBones[vertex];

			++s_trail3dCrowbarComponentCounts[root];
			for( int axis = 0; axis < 3; ++axis )
			{
				s_trail3dCrowbarComponentSums[root][axis] +=
					(double)vertices[vertex][axis];
				totalSum[axis] += (double)vertices[vertex][axis];
			}
			s_trail3dCrowbarComponentBones[root][bone >> 5] |=
				( 1U << ( bone & 31 ) );
			++totalReferenced;
		}

		if( totalReferenced < 8 )
			continue;

		/*
		 * A weapon component is usually more elongated and attached to fewer
		 * bones than the first-person arms. Score every connected component;
		 * do not assume the largest component or the first mesh is the weapon.
		 */
		for( vertex = 0; vertex < submodel->numverts; ++vertex )
		{
			int root;
			int componentCount;
			double covariance[3][3] = {
				{ 0.0, 0.0, 0.0 },
				{ 0.0, 0.0, 0.0 },
				{ 0.0, 0.0, 0.0 }
			};
			float axis[3] = { 1.0f, 0.731f, 0.417f };
			float minimum = 1.0e30f;
			float maximum = -1.0e30f;
			float minCenter[3] = { 0.0f, 0.0f, 0.0f };
			float maxCenter[3] = { 0.0f, 0.0f, 0.0f };
			int minCount = 0;
			int maxCount = 0;
			int row, column, sample;
			float range;
			float principalVariance;
			float totalVariance;
			float transverseVariance;
			float aspect;
			float otherCenter[3];
			float minDistance;
			float maxDistance;
			float sliceWidth;
			float score;
			int boneCount;

			if( !s_trail3dCrowbarReferenced[vertex] )
				continue;

			root = StudioCrowbarFindRoot(
				s_trail3dCrowbarParents, vertex );
			if( s_trail3dCrowbarRootProcessed[root] )
				continue;
			s_trail3dCrowbarRootProcessed[root] = 1;
			componentCount = s_trail3dCrowbarComponentCounts[root];
			if( componentCount < 8 )
				continue;

			{
				double mean[3];
				for( row = 0; row < 3; ++row )
					mean[row] =
						s_trail3dCrowbarComponentSums[root][row] /
						(double)componentCount;

				for( sample = 0; sample < submodel->numverts; ++sample )
				{
					double delta[3];
					if( !s_trail3dCrowbarReferenced[sample] ||
						StudioCrowbarFindRoot(
							s_trail3dCrowbarParents, sample ) != root )
						continue;

					for( row = 0; row < 3; ++row )
						delta[row] = (double)vertices[sample][row] -
							mean[row];

					for( row = 0; row < 3; ++row )
						for( column = 0; column < 3; ++column )
							covariance[row][column] +=
								delta[row] * delta[column];
				}

				for( row = 0; row < 3; ++row )
					for( column = 0; column < 3; ++column )
						covariance[row][column] /=
							(double)componentCount;
			}

			/*
			 * Seed from the largest covariance diagonal. This avoids a fixed
			 * starting vector accidentally being perpendicular to a straight,
			 * axis-aligned replacement weapon.
			 */
			{
				int seedAxis = 0;
				if( covariance[1][1] > covariance[seedAxis][seedAxis] )
					seedAxis = 1;
				if( covariance[2][2] > covariance[seedAxis][seedAxis] )
					seedAxis = 2;
				axis[0] = axis[1] = axis[2] = 0.0f;
				axis[seedAxis] = 1.0f;
			}

			/* Power iteration for the component's principal direction. */
			for( sample = 0; sample < 32; ++sample )
			{
				float next[3];
				float length;

				for( row = 0; row < 3; ++row )
					next[row] = (float)(
						covariance[row][0] * axis[0] +
						covariance[row][1] * axis[1] +
						covariance[row][2] * axis[2] );

				length = sqrtf(
					next[0] * next[0] +
					next[1] * next[1] +
					next[2] * next[2] );
				if( length < 0.0001f )
					break;

				for( row = 0; row < 3; ++row )
					axis[row] = next[row] / length;
			}

			principalVariance = 0.0f;
			for( row = 0; row < 3; ++row )
				for( column = 0; column < 3; ++column )
					principalVariance += (float)(
						axis[row] * covariance[row][column] *
						axis[column] );

			totalVariance = (float)(
				covariance[0][0] + covariance[1][1] +
				covariance[2][2] );
			transverseVariance = totalVariance - principalVariance;
			if( principalVariance <= 0.0001f ||
				transverseVariance < 0.0f )
				continue;

			for( sample = 0; sample < submodel->numverts; ++sample )
			{
				float projection;
				if( !s_trail3dCrowbarReferenced[sample] ||
					StudioCrowbarFindRoot(
						s_trail3dCrowbarParents, sample ) != root )
					continue;

				projection =
					vertices[sample][0] * axis[0] +
					vertices[sample][1] * axis[1] +
					vertices[sample][2] * axis[2];
				if( projection < minimum ) minimum = projection;
				if( projection > maximum ) maximum = projection;
			}

			range = maximum - minimum;
			if( range < 3.0f )
				continue;

			aspect = sqrtf(
				principalVariance /
				( transverseVariance * 0.5f + 0.0001f ) );
			boneCount = StudioCrowbarCountBones(
				s_trail3dCrowbarComponentBones[root] );
			if( boneCount < 1 )
				continue;

			/* Prefer a long, slender object with a small bone footprint. */
			score = range * ( aspect / ( aspect + 1.0f ) ) /
				sqrtf( (float)boneCount );

			sliceWidth = range * 0.065f;
			if( sliceWidth < 1.0f )
				sliceWidth = 1.0f;

			for( sample = 0; sample < submodel->numverts; ++sample )
			{
				float projection;
				if( !s_trail3dCrowbarReferenced[sample] ||
					StudioCrowbarFindRoot(
						s_trail3dCrowbarParents, sample ) != root )
					continue;

				projection =
					vertices[sample][0] * axis[0] +
					vertices[sample][1] * axis[1] +
					vertices[sample][2] * axis[2];

				if( projection <= minimum + sliceWidth )
				{
					for( row = 0; row < 3; ++row )
						minCenter[row] += vertices[sample][row];
					++minCount;
				}
				if( projection >= maximum - sliceWidth )
				{
					for( row = 0; row < 3; ++row )
						maxCenter[row] += vertices[sample][row];
					++maxCount;
				}
			}

			if( minCount <= 0 || maxCount <= 0 )
				continue;

			for( row = 0; row < 3; ++row )
			{
				minCenter[row] /= (float)minCount;
				maxCenter[row] /= (float)maxCount;
			}

			/*
			 * The end nearest the rest of the viewmodel is treated as the
			 * grip-side base. If the model contains no other geometry, use
			 * the MDL origin as the fallback reference.
			 */
			if( totalReferenced > componentCount )
			{
				for( row = 0; row < 3; ++row )
					otherCenter[row] = (float)(
						( totalSum[row] -
							s_trail3dCrowbarComponentSums[root][row] ) /
						(double)( totalReferenced - componentCount ) );
			}
			else
			{
				otherCenter[0] = 0.0f;
				otherCenter[1] = 0.0f;
				otherCenter[2] = 0.0f;
			}

			minDistance =
				( minCenter[0] - otherCenter[0] ) *
					( minCenter[0] - otherCenter[0] ) +
				( minCenter[1] - otherCenter[1] ) *
					( minCenter[1] - otherCenter[1] ) +
				( minCenter[2] - otherCenter[2] ) *
					( minCenter[2] - otherCenter[2] );
			maxDistance =
				( maxCenter[0] - otherCenter[0] ) *
					( maxCenter[0] - otherCenter[0] ) +
				( maxCenter[1] - otherCenter[1] ) *
					( maxCenter[1] - otherCenter[1] ) +
				( maxCenter[2] - otherCenter[2] ) *
					( maxCenter[2] - otherCenter[2] );

			if( score > bestScore )
			{
				int selected = 0;
				const qboolean baseAtMinimum =
					minDistance <= maxDistance;
				const float proximal = baseAtMinimum ? minimum : maximum;
				const float distal = baseAtMinimum ? maximum : minimum;

				for( sample = 0; sample < submodel->numverts; ++sample )
				{
					if( !s_trail3dCrowbarReferenced[sample] ||
						StudioCrowbarFindRoot(
							s_trail3dCrowbarParents, sample ) != root )
						continue;

					VectorCopy( vertices[sample],
						s_trail3dCrowbarVerts[selected] );
					s_trail3dCrowbarVertBones[selected] =
						vertexBones[sample];
					++selected;
				}

				if( selected < 8 )
					continue;

				s_trail3dCrowbarVertCount = selected;
				for( row = 0; row < 3; ++row )
					s_trail3dCrowbarAxis[row] =
						baseAtMinimum ? axis[row] : -axis[row];

				/*
				 * Keep the near-grip quarter out of the effect and sample
				 * almost to the far end. The result is a two-point blade span.
				 */
				s_trail3dCrowbarBaseProjection =
					proximal + ( distal - proximal ) * 0.22f;
				s_trail3dCrowbarTipProjection =
					distal - ( distal - proximal ) * 0.035f;
				s_trail3dCrowbarSliceWidth = sliceWidth;
				bestScore = score;
			}
		}
	}

	if( bestScore < 0.0f || s_trail3dCrowbarVertCount < 8 )
		return false;

	s_trail3dCrowbarGeometryReady = true;
	gEngfuncs.Con_Printf(
		"[Trail3D] Isolated replacement weapon geometry: %d connected vertices; automatic blade axis; no bone-name requirements.\n",
		s_trail3dCrowbarVertCount );

	return true;
}

static qboolean StudioCrowbarSampleSlice(
	CStudioModelRenderer *renderer,
	float projection,
	float output[3] )
{
	float sum[3] = { 0.0f, 0.0f, 0.0f };
	int count = 0;
	int vertex;
	int nearest = -1;
	float nearestDistance = 1.0e30f;

	for( vertex = 0; vertex < s_trail3dCrowbarVertCount; ++vertex )
	{
		const vec3_t *local = &s_trail3dCrowbarVerts[vertex];
		int bone = s_trail3dCrowbarVertBones[vertex];
		float currentProjection =
			(*local)[0] * s_trail3dCrowbarAxis[0] +
			(*local)[1] * s_trail3dCrowbarAxis[1] +
			(*local)[2] * s_trail3dCrowbarAxis[2];
		float distance = fabsf( currentProjection - projection );

		if( distance < nearestDistance )
		{
			nearestDistance = distance;
			nearest = vertex;
		}

		if( distance > s_trail3dCrowbarSliceWidth )
			continue;

		{
			vec3_t world;
			VectorTransform(
				*local, (*renderer->m_plighttransform)[bone], world );
			sum[0] += world[0];
			sum[1] += world[1];
			sum[2] += world[2];
			++count;
		}
	}

	if( count == 0 && nearest >= 0 )
	{
		vec3_t world;
		int bone = s_trail3dCrowbarVertBones[nearest];
		VectorTransform(
			s_trail3dCrowbarVerts[nearest],
			(*renderer->m_plighttransform)[bone], world );
		VectorCopy( world, output );
		return true;
	}

	if( count <= 0 )
		return false;

	output[0] = sum[0] / (float)count;
	output[1] = sum[1] / (float)count;
	output[2] = sum[2] / (float)count;
	return true;
}

static qboolean StudioCrowbarGetBladeSpan(
	CStudioModelRenderer *renderer,
	float bladeBase[3],
	float bladeTip[3] )
{
	model_t *model;
	studiohdr_t *header;
	int modelIndex;
	int bodyValue;

	if( !renderer || !renderer->m_pCurrentEntity ||
		!renderer->m_pRenderModel || !renderer->m_pStudioHeader )
		return false;

	model = renderer->m_pRenderModel;
	header = renderer->m_pStudioHeader;
	modelIndex = renderer->m_pCurrentEntity->curstate.modelindex;
	bodyValue = renderer->m_pCurrentEntity->curstate.body;

	if( !s_trail3dCrowbarGeometryAttempted ||
		s_trail3dCrowbarGeometryModel != model ||
		s_trail3dCrowbarGeometryHeader != header ||
		s_trail3dCrowbarGeometryModelIndex != modelIndex ||
		s_trail3dCrowbarGeometryBody != bodyValue )
	{
		if( !StudioCrowbarBuildGeometry( renderer ) )
			return false;
	}

	if( !s_trail3dCrowbarGeometryReady )
		return false;

	return StudioCrowbarSampleSlice(
			renderer, s_trail3dCrowbarBaseProjection, bladeBase ) &&
		StudioCrowbarSampleSlice(
			renderer, s_trail3dCrowbarTipProjection, bladeTip );
}


void CStudioModelRenderer::CaptureTrail3DPose( void )
{
	cl_entity_t *viewmodel;
	int expectedModelIndex;
	qboolean sameViewModelEntity;
	qboolean isViewModel;
	static qboolean s_reportedViewModelForCapture = false;

	if( !Trail3D_CrowbarCapturePending() )
	{
		s_reportedViewModelForCapture = false;
		return;
	}

	if( !m_pCurrentEntity || !m_pRenderModel || !m_pStudioHeader )
		return;

	viewmodel = gEngfuncs.GetViewModel ? gEngfuncs.GetViewModel() : NULL;
	expectedModelIndex = Trail3D_CrowbarCaptureModelIndex();
	sameViewModelEntity = viewmodel &&
		( m_pCurrentEntity == viewmodel ||
			m_pCurrentEntity->index == viewmodel->index );
	isViewModel = sameViewModelEntity && expectedModelIndex > 0 &&
		m_pCurrentEntity->curstate.modelindex == expectedModelIndex;

	if( !isViewModel )
		return;

	if( !s_reportedViewModelForCapture )
	{
		s_reportedViewModelForCapture = true;
		gEngfuncs.Con_Printf(
			"[Trail3D] Viewmodel pose source reached: entity %d, model %d, expected %d, bones %d.\\n",
			m_pCurrentEntity->index,
			m_pCurrentEntity->curstate.modelindex,
			expectedModelIndex,
			m_pStudioHeader->numbones );
	}

	if( m_pStudioHeader->numbones <= 0 ||
		m_pStudioHeader->numbones > MAXSTUDIOBONES ||
		!m_plighttransform )
		return;

	{
		vec3_t bladeBase, bladeTip;
		int sequence = m_pCurrentEntity->curstate.sequence;
		float sequenceDuration = 0.45f;

		if( !StudioCrowbarGetBladeSpan( this, bladeBase, bladeTip ) )
		{
			static model_t *s_lastCrowbarGeometryWarning = NULL;
			if( s_lastCrowbarGeometryWarning != m_pRenderModel )
			{
				s_lastCrowbarGeometryWarning = m_pRenderModel;
				gEngfuncs.Con_Printf(
					"[Trail3D] Could not derive a blade span from %s Studio mesh data.\\n",
					m_pRenderModel ? m_pRenderModel->name : "viewmodel" );
			}
			return;
		}

		if( sequence >= 0 && sequence < m_pStudioHeader->numseq &&
			m_pStudioHeader->seqindex > 0 )
		{
			mstudioseqdesc_t *sequences = (mstudioseqdesc_t *)
				( (byte *)m_pStudioHeader + m_pStudioHeader->seqindex );
			mstudioseqdesc_t *sequenceDesc = &sequences[sequence];
			float playbackRate = fabsf( m_pCurrentEntity->curstate.framerate );
			if( playbackRate < 0.01f )
				playbackRate = 1.0f;
			if( sequenceDesc->fps > 0.0f && sequenceDesc->numframes > 1 )
				sequenceDuration = (float)( sequenceDesc->numframes - 1 ) /
					( sequenceDesc->fps * playbackRate );
		}

		Trail3D_CaptureCrowbarPose(
			bladeBase, bladeTip, sequence, sequenceDuration,
			m_nFrameCount, m_pCurrentEntity->curstate.modelindex,
			m_pStudioHeader->numbones,
			&(*m_plighttransform)[0][0][0] );
	}
}

void CStudioModelRenderer::CaptureTrail3DFromBuiltInRenderer(
	cl_entity_t *entity, model_t *model, studiohdr_t *studioHeader )
{
	cl_entity_t *savedEntity;
	model_t *savedModel;
	studiohdr_t *savedHeader;
	int savedFrameCount;
	double savedTime, savedOldTime;

	if( !Trail3D_CrowbarCapturePending() || !entity || !model ||
		!studioHeader || !m_plighttransform )
		return;

	savedEntity = m_pCurrentEntity;
	savedModel = m_pRenderModel;
	savedHeader = m_pStudioHeader;
	savedFrameCount = m_nFrameCount;
	savedTime = m_clTime;
	savedOldTime = m_clOldTime;

	m_pCurrentEntity = entity;
	m_pRenderModel = model;
	m_pStudioHeader = studioHeader;

	if( IEngineStudio.GetTimes )
		IEngineStudio.GetTimes( &m_nFrameCount, &m_clTime, &m_clOldTime );

	CaptureTrail3DPose();

	m_pCurrentEntity = savedEntity;
	m_pRenderModel = savedModel;
	m_pStudioHeader = savedHeader;
	m_nFrameCount = savedFrameCount;
	m_clTime = savedTime;
	m_clOldTime = savedOldTime;
}

/*
====================
Init

====================
*/
void CStudioModelRenderer::Init( void )
{
	// Set up some variables shared with engine
	m_pCvarHiModels			= IEngineStudio.GetCvar( "cl_himodels" );
	m_pCvarDeveloper		= IEngineStudio.GetCvar( "developer" );
	m_pCvarDrawEntities		= IEngineStudio.GetCvar( "r_drawentities" );

	if( !cl_blobshadows )
		cl_blobshadows = CVAR_CREATE( "cl_blobshadows", "1", FCVAR_ARCHIVE );
	if( !cl_blobshadows_opacity )
		cl_blobshadows_opacity = CVAR_CREATE( "cl_blobshadows_opacity", "0.53", FCVAR_ARCHIVE );
	if( !cl_ragdoll_bloodmarks )
		cl_ragdoll_bloodmarks = CVAR_CREATE( "cl_ragdoll_bloodmarks", "1", FCVAR_ARCHIVE );
	if( !cl_ragdoll_bloodmarks_debug )
		cl_ragdoll_bloodmarks_debug = CVAR_CREATE(
			"cl_ragdoll_bloodmarks_debug", "0", FCVAR_ARCHIVE );
	if( !cl_ragdoll_studio_pose )
		cl_ragdoll_studio_pose = CVAR_CREATE(
			"cl_ragdoll_studio_pose", "1", FCVAR_ARCHIVE );

	m_pChromeSprite			= IEngineStudio.GetChromeSprite();

	IEngineStudio.GetModelCounters( &m_pStudioModelCount, &m_pModelsDrawn );

	// Get pointers to engine data structures
	m_pbonetransform		= (float (*)[MAXSTUDIOBONES][3][4])IEngineStudio.StudioGetBoneTransform();
	m_plighttransform		= (float (*)[MAXSTUDIOBONES][3][4])IEngineStudio.StudioGetLightTransform();
	m_paliastransform		= (float (*)[3][4])IEngineStudio.StudioGetAliasTransform();
	m_protationmatrix		= (float (*)[3][4])IEngineStudio.StudioGetRotationMatrix();
}

/*
====================
CStudioModelRenderer

====================
*/
CStudioModelRenderer::CStudioModelRenderer( void )
{
	m_fDoInterp		= 1;
	m_fGaitEstimation	= 1;
	m_pCurrentEntity	= NULL;
	m_pCvarHiModels		= NULL;
	m_pCvarDeveloper	= NULL;
	m_pCvarDrawEntities	= NULL;
	m_pChromeSprite		= NULL;
	m_pStudioModelCount	= NULL;
	m_pModelsDrawn		= NULL;
	m_protationmatrix	= NULL;
	m_paliastransform	= NULL;
	m_pbonetransform	= NULL;
	m_plighttransform	= NULL;
	m_pStudioHeader		= NULL;
	m_pBodyPart		= NULL;
	m_pSubModel		= NULL;
	m_pPlayerInfo		= NULL;
	m_pRenderModel		= NULL;
}

/*
====================
~CStudioModelRenderer

====================
*/
CStudioModelRenderer::~CStudioModelRenderer( void )
{
}

/*
====================
StudioCalcBoneAdj

====================
*/
void CStudioModelRenderer::StudioCalcBoneAdj( float dadt, float *adj, const byte *pcontroller1, const byte *pcontroller2, byte mouthopen )
{
	int i, j;
	float value;
	mstudiobonecontroller_t *pbonecontroller;

	pbonecontroller = (mstudiobonecontroller_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->bonecontrollerindex );

	for( j = 0; j < m_pStudioHeader->numbonecontrollers; j++ )
	{
		i = pbonecontroller[j].index;
		if( i <= 3 )
		{
			// check for 360% wrapping
			if( pbonecontroller[j].type & STUDIO_RLOOP )
			{
				if( abs( pcontroller1[i] - pcontroller2[i] ) > 128)
				{
					int a, b;
					a = ( pcontroller1[j] + 128 ) % 256;
					b = ( pcontroller2[j] + 128 ) % 256;
					value = ( ( a * dadt ) + ( b * ( 1.0f - dadt ) ) - 128.0f ) * ( 360.0f / 256.0f ) + pbonecontroller[j].start;
				}
				else
				{
					value = ( ( pcontroller1[i] * dadt + ( pcontroller2[i] ) * ( 1.0f - dadt ) ) ) * ( 360.0f / 256.0f ) + pbonecontroller[j].start;
				}
			}
			else
			{
				value = ( pcontroller1[i] * dadt + pcontroller2[i] * ( 1.0f - dadt ) ) / 255.0f;
				if( value < 0.0f ) value = 0.0f;
				if( value > 1.0f ) value = 1.0f;
				value = ( 1.0f - value ) * pbonecontroller[j].start + value * pbonecontroller[j].end;
			}
			// Con_DPrintf( "%d %d %f : %f\n", m_pCurrentEntity->curstate.controller[j], m_pCurrentEntity->latched.prevcontroller[j], value, dadt );
		}
		else
		{
			value = mouthopen / 64.0f;
			if( value > 1.0f ) value = 1.0f;				
			value = ( 1.0f - value ) * pbonecontroller[j].start + value * pbonecontroller[j].end;
			// Con_DPrintf( "%d %f\n", mouthopen, value );
		}
		switch( pbonecontroller[j].type & STUDIO_TYPES )
		{
		case STUDIO_XR:
		case STUDIO_YR:
		case STUDIO_ZR:
			adj[j] = value * ( M_PI_F / 180.0f );
			break;
		case STUDIO_X:
		case STUDIO_Y:
		case STUDIO_Z:
			adj[j] = value;
			break;
		}
	}
}


/*
====================
StudioCalcBoneQuaterion

====================
*/
void CStudioModelRenderer::StudioCalcBoneQuaterion( int frame, float s, mstudiobone_t *pbone, mstudioanim_t *panim, float *adj, float *q )
{
	int j, k;
	vec4_t q1, q2;
	vec3_t angle1, angle2;
	mstudioanimvalue_t *panimvalue;

	for( j = 0; j < 3; j++ )
	{
		if( panim->offset[j + 3] == 0 )
		{
			angle2[j] = angle1[j] = pbone->value[ j + 3]; // default;
		}
		else
		{
			panimvalue = (mstudioanimvalue_t *)( (byte *)panim + panim->offset[j + 3] );
			k = frame;
			// DEBUG
			if( panimvalue->num.total < panimvalue->num.valid )
				k = 0;
			while( panimvalue->num.total <= k )
			{
				k -= panimvalue->num.total;
				panimvalue += panimvalue->num.valid + 1;
				// DEBUG
				if( panimvalue->num.total < panimvalue->num.valid )
					k = 0;
			}
			// Bah, missing blend!
			if( panimvalue->num.valid > k )
			{
				angle1[j] = Unaligned( panimvalue[k + 1].value );

				if( panimvalue->num.valid > k + 1 )
				{
					angle2[j] = Unaligned( panimvalue[k + 2].value );
				}
				else
				{
					if( panimvalue->num.total > k + 1 )
						angle2[j] = angle1[j];
					else
						angle2[j] = Unaligned( panimvalue[panimvalue->num.valid + 2].value );
				}
			}
			else
			{
				angle1[j] = Unaligned( panimvalue[panimvalue->num.valid].value );
				if( panimvalue->num.total > k + 1 )
				{
					angle2[j] = angle1[j];
				}
				else
				{
					angle2[j] = Unaligned( panimvalue[panimvalue->num.valid + 2].value );
				}
			}
			angle1[j] = pbone->value[j+3] + angle1[j] * pbone->scale[j + 3];
			angle2[j] = pbone->value[j+3] + angle2[j] * pbone->scale[j + 3];
		}

		if( pbone->bonecontroller[j + 3] != -1 )
		{
			angle1[j] += adj[pbone->bonecontroller[j + 3]];
			angle2[j] += adj[pbone->bonecontroller[j + 3]];
		}
	}

	if( !VectorCompare( angle1, angle2 ) )
	{
		AngleQuaternion( angle1, q1 );
		AngleQuaternion( angle2, q2 );
		QuaternionSlerp( q1, q2, s, q );
	}
	else
	{
		AngleQuaternion( angle1, q );
	}
}

/*
====================
StudioCalcBonePosition

====================
*/
void CStudioModelRenderer::StudioCalcBonePosition( int frame, float s, mstudiobone_t *pbone, mstudioanim_t *panim, float *adj, float *pos )
{
	int j, k;
	mstudioanimvalue_t *panimvalue;

	for( j = 0; j < 3; j++ )
	{
		pos[j] = pbone->value[j]; // default;
		if( panim->offset[j] != 0 )
		{
			panimvalue = (mstudioanimvalue_t *)( (byte *)panim + panim->offset[j] );
			/*
			if( i == 0 && j == 0 )
				Con_DPrintf( "%d  %d:%d  %f\n", frame, panimvalue->num.valid, panimvalue->num.total, s );
			*/
			
			k = frame;
			// DEBUG
			if( panimvalue->num.total < panimvalue->num.valid )
				k = 0;
			// find span of values that includes the frame we want
			while( panimvalue->num.total <= k )
			{
				k -= panimvalue->num.total;
				panimvalue += panimvalue->num.valid + 1;
  				// DEBUG
				if( panimvalue->num.total < panimvalue->num.valid )
					k = 0;
			}
			// if we're inside the span
			if( panimvalue->num.valid > k )
			{
				// and there's more data in the span
				if( panimvalue->num.valid > k + 1 )
				{
					pos[j] += ( Unaligned( panimvalue[k + 1].value ) * ( 1.0f - s ) + s * Unaligned( panimvalue[k + 2].value ) ) * pbone->scale[j];
				}
				else
				{
					pos[j] += Unaligned( panimvalue[k + 1].value ) * pbone->scale[j];
				}
			}
			else
			{
				// are we at the end of the repeating values section and there's another section with data?
				if( panimvalue->num.total <= k + 1 )
				{
					pos[j] += ( Unaligned( panimvalue[panimvalue->num.valid].value ) * ( 1.0f - s ) + s * Unaligned( panimvalue[panimvalue->num.valid + 2].value ) ) * pbone->scale[j];
				}
				else
				{
					pos[j] += Unaligned( panimvalue[panimvalue->num.valid].value ) * pbone->scale[j];
				}
			}
		}
		if( pbone->bonecontroller[j] != -1 && adj )
		{
			pos[j] += adj[pbone->bonecontroller[j]];
		}
	}
}

/*
====================
StudioSlerpBones

====================
*/
void CStudioModelRenderer::StudioSlerpBones( vec4_t q1[], float pos1[][3], vec4_t q2[], float pos2[][3], float s )
{
	int i, tail;
	float s1;

	if( s < 0.0f )
		s = 0.0f;
	else if( s > 1.0f )
		s = 1.0f;

	s1 = 1.0f - s;

	tail = m_pStudioHeader->numbones & 3;

	for( i = 0; i < tail; i++ )
		QuaternionSlerp( q1[i], q2[i], s, q1[i] );

	for( ; i < m_pStudioHeader->numbones; i += 4 )
		QuaternionSlerpX4( q1 + i, q2 + i, s, q1 + i );

	for( i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		pos1[i][0] = pos1[i][0] * s1 + pos2[i][0] * s;
		pos1[i][1] = pos1[i][1] * s1 + pos2[i][1] * s;
		pos1[i][2] = pos1[i][2] * s1 + pos2[i][2] * s;
	}
}

/*
====================
StudioGetAnim

====================
*/
mstudioanim_t *CStudioModelRenderer::StudioGetAnim( model_t *m_pSubModel, mstudioseqdesc_t *pseqdesc )
{
	mstudioseqgroup_t *pseqgroup;
	cache_user_t *paSequences;

	pseqgroup = (mstudioseqgroup_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->seqgroupindex ) + pseqdesc->seqgroup;

	if( pseqdesc->seqgroup == 0 )
	{
		return (mstudioanim_t *)( (byte *)m_pStudioHeader + pseqdesc->animindex );
	}

	paSequences = (cache_user_t *)m_pSubModel->submodels;

	if( paSequences == NULL )
	{
		paSequences = (cache_user_t *)IEngineStudio.Mem_Calloc( 16, sizeof(cache_user_t) ); // UNDONE: leak!
		m_pSubModel->submodels = (dmodel_t *)paSequences;
	}

	if( !IEngineStudio.Cache_Check( (struct cache_user_s *)&( paSequences[pseqdesc->seqgroup] ) ) )
	{
		gEngfuncs.Con_DPrintf("loading %s\n", pseqgroup->name );
		IEngineStudio.LoadCacheFile( pseqgroup->name, (struct cache_user_s *)&paSequences[pseqdesc->seqgroup] );
	}

	return (mstudioanim_t *)( (byte *)paSequences[pseqdesc->seqgroup].data + pseqdesc->animindex );
}

/*
====================
StudioPlayerBlend

====================
*/
void CStudioModelRenderer::StudioPlayerBlend( mstudioseqdesc_t *pseqdesc, int *pBlend, float *pPitch )
{
	// calc up/down pointing
	*pBlend = ( *pPitch * 3 );
	if( *pBlend < pseqdesc->blendstart[0] )
	{
		*pPitch -= pseqdesc->blendstart[0] / 3.0f;
		*pBlend = 0;
	}
	else if( *pBlend > pseqdesc->blendend[0] )
	{
		*pPitch -= pseqdesc->blendend[0] / 3.0f;
		*pBlend = 255;
	}
	else
	{
		if( pseqdesc->blendend[0] - pseqdesc->blendstart[0] < 0.1f ) // catch qc error
			*pBlend = 127;
		else
			*pBlend = 255 * ( *pBlend - pseqdesc->blendstart[0] ) / ( pseqdesc->blendend[0] - pseqdesc->blendstart[0] );
		*pPitch = 0;
	}
}

/*
====================
StudioSetUpTransform

====================
*/
void CStudioModelRenderer::StudioSetUpTransform( int trivial_accept )
{
	int i;
	vec3_t angles;
	vec3_t modelpos;

	// tweek model origin
	//for( i = 0; i < 3; i++ )
	//	modelpos[i] = m_pCurrentEntity->origin[i];

	VectorCopy( m_pCurrentEntity->origin, modelpos );

// TODO: should really be stored with the entity instead of being reconstructed
// TODO: should use a look-up table
// TODO: could cache lazily, stored in the entity
	angles[ROLL] = m_pCurrentEntity->curstate.angles[ROLL];
	angles[PITCH] = m_pCurrentEntity->curstate.angles[PITCH];
	angles[YAW] = m_pCurrentEntity->curstate.angles[YAW];

	//Con_DPrintf( "Angles %4.2f prev %4.2f for %i\n", angles[PITCH], m_pCurrentEntity->index );
	//Con_DPrintf( "movetype %d %d\n", m_pCurrentEntity->movetype, m_pCurrentEntity->aiment );
	if( m_pCurrentEntity->curstate.movetype == MOVETYPE_STEP )
	{
		float f = 0;
		float d;

		// don't do it if the goalstarttime hasn't updated in a while.

		// NOTE:  Because we need to interpolate multiplayer characters, the interpolation time limit
		//  was increased to 1.0 s., which is 2x the max lag we are accounting for.

		if( ( m_clTime < m_pCurrentEntity->curstate.animtime + 1.0f ) &&
			( m_pCurrentEntity->curstate.animtime != m_pCurrentEntity->latched.prevanimtime ) )
		{
			f = ( m_clTime - m_pCurrentEntity->curstate.animtime ) / ( m_pCurrentEntity->curstate.animtime - m_pCurrentEntity->latched.prevanimtime );
			//Con_DPrintf( "%4.2f %.2f %.2f\n", f, m_pCurrentEntity->curstate.animtime, m_clTime );
		}

		if( m_fDoInterp )
		{
			// ugly hack to interpolate angle, position. current is reached 0.1 seconds after being set
			f = f - 1.0f;
		}
		else
		{
			f = 0.0f;
		}

		for( i = 0; i < 3; i++ )
		{
			modelpos[i] += ( m_pCurrentEntity->origin[i] - m_pCurrentEntity->latched.prevorigin[i] ) * f;
		}

		// NOTE:  Because multiplayer lag can be relatively large, we don't want to cap
		//  f at 1.5 anymore.
		//if( f > -1.0f && f < 1.5f ) {}
			//Con_DPrintf( "%.0f %.0f\n",m_pCurrentEntity->msg_angles[0][YAW], m_pCurrentEntity->msg_angles[1][YAW] );
		for( i = 0; i < 3; i++ )
		{
			float ang1, ang2;

			ang1 = m_pCurrentEntity->angles[i];
			ang2 = m_pCurrentEntity->latched.prevangles[i];

			d = ang1 - ang2;
			if( d > 180.0f )
			{
				d -= 360.0f;
			}
			else if( d < -180.0f )
			{
				d += 360.0f;
			}

			angles[i] += d * f;
		}
		//Con_DPrintf( "%.3f \n", f );
	}
	else if( m_pCurrentEntity->curstate.movetype != MOVETYPE_NONE ) 
	{
		VectorCopy( m_pCurrentEntity->angles, angles );
	}

	//Con_DPrintf( "%.0f %0.f %0.f\n", modelpos[0], modelpos[1], modelpos[2] );
	//Con_DPrintf( "%.0f %0.f %0.f\n", angles[0], angles[1], angles[2] );

	// Preserve the exact rendered origin for the later blob-shadow pass.
	VectorCopy( modelpos, g_BlobShadowStudioOrigin );
	g_BlobShadowStudioEntity = m_pCurrentEntity->index;

	angles[PITCH] = -angles[PITCH];
	AngleMatrix( angles, ( *m_protationmatrix ) );

	if( !IEngineStudio.IsHardware() )
	{
		static float viewmatrix[3][4];

		VectorCopy( m_vRight, viewmatrix[0] );
		VectorCopy( m_vUp, viewmatrix[1] );
		VectorInverse( viewmatrix[1] );
		VectorCopy( m_vNormal, viewmatrix[2] );

		(*m_protationmatrix)[0][3] = modelpos[0] - m_vRenderOrigin[0];
		(*m_protationmatrix)[1][3] = modelpos[1] - m_vRenderOrigin[1];
		(*m_protationmatrix)[2][3] = modelpos[2] - m_vRenderOrigin[2];

		ConcatTransforms( viewmatrix, (*m_protationmatrix), (*m_paliastransform) );

		// do the scaling up of x and y to screen coordinates as part of the transform
		// for the unclipped case (it would mess up clipping in the clipped case).
		// Also scale down z, so 1/z is scaled 31 bits for free, and scale down x and y
		// correspondingly so the projected x and y come out right
		// FIXME: make this work for clipped case too?
		if( trivial_accept )
		{
			for( i = 0; i < 4; i++ )
			{
				(*m_paliastransform)[0][i] *= m_fSoftwareXScale * ( 1.0f / ( ZISCALE * 0x10000 ) );
				(*m_paliastransform)[1][i] *= m_fSoftwareYScale * ( 1.0f / ( ZISCALE * 0x10000 ) );
				(*m_paliastransform)[2][i] *= 1.0f / ( ZISCALE * 0x10000 );
			}
		}
	}

	(*m_protationmatrix)[0][3] = modelpos[0];
	(*m_protationmatrix)[1][3] = modelpos[1];
	(*m_protationmatrix)[2][3] = modelpos[2];
}

/*
====================
StudioEstimateInterpolant

====================
*/
float CStudioModelRenderer::StudioEstimateInterpolant( void )
{
	float dadt = 1.0f;

	if( m_fDoInterp && ( m_pCurrentEntity->curstate.animtime >= m_pCurrentEntity->latched.prevanimtime + 0.01f ) )
	{
		dadt = ( m_clTime - m_pCurrentEntity->curstate.animtime ) / 0.1f;
		if( dadt > 2.0f )
		{
			dadt = 2.0f;
		}
	}
	return dadt;
}

/*
====================
StudioCalcRotations

====================
*/
void CStudioModelRenderer::StudioCalcRotations( float pos[][3], vec4_t *q, mstudioseqdesc_t *pseqdesc, mstudioanim_t *panim, float f )
{
	int i;
	int frame;
	mstudiobone_t *pbone;

	float s;
	float adj[MAXSTUDIOCONTROLLERS];
	float dadt;

	if( f > pseqdesc->numframes - 1 )
	{
		f = 0.0f;	// bah, fix this bug with changing sequences too fast
	}
	// BUG ( somewhere else ) but this code should validate this data.
	// This could cause a crash if the frame # is negative, so we'll go ahead
	//  and clamp it here
	else if( f < -0.01f )
	{
		f = -0.01f;
	}

	frame = (int)f;

	// Con_DPrintf( "%d %.4f %.4f %.4f %.4f %d\n", m_pCurrentEntity->curstate.sequence, m_clTime, m_pCurrentEntity->animtime, m_pCurrentEntity->frame, f, frame );

	// Con_DPrintf( "%f %f %f\n", m_pCurrentEntity->angles[ROLL], m_pCurrentEntity->angles[PITCH], m_pCurrentEntity->angles[YAW] );

	// Con_DPrintf( "frame %d %d\n", frame1, frame2 );

	dadt = StudioEstimateInterpolant();
	s = ( f - frame );

	// add in programtic controllers
	pbone = (mstudiobone_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->boneindex );

	StudioCalcBoneAdj( dadt, adj, m_pCurrentEntity->curstate.controller, m_pCurrentEntity->latched.prevcontroller, m_pCurrentEntity->mouth.mouthopen );

	for( i = 0; i < m_pStudioHeader->numbones; i++, pbone++, panim++ )
	{
		StudioCalcBoneQuaterion( frame, s, pbone, panim, adj, q[i] );

		StudioCalcBonePosition( frame, s, pbone, panim, adj, pos[i] );
		// if( 0 && i == 0 )
		//	Con_DPrintf( "%d %d %d %d\n", m_pCurrentEntity->curstate.sequence, frame, j, k );
	}

	if( pseqdesc->motiontype & STUDIO_X )
	{
		pos[pseqdesc->motionbone][0] = 0.0f;
	}
	if( pseqdesc->motiontype & STUDIO_Y )
	{
		pos[pseqdesc->motionbone][1] = 0.0f;
	}
	if( pseqdesc->motiontype & STUDIO_Z )
	{
		pos[pseqdesc->motionbone][2] = 0.0f;
	}

	s = 0 * ( ( 1.0f - ( f - (int)( f ) ) ) / ( pseqdesc->numframes ) ) * m_pCurrentEntity->curstate.framerate;

	if( pseqdesc->motiontype & STUDIO_LX )
	{
		pos[pseqdesc->motionbone][0] += s * pseqdesc->linearmovement[0];
	}
	if( pseqdesc->motiontype & STUDIO_LY )
	{
		pos[pseqdesc->motionbone][1] += s * pseqdesc->linearmovement[1];
	}
	if( pseqdesc->motiontype & STUDIO_LZ )
	{
		pos[pseqdesc->motionbone][2] += s * pseqdesc->linearmovement[2];
	}
}

/*
====================
Studio_FxTransform

====================
*/
void CStudioModelRenderer::StudioFxTransform( cl_entity_t *ent, float transform[3][4] )
{
	switch( ent->curstate.renderfx )
	{
	case kRenderFxDistort:
	case kRenderFxHologram:
		if( gEngfuncs.pfnRandomLong( 0, 49 ) == 0 )
		{
			int axis = gEngfuncs.pfnRandomLong( 0, 1 );
			if( axis == 1 ) // Choose between x & z
				axis = 2;
			VectorScale( transform[axis], gEngfuncs.pfnRandomFloat( 1.0f, 1.484f ), transform[axis] );
		}
		else if( gEngfuncs.pfnRandomLong( 0, 49 ) == 0 )
		{
			float offset;
			/*int axis = gEngfuncs.pfnRandomLong(0,1);
			if( axis == 1 ) // Choose between x & z
				axis = 2;*/
			offset = gEngfuncs.pfnRandomFloat( -10.0f, 10.0f );
			transform[gEngfuncs.pfnRandomLong( 0, 2 )][3] += offset;
		}
	break;
	case kRenderFxExplode:
		{
			float scale;

			scale = 1.0f + ( m_clTime - ent->curstate.animtime ) * 10.0f;
			if( scale > 2 )	// Don't blow up more than 200%
				scale = 2;
			transform[0][1] *= scale;
			transform[1][1] *= scale;
			transform[2][1] *= scale;
		}
	break;
	}
}

/*
====================
StudioEstimateFrame

====================
*/
float CStudioModelRenderer::StudioEstimateFrame( mstudioseqdesc_t *pseqdesc )
{
	double dfdt, f;

	if( m_fDoInterp )
	{
		if( m_clTime < m_pCurrentEntity->curstate.animtime )
		{
			dfdt = 0;
		}
		else
		{
			dfdt = ( m_clTime - m_pCurrentEntity->curstate.animtime ) * m_pCurrentEntity->curstate.framerate * pseqdesc->fps;
		}
	}
	else
	{
		dfdt = 0;
	}

	if( pseqdesc->numframes <= 1 )
	{
		f = 0.0;
	}
	else
	{
		f = ( m_pCurrentEntity->curstate.frame * ( pseqdesc->numframes - 1 ) ) / 256.0;
	}
 
	f += dfdt;

	if( pseqdesc->flags & STUDIO_LOOPING )
	{
		if( pseqdesc->numframes > 1 )
		{
			f -= (int)( f / ( pseqdesc->numframes - 1 ) ) * ( pseqdesc->numframes - 1 );
		}
		if( f < 0 )
		{
			f += ( pseqdesc->numframes - 1 );
		}
	}
	else 
	{
		if( f >= pseqdesc->numframes - 1.001 )
		{
			f = pseqdesc->numframes - 1.001;
		}
		if( f < 0.0 )
		{
			f = 0.0;
		}
	}
	return f;
}

/*
====================
StudioSetupBones

====================
*/
void CStudioModelRenderer::StudioSetupBones( void )
{
	int i, j;
	int ragdollAppliedBoneCount = 0;
	double f;

	mstudiobone_t *pbones;
	mstudioseqdesc_t *pseqdesc;
	mstudioanim_t *panim;

	static float pos[MAXSTUDIOBONES][3];
	static vec4_t q[MAXSTUDIOBONES];
	float bonematrix[3][4];

	static float pos2[MAXSTUDIOBONES][3];
	static vec4_t q2[MAXSTUDIOBONES];
	static float pos3[MAXSTUDIOBONES][3];
	static vec4_t q3[MAXSTUDIOBONES];
	static float pos4[MAXSTUDIOBONES][3];
	static vec4_t q4[MAXSTUDIOBONES];

	if( m_pCurrentEntity->curstate.sequence >=  m_pStudioHeader->numseq )
	{
		m_pCurrentEntity->curstate.sequence = 0;
	}

	pseqdesc = (mstudioseqdesc_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->seqindex ) + m_pCurrentEntity->curstate.sequence;

	f = StudioEstimateFrame( pseqdesc );

	if( m_pCurrentEntity->latched.prevframe > f )
	{
		//Con_DPrintf( "%f %f\n", m_pCurrentEntity->prevframe, f );
	}

	panim = StudioGetAnim( m_pRenderModel, pseqdesc );
	StudioCalcRotations( pos, q, pseqdesc, panim, f );

	if( pseqdesc->numblends > 1 )
	{
		float s;
		float dadt;

		panim += m_pStudioHeader->numbones;
		StudioCalcRotations( pos2, q2, pseqdesc, panim, f );

		dadt = StudioEstimateInterpolant();
		s = ( m_pCurrentEntity->curstate.blending[0] * dadt + m_pCurrentEntity->latched.prevblending[0] * ( 1.0 - dadt ) ) / 255.0;

		StudioSlerpBones( q, pos, q2, pos2, s );

		if( pseqdesc->numblends == 4 )
		{
			panim += m_pStudioHeader->numbones;
			StudioCalcRotations( pos3, q3, pseqdesc, panim, f );

			panim += m_pStudioHeader->numbones;
			StudioCalcRotations( pos4, q4, pseqdesc, panim, f );

			s = ( m_pCurrentEntity->curstate.blending[0] * dadt + m_pCurrentEntity->latched.prevblending[0] * ( 1.0 - dadt ) ) / 255.0;
			StudioSlerpBones( q3, pos3, q4, pos4, s );

			s = ( m_pCurrentEntity->curstate.blending[1] * dadt + m_pCurrentEntity->latched.prevblending[1] * ( 1.0 - dadt ) ) / 255.0;
			StudioSlerpBones( q, pos, q3, pos3, s );
		}
	}
	
	if( m_fDoInterp && m_pCurrentEntity->latched.sequencetime &&
		( m_pCurrentEntity->latched.sequencetime + 0.2 > m_clTime ) && 
		( m_pCurrentEntity->latched.prevsequence < m_pStudioHeader->numseq ) )
	{
		// blend from last sequence
		static float pos1b[MAXSTUDIOBONES][3];
		static vec4_t q1b[MAXSTUDIOBONES];
		float s;

		pseqdesc = (mstudioseqdesc_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->seqindex ) + m_pCurrentEntity->latched.prevsequence;
		panim = StudioGetAnim( m_pRenderModel, pseqdesc );
		// clip prevframe
		StudioCalcRotations( pos1b, q1b, pseqdesc, panim, m_pCurrentEntity->latched.prevframe );

		if( pseqdesc->numblends > 1 )
		{
			panim += m_pStudioHeader->numbones;
			StudioCalcRotations( pos2, q2, pseqdesc, panim, m_pCurrentEntity->latched.prevframe );

			s = (m_pCurrentEntity->latched.prevseqblending[0]) / 255.0;
			StudioSlerpBones( q1b, pos1b, q2, pos2, s );

			if( pseqdesc->numblends == 4 )
			{
				panim += m_pStudioHeader->numbones;
				StudioCalcRotations( pos3, q3, pseqdesc, panim, m_pCurrentEntity->latched.prevframe );

				panim += m_pStudioHeader->numbones;
				StudioCalcRotations( pos4, q4, pseqdesc, panim, m_pCurrentEntity->latched.prevframe );

				s = ( m_pCurrentEntity->latched.prevseqblending[0] ) / 255.0;
				StudioSlerpBones( q3, pos3, q4, pos4, s );

				s = ( m_pCurrentEntity->latched.prevseqblending[1] ) / 255.0;
				StudioSlerpBones( q1b, pos1b, q3, pos3, s );
			}
		}

		s = 1.0 - ( m_clTime - m_pCurrentEntity->latched.sequencetime ) / 0.2;
		StudioSlerpBones( q, pos, q1b, pos1b, s );
	}
	else
	{
		//Con_DPrintf("prevframe = %4.2f\n", f);
		m_pCurrentEntity->latched.prevframe = f;
	}

	pbones = (mstudiobone_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->boneindex );

	// calc gait animation
	if( m_pPlayerInfo && m_pPlayerInfo->gaitsequence != 0 )
	{
		if( m_pPlayerInfo->gaitsequence >= m_pStudioHeader->numseq )
		{
			m_pPlayerInfo->gaitsequence = 0;
		}

		pseqdesc = (mstudioseqdesc_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->seqindex ) + m_pPlayerInfo->gaitsequence;

		panim = StudioGetAnim( m_pRenderModel, pseqdesc );
		StudioCalcRotations( pos2, q2, pseqdesc, panim, m_pPlayerInfo->gaitframe );

		for( i = 0; i < m_pStudioHeader->numbones; i++ )
		{
			for( j = 0; j < LEGS_BONES_COUNT; j++ )
			{
				if( !strcmp( pbones[i].name, legs_bones[j] ) )
					break;
			}

			if( j == LEGS_BONES_COUNT )
				continue;	// not used for legs

			memcpy( pos[i], pos2[i], sizeof(pos[i]) );
			memcpy( q[i], q2[i], sizeof(q[i]) );
		}
	}


	// Match Source's ragdoll BuildTransformations path: simulated bones are
	// replaced as the hierarchy is traversed. Non-simulated bones continue
	// using the frozen death animation, relative to their already-simulated
	// parent when applicable. Applying all physics transforms after the loop
	// leaves children composed against the old walking-pose parent matrix.
	const int ragdollMarker = m_pCurrentEntity->curstate.iuser4;
	const int ragdollEntityIndex = m_pCurrentEntity->index;
	// The custom snapshot stream is authoritative. Entity-state user fields
	// are not guaranteed to survive every save/protocol path, so do not gate
	// the pose on curstate.iuser4. Ragdoll_GetBoneTransform verifies that this
	// entity has a complete, fresh snapshot before overriding any bone.
	const qboolean useRagdollPose =
		cl_ragdoll_studio_pose &&
		cl_ragdoll_studio_pose->value > 0.0f &&
		IEngineStudio.IsHardware() &&
		ragdollEntityIndex > 0;
	float ragdollTransform[3][4];

	if( ragdollEntityIndex > 0 )
		Ragdoll_DebugRenderGate(
			ragdollEntityIndex,
			ragdollMarker,
			IEngineStudio.IsHardware() ? 1 : 0
		);

	for( i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		if( useRagdollPose &&
			Ragdoll_GetBoneTransform( ragdollEntityIndex, i, ragdollTransform ) )
		{
			MatrixCopy( ragdollTransform, (*m_pbonetransform)[i] );
			MatrixCopy( ragdollTransform, (*m_plighttransform)[i] );
			++ragdollAppliedBoneCount;
			continue;
		}

		QuaternionMatrix( q[i], bonematrix );

		bonematrix[0][3] = pos[i][0];
		bonematrix[1][3] = pos[i][1];
		bonematrix[2][3] = pos[i][2];

		if( pbones[i].parent == -1 )
		{
			if( IEngineStudio.IsHardware() )
			{
				ConcatTransforms( (*m_protationmatrix), bonematrix, (*m_pbonetransform)[i] );
				MatrixCopy( (*m_pbonetransform)[i], (*m_plighttransform)[i] );
			}
			else
			{
				ConcatTransforms( (*m_paliastransform), bonematrix, (*m_pbonetransform)[i] );
				ConcatTransforms( (*m_protationmatrix), bonematrix, (*m_plighttransform)[i] );
			}

			StudioFxTransform( m_pCurrentEntity, (*m_pbonetransform)[i] );
		}
		else
		{
			ConcatTransforms( (*m_pbonetransform)[pbones[i].parent], bonematrix, (*m_pbonetransform)[i] );
			ConcatTransforms( (*m_plighttransform)[pbones[i].parent], bonematrix, (*m_plighttransform)[i] );
		}
	}

	if( ragdollAppliedBoneCount > 0 )
		Ragdoll_ReportAppliedBones(
			ragdollEntityIndex,
			ragdollAppliedBoneCount,
			m_pStudioHeader->numbones
		);
}

/*
====================
StudioSaveBones

====================
*/
void CStudioModelRenderer::StudioSaveBones( void )
{
	int i;

	mstudiobone_t *pbones;
	pbones = (mstudiobone_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->boneindex );

	m_nCachedBones = m_pStudioHeader->numbones;

	for( i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		strcpy( m_nCachedBoneNames[i], pbones[i].name );
		MatrixCopy( (*m_pbonetransform)[i], m_rgCachedBoneTransform[i] );
		MatrixCopy( (*m_plighttransform)[i], m_rgCachedLightTransform[i] );
	}
}

/*
====================
StudioMergeBones

====================
*/
void CStudioModelRenderer::StudioMergeBones( model_t *m_pSubModel )
{
	int i, j;
	double f;
	int do_hunt = true;

	mstudiobone_t *pbones;
	mstudioseqdesc_t *pseqdesc;
	mstudioanim_t *panim;

	static float pos[MAXSTUDIOBONES][3];
	float bonematrix[3][4];
	static vec4_t q[MAXSTUDIOBONES];

	if( m_pCurrentEntity->curstate.sequence >=  m_pStudioHeader->numseq )
	{
		m_pCurrentEntity->curstate.sequence = 0;
	}

	pseqdesc = (mstudioseqdesc_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->seqindex ) + m_pCurrentEntity->curstate.sequence;

	f = StudioEstimateFrame( pseqdesc );

	if( m_pCurrentEntity->latched.prevframe > f )
	{
		//Con_DPrintf( "%f %f\n", m_pCurrentEntity->prevframe, f );
	}

	panim = StudioGetAnim( m_pSubModel, pseqdesc );
	StudioCalcRotations( pos, q, pseqdesc, panim, f );

	pbones = (mstudiobone_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->boneindex );

	for( i = 0; i < m_pStudioHeader->numbones; i++ )
	{
		for( j = 0; j < m_nCachedBones; j++ )
		{
			if( stricmp( pbones[i].name, m_nCachedBoneNames[j] ) == 0 )
			{
				MatrixCopy( m_rgCachedBoneTransform[j], (*m_pbonetransform)[i] );
				MatrixCopy( m_rgCachedLightTransform[j], (*m_plighttransform)[i] );
				break;
			}
		}
		if( j >= m_nCachedBones )
		{
			QuaternionMatrix( q[i], bonematrix );

			bonematrix[0][3] = pos[i][0];
			bonematrix[1][3] = pos[i][1];
			bonematrix[2][3] = pos[i][2];

			if( pbones[i].parent == -1 )
			{
				if( IEngineStudio.IsHardware() )
				{
					ConcatTransforms( (*m_protationmatrix), bonematrix, (*m_pbonetransform)[i] );

					// MatrixCopy should be faster...
					//ConcatTransforms( (*m_protationmatrix), bonematrix, (*m_plighttransform)[i] );
					MatrixCopy( (*m_pbonetransform)[i], (*m_plighttransform)[i] );
				}
				else
				{
					ConcatTransforms( (*m_paliastransform), bonematrix, (*m_pbonetransform)[i] );
					ConcatTransforms( (*m_protationmatrix), bonematrix, (*m_plighttransform)[i] );
				}

				// Apply client-side effects to the transformation matrix
				StudioFxTransform( m_pCurrentEntity, (*m_pbonetransform)[i] );
			} 
			else 
			{
				ConcatTransforms( (*m_pbonetransform)[pbones[i].parent], bonematrix, (*m_pbonetransform)[i] );
				ConcatTransforms( (*m_plighttransform)[pbones[i].parent], bonematrix, (*m_plighttransform)[i] );
			}
		}
	}
}

/*
====================
StudioDrawModel

====================
*/
int CStudioModelRenderer::StudioDrawModel( int flags )
{
	alight_t lighting;
	vec3_t dir;
	cl_entity_t *viewmodel;
	int expectedModelIndex;
	qboolean sameViewModelEntity;
	qboolean isViewModel;

	m_pCurrentEntity = IEngineStudio.GetCurrentEntity();
	IEngineStudio.GetTimes( &m_nFrameCount, &m_clTime, &m_clOldTime );
	IEngineStudio.GetViewInfo( m_vRenderOrigin, m_vUp, m_vRight, m_vNormal );
	IEngineStudio.GetAliasScale( &m_fSoftwareXScale, &m_fSoftwareYScale );

	if( m_pCurrentEntity->curstate.renderfx == kRenderFxDeadPlayer )
	{
		entity_state_t deadplayer;

		int result;
		int save_interp;

		if( m_pCurrentEntity->curstate.renderamt <= 0 || m_pCurrentEntity->curstate.renderamt > gEngfuncs.GetMaxClients() )
			return 0;

		// get copy of player
		deadplayer = *( IEngineStudio.GetPlayerState( m_pCurrentEntity->curstate.renderamt - 1 ) ); //cl.frames[cl.parsecount & CL_UPDATE_MASK].playerstate[m_pCurrentEntity->curstate.renderamt - 1];

		// clear weapon, movement state
		deadplayer.number = m_pCurrentEntity->curstate.renderamt;
		deadplayer.weaponmodel = 0;
		deadplayer.gaitsequence = 0;

		deadplayer.movetype = MOVETYPE_NONE;
		VectorCopy( m_pCurrentEntity->curstate.angles, deadplayer.angles );
		VectorCopy( m_pCurrentEntity->curstate.origin, deadplayer.origin );

		save_interp = m_fDoInterp;
		m_fDoInterp = 0;
		
		// draw as though it were a player
		result = StudioDrawPlayer( flags, &deadplayer );
		
		m_fDoInterp = save_interp;
		return result;
	}

	m_pRenderModel = m_pCurrentEntity->model;
	m_pStudioHeader = (studiohdr_t *)IEngineStudio.Mod_Extradata( m_pRenderModel );
	IEngineStudio.StudioSetHeader( m_pStudioHeader );
	IEngineStudio.SetRenderModel( m_pRenderModel );

	/*
	 * Resolve the active viewmodel before the ordinary bbox early-out. A
	 * first-person weapon can be rejected by the world-space bbox test even
	 * though its Studio pose is needed for the melee sweep capture.
	 */
	viewmodel = gEngfuncs.GetViewModel ? gEngfuncs.GetViewModel() : NULL;
	expectedModelIndex = Trail3D_CrowbarCaptureModelIndex();
	/*
	 * Identify the actual viewmodel entity. Matching only its model index can
	 * accidentally accept another Studio entity that happens to use the same
	 * model; the viewmodel entity index is local-player-index + 1, not zero.
	 */
	sameViewModelEntity = viewmodel && m_pCurrentEntity &&
		( m_pCurrentEntity == viewmodel ||
			m_pCurrentEntity->index == viewmodel->index );
	isViewModel = sameViewModelEntity && expectedModelIndex > 0 &&
		m_pCurrentEntity->curstate.modelindex == expectedModelIndex;

	StudioSetUpTransform( 0 );

	if( flags & STUDIO_RENDER )
	{
		/*
		 * The ordinary studio bbox is built from the carrier's frozen animation,
		 * not the articulated physics pose. A valid ragdoll can extend outside
		 * that box, so rejecting it here prevents StudioSetupBones() from ever
		 * applying the authoritative networked bone transforms.
		 */
		const qboolean hasFreshRagdollPose =
			m_pCurrentEntity->index > 0 &&
			IEngineStudio.IsHardware() &&
			Ragdoll_HasFreshPose( m_pCurrentEntity->index );

		if( !hasFreshRagdollPose &&
			!( Trail3D_CrowbarCapturePending() && isViewModel ) &&
			!IEngineStudio.StudioCheckBBox() )
			return 0;

		( *m_pModelsDrawn )++;
		( *m_pStudioModelCount )++; // render data cache cookie

		if( m_pStudioHeader->numbodyparts == 0 )
			return 1;
	}

	if( m_pCurrentEntity->curstate.movetype == MOVETYPE_FOLLOW )
	{
		StudioMergeBones( m_pRenderModel );
	}
	else
	{
		StudioSetupBones();
	}


	// Sample the final pose regardless of which renderer owns Studio drawing.
	CaptureTrail3DPose();
	StudioSaveBones();

	if( flags & STUDIO_EVENTS )
	{
		StudioCalcAttachments();
		IEngineStudio.StudioClientEvents();
		// copy attachments into global entity array
		if( m_pCurrentEntity->index > 0 )
		{
			cl_entity_t *ent = gEngfuncs.GetEntityByIndex( m_pCurrentEntity->index );

			memcpy( ent->attachment, m_pCurrentEntity->attachment, sizeof(vec3_t) * 4 );
		}
	}

	if( flags & STUDIO_RENDER )
	{
		lighting.plightvec = dir;
		IEngineStudio.StudioDynamicLight( m_pCurrentEntity, &lighting );

		IEngineStudio.StudioEntityLight( &lighting );

		// model and frame independant
		IEngineStudio.StudioSetupLighting( &lighting );

		// get remap colors
		m_nTopColor = m_pCurrentEntity->curstate.colormap & 0xFF;
		m_nBottomColor = ( m_pCurrentEntity->curstate.colormap & 0xFF00 ) >> 8;

		IEngineStudio.StudioSetRemapColors( m_nTopColor, m_nBottomColor );

		StudioRenderModel();
	}

	return 1;
}

/*
====================
StudioEstimateGait

====================
*/
void CStudioModelRenderer::StudioEstimateGait( entity_state_t *pplayer )
{
	float dt;
	vec3_t est_velocity;

	dt = ( m_clTime - m_clOldTime );
	if( dt < 0.0f )
		dt = 0.0f;
	else if( dt > 1.0f )
		dt = 1.0f;

	if( dt == 0 || m_pPlayerInfo->renderframe == m_nFrameCount )
	{
		m_flGaitMovement = 0;
		return;
	}

	// VectorAdd( pplayer->velocity, pplayer->prediction_error, est_velocity );
	if( m_fGaitEstimation )
	{
		VectorSubtract( m_pCurrentEntity->origin, m_pPlayerInfo->prevgaitorigin, est_velocity );
		VectorCopy( m_pCurrentEntity->origin, m_pPlayerInfo->prevgaitorigin );
		m_flGaitMovement = Length( est_velocity );
		if( dt <= 0 || m_flGaitMovement / dt < 5 )
		{
			m_flGaitMovement = 0;
			est_velocity[0] = 0;
			est_velocity[1] = 0;
		}
	}
	else
	{
		VectorCopy( pplayer->velocity, est_velocity );
		m_flGaitMovement = Length( est_velocity ) * dt;
	}

	if( est_velocity[1] == 0 && est_velocity[0] == 0 )
	{
		float flYawDiff = m_pCurrentEntity->angles[YAW] - m_pPlayerInfo->gaityaw;
		flYawDiff = flYawDiff - (int)( flYawDiff / 360.0f ) * 360.0f;
		if( flYawDiff > 180.0f )
			flYawDiff -= 360.0f;
		if( flYawDiff < -180.0f )
			flYawDiff += 360.0f;

		if( dt < 0.25f )
			flYawDiff *= dt * 4.0f;
		else
			flYawDiff *= dt;

		m_pPlayerInfo->gaityaw += flYawDiff;
		m_pPlayerInfo->gaityaw = m_pPlayerInfo->gaityaw - (int)( m_pPlayerInfo->gaityaw / 360.0f ) * 360.0f;

		m_flGaitMovement = 0;
	}
	else
	{
		m_pPlayerInfo->gaityaw = ( atan2( est_velocity[1], est_velocity[0] ) * 180.0f / M_PI_F );
		if( m_pPlayerInfo->gaityaw > 180.0f )
			m_pPlayerInfo->gaityaw = 180.0f;
		if( m_pPlayerInfo->gaityaw < -180.0f )
			m_pPlayerInfo->gaityaw = -180.0f;
	}
}

/*
====================
StudioProcessGait

====================
*/
void CStudioModelRenderer::StudioProcessGait( entity_state_t *pplayer )
{
	mstudioseqdesc_t *pseqdesc;
	float dt;
	int iBlend;
	float flYaw;	 // view direction relative to movement

	if( m_pCurrentEntity->curstate.sequence >= m_pStudioHeader->numseq )
	{
		m_pCurrentEntity->curstate.sequence = 0;
	}

	pseqdesc = (mstudioseqdesc_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->seqindex ) + m_pCurrentEntity->curstate.sequence;

	StudioPlayerBlend( pseqdesc, &iBlend, &m_pCurrentEntity->angles[PITCH] );

	m_pCurrentEntity->latched.prevangles[PITCH] = m_pCurrentEntity->angles[PITCH];
	m_pCurrentEntity->curstate.blending[0] = iBlend;
	m_pCurrentEntity->latched.prevblending[0] = m_pCurrentEntity->curstate.blending[0];
	m_pCurrentEntity->latched.prevseqblending[0] = m_pCurrentEntity->curstate.blending[0];

	// Con_DPrintf( "%f %d\n", m_pCurrentEntity->angles[PITCH], m_pCurrentEntity->blending[0] );

	dt = ( m_clTime - m_clOldTime );
	if( dt < 0.0f )
		dt = 0.0f;
	else if( dt > 1.0f )
		dt = 1.0f;

	StudioEstimateGait( pplayer );

	// Con_DPrintf( "%f %f\n", m_pCurrentEntity->angles[YAW], m_pPlayerInfo->gaityaw );

	// calc side to side turning
	flYaw = m_pCurrentEntity->angles[YAW] - m_pPlayerInfo->gaityaw;
	flYaw = flYaw - (int)( flYaw / 360.0f ) * 360.0f;
	if( flYaw < -180.0f )
		flYaw = flYaw + 360.0f;
	if( flYaw > 180.0f )
		flYaw = flYaw - 360.0f;

	if( flYaw > 120.0f )
	{
		m_pPlayerInfo->gaityaw = m_pPlayerInfo->gaityaw - 180.0f;
		m_flGaitMovement = -m_flGaitMovement;
		flYaw = flYaw - 180.0f;
	}
	else if( flYaw < -120.0f )
	{
		m_pPlayerInfo->gaityaw = m_pPlayerInfo->gaityaw + 180.0f;
		m_flGaitMovement = -m_flGaitMovement;
		flYaw = flYaw + 180.0f;
	}

	// adjust torso
	m_pCurrentEntity->curstate.controller[0] = ( ( flYaw / 4.0f ) + 30.0f ) / ( 60.0f / 255.0f );
	m_pCurrentEntity->curstate.controller[1] = ( ( flYaw / 4.0f ) + 30.0f ) / ( 60.0f / 255.0f );
	m_pCurrentEntity->curstate.controller[2] = ( ( flYaw / 4.0f ) + 30.0f ) / ( 60.0f / 255.0f );
	m_pCurrentEntity->curstate.controller[3] = ( ( flYaw / 4.0f ) + 30.0f ) / ( 60.0f / 255.0f );
	m_pCurrentEntity->latched.prevcontroller[0] = m_pCurrentEntity->curstate.controller[0];
	m_pCurrentEntity->latched.prevcontroller[1] = m_pCurrentEntity->curstate.controller[1];
	m_pCurrentEntity->latched.prevcontroller[2] = m_pCurrentEntity->curstate.controller[2];
	m_pCurrentEntity->latched.prevcontroller[3] = m_pCurrentEntity->curstate.controller[3];

	m_pCurrentEntity->angles[YAW] = m_pPlayerInfo->gaityaw;
	if( m_pCurrentEntity->angles[YAW] < -0.0f )
		m_pCurrentEntity->angles[YAW] += 360.0f;
	m_pCurrentEntity->latched.prevangles[YAW] = m_pCurrentEntity->angles[YAW];

	if( pplayer->gaitsequence >= m_pStudioHeader->numseq )
	{
		pplayer->gaitsequence = 0;
	}

	pseqdesc = (mstudioseqdesc_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->seqindex ) + pplayer->gaitsequence;

	// calc gait frame
	if( pseqdesc->linearmovement[0] > 0 )
	{
		m_pPlayerInfo->gaitframe += ( m_flGaitMovement / pseqdesc->linearmovement[0] ) * pseqdesc->numframes;
	}
	else
	{
		m_pPlayerInfo->gaitframe += pseqdesc->fps * dt;
	}

	// do modulo
	m_pPlayerInfo->gaitframe = m_pPlayerInfo->gaitframe - (int)(m_pPlayerInfo->gaitframe / pseqdesc->numframes) * pseqdesc->numframes;
	if( m_pPlayerInfo->gaitframe < 0 )
		m_pPlayerInfo->gaitframe += pseqdesc->numframes;
}

/*
====================
StudioDrawPlayer

====================
*/
int CStudioModelRenderer::StudioDrawPlayer( int flags, entity_state_t *pplayer )
{
	alight_t lighting;
	vec3_t dir;

	m_pCurrentEntity = IEngineStudio.GetCurrentEntity();
	IEngineStudio.GetTimes( &m_nFrameCount, &m_clTime, &m_clOldTime );
	IEngineStudio.GetViewInfo( m_vRenderOrigin, m_vUp, m_vRight, m_vNormal );
	IEngineStudio.GetAliasScale( &m_fSoftwareXScale, &m_fSoftwareYScale );

	// Con_DPrintf( "DrawPlayer %d\n", m_pCurrentEntity->blending[0] );

	// Con_DPrintf( "DrawPlayer %d %d (%d)\n", m_nFrameCount, pplayer->player_index, m_pCurrentEntity->curstate.sequence );

	// Con_DPrintf("Player %.2f %.2f %.2f\n", pplayer->velocity[0], pplayer->velocity[1], pplayer->velocity[2] );

	m_nPlayerIndex = pplayer->number - 1;

	if( m_nPlayerIndex < 0 || m_nPlayerIndex >= gEngfuncs.GetMaxClients() )
		return 0;

	m_pRenderModel = IEngineStudio.SetupPlayerModel( m_nPlayerIndex );
	if( m_pRenderModel == NULL )
		return 0;

	m_pStudioHeader = (studiohdr_t *)IEngineStudio.Mod_Extradata( m_pRenderModel );
	IEngineStudio.StudioSetHeader( m_pStudioHeader );
	IEngineStudio.SetRenderModel( m_pRenderModel );

	if( pplayer->gaitsequence )
	{
		vec3_t orig_angles;
		m_pPlayerInfo = IEngineStudio.PlayerInfo( m_nPlayerIndex );

		VectorCopy( m_pCurrentEntity->angles, orig_angles );

		StudioProcessGait( pplayer );

		m_pPlayerInfo->gaitsequence = pplayer->gaitsequence;
		m_pPlayerInfo = NULL;

		StudioSetUpTransform( 0 );
		VectorCopy( orig_angles, m_pCurrentEntity->angles );
	}
	else
	{
		m_pCurrentEntity->curstate.controller[0] = 127;
		m_pCurrentEntity->curstate.controller[1] = 127;
		m_pCurrentEntity->curstate.controller[2] = 127;
		m_pCurrentEntity->curstate.controller[3] = 127;
		m_pCurrentEntity->latched.prevcontroller[0] = m_pCurrentEntity->curstate.controller[0];
		m_pCurrentEntity->latched.prevcontroller[1] = m_pCurrentEntity->curstate.controller[1];
		m_pCurrentEntity->latched.prevcontroller[2] = m_pCurrentEntity->curstate.controller[2];
		m_pCurrentEntity->latched.prevcontroller[3] = m_pCurrentEntity->curstate.controller[3];

		m_pPlayerInfo = IEngineStudio.PlayerInfo( m_nPlayerIndex );
		m_pPlayerInfo->gaitsequence = 0;

		StudioSetUpTransform( 0 );
	}

	if( flags & STUDIO_RENDER )
	{
		// see if the bounding box lets us trivially reject, also sets
		if( !IEngineStudio.StudioCheckBBox () )
			return 0;

		( *m_pModelsDrawn )++;
		( *m_pStudioModelCount )++; // render data cache cookie

		if( m_pStudioHeader->numbodyparts == 0 )
			return 1;
	}

	m_pPlayerInfo = IEngineStudio.PlayerInfo( m_nPlayerIndex );
	StudioSetupBones();
	StudioSaveBones();
	m_pPlayerInfo->renderframe = m_nFrameCount;

	m_pPlayerInfo = NULL;

	if( flags & STUDIO_EVENTS )
	{
		StudioCalcAttachments();
		IEngineStudio.StudioClientEvents();
		// copy attachments into global entity array
		if( m_pCurrentEntity->index > 0 )
		{
			cl_entity_t *ent = gEngfuncs.GetEntityByIndex( m_pCurrentEntity->index );

			memcpy( ent->attachment, m_pCurrentEntity->attachment, sizeof(vec3_t) * 4 );
		}
	}

	if( flags & STUDIO_RENDER )
	{
		if( m_pCvarHiModels->value && m_pRenderModel != m_pCurrentEntity->model )
		{
			// show highest resolution multiplayer model
			m_pCurrentEntity->curstate.body = 255;
		}

		if( !( m_pCvarDeveloper->value == 0 && gEngfuncs.GetMaxClients() == 1 ) && ( m_pRenderModel == m_pCurrentEntity->model ) )
		{
			m_pCurrentEntity->curstate.body = 1; // force helmet
		}

		lighting.plightvec = dir;
		IEngineStudio.StudioDynamicLight( m_pCurrentEntity, &lighting );

		IEngineStudio.StudioEntityLight( &lighting );

		// model and frame independant
		IEngineStudio.StudioSetupLighting( &lighting );

		m_pPlayerInfo = IEngineStudio.PlayerInfo( m_nPlayerIndex );

		// get remap colors
		m_nTopColor = m_pPlayerInfo->topcolor;
		m_nBottomColor = m_pPlayerInfo->bottomcolor;
		if( m_nTopColor < 0 )
			m_nTopColor = 0;
		if( m_nTopColor > 360 )
			m_nTopColor = 360;
		if( m_nBottomColor < 0 )
			m_nBottomColor = 0;
		if( m_nBottomColor > 360 )
			m_nBottomColor = 360;

		IEngineStudio.StudioSetRemapColors( m_nTopColor, m_nBottomColor );

		StudioRenderModel();
		m_pPlayerInfo = NULL;

		if( pplayer->weaponmodel )
		{
			cl_entity_t saveent = *m_pCurrentEntity;

			model_t *pweaponmodel = IEngineStudio.GetModelByIndex( pplayer->weaponmodel );

			m_pStudioHeader = (studiohdr_t *)IEngineStudio.Mod_Extradata( pweaponmodel );
			IEngineStudio.StudioSetHeader( m_pStudioHeader );

			StudioMergeBones( pweaponmodel );

			IEngineStudio.StudioSetupLighting( &lighting );

			StudioRenderModel();

			StudioCalcAttachments();

			*m_pCurrentEntity = saveent;
		}
	}

	return 1;
}

/*
====================
StudioCalcAttachments

====================
*/
void CStudioModelRenderer::StudioCalcAttachments( void )
{
	int i;
	mstudioattachment_t *pattachment;

	if( m_pStudioHeader->numattachments > 4 )
	{
		gEngfuncs.Con_DPrintf( "Too many attachments on %s\n", m_pCurrentEntity->model->name );
		exit( -1 );
	}

	// calculate attachment points
	pattachment = (mstudioattachment_t *)( (byte *)m_pStudioHeader + m_pStudioHeader->attachmentindex );
	for( i = 0; i < m_pStudioHeader->numattachments; i++ )
	{
		VectorTransform( pattachment[i].org, (*m_plighttransform)[pattachment[i].bone], m_pCurrentEntity->attachment[i] );
	}
}

/*
====================
StudioRenderModel

====================
*/
void CStudioModelRenderer::StudioRenderModel( void )
{
	IEngineStudio.SetChromeOrigin();
	IEngineStudio.SetForceFaceFlags( 0 );

	if( m_pCurrentEntity->curstate.renderfx == kRenderFxGlowShell )
	{
		m_pCurrentEntity->curstate.renderfx = kRenderFxNone;
		StudioRenderFinal();

		if( !IEngineStudio.IsHardware() )
		{
			gEngfuncs.pTriAPI->RenderMode( kRenderTransAdd );
		}

		IEngineStudio.SetForceFaceFlags( STUDIO_NF_CHROME );

		gEngfuncs.pTriAPI->SpriteTexture( m_pChromeSprite, 0 );
		m_pCurrentEntity->curstate.renderfx = kRenderFxGlowShell;

		StudioRenderFinal();
		if( !IEngineStudio.IsHardware() )
		{
			gEngfuncs.pTriAPI->RenderMode( kRenderNormal );
		}
	}
	else
	{
		StudioRenderFinal();
	}
}

/*
====================
StudioRenderFinal_Software

====================
*/
void CStudioModelRenderer::StudioRenderFinal_Software( void )
{
	int i;

	// Note, rendermode set here has effect in SW
	IEngineStudio.SetupRenderer( 0 ); 

	if( m_pCvarDrawEntities->value == 2 )
	{
		IEngineStudio.StudioDrawBones();
	}
	else if( m_pCvarDrawEntities->value == 3 )
	{
		IEngineStudio.StudioDrawHulls();
	}
	else
	{
		for( i = 0; i < m_pStudioHeader->numbodyparts; i++ )
		{
			IEngineStudio.StudioSetupModel( i, (void **)&m_pBodyPart, (void **)&m_pSubModel );
			IEngineStudio.StudioDrawPoints();
		}

	}

	if( m_pCvarDrawEntities->value == 4 )
	{
		gEngfuncs.pTriAPI->RenderMode( kRenderTransAdd );
		IEngineStudio.StudioDrawHulls();
		gEngfuncs.pTriAPI->RenderMode( kRenderNormal );
	}

	if( m_pCvarDrawEntities->value == 5 )
	{
		IEngineStudio.StudioDrawAbsBBox();
	}

	IEngineStudio.RestoreRenderer();

	// TriAPI vertices are world-space; draw only after the studio renderer
	// has restored the view transform and render state.
	if( m_pCvarDrawEntities->value != 2 && m_pCvarDrawEntities->value != 3 )
		StudioDrawBlobShadow(
			m_pCurrentEntity,
			g_BlobShadowStudioEntity == m_pCurrentEntity->index ?
				g_BlobShadowStudioOrigin : m_pCurrentEntity->origin
		);
}

/*
====================
StudioRenderFinal_Hardware

====================
*/
void CStudioModelRenderer::StudioRenderFinal_Hardware( void )
{
	int i;
	int rendermode;

	rendermode = IEngineStudio.GetForceFaceFlags() ? kRenderTransAdd : m_pCurrentEntity->curstate.rendermode;
	IEngineStudio.SetupRenderer( rendermode );

	if( m_pCvarDrawEntities->value == 2 )
	{
		IEngineStudio.StudioDrawBones();
	}
	else if( m_pCvarDrawEntities->value == 3 )
	{
		IEngineStudio.StudioDrawHulls();
	}
	else
	{
		for( i = 0; i < m_pStudioHeader->numbodyparts; i++ )
		{
			IEngineStudio.StudioSetupModel( i, (void **)&m_pBodyPart, (void **)&m_pSubModel );

			if( m_fDoInterp )
			{
				// interpolation messes up bounding boxes.
				m_pCurrentEntity->trivial_accept = 0; 
			}

			IEngineStudio.GL_SetRenderMode( rendermode );
			IEngineStudio.StudioDrawPoints();
			IEngineStudio.GL_StudioDrawShadow();
		}

	}

	if( m_pCvarDrawEntities->value == 4 )
	{
		gEngfuncs.pTriAPI->RenderMode( kRenderTransAdd );
		IEngineStudio.StudioDrawHulls();
		gEngfuncs.pTriAPI->RenderMode( kRenderNormal );
	}

	if( m_pCvarDrawEntities->value == 5 )
	{
		IEngineStudio.StudioDrawAbsBBox();
	}

	// Queue impacts for the renderer-owned studio decal pass.
	if( m_pCvarDrawEntities->value != 2 && m_pCvarDrawEntities->value != 3 )
		StudioPrepareRagdollImpactMarks( this );

	IEngineStudio.RestoreRenderer();

	// TriAPI vertices are world-space; draw only after the studio renderer
	// has restored the view transform and render state.
	if( m_pCvarDrawEntities->value != 2 && m_pCvarDrawEntities->value != 3 )
	{
		StudioDrawBlobShadow(
			m_pCurrentEntity,
			g_BlobShadowStudioEntity == m_pCurrentEntity->index ?
				g_BlobShadowStudioOrigin : m_pCurrentEntity->origin
		);
	}
}

/*
====================
StudioRenderFinal

====================
*/
void CStudioModelRenderer::StudioRenderFinal( void )
{
	if( IEngineStudio.IsHardware() )
	{
		StudioRenderFinal_Hardware();
	}
	else
	{
		StudioRenderFinal_Software();
	}
}
