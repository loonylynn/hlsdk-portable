//========= Copyright (c) 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

#include <assert.h>
#include "hud.h"
#include "cl_util.h"
#include "const.h"
#include "com_model.h"
#include "studio.h"
#include "entity_state.h"
#include "cl_entity.h"
#include "dlight.h"
#include "triangleapi.h"

#include <stdio.h>
#include <string.h>

#include "studio_util.h"
#include "r_studioint.h"

#include "StudioModelRenderer.h"
#include "GameStudioModelRenderer.h"
#include "ragdoll.h"

//
// Override the StudioModelRender virtual member functions here to implement custom bone
// setup, blending, etc.
//

// Global engine <-> studio model rendering code interface
extern engine_studio_api_t IEngineStudio;

// The renderer object, created on the stack.
CGameStudioModelRenderer g_StudioRenderer;
/*
====================
CGameStudioModelRenderer

====================
*/
CGameStudioModelRenderer::CGameStudioModelRenderer( void )
{
}

////////////////////////////////////
// Hooks to class implementation
////////////////////////////////////

/*
====================
R_StudioDrawPlayer

====================
*/
int R_StudioDrawPlayer( int flags, entity_state_t *pplayer )
{
	return g_StudioRenderer.StudioDrawPlayer( flags, pplayer );
}

/*
====================
R_StudioDrawModel

====================
*/
int R_StudioDrawModel( int flags )
{
	return g_StudioRenderer.StudioDrawModel( flags );
}

static int R_StudioHasRagdollPose( int entityIndex )
{
	return IEngineStudio.IsHardware && IEngineStudio.IsHardware() &&
		Ragdoll_HasFreshPose( entityIndex );
}

static void R_StudioCaptureTrail3D(
	struct cl_entity_s *entity, struct model_s *model, void *studioHeader )
{
	g_StudioRenderer.CaptureTrail3DFromBuiltInRenderer(
		(cl_entity_t *)entity, (model_t *)model, (studiohdr_t *)studioHeader );
}


/*
====================
R_StudioInit

====================
*/
void R_StudioInit( void )
{
	g_StudioRenderer.Init();
}

// The simple drawing interface we'll pass back to the engine
r_studio_interface_t studio =
{
	STUDIO_INTERFACE_VERSION,
	R_StudioDrawModel,
	R_StudioDrawPlayer,
	R_StudioHasRagdollPose,
	R_StudioCaptureTrail3D,
};

static r_studio_interface_t studioLegacy =
{
	STUDIO_INTERFACE_VERSION_LEGACY,
	R_StudioDrawModel,
	R_StudioDrawPlayer,
	R_StudioHasRagdollPose,
	NULL,
};

/*
====================
HUD_GetStudioModelInterface

Export this function for the engine to use the studio renderer class to render objects.
====================
*/
extern "C" int DLLEXPORT HUD_GetStudioModelInterface( int version, struct r_studio_interface_s **ppinterface, struct engine_studio_api_s *pstudio )
{
	if ( version == STUDIO_INTERFACE_VERSION )
		*ppinterface = &studio;
	else if ( version == STUDIO_INTERFACE_VERSION_LEGACY )
		*ppinterface = &studioLegacy;
	else
		return 0;

	// Point the engine to the version-compatible callback table.

	// Copy in engine helper functions
	memcpy( &IEngineStudio, pstudio, sizeof( IEngineStudio ) );

	// Initialize local variables, etc.
	R_StudioInit();

	// Success
	return 1;
}
