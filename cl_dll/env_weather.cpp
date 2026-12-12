/*
 * env_weather.cpp - client bridge for map-controlled weather
 *
 * The renderer owns the particle simulation. This client-DLL message handler
 * only transfers map settings into the renderer's public console variables.
 */

#include "hud.h"
#include "cl_util.h"
#include "parsemsg.h"
#include "env_weather.h"

struct client_env_weather_state_t
{
	float mode;
	float density;
	float distance;
	float height;
	float windX;
	float windY;
	float randomX;
	float randomY;
};

static client_env_weather_state_t g_EnvWeatherCurrent = { 0, 800, 1000, 1024, 0, 0, 12, 12 };
static client_env_weather_state_t g_EnvWeatherStart = { 0, 800, 1000, 1024, 0, 0, 12, 12 };
static client_env_weather_state_t g_EnvWeatherTarget = { 0, 800, 1000, 1024, 0, 0, 12, 12 };
static double g_EnvWeatherFadeStart = 0.0;
static float g_EnvWeatherFadeDuration = 0.0f;
static int g_EnvWeatherFading = 0;

static float EnvWeather_ClientClamp( float value, float minimum, float maximum )
{
	if( value < minimum ) return minimum;
	if( value > maximum ) return maximum;
	return value;
}

static float EnvWeather_ReadCvar( const char *name, float fallback )
{
	if( !gEngfuncs.pfnGetCvarFloat )
		return fallback;

	return gEngfuncs.pfnGetCvarFloat( name );
}

static void EnvWeather_WriteCvars( const client_env_weather_state_t *state )
{
	if( !gEngfuncs.Cvar_SetValue )
		return;

	gEngfuncs.Cvar_SetValue( "r_weather", state->mode );
	gEngfuncs.Cvar_SetValue( "r_weather_density", state->density );
	gEngfuncs.Cvar_SetValue( "r_weather_distance", state->distance );
	gEngfuncs.Cvar_SetValue( "r_weather_height", state->height );
	gEngfuncs.Cvar_SetValue( "r_weather_wind_x", state->windX );
	gEngfuncs.Cvar_SetValue( "r_weather_wind_y", state->windY );
	gEngfuncs.Cvar_SetValue( "r_weather_random_x", state->randomX );
	gEngfuncs.Cvar_SetValue( "r_weather_random_y", state->randomY );
}

static void EnvWeather_ReadCurrentCvars( client_env_weather_state_t *state )
{
	state->mode = EnvWeather_ReadCvar( "r_weather", 0.0f );
	state->density = EnvWeather_ReadCvar( "r_weather_density", 800.0f );
	state->distance = EnvWeather_ReadCvar( "r_weather_distance", 1000.0f );
	state->height = EnvWeather_ReadCvar( "r_weather_height", 1024.0f );
	state->windX = EnvWeather_ReadCvar( "r_weather_wind_x", 0.0f );
	state->windY = EnvWeather_ReadCvar( "r_weather_wind_y", 0.0f );
	state->randomX = EnvWeather_ReadCvar( "r_weather_random_x", 12.0f );
	state->randomY = EnvWeather_ReadCvar( "r_weather_random_y", 12.0f );
}

static float EnvWeather_Lerp( float from, float to, float fraction )
{
	return from + (to - from) * fraction;
}

