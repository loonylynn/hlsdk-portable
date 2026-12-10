/***
*
*	Copyright (c) 1996-2002, Valve LLC. All rights reserved.
*	
*	This product contains software technology licensed from Id 
*	Software, Inc. ("Id Technology").  Id Technology (c) 1996 Id Software, Inc. 
*	All Rights Reserved.
*
*   Use, distribution, and modification of this source code and/or resulting
*   object code is restricted to non-commercial enhancements to products from
*   Valve LLC.  All other use, distribution, or modification is prohibited
*   without written permission from Valve LLC.
*
****/

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "monsters.h"
#include "weapons.h"
#include "nodes.h"
#include "weapon_registry.h"
#include "weapon_json.h"
#include "weapon_framework_weapon.h"
#include "player.h"

#include "usercmd.h"
#include "entity_state.h"
#include "cl_entity.h"
#include "demo_api.h"
#include "pm_defs.h"
#include "event_api.h"
#include "r_efx.h"

#include "../hud_iface.h"
#include "../com_weapons.h"
#include "../demo.h"

extern globalvars_t *gpGlobals;
extern int g_iUser1;

// Pool of client side entities/entvars_t
static entvars_t ev[MAX_WEAPONS];
static int num_ents = 0;

// The entity we'll use to represent the local client
static CBasePlayer player;

// Local version of game .dll global variables ( time, etc. )
static globalvars_t Globals; 

static CBasePlayerWeapon *g_pWpns[MAX_WEAPONS];
static CFrameworkWeapon g_AddonWeapons[WeaponFramework::LastAddonWeaponId - WeaponFramework::FirstAddonWeaponId + 1];

float g_flApplyVel = 0.0;
int g_irunninggausspred = 0;

vec3_t previousorigin;

// HLDM Weapon placeholder entities.
CGlock g_Glock;
CCrowbar g_Crowbar;
CPython g_Python;
CMP5 g_Mp5;
CCrossbow g_Crossbow;
CShotgun g_Shotgun;
CRpg g_Rpg;
CGauss g_Gauss;
CEgon g_Egon;
CHgun g_HGun;
CHandGrenade g_HandGren;
CTeleportGrenade g_TeleportGrenade;
CSatchel g_Satchel;
CTripmine g_Tripmine;
CSqueak g_Snark;

/*
======================
AlertMessage

Print debug messages to console
======================
*/
void AlertMessage( ALERT_TYPE atype, const char *szFmt, ... )
{
	va_list argptr;
	static char string[1024];

	va_start( argptr, szFmt );
	vsprintf( string, szFmt, argptr );
	va_end( argptr );

	gEngfuncs.Con_Printf( "cl:  " );
	gEngfuncs.Con_Printf( string );
}

//Returns if it's multiplayer.
//Mostly used by the client side weapons.
bool bIsMultiplayer( void )
{
	return gEngfuncs.GetMaxClients() == 1 ? 0 : 1;
}

//Just loads a v_ model.
void LoadVModel( const char *szViewModel, CBasePlayer *m_pPlayer )
{
	gEngfuncs.CL_LoadModel( szViewModel, &m_pPlayer->pev->viewmodel );
}

/*
=====================
HUD_PrepEntity

Links the raw entity to an entvars_s holder.  If a player is passed in as the owner, then
we set up the m_pPlayer field.
=====================
*/
void HUD_PrepEntity( CBaseEntity *pEntity, CBasePlayer *pWeaponOwner )
{
	memset( &ev[num_ents], 0, sizeof(entvars_t) );
	pEntity->pev = &ev[num_ents++];

	pEntity->Precache();
	pEntity->Spawn();

	if( pWeaponOwner )
	{
		ItemInfo info;

		( (CBasePlayerWeapon *)pEntity )->m_pPlayer = pWeaponOwner;

		if( ( (CBasePlayerWeapon *)pEntity )->GetItemInfo( &info ) &&
			info.iId > 0 && info.iId < MAX_WEAPONS )
		{
			// The client weapon frame reads ammo names, clip limits and item
			// flags through this shared GoldSrc table as well as g_pWpns.
			CBasePlayerItem::ItemInfoArray[info.iId] = info;
			g_pWpns[info.iId] = (CBasePlayerWeapon *)pEntity;
		}
	}
}

/*
=====================
CBaseEntity::Killed

If weapons code "kills" an entity, just set its effects to EF_NODRAW
=====================
*/
void CBaseEntity::Killed( entvars_t *pevAttacker, int iGib )
{
	pev->effects |= EF_NODRAW;
}

/*
=====================
CBasePlayerWeapon::DefaultReload
=====================
*/
BOOL CBasePlayerWeapon::DefaultReload( int iClipSize, int iAnim, float fDelay, int body )
{
	if( m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0 )
		return FALSE;

	int j = Q_min( iClipSize - m_iClip, m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] );

	if( j == 0 )
		return FALSE;

	m_pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + fDelay;

	//!!UNDONE -- reload sound goes here !!!
	SendWeaponAnim( iAnim, UseDecrement(), body );

	m_fInReload = TRUE;

	m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 3.0f;
	return TRUE;
}

/*
=====================
CBasePlayerWeapon::CanDeploy
=====================
*/
BOOL CBasePlayerWeapon::CanDeploy( void ) 
{
	BOOL bHasAmmo = 0;

	if( !pszAmmo1() )
	{
		// this weapon doesn't use ammo, can always deploy.
		return TRUE;
	}

	if( pszAmmo1() )
	{
		bHasAmmo |= ( m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] != 0 );
	}
	if( pszAmmo2() )
	{
		bHasAmmo |= ( m_pPlayer->m_rgAmmo[m_iSecondaryAmmoType] != 0 );
	}
	if( m_iClip > 0 )
	{
		bHasAmmo |= 1;
	}
	if( !bHasAmmo )
	{
		return FALSE;
	}

	return TRUE;
}

