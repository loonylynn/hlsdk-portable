#ifndef ENV_WEATHER_CLIENT_H
#define ENV_WEATHER_CLIENT_H

int EnvWeather_MsgFunc( const char *pszName, int iSize, void *pbuf );
void EnvWeather_Update( double time );

#endif // ENV_WEATHER_CLIENT_H
