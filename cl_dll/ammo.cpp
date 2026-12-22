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
//
// Ammo.cpp
//
// implementation of CHudAmmo class
//

#include "hud.h"
#include "cl_util.h"
#include "hud_vgui.h"
#include "hud_digital.h"
#include "parsemsg.h"
#include "pm_shared.h"
#include "const.h"
#include "triangleapi.h"

#include <string.h>
#include <stdio.h>
#include <math.h>

extern "C" int IN_FreeAimIsActive( void );
extern "C" float IN_FreeAimGetYaw( void );
extern "C" float IN_FreeAimGetPitch( void );
extern void HUD_SetClientWeaponItemFlags( int iId, int iFlags );
extern float HUD_GetDynamicCrosshairSpread( void );
extern void HUD_ResetDynamicCrosshairSpread( void );

static qboolean s_bCrosshairOnTarget = FALSE;
// Server target state: 0-100 is hostile health, 254 is a friendly NPC,
// and 255 means no qualifying target is under the crosshair.
static int s_iCrosshairTargetHealth = 100;
static qboolean s_bCrosshairTargetActive = FALSE;
static qboolean s_bCrosshairFriendlyTargetActive = FALSE;
static float s_flFriendlyCrosshairBlendFrom = 0.0f;
static float s_flFriendlyCrosshairBlendTarget = 0.0f;
static float s_flFriendlyCrosshairTransitionStart = -1.0f;
static float s_flFriendlyCrosshairPulseStart = -1.0f;
// Shared Xash TGA reticles. The weapon .spr remains the ordinary fallback.
static HSPRITE s_hDynamicCrosshairTGA = 0;
static wrect_t s_rcDynamicCrosshairTGA = { 0, };
static HSPRITE s_hFriendlyCrosshairTGA = 0;
static wrect_t s_rcFriendlyCrosshairTGA = { 0, };

static float HUD_GetFriendlyCrosshairBlend( float currentTime )
{
	const float fadeDuration = 0.12f;
	if( s_flFriendlyCrosshairTransitionStart < 0.0f )
		return s_flFriendlyCrosshairBlendTarget;

	float fraction = ( currentTime - s_flFriendlyCrosshairTransitionStart ) /
		fadeDuration;
	if( fraction <= 0.0f )
		return s_flFriendlyCrosshairBlendFrom;
	if( fraction >= 1.0f )
	{
		s_flFriendlyCrosshairTransitionStart = -1.0f;
		s_flFriendlyCrosshairBlendFrom = s_flFriendlyCrosshairBlendTarget;
		return s_flFriendlyCrosshairBlendTarget;
	}

	return s_flFriendlyCrosshairBlendFrom +
		( s_flFriendlyCrosshairBlendTarget - s_flFriendlyCrosshairBlendFrom ) *
		fraction;
}
static void HUD_GetWeaponCrosshairSprite( const WEAPON *weapon, qboolean zoomed,
	qboolean onTarget, HSPRITE *sprite, wrect_t *rect );

#include "ammohistory.h"
#include "vgui_TeamFortressViewport.h"

WEAPON *gpActiveSel;	// NULL means off, 1 means just the menu bar, otherwise
						// this points to the active weapon menu item
WEAPON *gpLastSel;		// Last weapon menu selection 

client_sprite_t *GetSpriteList(client_sprite_t *pList, const char *psz, int iRes, int iCount);

WeaponsResource gWR;

int g_weaponselect = 0;

void WeaponsResource::LoadAllWeaponSprites( void )
{
	for( int i = 0; i < MAX_WEAPONS; i++ )
	{
		if( rgWeapons[i].iId )
			LoadWeaponSprites( &rgWeapons[i] );
	}
}

int WeaponsResource::CountAmmo( int iId ) 
{ 
	if( iId < 0 )
		return 0;

	return riAmmo[iId];
}

int WeaponsResource::HasAmmo( WEAPON *p )
{
	if( !p )
		return FALSE;

	// weapons with no max ammo can always be selected
	if( p->iMax1 == -1 )
		return TRUE;

	return ( p->iAmmoType == -1 ) || p->iClip > 0 || CountAmmo( p->iAmmoType ) 
		|| CountAmmo( p->iAmmo2Type ) || ( p->iFlags & WEAPON_FLAGS_SELECTONEMPTY );
}

void WeaponsResource::LoadWeaponSprites( WEAPON *pWeapon )
{
	int i, iRes;

	iRes = GetSpriteRes( ScreenWidth, ScreenHeight );

	char sz[256];

	if( !pWeapon )
		return;

	memset( &pWeapon->rcActive, 0, sizeof(wrect_t) );
	memset( &pWeapon->rcInactive, 0, sizeof(wrect_t) );
	memset( &pWeapon->rcAmmo, 0, sizeof(wrect_t) );
	memset( &pWeapon->rcAmmo2, 0, sizeof(wrect_t) );
	memset( &pWeapon->rcDivider, 0, sizeof(wrect_t) );
	memset( &pWeapon->rcAmmoText, 0, sizeof(wrect_t) );
	pWeapon->hInactive = 0;
	pWeapon->hActive = 0;
	pWeapon->hAmmo = 0;
	pWeapon->hAmmo2 = 0;
	pWeapon->hDivider = 0;
	pWeapon->hAmmoText = 0;

	sprintf( sz, "sprites/%s.txt", pWeapon->szName );
	client_sprite_t *pList = SPR_GetList( sz, &i );

	if( !pList )
		return;

	client_sprite_t *p;

	p = GetSpriteList( pList, "crosshair", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hCrosshair = SPR_Load( sz );
		pWeapon->rcCrosshair = p->rc;
	}
	else
		pWeapon->hCrosshair = 0;

	p = GetSpriteList( pList, "autoaim", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hAutoaim = SPR_Load( sz );
		pWeapon->rcAutoaim = p->rc;
	}
	else
		pWeapon->hAutoaim = 0;

	p = GetSpriteList( pList, "zoom", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hZoomedCrosshair = SPR_Load( sz );
		pWeapon->rcZoomedCrosshair = p->rc;
	}
	else
	{
		pWeapon->hZoomedCrosshair = pWeapon->hCrosshair; //default to non-zoomed crosshair
		pWeapon->rcZoomedCrosshair = pWeapon->rcCrosshair;
	}

	p = GetSpriteList( pList, "zoom_autoaim", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hZoomedAutoaim = SPR_Load( sz );
		pWeapon->rcZoomedAutoaim = p->rc;
	}
	else
	{
		pWeapon->hZoomedAutoaim = pWeapon->hZoomedCrosshair;  //default to zoomed crosshair
		pWeapon->rcZoomedAutoaim = pWeapon->rcZoomedCrosshair;
	}

	p = GetSpriteList( pList, "weapon", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hInactive = SPR_Load( sz );
		pWeapon->rcInactive = p->rc;

		gHR.iHistoryGap = Q_max( gHR.iHistoryGap, pWeapon->rcActive.bottom - pWeapon->rcActive.top );
	}
	else
		pWeapon->hInactive = 0;

	p = GetSpriteList( pList, "weapon_s", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hActive = SPR_Load( sz );
		pWeapon->rcActive = p->rc;
	}
	else
		pWeapon->hActive = 0;

	p = GetSpriteList( pList, "ammo", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hAmmo = SPR_Load( sz );
		pWeapon->rcAmmo = p->rc;

		gHR.iHistoryGap = Q_max( gHR.iHistoryGap, pWeapon->rcActive.bottom - pWeapon->rcActive.top );
	}
	else
		pWeapon->hAmmo = 0;

	p = GetSpriteList( pList, "ammo2", iRes, i );
	if( p )
	{
		sprintf( sz, "sprites/%s.spr", p->szSprite );
		pWeapon->hAmmo2 = SPR_Load( sz );
		pWeapon->rcAmmo2 = p->rc;

		gHR.iHistoryGap = Q_max( gHR.iHistoryGap, pWeapon->rcActive.bottom - pWeapon->rcActive.top );
	}
	else
		pWeapon->hAmmo2 = 0;
}

// Returns the first weapon for a given slot.
WEAPON *WeaponsResource::GetFirstPos( int iSlot )
{
	WEAPON *pret = NULL;

	for( int i = 0; i < MAX_WEAPON_POSITIONS; i++ )
	{
		if ( rgSlots[iSlot][i] && HasAmmo( rgSlots[iSlot][i] ) )
		{
			pret = rgSlots[iSlot][i];
			break;
		}
	}

	return pret;
}