/*
=====================
CBasePlayerWeapon::DefaultDeploy

=====================
*/
BOOL CBasePlayerWeapon::DefaultDeploy( const char *szViewModel, const char *szWeaponModel, int iAnim, const char *szAnimExt, int skiplocal, int body )
{
	if( !CanDeploy() )
		return FALSE;

	gEngfuncs.CL_LoadModel( szViewModel, &m_pPlayer->pev->viewmodel );

	SendWeaponAnim( iAnim, skiplocal, body );

	g_irunninggausspred = false;
	m_pPlayer->m_flNextAttack = 0.5f;
	m_flTimeWeaponIdle = 1.0f;
	return TRUE;
}

/*
=====================
CBasePlayerWeapon::PlayEmptySound

=====================
*/
BOOL CBasePlayerWeapon::PlayEmptySound( void )
{
	if( m_iPlayEmptySound )
	{
		HUD_PlaySound( "weapons/357_cock1.wav", 0.8f );
		m_iPlayEmptySound = 0;
		return 0;
	}
	return 0;
}

/*
=====================
CBasePlayerWeapon::ResetEmptySound

=====================
*/
void CBasePlayerWeapon::ResetEmptySound( void )
{
	m_iPlayEmptySound = 1;
}

/*
=====================
CBasePlayerWeapon::Holster

Put away weapon
=====================
*/
void CBasePlayerWeapon::Holster( int skiplocal /* = 0 */ )
{ 
	m_fInReload = FALSE; // cancel any reload in progress.
	g_irunninggausspred = false;
	m_pPlayer->pev->viewmodel = 0; 
}

/*
=====================
CBasePlayerWeapon::SendWeaponAnim

Animate weapon model
=====================
*/
void CBasePlayerWeapon::SendWeaponAnim( int iAnim, int skiplocal, int body )
{
	m_pPlayer->pev->weaponanim = iAnim;

	HUD_SendWeaponAnim( iAnim, body, 0 );
}

/*
=====================
CBaseEntity::FireBulletsPlayer

Only produces random numbers to match the server ones.
=====================
*/
Vector CBaseEntity::FireBulletsPlayer ( ULONG cShots, Vector vecSrc, Vector vecDirShooting, Vector vecSpread, float flDistance, int iBulletType, int iTracerFreq, int iDamage, entvars_t *pevAttacker, int shared_rand )
{
	float x = 0.0f, y = 0.0f, z;

	for( ULONG iShot = 1; iShot <= cShots; iShot++ )
	{
		if( pevAttacker == NULL )
		{
			// get circular gaussian spread
			do {
					x = RANDOM_FLOAT( -0.5f, 0.5f ) + RANDOM_FLOAT( -0.5f, 0.5f );
					y = RANDOM_FLOAT( -0.5f, 0.5f ) + RANDOM_FLOAT( -0.5f, 0.5f );
					z = x * x + y * y;
			} while( z > 1 );
		}
		else
		{
			//Use player's random seed.
			// get circular gaussian spread
			x = UTIL_SharedRandomFloat( shared_rand + iShot, -0.5f, 0.5f ) + UTIL_SharedRandomFloat( shared_rand + ( 1 + iShot ) , -0.5f, 0.5f );
			y = UTIL_SharedRandomFloat( shared_rand + ( 2 + iShot ), -0.5f, 0.5f ) + UTIL_SharedRandomFloat( shared_rand + ( 3 + iShot ), -0.5f, 0.5f );
			// z = x * x + y * y;
		}			
	}

	return Vector( x * vecSpread.x, y * vecSpread.y, 0.0f );
}

CBasePlayerWeapon::CBasePlayerWeapon( void )
	: m_flWeaponHeat( 0.0f ), m_flWeaponHeatLastUpdate( 0.0f ),
	  m_bWeaponOverheated( FALSE )
{
}


BOOL CBasePlayerWeapon::UsesWeaponHeat( void ) const
{
	return GetWeaponHeatPerShot() > 0.0f || GetWeaponHeatPerSecond() > 0.0f;
}

float CBasePlayerWeapon::GetWeaponHeatPerShot( void ) const
{
	const WeaponFramework::WeaponDefinition *pDefinition =
		WeaponFramework::GetRegistry().FindById( m_iId );
	return pDefinition ? pDefinition->GetHeatPerShot() : 0.0f;
}

float CBasePlayerWeapon::GetWeaponHeatPerSecond( void ) const
{
	const WeaponFramework::WeaponDefinition *pDefinition =
		WeaponFramework::GetRegistry().FindById( m_iId );
	return pDefinition ? pDefinition->GetHeatPerSecond() : 0.0f;
}

float CBasePlayerWeapon::GetWeaponHeatCoolingRate( void ) const
{
	const WeaponFramework::WeaponDefinition *pDefinition =
		WeaponFramework::GetRegistry().FindById( m_iId );
	return pDefinition ? pDefinition->GetHeatCoolingRate() : 0.0f;
}

float CBasePlayerWeapon::GetWeaponHeatResumeThreshold( void ) const
{
	const WeaponFramework::WeaponDefinition *pDefinition =
		WeaponFramework::GetRegistry().FindById( m_iId );
	return pDefinition ? pDefinition->GetHeatResumeThreshold() : 0.0f;
}

float CBasePlayerWeapon::GetWeaponHeat( void ) const
{
	return m_flWeaponHeat;
}

BOOL CBasePlayerWeapon::IsWeaponOverheated( void ) const
{
	return m_bWeaponOverheated ? TRUE : FALSE;
}

void CBasePlayerWeapon::UpdateWeaponHeat( void )
{
	if( !UsesWeaponHeat() || !gpGlobals )
		return;

	const float flCurrentTime = gpGlobals->time;
	if( m_flWeaponHeatLastUpdate <= 0.0f || flCurrentTime < m_flWeaponHeatLastUpdate )
	{
		m_flWeaponHeatLastUpdate = flCurrentTime;
		return;
	}

	// Holstered weapons cool while inactive; apply the full elapsed interval
	// when they are selected again rather than truncating it to a few seconds.
	const float flElapsed = flCurrentTime - m_flWeaponHeatLastUpdate;

	if( flElapsed > 0.0f && m_flWeaponHeat > 0.0f )
	{
		m_flWeaponHeat -= GetWeaponHeatCoolingRate() * flElapsed;
		if( m_flWeaponHeat < 0.0f )
			m_flWeaponHeat = 0.0f;
	}

	m_flWeaponHeatLastUpdate = flCurrentTime;
	if( m_bWeaponOverheated && m_flWeaponHeat <= GetWeaponHeatResumeThreshold() )
		m_bWeaponOverheated = FALSE;
}

