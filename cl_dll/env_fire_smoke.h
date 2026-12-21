#ifndef CLIENT_ENV_FIRE_SMOKE_H
#define CLIENT_ENV_FIRE_SMOKE_H
int EnvFireSmoke_MsgFunc( const char *pszName, int iSize, void *pbuf );
void EnvFireSmoke_Clear( void );
void EnvFireSmoke_VidInit( void );
void EnvFireSmoke_Update( void );
void EnvFireSmoke_Draw( void );
void EnvFireSmoke_AdjustFlameEntity( int type, struct cl_entity_s *ent, const char *modelname );
#endif