WEAPON* WeaponsResource::GetNextActivePos( int iSlot, int iSlotPos )
{
	if ( iSlotPos >= MAX_WEAPON_POSITIONS || iSlot >= MAX_WEAPON_SLOTS )
		return NULL;

	WEAPON *p = gWR.rgSlots[iSlot][iSlotPos + 1];
	
	if ( !p || !gWR.HasAmmo( p ) )
		return GetNextActivePos( iSlot, iSlotPos + 1 );

	return p;
}

int giBucketHeight, giBucketWidth, giABHeight, giABWidth; // Ammo Bar width and height

HSPRITE ghsprBuckets;					// Sprite for top row of weapons menu

DECLARE_MESSAGE( m_Ammo, CurWeapon )	// Current weapon and clip
DECLARE_MESSAGE( m_Ammo, WeaponList )	// new weapon type
DECLARE_MESSAGE( m_Ammo, AmmoX )		// update known ammo type's count
DECLARE_MESSAGE( m_Ammo, AmmoPickup )	// flashes an ammo pickup record
DECLARE_MESSAGE( m_Ammo, WeapPickup )    // flashes a weapon pickup record
DECLARE_MESSAGE( m_Ammo, HideWeapon )	// hides the weapon, ammo, and crosshair displays temporarily
DECLARE_MESSAGE( m_Ammo, ItemPickup )
DECLARE_MESSAGE( m_Ammo, CrosshairTarget )

DECLARE_COMMAND( m_Ammo, Slot1 )
DECLARE_COMMAND( m_Ammo, Slot2 )
DECLARE_COMMAND( m_Ammo, Slot3 )
DECLARE_COMMAND( m_Ammo, Slot4 )
DECLARE_COMMAND( m_Ammo, Slot5 )
DECLARE_COMMAND( m_Ammo, Slot6 )
DECLARE_COMMAND( m_Ammo, Slot7 )
DECLARE_COMMAND( m_Ammo, Slot8 )
DECLARE_COMMAND( m_Ammo, Slot9 )
DECLARE_COMMAND( m_Ammo, Slot10 )
DECLARE_COMMAND( m_Ammo, Close )
DECLARE_COMMAND( m_Ammo, NextWeapon )
DECLARE_COMMAND( m_Ammo, PrevWeapon )

// width of ammo fonts
#define AMMO_SMALL_WIDTH 10
#define AMMO_LARGE_WIDTH 20

#define HISTORY_DRAW_TIME	"5"

int CHudAmmo::Init( void )
{
	gHUD.AddHudElem( this );

	HOOK_MESSAGE( CurWeapon );
	HOOK_MESSAGE( WeaponList );
	HOOK_MESSAGE( AmmoPickup );
	HOOK_MESSAGE( WeapPickup );
	HOOK_MESSAGE( ItemPickup );
	HOOK_MESSAGE( CrosshairTarget );
	HOOK_MESSAGE( HideWeapon );
	HOOK_MESSAGE( AmmoX );

	HOOK_COMMAND( "slot1", Slot1 );
	HOOK_COMMAND( "slot2", Slot2 );
	HOOK_COMMAND( "slot3", Slot3 );
	HOOK_COMMAND( "slot4", Slot4 );
	HOOK_COMMAND( "slot5", Slot5 );
	HOOK_COMMAND( "slot6", Slot6 );
	HOOK_COMMAND( "slot7", Slot7 );
	HOOK_COMMAND( "slot8", Slot8 );
	HOOK_COMMAND( "slot9", Slot9 );
	HOOK_COMMAND( "slot10", Slot10 );
	HOOK_COMMAND( "cancelselect", Close );
	HOOK_COMMAND( "invnext", NextWeapon );
	HOOK_COMMAND( "invprev", PrevWeapon );

	Reset();

	CVAR_CREATE( "hud_drawhistory_time", HISTORY_DRAW_TIME, 0 );
	CVAR_CREATE( "hud_fastswitch", "0", FCVAR_ARCHIVE );
	CVAR_CREATE( "cl_dynamiccrosshair", "1", FCVAR_ARCHIVE );
	CVAR_CREATE( "cl_crosshairalpha", "1", FCVAR_ARCHIVE );
	// 0: red-to-white health tint; 1: vertical red health meter.
	CVAR_CREATE( "cl_crosshairhealthmode", "0", FCVAR_ARCHIVE );

	m_iFlags |= HUD_ACTIVE; //!!!

	gWR.Init();
	gHR.Init();

	return 1;
}

void CHudAmmo::Reset( void )
{
	m_fFade = 0;
	m_iFlags |= HUD_ACTIVE; //!!!

	gpActiveSel = NULL;
	gHUD.m_iHideHUDDisplay = 0;

	gWR.Reset();
	gHR.Reset();

	//VidInit();
	wrect_t nullrc = {0,};
	SetCrosshair( 0, nullrc, 0, 0, 0 ); // reset crosshair
	m_pWeapon = NULL; // reset last weapon
	s_bCrosshairOnTarget = FALSE;
	s_iCrosshairTargetHealth = 100;
	s_bCrosshairTargetActive = FALSE;
	s_bCrosshairFriendlyTargetActive = FALSE;
	s_flFriendlyCrosshairBlendFrom = 0.0f;
	s_flFriendlyCrosshairBlendTarget = 0.0f;
	s_flFriendlyCrosshairTransitionStart = -1.0f;
	s_flFriendlyCrosshairPulseStart = -1.0f;
	HUD_ResetDynamicCrosshairSpread();
}

int CHudAmmo::VidInit( void )
{
	// Load the reference sprite-HUD pieces and the weapon buckets.
	m_HUD_bucket0 = gHUD.GetSpriteIndex( "bucket1" );
	m_HUD_selection = gHUD.GetSpriteIndex( "selection" );

	m_HUD_divider = gHUD.GetSpriteIndex( "divider" );
	m_HUD_AmmoText = gHUD.GetSpriteIndex( "ammotext" );
	m_hDivider = ( m_HUD_divider >= 0 ) ? gHUD.GetSprite( m_HUD_divider ) : 0;
	m_hAmmoText = ( m_HUD_AmmoText >= 0 ) ? gHUD.GetSprite( m_HUD_AmmoText ) : 0;
	m_prcDivider = ( m_HUD_divider >= 0 ) ? &gHUD.GetSpriteRect( m_HUD_divider ) : NULL;
	m_prcAmmoText = ( m_HUD_AmmoText >= 0 ) ? &gHUD.GetSpriteRect( m_HUD_AmmoText ) : NULL;

	// Large and small unlit digit slots, shared through CHudBase.
	m_HUD_DigitsBG1 = gHUD.GetSpriteIndex( "number_dull1" );
	m_HUD_DigitsBG2 = gHUD.GetSpriteIndex( "number_dull2" );
	m_hDigitsBG1 = ( m_HUD_DigitsBG1 >= 0 ) ? gHUD.GetSprite( m_HUD_DigitsBG1 ) : 0;
	m_hDigitsBG2 = ( m_HUD_DigitsBG2 >= 0 ) ? gHUD.GetSprite( m_HUD_DigitsBG2 ) : 0;
	m_prcDigitsBG1 = ( m_HUD_DigitsBG1 >= 0 ) ? &gHUD.GetSpriteRect( m_HUD_DigitsBG1 ) : NULL;
	m_prcDigitsBG2 = ( m_HUD_DigitsBG2 >= 0 ) ? &gHUD.GetSpriteRect( m_HUD_DigitsBG2 ) : NULL;

	m_HUD_DigitsSmBG1 = gHUD.GetSpriteIndex( "number_sm_dull1" );
	m_HUD_DigitsSmBG2 = gHUD.GetSpriteIndex( "number_sm_dull2" );
	m_hDigitsSmBG1 = ( m_HUD_DigitsSmBG1 >= 0 ) ? gHUD.GetSprite( m_HUD_DigitsSmBG1 ) : 0;
	m_hDigitsSmBG2 = ( m_HUD_DigitsSmBG2 >= 0 ) ? gHUD.GetSprite( m_HUD_DigitsSmBG2 ) : 0;
	m_prcDigitsSmBG1 = ( m_HUD_DigitsSmBG1 >= 0 ) ? &gHUD.GetSpriteRect( m_HUD_DigitsSmBG1 ) : NULL;
	m_prcDigitsSmBG2 = ( m_HUD_DigitsSmBG2 >= 0 ) ? &gHUD.GetSpriteRect( m_HUD_DigitsSmBG2 ) : NULL;

	ghsprBuckets = gHUD.GetSprite( m_HUD_bucket0 );
	giBucketWidth = gHUD.GetSpriteRect( m_HUD_bucket0 ).right - gHUD.GetSpriteRect( m_HUD_bucket0 ).left;
	giBucketHeight = gHUD.GetSpriteRect( m_HUD_bucket0 ).bottom - gHUD.GetSpriteRect( m_HUD_bucket0 ).top;

	gHR.iHistoryGap = gHUD.GetSpriteRect( m_HUD_bucket0 ).bottom - gHUD.GetSpriteRect( m_HUD_bucket0 ).top;

	// If we've already loaded weapons, let's get new sprites
	gWR.LoadAllWeaponSprites();

	// Keep source-image dimensions separate from the HUD destination size.
	// Xash builds each texture's mip chain once during upload; the draw path
	// scales the full source rectangle as spread changes.
	s_hDynamicCrosshairTGA = 0;
	memset( &s_rcDynamicCrosshairTGA, 0, sizeof( s_rcDynamicCrosshairTGA ) );
	s_hFriendlyCrosshairTGA = 0;
	memset( &s_rcFriendlyCrosshairTGA, 0, sizeof( s_rcFriendlyCrosshairTGA ) );
	if( IsXashFWGS() )
	{
		HSPRITE sprite = SPR_Load( "gfx/2d/dyna_crossh1.tga" );
		if( sprite )
		{
			const int width = SPR_Width( sprite, 0 );
			const int height = SPR_Height( sprite, 0 );
			if( width > 0 && height > 0 )
			{
				s_hDynamicCrosshairTGA = sprite;
				s_rcDynamicCrosshairTGA.left = 0;
				s_rcDynamicCrosshairTGA.top = 0;
				s_rcDynamicCrosshairTGA.right = width;
				s_rcDynamicCrosshairTGA.bottom = height;
			}
		}

		HSPRITE friendlySprite = SPR_Load( "gfx/2d/dyna_friendlych.tga" );
		if( friendlySprite )
		{
			const int width = SPR_Width( friendlySprite, 0 );
			const int height = SPR_Height( friendlySprite, 0 );
			if( width > 0 && height > 0 )
			{
				s_hFriendlyCrosshairTGA = friendlySprite;
				s_rcFriendlyCrosshairTGA.left = 0;
				s_rcFriendlyCrosshairTGA.top = 0;
				s_rcFriendlyCrosshairTGA.right = width;
				s_rcFriendlyCrosshairTGA.bottom = height;
			}
		}
	}

	const int res = GetSpriteRes( ScreenWidth, ScreenHeight );
	int factor;
	if( res >= 2560 )
		factor = 4;
	else if( res >= 1280 )
		factor = 3;
	else if( res >= 640 )
		factor = 2;
	else
		factor = 1;

	giABWidth = 10 * factor;
	giABHeight = 2 * factor;

	return 1;
}