BOOL CBasePlayerWeapon::AddWeaponHeat( float flAmount )
{
	if( !UsesWeaponHeat() || flAmount <= 0.0f || !gpGlobals || m_bWeaponOverheated )
		return FALSE;

	UpdateWeaponHeat();
	m_flWeaponHeat += flAmount;
	if( m_flWeaponHeat > 100.0f )
		m_flWeaponHeat = 100.0f;

	m_flWeaponHeatLastUpdate = gpGlobals->time;
	if( !m_bWeaponOverheated && m_flWeaponHeat >= 100.0f )
	{
		m_bWeaponOverheated = TRUE;
		ResetEmptySound();
		PlayEmptySound();
		return TRUE;
	}

	return FALSE;
}

void CBasePlayerWeapon::RestorePredictedWeaponHeat( float flHeat, int iOverheated )
{
	if( !UsesWeaponHeat() )
		return;

	if( flHeat < 0.0f )
		flHeat = 0.0f;
	else if( flHeat > 100.0f )
		flHeat = 100.0f;

	m_flWeaponHeat = flHeat;
	m_bWeaponOverheated = iOverheated ? TRUE : FALSE;
	m_flWeaponHeatLastUpdate = gpGlobals ? gpGlobals->time : 0.0f;
}

/*
=====================
CBasePlayerWeapon::ItemPostFrame

Handles weapon firing, reloading, etc.
=====================
*/
void CBasePlayerWeapon::ItemPostFrame( void )
{
	UpdateWeaponHeat();

	if( ( m_fInReload ) && ( m_pPlayer->m_flNextAttack <= 0.0f ) )
	{
#if 1
		// complete the reload. 
		ItemInfo itemInfo;
		memset( &itemInfo, 0, sizeof( itemInfo ) );
		GetItemInfo( &itemInfo );

		int j = Q_min( itemInfo.iMaxClip - m_iClip, m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] );

		// Add them to the clip
		m_iClip += j;
		m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] -= j;
#else
		m_iClip += 10;
#endif
		m_fInReload = FALSE;
	}

	// Match the server lockout while keeping reload and passive cooling available.
	if( IsWeaponOverheated() && ( m_pPlayer->pev->button & ( IN_ATTACK | IN_ATTACK2 ) ) )
	{
		m_fFireOnEmpty = FALSE;
		return;
	}

	if( ( m_pPlayer->pev->button & IN_ATTACK2 ) && ( m_flNextSecondaryAttack <= 0.0f ) )
	{
		if( pszAmmo2() && !m_pPlayer->m_rgAmmo[SecondaryAmmoIndex()] )
		{
			m_fFireOnEmpty = TRUE;
		}

		SecondaryAttack();
		m_pPlayer->pev->button &= ~IN_ATTACK2;
	}
	else if( ( m_pPlayer->pev->button & IN_ATTACK ) && ( m_flNextPrimaryAttack <= 0.0f ) )
	{
		if( ( m_iClip == 0 && pszAmmo1() ) || ( iMaxClip() == -1 && !m_pPlayer->m_rgAmmo[PrimaryAmmoIndex()] ) )
		{
			m_fFireOnEmpty = TRUE;
		}

		PrimaryAttack();
	}
	else if( m_pPlayer->pev->button & IN_RELOAD && iMaxClip() != WEAPON_NOCLIP && !m_fInReload )
	{
		// reload when reload is pressed, or if no buttons are down and weapon is empty.
		Reload();
	}
	else if( !( m_pPlayer->pev->button & ( IN_ATTACK | IN_ATTACK2 ) ) )
	{
		// no fire buttons down
		m_fFireOnEmpty = FALSE;

		// weapon is useable. Reload if empty and weapon has waited as long as it has to after firing
		if( m_iClip == 0 && !( iFlags() & ITEM_FLAG_NOAUTORELOAD ) && m_flNextPrimaryAttack <= 0.0f )
		{
			Reload();
			return;
		}

		WeaponIdle( );
		return;
	}

	// catch all
	if( ShouldWeaponIdle() )
	{
		WeaponIdle();
	}
}

/*
=====================
CBasePlayer::SelectItem

  Switch weapons
=====================
*/
void CBasePlayer::SelectItem( const char *pstr )
{
	if( !pstr )
		return;

	CBasePlayerItem *pItem = NULL;

	if( !pItem )
		return;

	if( pItem == m_pActiveItem )
		return;

	if( m_pActiveItem )
		m_pActiveItem->Holster();

	m_pLastItem = m_pActiveItem;
	m_pActiveItem = pItem;

	if( m_pActiveItem )
	{
		m_pActiveItem->Deploy();
	}
}

/*
=====================
CBasePlayer::SelectLastItem

=====================
*/
void CBasePlayer::SelectLastItem( void )
{
	if( !m_pLastItem )
	{
		return;
	}

	if( m_pActiveItem && !m_pActiveItem->CanHolster() )
	{
		return;
	}

	if( m_pActiveItem )
		m_pActiveItem->Holster();

	CBasePlayerItem *pTemp = m_pActiveItem;
	m_pActiveItem = m_pLastItem;
	m_pLastItem = pTemp;
	m_pActiveItem->Deploy( );
}

/*
=====================
CBasePlayer::Killed

=====================
*/
void CBasePlayer::Killed( entvars_t *pevAttacker, int iGib )
{
	// Holster weapon immediately, to allow it to cleanup
	if( m_pActiveItem )
		 m_pActiveItem->Holster();

	g_irunninggausspred = false;
}

