/*
 * env_weather.cpp - map-controlled rain and snow settings
 *
 * This is original Half-Life SDK glue for the Xash3D renderer's r_weather
 * controls. The renderer-side particle algorithms are adapted separately
 * under the renderer's GPL license.
 */

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "gamerules.h"
#include "env_weather.h"

#define SF_RAINMODIFY_CONSTANT BIT( 0 )

struct env_weather_state_t
{
	int enabled;
	int mode;
	int density;
	int distance;
	int height;
	float windX;
	float windY;
	float randomX;
	float randomY;
};

static int gmsgEnvWeather = 0;
static env_weather_state_t g_EnvWeatherState =
{
	0, 0, 800, 1000, 1024, 0.0f, 0.0f, 0.0f, 0.0f
};

static float EnvWeather_Clamp( float value, float minimum, float maximum )
{
	if( value < minimum ) return minimum;
	if( value > maximum ) return maximum;
	return value;
}

static int EnvWeather_ClampInt( int value, int minimum, int maximum )
{
	if( value < minimum ) return minimum;
	if( value > maximum ) return maximum;
	return value;
}

static void EnvWeather_EnsureMessage( void )
{
	if( gmsgEnvWeather <= 0 )
		gmsgEnvWeather = REG_USER_MSG( "EnvWeather", -1 );
}

static void EnvWeather_WriteState( int destination, edict_t *pClient, float fadeTime )
{
	if( gmsgEnvWeather <= 0 )
		return;

	MESSAGE_BEGIN( destination, gmsgEnvWeather, NULL, pClient );
		WRITE_BYTE( g_EnvWeatherState.enabled ? 1 : 0 );
		WRITE_BYTE( g_EnvWeatherState.mode );
		WRITE_SHORT( g_EnvWeatherState.density );
		WRITE_SHORT( g_EnvWeatherState.distance );
		WRITE_SHORT( g_EnvWeatherState.height );
		WRITE_SHORT( (int)( g_EnvWeatherState.windX * 8.0f ) );
		WRITE_SHORT( (int)( g_EnvWeatherState.windY * 8.0f ) );
		WRITE_SHORT( (int)( g_EnvWeatherState.randomX * 8.0f ) );
		WRITE_SHORT( (int)( g_EnvWeatherState.randomY * 8.0f ) );
		WRITE_SHORT( (int)( EnvWeather_Clamp( fadeTime, 0.0f, 25.0f ) * 10.0f ) );
	MESSAGE_END();
}

class CEnvRain : public CPointEntity
{
public:
	CEnvRain() :
		m_iMode( 0 ), m_iDensity( 800 ), m_iDistance( 1000 ), m_iHeight( 1024 ),
		m_flWindX( 0.0f ), m_flWindY( 0.0f ),
		m_flRandomX( 12.0f ), m_flRandomY( 12.0f ) {}

	void Spawn( void );
	void KeyValue( KeyValueData *pkvd );

private:
	int m_iMode;
	int m_iDensity;
	int m_iDistance;
	int m_iHeight;
	float m_flWindX;
	float m_flWindY;
	float m_flRandomX;
	float m_flRandomY;
};

LINK_ENTITY_TO_CLASS( env_rain, CEnvRain );

void CEnvRain::Spawn( void )
{
	pev->solid = SOLID_NOT;
	pev->movetype = MOVETYPE_NONE;

	g_EnvWeatherState.enabled = TRUE;
	g_EnvWeatherState.mode = EnvWeather_ClampInt( m_iMode, 0, 1 );
	g_EnvWeatherState.density = EnvWeather_ClampInt( m_iDensity, 0, 5000 );
	g_EnvWeatherState.distance = EnvWeather_ClampInt( m_iDistance, 128, 8192 );
	g_EnvWeatherState.height = EnvWeather_ClampInt( m_iHeight, 128, 8192 );
	g_EnvWeatherState.windX = EnvWeather_Clamp( m_flWindX, -512.0f, 512.0f );
	g_EnvWeatherState.windY = EnvWeather_Clamp( m_flWindY, -512.0f, 512.0f );
	g_EnvWeatherState.randomX = EnvWeather_Clamp( m_flRandomX, 0.0f, 512.0f );
	g_EnvWeatherState.randomY = EnvWeather_Clamp( m_flRandomY, 0.0f, 512.0f );

	EnvWeather_WriteState( MSG_ALL, (edict_t *)NULL, 0.0f );
}