//
// Think:
//  Used for selection of weapon menu item.
//
void CHudAmmo::Think( void )
{
	if( gHUD.m_fPlayerDead )
		return;

	if( gHUD.m_iWeaponBits != gWR.iOldWeaponBits )
	{
		gWR.iOldWeaponBits = gHUD.m_iWeaponBits;

		for( int i = MAX_WEAPONS-1; i > 0; i-- )
		{
			WEAPON *p = gWR.GetWeapon( i );

			if( p && p->iId )
			{
				if( gHUD.m_iWeaponBits & ( 1 << p->iId ) )
					gWR.PickupWeapon( p );
				else
					gWR.DropWeapon( p );
			}
		}
	}

	if( !gpActiveSel )
		return;

	// has the player selected one?
	if( gHUD.m_iKeyBits & IN_ATTACK )
	{
		if( gpActiveSel != (WEAPON *) 1 )
		{
			ServerCmd( gpActiveSel->szName );
			g_weaponselect = gpActiveSel->iId;
		}

		gpLastSel = gpActiveSel;
		gpActiveSel = NULL;
		gHUD.m_iKeyBits &= ~IN_ATTACK;

		PlaySound( "common/wpn_select.wav", 1 );
	}

}

//
// Helper function to return a Ammo pointer from id
//
HSPRITE* WeaponsResource::GetAmmoPicFromWeapon( int iAmmoId, wrect_t& rect )
{
	for( int i = 0; i < MAX_WEAPONS; i++ )
	{
		if( rgWeapons[i].iAmmoType == iAmmoId )
		{
			rect = rgWeapons[i].rcAmmo;
			return &rgWeapons[i].hAmmo;
		}
		else if( rgWeapons[i].iAmmo2Type == iAmmoId )
		{
			rect = rgWeapons[i].rcAmmo2;
			return &rgWeapons[i].hAmmo2;
		}
	}

	return NULL;
}

// Menu Selection Code
void WeaponsResource::SelectSlot( int iSlot, int fAdvance, int iDirection )
{
	if( gHUD.m_Menu.m_fMenuDisplayed && ( fAdvance  == FALSE ) && ( iDirection == 1 ) )	
	{
		// menu is overriding slot use commands
		gHUD.m_Menu.SelectMenuItem( iSlot + 1 );  // slots are one off the key numbers
		return;
	}

	if( iSlot > MAX_WEAPON_SLOTS )
		return;

	if( gHUD.m_fPlayerDead || gHUD.m_iHideHUDDisplay & ( HIDEHUD_WEAPONS | HIDEHUD_ALL ) )
		return;

	if ( !( gHUD.m_iWeaponBits & ( 1 << ( WEAPON_SUIT ) ) ) )
		return;

	if( ! ( gHUD.m_iWeaponBits & ~( 1 << ( WEAPON_SUIT ) ) ) )
		return;

	WEAPON *p = NULL;
	bool fastSwitch = CVAR_GET_FLOAT( "hud_fastswitch" ) != 0;

	if ( ( gpActiveSel == NULL ) || ( gpActiveSel == (WEAPON *) 1 ) || ( iSlot != gpActiveSel->iSlot ) )
	{
		PlaySound( "common/wpn_hudon.wav", 1 );
		p = GetFirstPos( iSlot );

		if ( p && fastSwitch ) // check for fast weapon switch mode
		{
			// if fast weapon switch is on, then weapons can be selected in a single keypress
			// but only if there is only one item in the bucket
			WEAPON *p2 = GetNextActivePos( p->iSlot, p->iSlotPos );
			if ( !p2 )
			{
				// only one active item in bucket, so change directly to weapon
				ServerCmd( p->szName );
				g_weaponselect = p->iId;
				return;
			}
		}
	}
	else
	{
		PlaySound( "common/wpn_moveselect.wav", 1 );
		if ( gpActiveSel )
			p = GetNextActivePos( gpActiveSel->iSlot, gpActiveSel->iSlotPos );
		if ( !p )
			p = GetFirstPos( iSlot );
	}

	
	if ( !p )  // no selection found
	{
		// just display the weapon list, unless fastswitch is on just ignore it
		if ( !fastSwitch )
			gpActiveSel = (WEAPON *)1;
		else
			gpActiveSel = NULL;
	}
	else 
		gpActiveSel = p;
}

//------------------------------------------------------------------------
// Message Handlers
//------------------------------------------------------------------------

//
// AmmoX  -- Update the count of a known type of ammo
// 
int CHudAmmo::MsgFunc_AmmoX( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );

	int iIndex = READ_BYTE();
	int iCount = READ_BYTE();

	gWR.SetAmmo( iIndex, abs( iCount ) );

	return 1;
}

int CHudAmmo::MsgFunc_AmmoPickup( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	int iIndex = READ_BYTE();
	int iCount = READ_BYTE();

	// Add ammo to the history
	gHR.AddToHistory( HISTSLOT_AMMO, iIndex, abs( iCount ) );

	return 1;
}

int CHudAmmo::MsgFunc_WeapPickup( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	int iIndex = READ_BYTE();

	// Add the weapon to the history
	gHR.AddToHistory( HISTSLOT_WEAP, iIndex );

	return 1;
}

int CHudAmmo::MsgFunc_ItemPickup( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	const char *szName = READ_STRING();

	// Add the weapon to the history
	gHR.AddToHistory( HISTSLOT_ITEM, szName );

	return 1;
}

int CHudAmmo::MsgFunc_CrosshairTarget( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	const int targetState = READ_BYTE();
	const qboolean friendlyTarget = ( targetState == 254 );

	if( friendlyTarget != s_bCrosshairFriendlyTargetActive )
	{
		const float currentBlend = HUD_GetFriendlyCrosshairBlend( gHUD.m_flTime );
		s_flFriendlyCrosshairBlendFrom = currentBlend;
		s_flFriendlyCrosshairBlendTarget = friendlyTarget ? 1.0f : 0.0f;
		s_flFriendlyCrosshairTransitionStart = gHUD.m_flTime;
		if( friendlyTarget )
			s_flFriendlyCrosshairPulseStart = gHUD.m_flTime;
		else
			s_flFriendlyCrosshairPulseStart = -1.0f;
		s_bCrosshairFriendlyTargetActive = friendlyTarget;
	}

	if( targetState <= 100 )
	{
		s_bCrosshairTargetActive = TRUE;
		s_iCrosshairTargetHealth = targetState;
	}
	else
	{
		s_bCrosshairTargetActive = FALSE;
		s_iCrosshairTargetHealth = 100;
	}

	return 1;
}