/*
=====================
CBasePlayer::Spawn

=====================
*/
void CBasePlayer::Spawn( void )
{
	if( m_pActiveItem )
		m_pActiveItem->Deploy( );

	g_irunninggausspred = false;
}

/*
=====================
UTIL_TraceLine

Don't actually trace, but act like the trace didn't hit anything.
=====================
*/
void UTIL_TraceLine( const Vector &vecStart, const Vector &vecEnd, IGNORE_MONSTERS igmon, edict_t *pentIgnore, TraceResult *ptr )
{
	memset( ptr, 0, sizeof(*ptr) );
	ptr->flFraction = 1.0f;
}

/*
=====================
UTIL_ParticleBox

For debugging, draw a box around a player made out of particles
=====================
*/
void UTIL_ParticleBox( CBasePlayer *player, float *mins, float *maxs, float life, unsigned char r, unsigned char g, unsigned char b )
{
	int i;
	vec3_t mmin, mmax;

	for( i = 0; i < 3; i++ )
	{
		mmin[i] = player->pev->origin[i] + mins[i];
		mmax[i] = player->pev->origin[i] + maxs[i];
	}

	gEngfuncs.pEfxAPI->R_ParticleBox( (float *)&mmin, (float *)&mmax, 5.0, 0, 255, 0 );
}

/*
=====================
UTIL_ParticleBoxes

For debugging, draw boxes for other collidable players
=====================
*/
void UTIL_ParticleBoxes( void )
{
	int idx;
	physent_t *pe;
	cl_entity_t *player;
	vec3_t mins, maxs;

	gEngfuncs.pEventAPI->EV_SetUpPlayerPrediction( false, true );

	// Store off the old count
	gEngfuncs.pEventAPI->EV_PushPMStates();

	player = gEngfuncs.GetLocalPlayer();
	// Now add in all of the players.
	gEngfuncs.pEventAPI->EV_SetSolidPlayers ( player->index - 1 );	

	for( idx = 1; idx < 100; idx++ )
	{
		pe = gEngfuncs.pEventAPI->EV_GetPhysent( idx );
		if( !pe )
			break;

		if( pe->info >= 1 && pe->info <= gEngfuncs.GetMaxClients() )
		{
			mins = pe->origin + pe->mins;
			maxs = pe->origin + pe->maxs;

			gEngfuncs.pEfxAPI->R_ParticleBox( (float *)&mins, (float *)&maxs, 0, 0, 255, 2.0 );
		}
	}

	gEngfuncs.pEventAPI->EV_PopPMStates();
}

/*
=====================
UTIL_ParticleLine

For debugging, draw a line made out of particles
=====================
*/
void UTIL_ParticleLine( CBasePlayer *player, float *start, float *end, float life, unsigned char r, unsigned char g, unsigned char b )
{
	gEngfuncs.pEfxAPI->R_ParticleLine( start, end, r, g, b, life );
}

/*
=====================
HUD_InitClientWeapons

Set up weapons, player and functions needed to run weapons code client-side.
=====================
*/
static unsigned char *LoadWeaponFrameworkClientFile(const char *path, int *fileLength)
{
	return (unsigned char *)gEngfuncs.COM_LoadFile(path, 5, fileLength);
}

static void FreeWeaponFrameworkClientFile(unsigned char *fileData)
{
	if (fileData)
		gEngfuncs.COM_FreeFile(fileData);
}

static bool LoadWeaponDefinitionsFromClientFiles()
{
	const bool loaded = WeaponFramework::LoadWeaponPackageCatalog(
		"scripts/weapons/packages.json",
		LoadWeaponFrameworkClientFile, FreeWeaponFrameworkClientFile);

	if (!loaded)
	{
		gEngfuncs.Con_Printf("WeaponFramework: package catalogue or one of its definitions failed to load; using built-in Glock metadata\n");
		return WeaponFramework::RegisterBuiltinWeapons();
	}

	return true;
}

void HUD_InitClientWeapons( void )
{
	static int initialized = 0;
	if( initialized )
		return;

	initialized = 1;

	// Keep prediction metadata aligned with the server's package catalogue.
	LoadWeaponDefinitionsFromClientFiles();

	// Set up pointer ( dummy object )
	gpGlobals = &Globals;

	// Fill in current time ( probably not needed )
	gpGlobals->time = gEngfuncs.GetClientTime();

	// Fake functions
	g_engfuncs.pfnPrecacheModel = stub_PrecacheModel;
	g_engfuncs.pfnPrecacheSound = stub_PrecacheSound;
	g_engfuncs.pfnPrecacheEvent = stub_PrecacheEvent;
	g_engfuncs.pfnNameForFunction = stub_NameForFunction;
	g_engfuncs.pfnSetModel = stub_SetModel;
	g_engfuncs.pfnSetClientMaxspeed = HUD_SetMaxSpeed;

	// Handled locally
	g_engfuncs.pfnPlaybackEvent = HUD_PlaybackEvent;
	g_engfuncs.pfnAlertMessage = AlertMessage;

	// Pass through to engine
	g_engfuncs.pfnPrecacheEvent = gEngfuncs.pfnPrecacheEvent;
	g_engfuncs.pfnRandomFloat = gEngfuncs.pfnRandomFloat;
	g_engfuncs.pfnRandomLong = gEngfuncs.pfnRandomLong;

	// Allocate a slot for the local player
	HUD_PrepEntity( &player, NULL );

	// Allocate slot(s) for each weapon that we are going to be predicting
	HUD_PrepEntity( &g_Glock, &player );
	HUD_PrepEntity( &g_Crowbar, &player );
	HUD_PrepEntity( &g_Python, &player );
	HUD_PrepEntity( &g_Mp5, &player );
	HUD_PrepEntity( &g_Crossbow, &player );
	HUD_PrepEntity( &g_Shotgun, &player );
	HUD_PrepEntity( &g_Rpg, &player );
	HUD_PrepEntity( &g_Gauss, &player );
	HUD_PrepEntity( &g_Egon, &player );
	HUD_PrepEntity( &g_HGun, &player );
	HUD_PrepEntity( &g_HandGren, &player );
	HUD_PrepEntity( &g_TeleportGrenade, &player );
	HUD_PrepEntity( &g_Satchel, &player );
	HUD_PrepEntity( &g_Tripmine, &player );
	HUD_PrepEntity( &g_Snark, &player );
	for( int id = WeaponFramework::FirstAddonWeaponId; id <= WeaponFramework::LastAddonWeaponId; ++id )
	{
		const WeaponFramework::WeaponDefinition *definition = WeaponFramework::GetRegistry().FindById(id);
		if (!definition || definition->GetActionType() != WeaponFramework::WeaponActionHitscan) continue;
		CFrameworkWeapon &weapon = g_AddonWeapons[id - WeaponFramework::FirstAddonWeaponId];
		weapon.SetDefinitionId(id);
		HUD_PrepEntity(&weapon, &player);
	}
}

