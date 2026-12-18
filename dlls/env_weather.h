#ifndef ENV_WEATHER_H
#define ENV_WEATHER_H

#include "extdll.h"

void EnvWeather_ResetState( void );
void EnvWeather_Init( void );
void EnvWeather_SendToClient( edict_t *pClient );

#endif // ENV_WEATHER_H