int CHudAmmo::MsgFunc_HideWeapon( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	
	gHUD.m_iHideHUDDisplay = READ_BYTE();

	if( gEngfuncs.IsSpectateOnly() )
		return 1;

	wrect_t nullrc = {0,};
	if( gHUD.m_iHideHUDDisplay & ( HIDEHUD_WEAPONS | HIDEHUD_ALL ) )
	{
		gpActiveSel = NULL;
		SetCrosshair( 0, nullrc, 0, 0, 0 );
	}
	else if( ( IsFreeAimWeapon() && IN_FreeAimIsActive() ) || CVAR_GET_FLOAT( "cl_dynamiccrosshair" ) != 0.0f )
	{
		SetCrosshair( 0, nullrc, 0, 0, 0 );
	}
	else if( m_pWeapon )
	{
		HSPRITE sprite = 0;
		wrect_t rect;
		HUD_GetWeaponCrosshairSprite( m_pWeapon, gHUD.m_inScope,
			s_bCrosshairOnTarget, &sprite, &rect );
		SetCrosshair( sprite, rect, 255, 255, 255 );
	}
	else
		SetCrosshair( 0, nullrc, 0, 0, 0 );

	return 1;
}

// 
//  CurWeapon: Update hud state with the current weapon and clip count. Ammo
//  counts are updated with AmmoX. Server assures that the Weapon ammo type 
//  numbers match a real ammo type.
//
int CHudAmmo::MsgFunc_CurWeapon( const char *pszName, int iSize, void *pbuf )
{
	wrect_t nullrc = {0,};
	int fOnTarget = FALSE;

	BEGIN_READ( pbuf, iSize );

	int iState = READ_BYTE();
	int iId = READ_CHAR();
	int iClip = READ_CHAR();

	// detect if we're also on target
	if( iState > 1 )
	{
		fOnTarget = TRUE;
	}

	if( iId < 1 )
	{
		s_bCrosshairOnTarget = FALSE;
		SetCrosshair( 0, nullrc, 0, 0, 0 );
		// Clear out the weapon so we don't keep drawing the last active weapon's ammo. - Solokiller
		m_pWeapon = 0;
		return 0;
	}

	if( g_iUser1 != OBS_IN_EYE )
	{
		// Is player dead???
		if( ( iId == -1 ) && ( iClip == -1 ) )
		{
			gHUD.m_fPlayerDead = TRUE;
			gpActiveSel = NULL;
			return 1;
		}
		gHUD.m_fPlayerDead = FALSE;
	}

	WEAPON *pWeapon = gWR.GetWeapon( iId );

	if( !pWeapon )
		return 0;

	if( iClip < -1 )
		pWeapon->iClip = abs( iClip );
	else
		pWeapon->iClip = iClip;

	if( iState == 0 )	// we're not the current weapon, so update no more
		return 1;

	m_pWeapon = pWeapon;
	s_bCrosshairOnTarget = fOnTarget ? TRUE : FALSE;

	if( ( IsFreeAimWeapon() && IN_FreeAimIsActive() ) || CVAR_GET_FLOAT( "cl_dynamiccrosshair" ) != 0.0f )
	{
		// The client HUD draws free-aim and dynamically scaled crosshairs.
		SetCrosshair( 0, nullrc, 0, 0, 0 );
	}
	else if( !( gHUD.m_iHideHUDDisplay & ( HIDEHUD_WEAPONS | HIDEHUD_ALL ) ) )
	{
		HSPRITE sprite = 0;
		wrect_t rect;
		HUD_GetWeaponCrosshairSprite( m_pWeapon, gHUD.m_inScope,
			s_bCrosshairOnTarget, &sprite, &rect );
		SetCrosshair( sprite, rect, 255, 255, 255 );
	}

	m_fFade = 200.0f; //!!!
	m_iFlags |= HUD_ACTIVE;
	
	return 1;
}

//
// WeaponList -- Tells the hud about a new weapon type.
//
int CHudAmmo::MsgFunc_WeaponList( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	
	WEAPON Weapon;
	memset( &Weapon, 0, sizeof( Weapon ) );

	strlcpy( Weapon.szName, READ_STRING(), sizeof( Weapon.szName ));

	Weapon.iAmmoType = (int)READ_CHAR();	
	
	Weapon.iMax1 = READ_BYTE();
	if( Weapon.iMax1 == 255 )
		Weapon.iMax1 = -1;

	Weapon.iAmmo2Type = READ_CHAR();
	Weapon.iMax2 = READ_BYTE();
	if( Weapon.iMax2 == 255 )
		Weapon.iMax2 = -1;

	Weapon.iSlot = READ_CHAR();
	Weapon.iSlotPos = READ_CHAR();
	Weapon.iId = READ_CHAR();
	Weapon.iFlags = READ_BYTE();
	Weapon.iClip = 0;

	if( Weapon.iId < 0 || Weapon.iId >= MAX_WEAPONS )
		return 0;
	if( Weapon.iSlot < 0 || Weapon.iSlot >= MAX_WEAPON_SLOTS + 1 )
		return 0;
	if( Weapon.iSlotPos < 0 || Weapon.iSlotPos >= MAX_WEAPON_POSITIONS + 1 )
		return 0;
	if( Weapon.iAmmoType < -1 || Weapon.iAmmoType >= MAX_AMMO_TYPES )
		return 0;
	if( Weapon.iAmmo2Type < -1 || Weapon.iAmmo2Type >= MAX_AMMO_TYPES )
		return 0;
	/*if( Weapon.iAmmoType >= 0 && Weapon.iMax1 == 0 )
		return 0;
	if( Weapon.iAmmo2Type >= 0 && Weapon.iMax2 == 0 )
		return 0;*/

	HUD_SetClientWeaponItemFlags( Weapon.iId, Weapon.iFlags );
	gWR.AddWeapon( &Weapon );

	return 1;
}

//------------------------------------------------------------------------
// Command Handlers
//------------------------------------------------------------------------
// Slot button pressed
void CHudAmmo::SlotInput( int iSlot )
{
	// Let the Viewport use it first, for menus
	if( gViewPort && gViewPort->SlotInput( iSlot ) )
		return;
	gWR.SelectSlot(iSlot, FALSE, 1);
}

void CHudAmmo::UserCmd_Slot1( void )
{
	SlotInput( 0 );
}

void CHudAmmo::UserCmd_Slot2( void )
{
	SlotInput( 1 );
}

void CHudAmmo::UserCmd_Slot3( void )
{
	SlotInput( 2 );
}

void CHudAmmo::UserCmd_Slot4( void )
{
	SlotInput( 3 );
}

void CHudAmmo::UserCmd_Slot5( void )
{
	SlotInput( 4 );
}

void CHudAmmo::UserCmd_Slot6( void )
{
	SlotInput( 5 );
}

void CHudAmmo::UserCmd_Slot7( void )
{
	SlotInput( 6 );
}

void CHudAmmo::UserCmd_Slot8( void )
{
	SlotInput( 7 );
}

void CHudAmmo::UserCmd_Slot9( void )
{
	SlotInput( 8 );
}

void CHudAmmo::UserCmd_Slot10( void )
{
	SlotInput( 9 );
}

void CHudAmmo::UserCmd_Close( void )
{
	if( gpActiveSel )
	{
		gpLastSel = gpActiveSel;
		gpActiveSel = NULL;
		PlaySound( "common/wpn_hudoff.wav", 1 );
	}
	else
		ClientCmd( "escape" );
}


// Selects the next item in the weapon menu
void CHudAmmo::UserCmd_NextWeapon( void )
{
	if( gHUD.m_fPlayerDead || ( gHUD.m_iHideHUDDisplay & ( HIDEHUD_WEAPONS | HIDEHUD_ALL ) ) )
		return;

	if( !gpActiveSel || gpActiveSel == (WEAPON*)1 )
		gpActiveSel = m_pWeapon;

	int pos = 0;
	int slot = 0;
	if ( gpActiveSel )
	{
		pos = gpActiveSel->iSlotPos + 1;
		slot = gpActiveSel->iSlot;
	}

	for( int loop = 0; loop <= 1; loop++ )
	{
		for( ; slot < MAX_WEAPON_SLOTS; slot++ )
		{
			for( ; pos < MAX_WEAPON_POSITIONS; pos++ )
			{
				WEAPON *wsp = gWR.GetWeaponSlot( slot, pos );

				if( wsp && gWR.HasAmmo( wsp ) )
				{
					gpActiveSel = wsp;
					return;
				}
			}

			pos = 0;
		}

		slot = 0;  // start looking from the first slot again
	}

	gpActiveSel = NULL;
}