/*
=====================
HUD_GetLastOrg

Retruns the last position that we stored for egon beam endpoint.
=====================
*/
void HUD_GetLastOrg( float *org )
{
	int i;

	// Return last origin
	for( i = 0; i < 3; i++ )
	{
		org[i] = previousorigin[i];
	}
}

/*
=====================
HUD_SetLastOrg

Remember our exact predicted origin so we can draw the egon to the right position.
=====================
*/
void HUD_SetLastOrg( void )
{
	int i;

	// Offset final origin by view_offset
	for( i = 0; i < 3; i++ )
	{
		previousorigin[i] = g_finalstate->playerstate.origin[i] + g_finalstate->client.view_ofs[i];
	}
}

/*
=====================
HUD_WeaponsPostThink

Run Weapon firing code on client
=====================
*/
void HUD_WeaponsPostThink( local_state_s *from, local_state_s *to, usercmd_t *cmd, double time, unsigned int random_seed )
{
	int i;
	int buttonsChanged;
	CBasePlayerWeapon *pWeapon = NULL;
	CBasePlayerWeapon *pCurrent;
	weapon_data_t nulldata = {0}, *pfrom, *pto;
	static int lasthealth;

	HUD_InitClientWeapons();

	// Get current clock
	gpGlobals->time = time;

	// Fill in data based on selected weapon
	// FIXME, make this a method in each weapon?  where you pass in an entity_state_t *?
	switch( from->client.m_iId )
	{
		case WEAPON_CROWBAR:
			pWeapon = &g_Crowbar;
			break;
		case WEAPON_GLOCK:
			pWeapon = &g_Glock;
			break;
		case WEAPON_PYTHON:
			pWeapon = &g_Python;
			break;
		case WEAPON_MP5:
			pWeapon = &g_Mp5;
			break;
		case WEAPON_CROSSBOW:
			pWeapon = &g_Crossbow;
			break;
		case WEAPON_SHOTGUN:
			pWeapon = &g_Shotgun;
			break;
		case WEAPON_RPG:
			pWeapon = &g_Rpg;
			break;
		case WEAPON_GAUSS:
			pWeapon = &g_Gauss;
			break;
		case WEAPON_EGON:
			pWeapon = &g_Egon;
			break;
		case WEAPON_HORNETGUN:
			pWeapon = &g_HGun;
			break;
		case WEAPON_HANDGRENADE:
			pWeapon = &g_HandGren;
			break;
		case WEAPON_TELEPORT:
			pWeapon = &g_TeleportGrenade;
			break;
		case WEAPON_SATCHEL:
			pWeapon = &g_Satchel;
			break;
		case WEAPON_TRIPMINE:
			pWeapon = &g_Tripmine;
			break;
		case WEAPON_SNARK:
			pWeapon = &g_Snark;
			break;
		default:
			if (from->client.m_iId >= WeaponFramework::FirstAddonWeaponId &&
				from->client.m_iId <= WeaponFramework::LastAddonWeaponId)
				pWeapon = g_pWpns[from->client.m_iId];
			break;
	}

	// Store pointer to our destination entity_state_t so we can get our origin, etc. from it
	//  for setting up events on the client
	g_finalstate = to;

	// If we are running events/etc. go ahead and see if we
	//  managed to die between last frame and this one
	// If so, run the appropriate player killed or spawn function
	if( g_runfuncs )
	{
		if( to->client.health <= 0 && lasthealth > 0 )
		{
			player.Killed( NULL, 0 );
		}
		else if( to->client.health > 0 && lasthealth <= 0 )
		{
			player.Spawn();
		}

		lasthealth = to->client.health;
	}

	// We are not predicting the current weapon, just bow out here.
	if( !pWeapon )
		return;

	for( i = 0; i < MAX_WEAPONS; i++ )
	{
		pCurrent = g_pWpns[i];
		if( !pCurrent )
		{
			continue;
		}

		pfrom = &from->weapondata[i];

		pCurrent->m_fInReload = pfrom->m_fInReload;
		pCurrent->m_fInSpecialReload = pfrom->m_fInSpecialReload;
		//pCurrent->m_flPumpTime = pfrom->m_flPumpTime;
		pCurrent->m_iClip = ( pCurrent == &g_TeleportGrenade ) ? WEAPON_NOCLIP : pfrom->m_iClip;
		pCurrent->m_flNextPrimaryAttack	= pfrom->m_flNextPrimaryAttack;
		pCurrent->m_flNextSecondaryAttack = pfrom->m_flNextSecondaryAttack;
		pCurrent->m_flTimeWeaponIdle = pfrom->m_flTimeWeaponIdle;
		pCurrent->pev->fuser1 = pfrom->fuser1;
		pCurrent->pev->fuser4 = pfrom->fuser4;
		if( pCurrent->UsesWeaponHeat() && pfrom->m_iId == i )
		{
			pCurrent->RestorePredictedWeaponHeat( pfrom->fuser2, pfrom->iuser4 );
		}
		else
		{
			pCurrent->m_flStartThrow = pfrom->fuser2;
			pCurrent->m_flReleaseThrow = pfrom->fuser3;
			if( pCurrent == &g_TeleportGrenade )
				g_TeleportGrenade.m_iProjectileActive = pfrom->iuser4;
		}
		pCurrent->m_chargeReady = pfrom->iuser1;
		pCurrent->m_fInAttack = pfrom->iuser2;
		pCurrent->m_fireState = pfrom->iuser3;

		pCurrent->m_iSecondaryAmmoType = (int)from->client.vuser3[2];
		pCurrent->m_iPrimaryAmmoType = (int)from->client.vuser4[0];
		player.m_rgAmmo[pCurrent->m_iPrimaryAmmoType] = (int)from->client.vuser4[1];
		player.m_rgAmmo[pCurrent->m_iSecondaryAmmoType] = (int)from->client.vuser4[2];
	}

	// For random weapon events, use this seed to seed random # generator
	player.random_seed = random_seed;

	// Get old buttons from previous state.
	player.m_afButtonLast = from->playerstate.oldbuttons;

	// Which buttsons chave changed
	buttonsChanged = ( player.m_afButtonLast ^ cmd->buttons );	// These buttons have changed this frame

	// Debounced button codes for pressed/released
	// The changed ones still down are "pressed"
	player.m_afButtonPressed =  buttonsChanged & cmd->buttons;	
	// The ones not down are "released"
	player.m_afButtonReleased = buttonsChanged & ( ~cmd->buttons );

	// Set player variables that weapons code might check/alter
	player.pev->button = cmd->buttons;
	// The server applies cmd->viewangles before weapon processing. Mirror
	// that same view direction in the predicted player entity so free-aim
	// uses an identical base orientation under cl_lw 1.
	player.pev->v_angle = Vector( cmd->viewangles[0], cmd->viewangles[1], cmd->viewangles[2] );
	player.pev->punchangle = Vector( from->client.punchangle[0], from->client.punchangle[1], from->client.punchangle[2] );

	player.pev->velocity = from->client.velocity;
	player.pev->flags = from->client.flags;

	player.pev->deadflag = from->client.deadflag;
	player.pev->waterlevel = from->client.waterlevel;
	player.pev->maxspeed = from->client.maxspeed;
	player.pev->fov = from->client.fov;
	player.pev->weaponanim = from->client.weaponanim;
	player.pev->viewmodel = from->client.viewmodel;
	player.m_flNextAttack = from->client.m_flNextAttack;
	player.m_flNextAmmoBurn = from->client.fuser2;
	player.m_flAmmoStartCharge = from->client.fuser3;

	//Stores all our ammo info, so the client side weapons can use them.
	player.ammo_9mm = (int)from->client.vuser1[0];
	player.ammo_357 = (int)from->client.vuser1[1];
	player.ammo_argrens = (int)from->client.vuser1[2];
	player.ammo_bolts = (int)from->client.ammo_nails; //is an int anyways...
	player.ammo_buckshot = (int)from->client.ammo_shells; 
	player.ammo_uranium = (int)from->client.ammo_cells;
	player.ammo_hornets = (int)from->client.vuser2[0];
	player.ammo_rockets = (int)from->client.ammo_rockets;

	// Point to current weapon object
	if( from->client.m_iId )
	{
		player.m_pActiveItem = g_pWpns[from->client.m_iId];
	}

	// Report the command and capability metadata before prediction validation.
	if( cmd && ( cmd->buttons & IN_ATTACK ) )
	{
		const int iPredictedFlags = player.m_pActiveItem ?
			player.m_pActiveItem->iFlags() : -1;

		gEngfuncs.Con_Printf(
			"[FA PRED CHECK] tag=%d payload=(%.3f,%.3f,%.3f) weapon=%d flags=0x%X buttons=0x%X\n",
			cmd->impact_index,
			cmd->impact_position[0], cmd->impact_position[1],
			cmd->impact_position[2],
			player.m_pActiveItem ? player.m_pActiveItem->m_iId : -1,
			iPredictedFlags, cmd->buttons );
	}

	// Mirror the validated usercmd free-aim state into client weapon prediction.
	player.m_bFreeAimActive = FALSE;
	player.m_flFreeAimYaw = 0.0f;
	player.m_flFreeAimPitch = 0.0f;
	if( cmd && cmd->impact_index == FREE_AIM_USERCMD_TAG &&
		cmd->impact_position[2] >= 0.5f &&
		cmd->impact_position[0] >= -FREE_AIM_MAX_YAW &&
		cmd->impact_position[0] <= FREE_AIM_MAX_YAW &&
		cmd->impact_position[1] >= -FREE_AIM_MAX_PITCH &&
		cmd->impact_position[1] <= FREE_AIM_MAX_PITCH &&
		player.m_pActiveItem &&
		( player.m_pActiveItem->iFlags() & ITEM_FLAG_FREE_AIM ) )
	{
		player.m_bFreeAimActive = TRUE;
		player.m_flFreeAimYaw = cmd->impact_position[0];
		player.m_flFreeAimPitch = cmd->impact_position[1];

		if( cmd->buttons & IN_ATTACK )
		{
			gEngfuncs.Con_Printf(
				"[FA PRED] tag=%d payload=(%.3f,%.3f,%.3f) active=%d weapon=%d cmd=(%.3f,%.3f) punch=(%.3f,%.3f)\n",
				cmd->impact_index, cmd->impact_position[0], cmd->impact_position[1],
				cmd->impact_position[2], player.m_bFreeAimActive,
				player.m_pActiveItem ? player.m_pActiveItem->m_iId : -1,
				cmd->viewangles[0], cmd->viewangles[1],
				player.pev->punchangle.x, player.pev->punchangle.y );
		}

	}

	if( player.m_pActiveItem->m_iId == WEAPON_RPG )
	{
		( (CRpg *)player.m_pActiveItem )->m_fSpotActive = (int)from->client.vuser2[1];
		( (CRpg *)player.m_pActiveItem )->m_cActiveRockets = (int)from->client.vuser2[2];
	}

	// Don't go firing anything if we have died.
	// Or if we don't have a weapon model deployed
	if( ( player.pev->deadflag != ( DEAD_DISCARDBODY + 1 ) ) && 
		 !CL_IsDead() && player.pev->viewmodel && !g_iUser1 )
	{
		if( player.m_flNextAttack <= 0 )
		{
			pWeapon->ItemPostFrame();
		}
	}

	// Assume that we are not going to switch weapons
	to->client.m_iId = from->client.m_iId;

	// Now see if we issued a changeweapon command ( and we're not dead )
	if( cmd->weaponselect && ( player.pev->deadflag != ( DEAD_DISCARDBODY + 1 ) ) )
	{
		// Switched to a different weapon?
		if( from->weapondata[cmd->weaponselect].m_iId == cmd->weaponselect )
		{
			CBasePlayerWeapon *pNew = g_pWpns[cmd->weaponselect];
			if( pNew && ( pNew != pWeapon ) )
			{
				// Put away old weapon
				if( player.m_pActiveItem )
					player.m_pActiveItem->Holster();

				player.m_pLastItem = player.m_pActiveItem;
				player.m_pActiveItem = pNew;

				// Deploy new weapon
				if( player.m_pActiveItem )
				{
					player.m_pActiveItem->Deploy();
				}

				// Update weapon id so we can predict things correctly.
				to->client.m_iId = cmd->weaponselect;
			}
		}
	}

	// Copy in results of prediction code
	to->client.viewmodel = player.pev->viewmodel;
	to->client.fov = player.pev->fov;
	to->client.weaponanim = player.pev->weaponanim;
	to->client.m_flNextAttack = player.m_flNextAttack;
	to->client.fuser2 = player.m_flNextAmmoBurn;
	to->client.fuser3 = player.m_flAmmoStartCharge;
	to->client.maxspeed = player.pev->maxspeed;

	//HL Weapons
	to->client.vuser1[0] = player.ammo_9mm;
	to->client.vuser1[1] = player.ammo_357;
	to->client.vuser1[2] = player.ammo_argrens;

	to->client.ammo_nails = player.ammo_bolts;
	to->client.ammo_shells = player.ammo_buckshot;
	to->client.ammo_cells = player.ammo_uranium;
	to->client.vuser2[0] = player.ammo_hornets;
	to->client.ammo_rockets = player.ammo_rockets;

	if( player.m_pActiveItem->m_iId == WEAPON_RPG )
	{
		to->client.vuser2[1] = ( (CRpg *)player.m_pActiveItem)->m_fSpotActive;
		to->client.vuser2[2] = ( (CRpg *)player.m_pActiveItem)->m_cActiveRockets;
	}

	// Make sure that weapon animation matches what the game .dll is telling us
	//  over the wire ( fixes some animation glitches )
	if( g_runfuncs && ( HUD_GetWeaponAnim() != to->client.weaponanim ) )
	{
		int body = 0;

		//Show laser sight/scope combo
		if( pWeapon == &g_Python && bIsMultiplayer() )
			 body = 1;

		// Force a fixed anim down to viewmodel
		HUD_SendWeaponAnim( to->client.weaponanim, body, 1 );
	}

	for( i = 0; i < MAX_WEAPONS; i++ )
	{
		pCurrent = g_pWpns[i];

		pto = &to->weapondata[i];

		if( !pCurrent )
		{
			memset( pto, 0, sizeof(weapon_data_t) );
			continue;
		}

		pto->m_fInReload = pCurrent->m_fInReload;
		pto->m_fInSpecialReload = pCurrent->m_fInSpecialReload;
		//pto->m_flPumpTime = pCurrent->m_flPumpTime;
		pto->m_iClip = ( pCurrent == &g_TeleportGrenade ) ? WEAPON_NOCLIP : pCurrent->m_iClip; 
		pto->m_flNextPrimaryAttack = pCurrent->m_flNextPrimaryAttack;
		pto->m_flNextSecondaryAttack = pCurrent->m_flNextSecondaryAttack;
		pto->m_flTimeWeaponIdle = pCurrent->m_flTimeWeaponIdle;
		pto->fuser1 = pCurrent->pev->fuser1;
		pto->fuser4 = pCurrent->pev->fuser4;
		pto->fuser3 = pCurrent->m_flReleaseThrow;
		pto->iuser1 = pCurrent->m_chargeReady;
		pto->iuser2 = pCurrent->m_fInAttack;
		pto->iuser3 = pCurrent->m_fireState;
		if( pCurrent->UsesWeaponHeat() )
		{
			pto->m_iId = i;
			pto->fuser2 = pCurrent->GetWeaponHeat();
			pto->iuser4 = pCurrent->IsWeaponOverheated() ? 1 : 0;
		}
		else
		{
			pto->fuser2 = pCurrent->m_flStartThrow;
			if( pCurrent == &g_TeleportGrenade )
				pto->iuser4 = g_TeleportGrenade.m_iProjectileActive;
			else
				pto->iuser4 = 0;
		}

		// Decrement weapon counters, server does this at same time ( during post think, after doing everything else )
		pto->m_flNextReload -= cmd->msec / 1000.0f;
		pto->m_fNextAimBonus -= cmd->msec / 1000.0f;
		pto->m_flNextPrimaryAttack -= cmd->msec / 1000.0f;
		pto->m_flNextSecondaryAttack -= cmd->msec / 1000.0f;
		pto->m_flTimeWeaponIdle -= cmd->msec / 1000.0f;
		pto->fuser1 -= cmd->msec / 1000.0f;

		to->client.vuser3[2] = pCurrent->m_iSecondaryAmmoType;
		to->client.vuser4[0] = pCurrent->m_iPrimaryAmmoType;
		to->client.vuser4[1] = player.m_rgAmmo[pCurrent->m_iPrimaryAmmoType];
		to->client.vuser4[2] = player.m_rgAmmo[pCurrent->m_iSecondaryAmmoType];

/*		if( pto->m_flPumpTime != -9999.0f )
		{
			pto->m_flPumpTime -= cmd->msec / 1000.0f;
			if( pto->m_flPumpTime < -0.001f )
				pto->m_flPumpTime = -0.001f;
		}*/

		if( pto->m_fNextAimBonus < -1.0f )
		{
			pto->m_fNextAimBonus = -1.0f;
		}

		if( pto->m_flNextPrimaryAttack < -1.0f )
		{
			pto->m_flNextPrimaryAttack = -1.0f;
		}

		if( pto->m_flNextSecondaryAttack < -0.001f )
		{
			pto->m_flNextSecondaryAttack = -0.001f;
		}

		if( pto->m_flTimeWeaponIdle < -0.001f )
		{
			pto->m_flTimeWeaponIdle = -0.001f;
		}

		if( pto->m_flNextReload < -0.001f )
		{
			pto->m_flNextReload = -0.001f;
		}

		if( pto->fuser1 < -0.001f )
		{
			pto->fuser1 = -0.001f;
		}
	}

	// m_flNextAttack is now part of the weapons, but is part of the player instead
	to->client.m_flNextAttack -= cmd->msec / 1000.0f;
	if( to->client.m_flNextAttack < -0.001f )
	{
		to->client.m_flNextAttack = -0.001f;
	}

	to->client.fuser2 -= cmd->msec / 1000.0f;
	if( to->client.fuser2 < -0.001f )
	{
		to->client.fuser2 = -0.001f;
	}

	to->client.fuser3 -= cmd->msec / 1000.0f;
	if( to->client.fuser3 < -0.001f )
	{
		to->client.fuser3 = -0.001f;
	}

	// Store off the last position from the predicted state.
	HUD_SetLastOrg();

	// Wipe it so we can't use it after this frame
	g_finalstate = NULL;
}