void CEnvRain::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "m_iMode" ) )
	{
		m_iMode = atoi( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flDistance" ) )
	{
		m_iDistance = (int)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flHeight" ) )
	{
		m_iHeight = (int)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_iDripsPerSecond" ) )
	{
		m_iDensity = atoi( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flWindX" ) )
	{
		m_flWindX = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flWindY" ) )
	{
		m_flWindY = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flRandX" ) )
	{
		m_flRandomX = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flRandY" ) )
	{
		m_flRandomY = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else
		CPointEntity::KeyValue( pkvd );
}

class CEnvRainModify : public CPointEntity
{
public:
	CEnvRainModify() :
		m_iDensity( 800 ), m_iDistance( -1 ), m_iHeight( -1 ), m_iMode( -1 ),
		m_flWindX( 0.0f ), m_flWindY( 0.0f ),
		m_flRandomX( 12.0f ), m_flRandomY( 12.0f ), m_flFadeTime( 0.0f ) {}

	void Spawn( void );
	void KeyValue( KeyValueData *pkvd );
	void Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value );

private:
	void Apply( void );
	int m_iDensity;
	int m_iDistance;
	int m_iHeight;
	int m_iMode;
	float m_flWindX;
	float m_flWindY;
	float m_flRandomX;
	float m_flRandomY;
	float m_flFadeTime;
};

LINK_ENTITY_TO_CLASS( env_rainmodify, CEnvRainModify );

void CEnvRainModify::Spawn( void )
{
	pev->solid = SOLID_NOT;
	pev->movetype = MOVETYPE_NONE;

	if( g_pGameRules && g_pGameRules->IsMultiplayer() )
		SetBits( pev->spawnflags, SF_RAINMODIFY_CONSTANT );

	if( FStringNull( pev->targetname ) )
		SetBits( pev->spawnflags, SF_RAINMODIFY_CONSTANT );

	if( FBitSet( pev->spawnflags, SF_RAINMODIFY_CONSTANT ))
		Apply();
	else
		SetUse( &CEnvRainModify::Use );
}

void CEnvRainModify::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "m_iDripsPerSecond" ) )
	{
		m_iDensity = atoi( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flDistance" ) )
	{
		m_iDistance = (int)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flHeight" ) )
	{
		m_iHeight = (int)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_iMode" ) )
	{
		m_iMode = atoi( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flWindX" ) )
	{
		m_flWindX = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flWindY" ) )
	{
		m_flWindY = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flRandX" ) )
	{
		m_flRandomX = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flRandY" ) )
	{
		m_flRandomY = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "m_flTime" ) )
	{
		m_flFadeTime = (float)atof( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else
		CPointEntity::KeyValue( pkvd );
}

void CEnvRainModify::Apply( void )
{
	if( m_iMode >= 0 )
		g_EnvWeatherState.mode = EnvWeather_ClampInt( m_iMode, 0, 1 );
	if( m_iDistance > 0 )
		g_EnvWeatherState.distance = EnvWeather_ClampInt( m_iDistance, 128, 8192 );
	if( m_iHeight > 0 )
		g_EnvWeatherState.height = EnvWeather_ClampInt( m_iHeight, 128, 8192 );

	g_EnvWeatherState.enabled = TRUE;
	g_EnvWeatherState.density = EnvWeather_ClampInt( m_iDensity, 0, 5000 );
	g_EnvWeatherState.windX = EnvWeather_Clamp( m_flWindX, -512.0f, 512.0f );
	g_EnvWeatherState.windY = EnvWeather_Clamp( m_flWindY, -512.0f, 512.0f );
	g_EnvWeatherState.randomX = EnvWeather_Clamp( m_flRandomX, 0.0f, 512.0f );
	g_EnvWeatherState.randomY = EnvWeather_Clamp( m_flRandomY, 0.0f, 512.0f );

	EnvWeather_WriteState( MSG_ALL, (edict_t *)NULL, m_flFadeTime );
}

void CEnvRainModify::Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value )
{
	(void)pActivator;
	(void)pCaller;
	(void)value;

	if( FBitSet( pev->spawnflags, SF_RAINMODIFY_CONSTANT ))
		return;

	if( useType == USE_OFF )
	{
		g_EnvWeatherState.enabled = FALSE;
		EnvWeather_WriteState( MSG_ALL, (edict_t *)NULL, m_flFadeTime );
		return;
	}
	if( useType == USE_TOGGLE && g_EnvWeatherState.enabled )
	{
		g_EnvWeatherState.enabled = FALSE;
		EnvWeather_WriteState( MSG_ALL, (edict_t *)NULL, m_flFadeTime );
		return;
	}

	Apply();
}

void EnvWeather_Init( void )
{
	EnvWeather_EnsureMessage();
	EnvWeather_WriteState( MSG_ALL, (edict_t *)NULL, 0.0f );
}

void EnvWeather_ResetState( void )
{
	g_EnvWeatherState.enabled = FALSE;
	g_EnvWeatherState.mode = 0;
	g_EnvWeatherState.density = 800;
	g_EnvWeatherState.distance = 1000;
	g_EnvWeatherState.height = 1024;
	g_EnvWeatherState.windX = 0.0f;
	g_EnvWeatherState.windY = 0.0f;
	g_EnvWeatherState.randomX = 0.0f;
	g_EnvWeatherState.randomY = 0.0f;
}

void EnvWeather_SendToClient( edict_t *pClient )
{
	EnvWeather_WriteState( MSG_ONE, pClient, 0.0f );
}