// Selects the previous item in the menu
void CHudAmmo::UserCmd_PrevWeapon( void )
{
	if( gHUD.m_fPlayerDead || ( gHUD.m_iHideHUDDisplay & ( HIDEHUD_WEAPONS | HIDEHUD_ALL ) ) )
		return;

	if( !gpActiveSel || gpActiveSel == (WEAPON*) 1 )
		gpActiveSel = m_pWeapon;

	int pos = MAX_WEAPON_POSITIONS - 1;
	int slot = MAX_WEAPON_SLOTS - 1;
	if( gpActiveSel )
	{
		pos = gpActiveSel->iSlotPos - 1;
		slot = gpActiveSel->iSlot;
	}
	
	for( int loop = 0; loop <= 1; loop++ )
	{
		for( ; slot >= 0; slot-- )
		{
			for( ; pos >= 0; pos-- )
			{
				WEAPON *wsp = gWR.GetWeaponSlot( slot, pos );

				if( wsp && gWR.HasAmmo( wsp ) )
				{
					gpActiveSel = wsp;
					return;
				}
			}

			pos = MAX_WEAPON_POSITIONS - 1;
		}
		
		slot = MAX_WEAPON_SLOTS - 1;
	}

	gpActiveSel = NULL;
}

//-------------------------------------------------------------------------
// Drawing code
//-------------------------------------------------------------------------
// Draw three inactive digit slots before the live ammo value.
static void HUD_DrawAmmoDigitGhosts( int x, int y, int digitWidth,
	int red, int green, int blue, HSPRITE dull1, HSPRITE dull2,
	wrect_t *rect1, wrect_t *rect2, int fallbackDigitIndex )
{
	int dimRed = red;
	int dimGreen = green;
	int dimBlue = blue;
	ScaleColors( dimRed, dimGreen, dimBlue, HUD_DIGITAL_DIM_ALPHA );

	if( dull1 && dull2 && rect1 && rect2 )
	{
		SPR_Set( dull1, dimRed, dimGreen, dimBlue );
		SPR_DrawAdditive( 0, x, y, rect1 );
		SPR_Set( dull2, dimRed, dimGreen, dimBlue );
		SPR_DrawAdditive( 0, x + digitWidth, y, rect2 );
		SPR_Set( dull1, dimRed, dimGreen, dimBlue );
		SPR_DrawAdditive( 0, x + 2 * digitWidth, y, rect1 );
		return;
	}

	// Some low-resolution HUD atlases omit the dull sprites.
	HSPRITE fallback = gHUD.GetSprite( fallbackDigitIndex );
	if( fallback && fallbackDigitIndex >= 0 )
	{
		const wrect_t *rect = &gHUD.GetSpriteRect( fallbackDigitIndex );
		for( int slot = 0; slot < 3; ++slot )
		{
			SPR_Set( fallback, dimRed, dimGreen, dimBlue );
			SPR_DrawAdditive( 0, x + slot * digitWidth, y, rect );
		}
	}
}

bool CHudAmmo::IsFreeAimWeapon( void ) const
{
	return m_pWeapon && ( m_pWeapon->iFlags & ITEM_FLAG_FREE_AIM ) != 0;
}

float IN_FreeAimGetRenderFov( void );

static void HUD_GetWeaponCrosshairSprite( const WEAPON *weapon, qboolean zoomed,
	qboolean onTarget, HSPRITE *sprite, wrect_t *rect )
{
	if( sprite )
		*sprite = 0;
	if( rect )
		memset( rect, 0, sizeof( *rect ) );

	if( !weapon || !sprite || !rect )
		return;

	if( zoomed )
	{
		if( onTarget && weapon->hZoomedAutoaim )
		{
			*sprite = weapon->hZoomedAutoaim;
			*rect = weapon->rcZoomedAutoaim;
		}
		else
		{
			*sprite = weapon->hZoomedCrosshair;
			*rect = weapon->rcZoomedCrosshair;
		}
	}
	else if( onTarget && weapon->hAutoaim )
	{
		*sprite = weapon->hAutoaim;
		*rect = weapon->rcAutoaim;
	}
	else
	{
		*sprite = weapon->hCrosshair;
		*rect = weapon->rcCrosshair;
	}
}

static void HUD_DrawScaledCrosshairPass( HSPRITE sprite, const wrect_t *rect,
	int x, int y, int drawWidth, int drawHeight, int alpha,
	int red, int green, int blue )
{
	SPR_Set( sprite, red, green, blue );
	if( gEngfuncs.pfnSPR_SetAlpha )
		gEngfuncs.pfnSPR_SetAlpha( alpha );

	// Use Xash's generic HUD-sprite path to preserve the source UV rectangle
	// while drawing either the full reticle or a vertically cropped section.
	if( gEngfuncs.pfnSPR_DrawGeneric )
	{
		gEngfuncs.pfnSPR_DrawGeneric( 0,
			HUD_AdjustX( x ), HUD_AdjustY( y ), rect, 0, 0,
			HUD_AdjustWidth( x, drawWidth ),
			HUD_AdjustHeight( y, drawHeight ) );
	}
	else
	{
		// Compatibility fallback retains the sprite's native dimensions.
		SPR_DrawHoles( 0, x, y, rect );
	}
}

static void HUD_DrawVerticalHealthMeter( HSPRITE sprite, const wrect_t *rect,
	int x, int y, int drawWidth, int drawHeight, int alpha,
	float healthFraction, float animationTime )
{
	const int sourceWidth = rect->right - rect->left;
	const int sourceHeight = rect->bottom - rect->top;
	if( sourceWidth <= 0 || sourceHeight <= 0 )
		return;

	// The reticle remains white underneath the red health fill.
	HUD_DrawScaledCrosshairPass( sprite, rect, x, y,
		drawWidth, drawHeight, alpha, 255, 255, 255 );

	if( healthFraction <= 0.0f )
		return;

	if( healthFraction >= 1.0f )
	{
		HUD_DrawScaledCrosshairPass( sprite, rect, x, y,
			drawWidth, drawHeight, alpha, 255, 0, 0 );
		return;
	}

	// Older renderers without generic scaled sprite drawing retain the
	// straight-edged meter rather than receiving incorrectly-sized slices.
	if( !gEngfuncs.pfnSPR_DrawGeneric )
	{
		int fillSourceHeight = (int)( sourceHeight * healthFraction + 0.5f );
		int fillDrawHeight = (int)( drawHeight * healthFraction + 0.5f );
		if( fillSourceHeight < 1 ) fillSourceHeight = 1;
		if( fillDrawHeight < 1 ) fillDrawHeight = 1;
		if( fillSourceHeight > sourceHeight ) fillSourceHeight = sourceHeight;
		if( fillDrawHeight > drawHeight ) fillDrawHeight = drawHeight;

		wrect_t fillRect = *rect;
		fillRect.top = rect->bottom - fillSourceHeight;
		HUD_DrawScaledCrosshairPass( sprite, &fillRect, x,
			y + drawHeight - fillDrawHeight, drawWidth, fillDrawHeight,
			alpha, 255, 0, 0 );
		return;
	}

	// A handful of thin vertical slices lets the red fill follow a smooth,
	// animated liquid surface instead of one straight horizontal boundary.
	// The wave has zero average offset, so its centre remains tied to health.
	int segments = drawWidth;
	if( segments > sourceWidth ) segments = sourceWidth;
	if( segments > 64 ) segments = 64;
	if( segments < 1 ) return;

	const float edgeEnvelope = fminf( 1.0f,
		fminf( healthFraction * 8.0f, ( 1.0f - healthFraction ) * 8.0f ) );
	const float wavePhase = animationTime * 1.7f;

	for( int i = 0; i < segments; ++i )
	{
		const int sourceLeft = rect->left + ( sourceWidth * i ) / segments;
		const int sourceRight = rect->left + ( sourceWidth * ( i + 1 ) ) / segments;
		const int destLeft = x + ( drawWidth * i ) / segments;
		const int destRight = x + ( drawWidth * ( i + 1 ) ) / segments;
		const int columnSourceWidth = sourceRight - sourceLeft;
		const int columnDrawWidth = destRight - destLeft;

		if( columnSourceWidth <= 0 || columnDrawWidth <= 0 )
			continue;

		const float normalizedX = ( (float)i + 0.5f ) / (float)segments;
		const float phase = normalizedX * 6.28318530718f;
		const float wave =
			( 0.035f * sinf( phase + wavePhase ) +
			  0.012f * sinf( phase * 2.0f - wavePhase * 0.67f ) ) *
			edgeEnvelope;

		float columnHealth = healthFraction + wave;
		if( columnHealth < 0.0f ) columnHealth = 0.0f;
		if( columnHealth > 1.0f ) columnHealth = 1.0f;

		int fillSourceHeight = (int)( sourceHeight * columnHealth + 0.5f );
		int fillDrawHeight = (int)( drawHeight * columnHealth + 0.5f );
		if( fillSourceHeight < 1 || fillDrawHeight < 1 )
			continue;
		if( fillSourceHeight > sourceHeight ) fillSourceHeight = sourceHeight;
		if( fillDrawHeight > drawHeight ) fillDrawHeight = drawHeight;

		wrect_t columnRect = *rect;
		columnRect.left = sourceLeft;
		columnRect.right = sourceRight;
		columnRect.top = rect->bottom - fillSourceHeight;

		const int fillY = y + drawHeight - fillDrawHeight;
		HUD_DrawScaledCrosshairPass( sprite, &columnRect,
			destLeft, fillY, columnDrawWidth, fillDrawHeight,
			alpha, 255, 0, 0 );
	}
}