/*
=====================
HUD_PostRunCmd

Client calls this during prediction, after it has moved the player and updated any info changed into to->
time is the current client clock based on prediction
cmd is the command that caused the movement, etc
runfuncs is 1 if this is the first time we've predicted this command.  If so, sounds and effects should play, otherwise, they should
be ignored
=====================
*/
extern float g_flAuxPowerPostRun;
extern float g_flAuxPowerFrom;
extern float g_flAuxDrainRate;
extern float g_flAuxRechargeRate;
extern float g_flAuxStartMinimum;
extern int g_iAuxFlagsFrom;
extern int g_iAuxFlagsPost;
extern int g_iAuxButtons;
extern unsigned int g_iAuxWeaponsFrom;
extern unsigned int g_iAuxWeaponsPost;

/*
=====================
HUD_UpdateViewModelHeat

Pass active-weapon heat to the renderer through the viewmodel's user fields.
The renderer consumes this only while drawing the local first-person model.
=====================
*/
static void HUD_UpdateViewModelHeat( const local_state_s *state )
{
	struct cl_entity_s *viewModel;
	CBasePlayerWeapon *weapon;
	int weaponId;

	viewModel = gEngfuncs.GetViewModel();
	if( !viewModel )
		return;

	// Clear previous data first so switching to an unheated weapon cannot
	// leave a stale overlay on the new viewmodel.
	viewModel->curstate.iuser1 = 0;
	viewModel->curstate.fuser1 = 0.0f;
	viewModel->curstate.fuser2 = 0.0f;

	if( !state )
		return;

	weaponId = state->client.m_iId;
	if( weaponId <= 0 || weaponId >= MAX_WEAPONS )
		return;

	// Also initialize the prediction objects when cl_lw is disabled. In
	// that case the heat data below comes from the server weapon-data packet.
	HUD_InitClientWeapons();

	weapon = g_pWpns[weaponId];
	if( !weapon || !weapon->UsesWeaponHeat() )
		return;

	if( state->weapondata[weaponId].m_iId == weaponId )
	{
		weapon->RestorePredictedWeaponHeat(
			state->weapondata[weaponId].fuser2,
			state->weapondata[weaponId].iuser4 );
	}

	// Shared client/renderer contract:
	// iuser1 = heat marker, fuser1 = heat [0..1], fuser2 = restart threshold [0..1].
	viewModel->curstate.iuser1 = 0x4854; // "HT"
	viewModel->curstate.fuser1 = weapon->GetWeaponHeat() * 0.01f;
	viewModel->curstate.fuser2 = weapon->GetWeaponHeatResumeThreshold() * 0.01f;
}

