#include "extdll.h"
#include "util.h"
#include "cbase.h"

#define SF_ENVSKY_START_OFF (1 << 0)

// 3D skybox camera. The renderer consumes EF_SKYCAMERA and interprets
// fuser2 as an optional horizontal FOV and scale as the skybox scale.
class CEnvSky : public CPointEntity
{
public:
	void Spawn( void );
	void KeyValue( KeyValueData *pkvd );
	void Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value );
};

LINK_ENTITY_TO_CLASS( env_sky, CEnvSky )

void CEnvSky::Spawn( void )
{
	PRECACHE_MODEL( "sprites/null.spr" );
	SET_MODEL( edict(), "sprites/null.spr" );

	pev->solid = SOLID_NOT;
	pev->movetype = MOVETYPE_NONE;
	pev->renderamt = 0;
	pev->rendermode = kRenderTransTexture;
	UTIL_SetSize( pev, g_vecZero, g_vecZero );
	UTIL_SetOrigin( pev, pev->origin );

	// Hammer supplies the default, but keep maps without an explicit scale
	// usable as well.
	if( pev->scale <= 0.0f )
		pev->scale = 16.0f;

	if( !( pev->spawnflags & SF_ENVSKY_START_OFF ) )
		SetBits( pev->effects, EF_MERGE_VISIBILITY | EF_SKYCAMERA );
	else
		ClearBits( pev->effects, EF_MERGE_VISIBILITY | EF_SKYCAMERA );
}

void CEnvSky::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "fov" ) )
	{
		pev->fuser2 = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "scale" ) )
	{
		pev->scale = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else
		CPointEntity::KeyValue( pkvd );
}

void CEnvSky::Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value )
{
	int active = FBitSet( pev->effects, EF_SKYCAMERA );

	switch( useType )
	{
	case USE_ON: active = TRUE; break;
	case USE_OFF: active = FALSE; break;
	case USE_TOGGLE: active = !active; break;
	case USE_SET: active = value >= 0.5f; break;
	default: return;
	}

	if( active )
		SetBits( pev->effects, EF_MERGE_VISIBILITY | EF_SKYCAMERA );
	else
		ClearBits( pev->effects, EF_MERGE_VISIBILITY | EF_SKYCAMERA );
}