static void HUD_DrawScaledCrosshair( HSPRITE sprite, const wrect_t *rect,
	int centerX, int centerY, float scale, int alpha, int red, int green, int blue,
	float healthMeterFraction )
{
	int width, height, drawWidth, drawHeight;
	int x, y;

	if( !sprite || !rect )
		return;

	width = rect->right - rect->left;
	height = rect->bottom - rect->top;
	if( width <= 0 || height <= 0 )
		return;

	if( scale < 1.0f ) scale = 1.0f;
	if( scale > 3.0f ) scale = 3.0f;

	// The shared TGA is a full-canvas image, not its on-screen dimensions.
	// Keep its normal HUD footprint at 40x40 and scale that destination
	// size with the RealRTCW spread response.
	const int baseWidth = ( sprite == s_hDynamicCrosshairTGA ) ? 40 : width;
	const int baseHeight = ( sprite == s_hDynamicCrosshairTGA ) ? 40 : height;
	drawWidth = (int)( baseWidth * scale + 0.5f );
	drawHeight = (int)( baseHeight * scale + 0.5f );
	if( drawWidth < 1 ) drawWidth = 1;
	if( drawHeight < 1 ) drawHeight = 1;

	x = centerX - drawWidth / 2;
	y = centerY - drawHeight / 2;

	if( alpha < 0 ) alpha = 0;
	if( alpha > 255 ) alpha = 255;

	if( healthMeterFraction >= 0.0f )
	{
		if( healthMeterFraction > 1.0f )
			healthMeterFraction = 1.0f;

		HUD_DrawVerticalHealthMeter( sprite, rect, x, y,
			drawWidth, drawHeight, alpha, healthMeterFraction,
			gHUD.m_flTime );
		return;
	}

	if( red < 0 ) red = 0;
	if( red > 255 ) red = 255;
	if( green < 0 ) green = 0;
	if( green > 255 ) green = 255;
	if( blue < 0 ) blue = 0;
	if( blue > 255 ) blue = 255;

	HUD_DrawScaledCrosshairPass( sprite, rect, x, y,
		drawWidth, drawHeight, alpha, red, green, blue );
}

void CHudAmmo::DrawFreeAimCrosshair( void )
{
	const bool freeAim = IsFreeAimWeapon() && IN_FreeAimIsActive();
	const bool dynamicCrosshair = ( CVAR_GET_FLOAT( "cl_dynamiccrosshair" ) != 0.0f );
	const float friendlyBlendAtFrameStart = HUD_GetFriendlyCrosshairBlend( gHUD.m_flTime );
	const bool friendlyCrosshairActive = s_hFriendlyCrosshairTGA &&
		( s_bCrosshairFriendlyTargetActive || friendlyBlendAtFrameStart > 0.0f );
	const bool useClientCrosshair = freeAim || dynamicCrosshair ||
		friendlyCrosshairActive;
	const bool hudHidden = ( gHUD.m_iHideHUDDisplay & ( HIDEHUD_WEAPONS | HIDEHUD_ALL ) ) != 0;
	wrect_t nullRect = { 0, };
	HSPRITE sprite = 0;
	wrect_t rect;
	int centerX, centerY;
	float scale = 1.0f;
	int alpha;

	// When dynamic sizing is disabled, return ordinary weapons to Xash's
	// native crosshair renderer. Free-aim keeps its existing off-centre path.
	if( !useClientCrosshair )
	{
		if( !m_pWeapon || hudHidden || gHUD.m_fPlayerDead ||
			CVAR_GET_FLOAT( "crosshair" ) == 0.0f )
		{
			SetCrosshair( 0, nullRect, 0, 0, 0 );
		}
		else
		{
			HUD_GetWeaponCrosshairSprite( m_pWeapon, gHUD.m_inScope,
				s_bCrosshairOnTarget, &sprite, &rect );
			SetCrosshair( sprite, rect, 255, 255, 255 );
		}
		return;
	}

	// The engine crosshair must be disabled while the HUD draws its scaled
	// replacement, otherwise the fixed-size engine sprite would be doubled.
	SetCrosshair( 0, nullRect, 0, 0, 0 );

	if( !m_pWeapon || hudHidden || gHUD.m_fPlayerDead ||
		CVAR_GET_FLOAT( "crosshair" ) == 0.0f ||
		ScreenWidth <= 0 || ScreenHeight <= 0 )
		return;

	if( freeAim )
	{
		if( !IN_FreeAimIsActive() )
			return;

		if( s_hDynamicCrosshairTGA )
		{
			sprite = s_hDynamicCrosshairTGA;
			rect = s_rcDynamicCrosshairTGA;
		}
		else
		{
			sprite = m_pWeapon->hCrosshair;
			rect = m_pWeapon->rcCrosshair;
		}

		float flFov = IN_FreeAimGetRenderFov();
		if( flFov < 1.0f ) flFov = 1.0f;
		if( flFov > 179.0f ) flFov = 179.0f;
		const float flHalfFovTan = tanf( flFov * 0.008726646259971648f );
		if( flHalfFovTan <= 0.0001f )
			return;

		// GoldSrc's FOV is horizontal. Equal pixel scaling follows from the
		// perspective projection for square pixels, including non-4:3 screens.
		const float flPixelsPerTangent = ( ScreenWidth * 0.5f ) / flHalfFovTan;
		const float flYaw = IN_FreeAimGetYaw() * 0.017453292519943295f;
		const float flPitch = IN_FreeAimGetPitch() * 0.017453292519943295f;
		centerX = ScreenWidth / 2 - (int)( tanf( flYaw ) * flPixelsPerTangent );
		const float flCosYaw = Q_max( 0.001f, cosf( flYaw ) );
		centerY = ScreenHeight / 2 + (int)( tanf( flPitch ) / flCosYaw * flPixelsPerTangent );
	}
	else
	{
		if( s_hDynamicCrosshairTGA )
		{
			sprite = s_hDynamicCrosshairTGA;
			rect = s_rcDynamicCrosshairTGA;
		}
		else
		{
			HUD_GetWeaponCrosshairSprite( m_pWeapon, gHUD.m_inScope,
				s_bCrosshairOnTarget, &sprite, &rect );
		}
		centerX = ScreenWidth / 2;
		centerY = ScreenHeight / 2;
	}

	if( !sprite )
		return;

	// RealRTCW scales a normal reticle by 1 + 2 * normalized aim spread.
	// Keep dedicated zoom/scope graphics fixed, but retain the same response
	// for ordinary weapons and the already-offset free-aim reticle.
	if( dynamicCrosshair && !gHUD.m_inScope )
		scale = 1.0f + 2.0f * HUD_GetDynamicCrosshairSpread();

	float crosshairAlpha = CVAR_GET_FLOAT( "cl_crosshairalpha" );
	if( crosshairAlpha < 0.0f ) crosshairAlpha = 0.0f;
	if( crosshairAlpha > 1.0f ) crosshairAlpha = 1.0f;
	alpha = (int)( crosshairAlpha * 255.0f + 0.5f );
	int red = 255;
	int green = 255;
	int blue = 255;
	float healthMeterFraction = -1.0f;
	const bool verticalHealthMeter =
		( CVAR_GET_FLOAT( "cl_crosshairhealthmode" ) != 0.0f );

	if( s_bCrosshairTargetActive )
	{
		const float healthFraction = s_iCrosshairTargetHealth / 100.0f;
		if( verticalHealthMeter )
		{
			// Mode 1 uses a bottom-anchored red fill instead of color blending.
			healthMeterFraction = healthFraction;
		}
		else
		{
			// Default mode: full-health enemies are red, fading toward white
			// as their health approaches zero.
			const int white = (int)( ( 1.0f - healthFraction ) * 255.0f + 0.5f );
			green = white;
			blue = white;
		}
	}

	float friendlyBlend = friendlyCrosshairActive ?
		friendlyBlendAtFrameStart : 0.0f;
	// A smoothstep gives the short crossfade a soft, unobtrusive start/end.
	friendlyBlend = friendlyBlend * friendlyBlend *
		( 3.0f - 2.0f * friendlyBlend );
	const int normalAlpha = (int)( alpha * ( 1.0f - friendlyBlend ) + 0.5f );

	if( normalAlpha > 0 )
	{
		HUD_DrawScaledCrosshair( sprite, &rect, centerX, centerY, scale,
			normalAlpha, red, green, blue, healthMeterFraction );
	}

	if( friendlyCrosshairActive && friendlyBlend > 0.0f )
	{
		float pulseScale = 1.0f;
		if( s_flFriendlyCrosshairPulseStart >= 0.0f )
		{
			const float pulseDuration = 0.22f;
			const float pulseTime = gHUD.m_flTime - s_flFriendlyCrosshairPulseStart;
			if( pulseTime >= 0.0f && pulseTime < pulseDuration )
			{
				pulseScale += 0.075f * sinf( pulseTime *
					3.14159265359f / pulseDuration );
			}
			else if( pulseTime >= pulseDuration )
			{
				s_flFriendlyCrosshairPulseStart = -1.0f;
			}
		}

		// Friendly reticle is fixed-size after its single entry pulse.
		const int friendlyWidth = (int)( 40.0f * pulseScale + 0.5f );
		const int friendlyHeight = (int)( 40.0f * pulseScale + 0.5f );
		const int friendlyAlpha = (int)( alpha * friendlyBlend + 0.5f );
		if( friendlyAlpha > 0 )
		{
			HUD_DrawScaledCrosshairPass( s_hFriendlyCrosshairTGA,
				&s_rcFriendlyCrosshairTGA,
				centerX - friendlyWidth / 2,
				centerY - friendlyHeight / 2,
				friendlyWidth, friendlyHeight, friendlyAlpha,
				255, 255, 255 );
		}
	}
}