void _DLLEXPORT HUD_PostRunCmd( struct local_state_s *from, struct local_state_s *to, struct usercmd_s *cmd, int runfuncs, double time, unsigned int random_seed )
{
	g_runfuncs = runfuncs;

	// Capture the playerdata entering and leaving prediction, plus the
	// settings and button/flag state that determine suit-device activity.
	if( from )
	{
		g_flAuxPowerFrom = from->client.fuser4;
		g_iAuxFlagsFrom = from->client.iuser4;
		g_iAuxWeaponsFrom = (unsigned int)from->client.weapons;
	}
	if( to )
	{
		g_flAuxPowerPostRun = to->client.fuser4;
		g_iAuxWeaponsPost = (unsigned int)to->client.weapons;
		g_flAuxDrainRate = to->client.vuser4[0];
		g_flAuxRechargeRate = to->client.vuser4[1];
		g_flAuxStartMinimum = to->client.vuser4[2];
		g_iAuxFlagsPost = to->client.iuser4;
	}
	if( cmd )
		g_iAuxButtons = cmd->buttons;

#if CLIENT_WEAPONS
	if( cl_lw && cl_lw->value )
	{
		HUD_WeaponsPostThink( from, to, cmd, time, random_seed );
	}
	else
#endif
	{
		to->client.fov = g_lastFOV;
	}

	if( g_irunninggausspred == 1 )
	{
		Vector forward;
		gEngfuncs.pfnAngleVectors( v_angles, forward, NULL, NULL );
		to->client.velocity = to->client.velocity - forward * g_flApplyVel * 5; 
		g_irunninggausspred = false;
	}

	// Feed the current predicted/authoritative heat into the engine viewmodel.
	HUD_UpdateViewModelHeat( to );

	// All games can use FOV state
	g_lastFOV = to->client.fov;
}