int EnvWeather_MsgFunc( const char *pszName, int iSize, void *pbuf )
{
	(void)pszName;
	if( !pbuf || iSize < 18 )
		return 0;

	BEGIN_READ( pbuf, iSize );
	int enabled = READ_BYTE() != 0;
	int mode = READ_BYTE();
	g_EnvWeatherTarget.density = (float)READ_SHORT();
	g_EnvWeatherTarget.distance = (float)READ_SHORT();
	g_EnvWeatherTarget.height = (float)READ_SHORT();
	g_EnvWeatherTarget.windX = (float)READ_SHORT() / 8.0f;
	g_EnvWeatherTarget.windY = (float)READ_SHORT() / 8.0f;
	g_EnvWeatherTarget.randomX = (float)READ_SHORT() / 8.0f;
	g_EnvWeatherTarget.randomY = (float)READ_SHORT() / 8.0f;
	g_EnvWeatherFadeDuration = (float)READ_SHORT() / 10.0f;

	g_EnvWeatherTarget.mode = enabled ? (mode == 1 ? 2.0f : 1.0f) : 0.0f;
	g_EnvWeatherTarget.density = EnvWeather_ClientClamp( g_EnvWeatherTarget.density, 0.0f, 5000.0f );
	g_EnvWeatherTarget.distance = EnvWeather_ClientClamp( g_EnvWeatherTarget.distance, 128.0f, 8192.0f );
	g_EnvWeatherTarget.height = EnvWeather_ClientClamp( g_EnvWeatherTarget.height, 128.0f, 8192.0f );
	g_EnvWeatherTarget.windX = EnvWeather_ClientClamp( g_EnvWeatherTarget.windX, -512.0f, 512.0f );
	g_EnvWeatherTarget.windY = EnvWeather_ClientClamp( g_EnvWeatherTarget.windY, -512.0f, 512.0f );
	g_EnvWeatherTarget.randomX = EnvWeather_ClientClamp( g_EnvWeatherTarget.randomX, 0.0f, 512.0f );
	g_EnvWeatherTarget.randomY = EnvWeather_ClientClamp( g_EnvWeatherTarget.randomY, 0.0f, 512.0f );

	if( g_EnvWeatherFadeDuration <= 0.0f )
	{
		g_EnvWeatherCurrent = g_EnvWeatherTarget;
		g_EnvWeatherFading = 0;
		EnvWeather_WriteCvars( &g_EnvWeatherCurrent );
		return 1;
	}

	EnvWeather_ReadCurrentCvars( &g_EnvWeatherStart );
	// The renderer treats the weather mode as an enum, not a blendable value.
	// Fade particle density instead and switch the discrete mode immediately,
	// except when turning weather off, where the old mode remains until the
	// density reaches zero.
	if( g_EnvWeatherStart.mode < 1.0f )
		g_EnvWeatherStart.density = 0.0f;
	if( g_EnvWeatherTarget.mode < 1.0f )
		g_EnvWeatherTarget.density = 0.0f;
	g_EnvWeatherFadeStart = gEngfuncs.GetClientTime ? gEngfuncs.GetClientTime() : 0.0;
	g_EnvWeatherFading = 1;
	return 1;
}

void EnvWeather_Update( double time )
{
	if( !g_EnvWeatherFading )
		return;

	float fraction = EnvWeather_ClientClamp(
		(float)((time - g_EnvWeatherFadeStart) / g_EnvWeatherFadeDuration), 0.0f, 1.0f );

	g_EnvWeatherCurrent.mode = g_EnvWeatherTarget.mode < 1.0f && fraction < 1.0f ? g_EnvWeatherStart.mode : g_EnvWeatherTarget.mode;
	g_EnvWeatherCurrent.density = EnvWeather_Lerp( g_EnvWeatherStart.density, g_EnvWeatherTarget.density, fraction );
	g_EnvWeatherCurrent.distance = EnvWeather_Lerp( g_EnvWeatherStart.distance, g_EnvWeatherTarget.distance, fraction );
	g_EnvWeatherCurrent.height = EnvWeather_Lerp( g_EnvWeatherStart.height, g_EnvWeatherTarget.height, fraction );
	g_EnvWeatherCurrent.windX = EnvWeather_Lerp( g_EnvWeatherStart.windX, g_EnvWeatherTarget.windX, fraction );
	g_EnvWeatherCurrent.windY = EnvWeather_Lerp( g_EnvWeatherStart.windY, g_EnvWeatherTarget.windY, fraction );
	g_EnvWeatherCurrent.randomX = EnvWeather_Lerp( g_EnvWeatherStart.randomX, g_EnvWeatherTarget.randomX, fraction );
	g_EnvWeatherCurrent.randomY = EnvWeather_Lerp( g_EnvWeatherStart.randomY, g_EnvWeatherTarget.randomY, fraction );

	EnvWeather_WriteCvars( &g_EnvWeatherCurrent );
	if( fraction >= 1.0f )
		g_EnvWeatherFading = 0;
}