int CHudAmmo::Draw( float flTime )
{
	int a, x, y, r, g, b;
	int ammoWidth, smallWidth;
	const int hasSuit = ( ( gHUD.m_iWeaponBits & ( 1 << WEAPON_SUIT ) ) != 0 );

	if( !hasSuit || ( gHUD.m_iHideHUDDisplay & ( HIDEHUD_WEAPONS | HIDEHUD_ALL ) ) )
	{
		HUD_VGuiAmmoSetVisible( 0 );
		return 1;
	}

	DrawWList( flTime );
	gHR.DrawAmmoHistory( flTime );

	if( !( m_iFlags & HUD_ACTIVE ) || !m_pWeapon )
	{
		HUD_VGuiAmmoSetVisible( 0 );
		return 0;
	}

	WEAPON *pw = m_pWeapon;
	if( pw->iAmmoType < 0 && pw->iAmmo2Type < 0 )
	{
		HUD_VGuiAmmoSetVisible( 0 );
		return 0;
	}

	ammoWidth = gHUD.GetSpriteRect( gHUD.m_HUD_number_0 ).right -
		gHUD.GetSpriteRect( gHUD.m_HUD_number_0 ).left;
	const int smallBase = ( gHUD.m_HUD_number_sm_0 >= 0 ) ?
		gHUD.m_HUD_number_sm_0 : gHUD.m_HUD_number_0;
	smallWidth = gHUD.GetSpriteRect( smallBase ).right -
		gHUD.GetSpriteRect( smallBase ).left;
	if( ammoWidth <= 0 )
		return 0;
	if( smallWidth <= 0 )
		smallWidth = ammoWidth;

	a = (int)Q_max( MIN_ALPHA, m_fFade );
	if( m_fFade > 0 )
		m_fFade -= ( (float)gHUD.m_flTimeDelta * 20.0f );

	HUD_DigitalSetWhite( r, g, b );
	ScaleColors( r, g, b, a );

	y = ScreenHeight - gHUD.m_iFontHeight - gHUD.m_iFontHeight / 2;
	y += gHUD.m_iHudNumbersYOffset;

	if( pw->iAmmoType > 0 )
	{
		const int reserveAmmo = gWR.CountAmmo( pw->iAmmoType );
		const int iconWidth = pw->rcAmmo.right - pw->rcAmmo.left;
		const bool hasIcon = ( pw->hAmmo && iconWidth > 0 );
		const bool useVGuiRequested = ( CVAR_GET_FLOAT( "hud_vgui" ) != 0.0f );
		bool useVGuiAmmo = useVGuiRequested;

		if( pw->iClip >= 0 )
		{
			// Preserve the established VGUI anchor. Sprite mode uses the same
			// three large slots, followed by the divider and three small slots.
			const int numberStartX = ScreenWidth - ( 8 * ammoWidth ) - iconWidth;
			const int dividerWidth = ( m_prcDivider ) ?
				( m_prcDivider->right - m_prcDivider->left ) : Q_max( 1, ammoWidth / 10 );
			const int vguiNumberEndX = numberStartX + ( 3 * ammoWidth ) +
				ammoWidth / 2 + ( ammoWidth / 10 ) + ammoWidth / 2 + ( 3 * ammoWidth );
			x = numberStartX + ( 3 * ammoWidth ) + ammoWidth / 2 +
				dividerWidth + ammoWidth / 2 + ( 3 * smallWidth );

			if( useVGuiAmmo &&
				!HUD_VGuiAmmoUpdate( pw->iClip, reserveAmmo, 1, r, g, b,
					vguiNumberEndX + ( hasIcon ? iconWidth : 0 ), y ) )
				useVGuiAmmo = false;

			if( !useVGuiAmmo )
			{
				HUD_VGuiAmmoSetVisible( 0 );

				HUD_DrawAmmoDigitGhosts( numberStartX, y, ammoWidth, r, g, b,
					m_hDigitsBG1, m_hDigitsBG2, m_prcDigitsBG1, m_prcDigitsBG2,
					gHUD.m_HUD_number_0 + 8 );

				if( m_hAmmoText && m_prcAmmoText )
				{
					SPR_Set( m_hAmmoText, r, g, b );
					SPR_DrawAdditive( 0, numberStartX, y - 10, m_prcAmmoText );
				}

				x = gHUD.DrawHudNumber( numberStartX, y,
					DHN_DRAWZERO | DHN_3DIGITS, pw->iClip, r, g, b );

				const int dividerX = x + ammoWidth / 2;
				if( m_hDivider && m_prcDivider )
				{
					SPR_Set( m_hDivider, r, g, b );
					SPR_DrawAdditive( 0, dividerX, y, m_prcDivider );
				}
				else
					FillRGBA( dividerX, y, dividerWidth, gHUD.m_iFontHeight, r, g, b, a );

				const int reserveX = dividerX + dividerWidth + ammoWidth / 2;
				HUD_DrawAmmoDigitGhosts( reserveX, y + 7, smallWidth, r, g, b,
					m_hDigitsSmBG1, m_hDigitsSmBG2,
					m_prcDigitsSmBG1, m_prcDigitsSmBG2, smallBase + 8 );

				x = gHUD.DrawHudNumberSm( reserveX, y + 7,
					DHN_DRAWZERO_SM | DHN_3DIGITS_SM, reserveAmmo, r, g, b );

				if( hasIcon )
				{
					const int iconY = y - ( ( pw->rcAmmo.bottom - pw->rcAmmo.top ) / 8 );
					SPR_Set( pw->hAmmo, r, g, b );
					SPR_DrawAdditive( 0, x + 5, iconY, &pw->rcAmmo );
				}
			}
		}
		else
		{
			const int numberStartX = ScreenWidth - ( 4 * ammoWidth ) - iconWidth;
			if( useVGuiAmmo )
			{
				x = numberStartX + ( 3 * ammoWidth );
				if( !HUD_VGuiAmmoUpdate( 0, reserveAmmo, 0, r, g, b,
					x + ( hasIcon ? iconWidth : 0 ), y ) )
					useVGuiAmmo = false;
			}

			if( !useVGuiAmmo )
			{
				HUD_VGuiAmmoSetVisible( 0 );
				HUD_DrawAmmoDigitGhosts( numberStartX, y, ammoWidth, r, g, b,
					m_hDigitsBG1, m_hDigitsBG2, m_prcDigitsBG1, m_prcDigitsBG2,
					gHUD.m_HUD_number_0 + 8 );

				if( m_hAmmoText && m_prcAmmoText )
				{
					SPR_Set( m_hAmmoText, r, g, b );
					SPR_DrawAdditive( 0, numberStartX, y - 10, m_prcAmmoText );
				}

				x = gHUD.DrawHudNumber( numberStartX, y,
					DHN_DRAWZERO | DHN_3DIGITS, reserveAmmo, r, g, b );
				if( hasIcon )
				{
					const int iconY = y - ( ( pw->rcAmmo.bottom - pw->rcAmmo.top ) / 8 );
					SPR_Set( pw->hAmmo, r, g, b );
					SPR_DrawAdditive( 0, x + 5, iconY, &pw->rcAmmo );
				}
			}
		}
	}
	else
		HUD_VGuiAmmoSetVisible( 0 );

	// The reference HUD uses the small digit atlas for the secondary ammo row.
	if( pw->iAmmo2Type > 0 )
	{
		const int secondaryAmmo = gWR.CountAmmo( pw->iAmmo2Type );
		const int iconWidth = pw->rcAmmo2.right - pw->rcAmmo2.left;
		if( secondaryAmmo > 0 )
		{
			const int secondaryY = y - gHUD.m_iFontHeight - gHUD.m_iFontHeight / 4;
			const int numberX = ScreenWidth - ( 3 * smallWidth ) - ( pw->hAmmo2 ? iconWidth + 5 : 0 );
			HUD_DrawAmmoDigitGhosts( numberX, secondaryY, smallWidth, r, g, b,
				m_hDigitsSmBG1, m_hDigitsSmBG2,
				m_prcDigitsSmBG1, m_prcDigitsSmBG2, smallBase + 8 );
			x = gHUD.DrawHudNumberSm( numberX, secondaryY,
				DHN_DRAWZERO_SM | DHN_3DIGITS_SM, secondaryAmmo, r, g, b );

			if( pw->hAmmo2 && iconWidth > 0 )
			{
				const int iconY = secondaryY -
					( ( pw->rcAmmo2.bottom - pw->rcAmmo2.top ) / 8 );
				SPR_Set( pw->hAmmo2, r, g, b );
				SPR_DrawAdditive( 0, x + 5, iconY, &pw->rcAmmo2 );
			}
		}
	}

	return 1;
}
//
// Draws the ammo bar on the hud
//
int DrawBar( int x, int y, int width, int height, float f )
{
	int r, g, b;

	if( f < 0 )
		f = 0;
	if( f > 1 )
		f = 1;

	if( f )
	{
		int w = f * width;

		// Always show at least one pixel if we have ammo.
		if( w <= 0 )
			w = 1;
		UnpackRGB( r, g, b, RGB_GREENISH );
		FillRGBA( x, y, w, height, r, g, b, 255 );
		x += w;
		width -= w;
	}

	UnpackRGB( r, g, b, RGB_YELLOWISH );

	FillRGBA( x, y, width, height, r, g, b, 128 );

	return ( x + width );
}

void DrawAmmoBar( WEAPON *p, int x, int y, int width, int height )
{
	if( !p )
		return;

	if( p->iAmmoType != -1 )
	{
		if( !gWR.CountAmmo( p->iAmmoType ) )
			return;

		float f = (float)gWR.CountAmmo( p->iAmmoType ) / (float)p->iMax1;
		
		x = DrawBar( x, y, width, height, f );

		// Do we have secondary ammo too?
		if( p->iAmmo2Type != -1 )
		{
			f = (float)gWR.CountAmmo( p->iAmmo2Type ) / (float)p->iMax2;

			x += 5; //!!!

			DrawBar( x, y, width, height, f );
		}
	}
}

//
// Draw Weapon Menu
//
int CHudAmmo::DrawWList( float flTime )
{
	int r, g, b, x, y, a, i;

	if( !gpActiveSel )
		return 0;

	int iActiveSlot;

	if( gpActiveSel == (WEAPON *) 1 )
		iActiveSlot = -1;	// current slot has no weapons
	else 
		iActiveSlot = gpActiveSel->iSlot;

	x = 10; //!!!
	y = 10; //!!!

	// Ensure that there are available choices in the active slot
	if( iActiveSlot > 0 )
	{
		if( !gWR.GetFirstPos( iActiveSlot ) )
		{
			gpActiveSel = (WEAPON *) 1;
			iActiveSlot = -1;
		}
	}

	// Draw top line
	for( i = 0; i < MAX_WEAPON_SLOTS; i++ )
	{
		int iWidth;

		UnpackRGB( r, g, b, RGB_YELLOWISH );

		if( iActiveSlot == i )
			a = 255;
		else
			a = 192;

		ScaleColors( r, g, b, 255 );
		SPR_Set( gHUD.GetSprite( m_HUD_bucket0 + i ), r, g, b );

		// make active slot wide enough to accomodate gun pictures
		if( i == iActiveSlot )
		{
			WEAPON *p = gWR.GetFirstPos( iActiveSlot );
			if( p )
				iWidth = p->rcActive.right - p->rcActive.left;
			else
				iWidth = giBucketWidth;
		}
		else
			iWidth = giBucketWidth;

		SPR_DrawAdditive( 0, x, y, &gHUD.GetSpriteRect( m_HUD_bucket0 + i ) );
		
		x += iWidth + 5;
	}

	a = 128; //!!!
	x = 10;

	// Draw all of the buckets
	for( i = 0; i < MAX_WEAPON_SLOTS; i++ )
	{
		y = giBucketHeight + 10;

		// If this is the active slot, draw the bigger pictures,
		// otherwise just draw boxes
		if( i == iActiveSlot )
		{
			WEAPON *p = gWR.GetFirstPos( i );
			int iWidth = giBucketWidth;
			if( p )
				iWidth = p->rcActive.right - p->rcActive.left;

			for( int iPos = 0; iPos < MAX_WEAPON_POSITIONS; iPos++ )
			{
				p = gWR.GetWeaponSlot( i, iPos );

				if( !p || !p->iId )
					continue;

				UnpackRGB( r, g, b, RGB_YELLOWISH );

				// if active, then we must have ammo.
				if( gpActiveSel == p )
				{
					SPR_Set( p->hActive, r, g, b );
					SPR_DrawAdditive( 0, x, y, &p->rcActive );

					SPR_Set( gHUD.GetSprite( m_HUD_selection ), r, g, b );
					SPR_DrawAdditive( 0, x, y, &gHUD.GetSpriteRect( m_HUD_selection ) );
				}
				else
				{
					// Draw Weapon if Red if no ammo
					if( gWR.HasAmmo( p ) )
						ScaleColors( r, g, b, 192 );
					else
					{
						UnpackRGB( r, g, b, RGB_REDISH );
						ScaleColors( r, g, b, 128 );
					}

					SPR_Set( p->hInactive, r, g, b );
					SPR_DrawAdditive( 0, x, y, &p->rcInactive );
				}

				// Draw Ammo Bar
				DrawAmmoBar( p, x + giABWidth / 2, y, giABWidth, giABHeight );
				
				y += p->rcActive.bottom - p->rcActive.top + 5;
			}

			x += iWidth + 5;
		}
		else
		{
			// Draw Row of weapons.
			UnpackRGB( r, g, b, RGB_YELLOWISH );

			for( int iPos = 0; iPos < MAX_WEAPON_POSITIONS; iPos++ )
			{
				WEAPON *p = gWR.GetWeaponSlot( i, iPos );

				if( !p || !p->iId )
					continue;

				if( gWR.HasAmmo( p ) )
				{
					UnpackRGB( r, g, b, RGB_YELLOWISH );
					a = 128;
				}
				else
				{
					UnpackRGB( r, g, b, RGB_REDISH );
					a = 96;
				}

				FillRGBA( x, y, giBucketWidth, giBucketHeight, r, g, b, a );

				y += giBucketHeight + 5;
			}

			x += giBucketWidth + 5;
		}
	}

	return 1;
}

/* =================================
	GetSpriteList

Finds and returns the matching 
sprite name 'psz' and resolution 'iRes'
in the given sprite list 'pList'
iCount is the number of items in the pList
================================= */
client_sprite_t *GetSpriteList( client_sprite_t *pList, const char *psz, int iRes, int iCount )
{
	if( !pList )
		return NULL;

	int i = iCount;
	client_sprite_t *p = pList;

	while( i-- )
	{
		if( p->iRes == iRes && !strcmp( psz, p->szName ))
			return p;
		p++;
	}

	return NULL;
}
