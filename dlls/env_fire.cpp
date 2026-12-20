// GoldSrc/Xash3D port of Source SDK env_fire heat and fuel behavior.
//
// The gameplay model follows Valve's Source SDK CFire implementation:
// heat accumulation, ignition, finite fuel, fire-to-fire heat transfer,
// periodic burn damage, extinguishing, and Source-compatible key/flag values.
// Rendering deliberately uses the native GoldSrc CSprite path so the effect
// remains independent of Source's particle system.
//
// Default flame asset: sprites/fire.spr
// Valve Source SDK reference: src/game/server/fire.cpp and fire.h.

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "saverestore.h"
#include "effects.h"

#include <cmath>
#include <stdio.h>
#include "env_fire.h"

#define ENV_FIRE_SPRITE "sprites/fire.spr"

#define SF_FIRE_INFINITE             0x0001
#define SF_FIRE_SMOKELESS            0x0002
#define SF_FIRE_START_ON             0x0004
#define SF_FIRE_START_FULL           0x0008
#define SF_FIRE_DONT_DROP            0x0010
#define SF_FIRE_NO_GLOW              0x0020
#define SF_FIRE_DIE_PERMANENT        0x0080
#define SF_FIRE_VISIBLE_FROM_ABOVE   0x0100

#define FIRE_MAX_HEAT_LEVEL          64.0f
#define FIRE_HEIGHT                  256.0f
#define FIRE_WIDTH                   128.0f
#define FIRE_SPREAD_DAMAGE_MULTIPLIER 2.0f
#define FIRE_THINK_INTERVAL          0.1f
#define FIRE_DAMAGE_INTERVAL         1.0f
#define FIRE_DEFAULT_ATTACK_TIME     4.0f
#define FIRE_DEFAULT_FUEL            30.0f
#define FIRE_NORMAL_ATTACK_TIME       20.0f
#define FIRE_SPRITE_REFERENCE_HEIGHT 128.0f

// Source SDK fire tuning defaults. Kept local to this entity instead of
// introducing global engine cvars with potentially conflicting names.
#define FIRE_ABSORPTION_RATE         3.0f
#define FIRE_MAX_ABSORPTION          50.0f
#define FIRE_EXTINGUISH_ABSORPTION   5.0f
#define FIRE_INCOMING_HEAT_SCALE     0.1f
#define FIRE_HEAT_SCALE              1.0f
#define FIRE_DAMAGE_BASE             1.0f
#define FIRE_DAMAGE_SCALE             0.1f
#define FIRE_GROWTH_RATE             1.0f

enum
{
	FIRE_NATURAL = 0,
	FIRE_PLASMA = 1
};

static float EnvFire_Clamp( float value, float minimum, float maximum )
{
	if( value < minimum )
		return minimum;
	if( value > maximum )
		return maximum;
	return value;
}

static string_t EnvFire_AppendOutput( string_t current, const char *value )
{
	if( FStringNull( current ) )
		return ALLOC_STRING( value );

	char combined[2048];
	snprintf( combined, sizeof( combined ), "%s\n%s", STRING( current ), value );
	return ALLOC_STRING( combined );
}

static BOOL EnvFire_BoxesIntersect(
	const Vector &minsA, const Vector &maxsA,
	const Vector &minsB, const Vector &maxsB )
{
	if( maxsA.x < minsB.x || minsA.x > maxsB.x ||
		maxsA.y < minsB.y || minsA.y > maxsB.y ||
		maxsA.z < minsB.z || minsA.z > maxsB.z )
		return FALSE;

	return TRUE;
}

static void EnvFire_FireOutput( string_t targetSpec, CBaseEntity *pActivator, CBaseEntity *pCaller );
static int gmsgEnvFire = 0;
static int g_iEnvFireSmokeGeneration = 0;

static int EnvFire_NextSmokeGeneration( void )
{
	if( g_iEnvFireSmokeGeneration >= 0x7ffffffe )
		g_iEnvFireSmokeGeneration = 1;
	else
		++g_iEnvFireSmokeGeneration;
	return g_iEnvFireSmokeGeneration;
}

void EnvFire_Init( void )
{
	if( gmsgEnvFire <= 0 )
	{
		gmsgEnvFire = REG_USER_MSG( "EnvFire", -1 );
		if( gmsgEnvFire <= 0 )
			ALERT( at_console, "env_fire: failed to register EnvFire user message\n" );
	}
}

class CEnvFire : public CPointEntity
{
public:
	CEnvFire();

	void Precache( void );
	void Spawn( void );
	void Activate( void );
	void KeyValue( KeyValueData *pkvd );
	void Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value );
	void UpdateOnRemove( void );
	void FireInput( const char *inputName, const char *parameter );
	void SendSmokeState( int action, int destination, edict_t *pClient, float emissionScale );
	void SendSmokeStateToClient( edict_t *pClient );

	void EXPORT FireThink( void );

	int ObjectCaps( void )
	{
		return CPointEntity::ObjectCaps() & ~FCAP_ACROSS_TRANSITION;
	}

	virtual int Save( CSave &save );
	virtual int Restore( CRestore &restore );
	static TYPEDESCRIPTION m_SaveData[];

private:
	void StartFire( void );
	void Disable( void );
	void GoOut( void );
	void GoOutInSeconds( float seconds );
	void Extinguish( float heat );
	void AddHeat( float heat, BOOL selfHeat );
	void DestroyEffect( void );
	void UpdateEffectScale( float simTime, float fadeScale = 1.0f );
	BOOL GetFireDimensions( Vector *pFireMins, Vector *pFireMaxs );
	void UpdateFireBounds( void );
	void SetToOutSize( void );
	void StartSmoke( void );
	void UpdateSmokeState( float emissionScale );
	void StopSmoke( void );

	float m_flFuel;
	float m_flFireSize;
	float m_flAttackTime;
	float m_flIgnitionPoint;
	float m_flDamageScale;

	float m_flHeatLevel;
	float m_flHeatAbsorb;
	float m_flMaxHeat;
	float m_flDamageTime;
	float m_flLastThinkTime;
	float m_flNextSmokeUpdate;

	float m_flExtinguishStartTime;
	float m_flExtinguishEndTime;
	float m_flVisualScale;
	float m_flTargetVisualScale;

	int m_iFireType;
	int m_iEnabled;
	int m_iStartDisabled;
	int m_iExtinguishing;
	int m_iSmokeActive;
	int m_iSmokeGeneration;

	string_t m_iszOnIgnited;
	string_t m_iszOnExtinguished;

	CSprite *m_pFlameSprite;
};

LINK_ENTITY_TO_CLASS( env_fire, CEnvFire )

TYPEDESCRIPTION CEnvFire::m_SaveData[] =
{
	DEFINE_FIELD( CEnvFire, m_flFuel, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flFireSize, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flAttackTime, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flIgnitionPoint, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flDamageScale, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flHeatLevel, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flHeatAbsorb, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flMaxHeat, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flDamageTime, FIELD_TIME ),
	DEFINE_FIELD( CEnvFire, m_flLastThinkTime, FIELD_TIME ),
	DEFINE_FIELD( CEnvFire, m_flNextSmokeUpdate, FIELD_TIME ),
	DEFINE_FIELD( CEnvFire, m_flExtinguishStartTime, FIELD_TIME ),
	DEFINE_FIELD( CEnvFire, m_flExtinguishEndTime, FIELD_TIME ),
	DEFINE_FIELD( CEnvFire, m_flVisualScale, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_flTargetVisualScale, FIELD_FLOAT ),
	DEFINE_FIELD( CEnvFire, m_iFireType, FIELD_INTEGER ),
	DEFINE_FIELD( CEnvFire, m_iEnabled, FIELD_INTEGER ),
	DEFINE_FIELD( CEnvFire, m_iStartDisabled, FIELD_INTEGER ),
	DEFINE_FIELD( CEnvFire, m_iExtinguishing, FIELD_INTEGER ),
	DEFINE_FIELD( CEnvFire, m_iSmokeActive, FIELD_INTEGER ),
	DEFINE_FIELD( CEnvFire, m_iSmokeGeneration, FIELD_INTEGER ),
	DEFINE_FIELD( CEnvFire, m_iszOnIgnited, FIELD_STRING ),
	DEFINE_FIELD( CEnvFire, m_iszOnExtinguished, FIELD_STRING ),
	DEFINE_FIELD( CEnvFire, m_pFlameSprite, FIELD_CLASSPTR ),
};

IMPLEMENT_SAVERESTORE( CEnvFire, CPointEntity )

CEnvFire::CEnvFire()
{
	m_flFuel = FIRE_DEFAULT_FUEL;
	m_flFireSize = 64.0f;
	m_flAttackTime = FIRE_DEFAULT_ATTACK_TIME;
	m_flIgnitionPoint = 32.0f;
	m_flDamageScale = 1.0f;

	m_flHeatLevel = 0.0f;
	m_flHeatAbsorb = 0.0f;
	m_flMaxHeat = FIRE_MAX_HEAT_LEVEL * ( m_flFireSize / FIRE_HEIGHT );
	m_flDamageTime = 0.0f;
	m_flLastThinkTime = 0.0f;
	m_flNextSmokeUpdate = 0.0f;

	m_flExtinguishStartTime = 0.0f;
	m_flExtinguishEndTime = 0.0f;
	m_flVisualScale = 0.0f;
	m_flTargetVisualScale = 0.0f;

	m_iFireType = FIRE_NATURAL;
	m_iEnabled = TRUE;
	m_iStartDisabled = FALSE;
	m_iExtinguishing = FALSE;
	m_iSmokeActive = FALSE;
	m_iSmokeGeneration = 0;

	m_iszOnIgnited = 0;
	m_iszOnExtinguished = 0;
	m_pFlameSprite = NULL;
}


void CEnvFire::SendSmokeState( int action, int destination, edict_t *pClient, float emissionScale )
{
	if( gmsgEnvFire <= 0 || !m_iSmokeActive || !pev || m_iSmokeGeneration <= 0 )
		return;
	float strength = EnvFire_Clamp( m_flHeatLevel / FIRE_MAX_HEAT_LEVEL, 0.0f, 1.0f );
	strength *= EnvFire_Clamp( emissionScale, 0.0f, 1.0f );
	if( strength > 0.0f && strength < 0.06f ) strength = 0.06f;
	MESSAGE_BEGIN( destination, gmsgEnvFire, NULL, pClient );
		WRITE_BYTE( action );
		WRITE_SHORT( (short)ENTINDEX( edict() ) );
		WRITE_LONG( m_iSmokeGeneration );
		WRITE_COORD( pev->origin.x );
		WRITE_COORD( pev->origin.y );
		WRITE_COORD( pev->origin.z );
		WRITE_COORD( m_flFireSize );
		WRITE_BYTE( (int)( strength * 255.0f + 0.5f ) );
		int clientFlags = ( m_iFireType == FIRE_PLASMA ) ? 0x01 : 0;
		if( m_iFireType != FIRE_PLASMA && ( pev->spawnflags & SF_FIRE_SMOKELESS ) ) clientFlags |= 0x02;
		// Source applies these two flags to CFireSmoke, not to CPlasma.
		if( m_iFireType != FIRE_PLASMA && ( pev->spawnflags & SF_FIRE_NO_GLOW ) ) clientFlags |= 0x04;
		if( m_iFireType != FIRE_PLASMA && ( pev->spawnflags & SF_FIRE_VISIBLE_FROM_ABOVE ) ) clientFlags |= 0x08;
		WRITE_BYTE( clientFlags );
	MESSAGE_END();
}

void CEnvFire::SendSmokeStateToClient( edict_t *pClient )
{
	if( !m_iSmokeActive || !m_pFlameSprite || !pClient ) return;
	if( m_iSmokeGeneration <= 0 )
		m_iSmokeGeneration = EnvFire_NextSmokeGeneration();
	else if( m_iSmokeGeneration > g_iEnvFireSmokeGeneration )
		g_iEnvFireSmokeGeneration = m_iSmokeGeneration;
	float fade = 1.0f;
	if( m_iExtinguishing )
	{
		const float duration = m_flExtinguishEndTime - m_flExtinguishStartTime;
		if( duration > 0.0f )
			fade = 1.0f - EnvFire_Clamp(
				( gpGlobals->time - m_flExtinguishStartTime ) / duration, 0.0f, 1.0f );
	}
	SendSmokeState( 2, MSG_ONE, pClient, fade );
}

void CEnvFire::StartSmoke( void )
{
	if( !m_pFlameSprite ) return;
	// Always register the client visual state. Smokeless suppresses only smoke
	// injection; the warm light and optional above-view sprite remain active.
	m_iSmokeGeneration = EnvFire_NextSmokeGeneration();
	m_iSmokeActive = TRUE;
	m_flNextSmokeUpdate = gpGlobals->time + 0.5f;
	SendSmokeState( 2, MSG_ALL, NULL, 1.0f );
}

void CEnvFire::UpdateSmokeState( float emissionScale )
{
	if( !m_iSmokeActive || !m_pFlameSprite || gpGlobals->time < m_flNextSmokeUpdate )
		return;
	SendSmokeState( 0, MSG_ALL, NULL, emissionScale );
	m_flNextSmokeUpdate = gpGlobals->time + 0.5f;
}

void CEnvFire::StopSmoke( void )
{
	if( !m_iSmokeActive ) return;
	if( gmsgEnvFire > 0 )
	{
		MESSAGE_BEGIN( MSG_ALL, gmsgEnvFire, NULL );
			WRITE_BYTE( 1 );
			WRITE_SHORT( (short)ENTINDEX( edict() ) );
			WRITE_LONG( m_iSmokeGeneration );
		MESSAGE_END();
	}
	m_iSmokeActive = FALSE;
}

void EnvFire_SendSmokeStatesToClient( edict_t *pClient )
{
	if( !pClient || gmsgEnvFire <= 0 ) return;
	CBaseEntity *pEntity = NULL;
	while( ( pEntity = UTIL_FindEntityByClassname( pEntity, "env_fire" ) ) != NULL )
		((CEnvFire *)pEntity)->SendSmokeStateToClient( pClient );
}

void CEnvFire::Precache( void )
{
	PRECACHE_MODEL( ENV_FIRE_SPRITE );
}

void CEnvFire::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "health" ) )
	{
		m_flFuel = EnvFire_Clamp( (float)atof( pkvd->szValue ), 0.0f, 65535.0f );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "firesize" ) )
	{
		m_flFireSize = EnvFire_Clamp( (float)atof( pkvd->szValue ), 1.0f, 4096.0f );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "fireattack" ) )
	{
		m_flAttackTime = EnvFire_Clamp( (float)atof( pkvd->szValue ), 0.0f, 65535.0f );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "ignitionpoint" ) )
	{
		m_flIgnitionPoint = EnvFire_Clamp( (float)atof( pkvd->szValue ), 0.0f, 65535.0f );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "damagescale" ) )
	{
		m_flDamageScale = EnvFire_Clamp( (float)atof( pkvd->szValue ), 0.0f, 100.0f );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "firetype" ) )
	{
		m_iFireType = atoi( pkvd->szValue );
		if( m_iFireType != FIRE_PLASMA )
			m_iFireType = FIRE_NATURAL;
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "StartDisabled" ) || FStrEq( pkvd->szKeyName, "startdisabled" ) )
	{
		m_iStartDisabled = atoi( pkvd->szValue ) != 0;
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "OnIgnited" ) )
	{
		m_iszOnIgnited = EnvFire_AppendOutput( m_iszOnIgnited, pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "OnExtinguished" ) )
	{
		m_iszOnExtinguished = EnvFire_AppendOutput( m_iszOnExtinguished, pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else
	{
		CPointEntity::KeyValue( pkvd );
	}
}

void CEnvFire::Spawn( void )
{
	Precache();

	pev->solid = SOLID_NOT;
	pev->movetype = MOVETYPE_NONE;
	pev->takedamage = DAMAGE_NO;
	pev->effects |= EF_NODRAW;

	m_flFireSize = EnvFire_Clamp( m_flFireSize, 1.0f, 4096.0f );
	m_flMaxHeat = FIRE_MAX_HEAT_LEVEL * ( m_flFireSize / FIRE_HEIGHT );
	if( m_flMaxHeat < 0.001f )
		m_flMaxHeat = 0.001f;

	// Source's ignitionpoint is converted into an initial heat-absorption
	// reserve. Nearby fires must overcome it before this entity ignites.
	m_flHeatAbsorb = m_flIgnitionPoint * 0.05f;
	m_flHeatLevel = ( pev->spawnflags & SF_FIRE_START_FULL ) ? m_flMaxHeat : 0.0f;

	if( ( pev->spawnflags & SF_FIRE_INFINITE ) )
		m_flFuel = 0.0f;
	else if( m_flFuel > 0.0f )
		pev->spawnflags |= SF_FIRE_DIE_PERMANENT;

	if( m_iStartDisabled )
	{
		m_iEnabled = FALSE;
		// Source Disable() extinguishes a StartFull fire during Spawn.
		m_flHeatLevel = 0.0f;
	}
	else
	{
		m_iEnabled = TRUE;
	}

	m_iExtinguishing = FALSE;
	m_pFlameSprite = NULL;
	m_flVisualScale = 0.0f;
	m_flTargetVisualScale = 0.0f;
	m_flDamageTime = 0.0f;
	m_flLastThinkTime = gpGlobals->time;
	m_flNextSmokeUpdate = gpGlobals->time;
	m_iSmokeActive = FALSE;

	SetToOutSize();
	SetThink( NULL );
	pev->nextthink = 0.0f;
}

void CEnvFire::Activate( void )
{
	CPointEntity::Activate();

	// Preserve the generation sequence when restoring a save with active fires.
	if( m_iSmokeGeneration > g_iEnvFireSmokeGeneration )
		g_iEnvFireSmokeGeneration = m_iSmokeGeneration;
	if( m_iSmokeActive && m_iSmokeGeneration <= 0 )
		m_iSmokeGeneration = EnvFire_NextSmokeGeneration();

	if( !m_iStartDisabled && ( pev->spawnflags & SF_FIRE_START_ON ) )
	{
		m_iEnabled = TRUE;
		// Source SDK activates start-on fires at their maximum heat.
		m_flHeatLevel = m_flMaxHeat;
		StartFire();
	}
}

void CEnvFire::SetToOutSize( void )
{
	UTIL_SetSize( pev, Vector( -8.0f, -8.0f, 0.0f ), Vector( 8.0f, 8.0f, 8.0f ) );
}

void CEnvFire::UpdateFireBounds( void )
{
	// Match CFire::Start()'s fixed entity bounds. The active damage/spread
	// bounds are calculated separately from current heat in GetFireDimensions.
	const float boxWidth = ( m_flFireSize * ( FIRE_WIDTH / FIRE_HEIGHT ) ) * 0.5f;
	UTIL_SetSize( pev, Vector( -boxWidth, -boxWidth, 0.0f ),
		Vector( boxWidth, boxWidth, m_flFireSize ) );
}

BOOL CEnvFire::GetFireDimensions( Vector *pFireMins, Vector *pFireMaxs )
{
	if( m_flHeatLevel <= 0.0f )
	{
		*pFireMins = g_vecZero;
		*pFireMaxs = g_vecZero;
		return FALSE;
	}

	float scale = m_flHeatLevel / m_flMaxHeat;
	float damageRadius = scale * m_flFireSize * FIRE_WIDTH / FIRE_HEIGHT * 0.5f;
	damageRadius *= FIRE_SPREAD_DAMAGE_MULTIPLIER;

	if( damageRadius < 16.0f )
		damageRadius = 16.0f;

	*pFireMins = Vector( -damageRadius, -damageRadius, 0.0f );
	*pFireMaxs = Vector( damageRadius, damageRadius, m_flFireSize * scale );
	return TRUE;
}

void CEnvFire::StartFire( void )
{
	if( !m_iEnabled || m_pFlameSprite )
		return;

	Vector firePosition = pev->origin;

	if( !( pev->spawnflags & SF_FIRE_DONT_DROP ) )
	{
		TraceResult tr;
		UTIL_TraceLine( pev->origin, pev->origin - Vector( 0.0f, 0.0f, 1024.0f ),
			ignore_monsters, dont_ignore_glass, edict(), &tr );
		firePosition = tr.vecEndPos;
	}

	UTIL_SetOrigin( pev, firePosition );
	UpdateFireBounds();

	// Source's finite-fuel fires are removed permanently after burning out.
	if( !( pev->spawnflags & SF_FIRE_INFINITE ) && m_flFuel > 0.0f )
		pev->spawnflags |= SF_FIRE_DIE_PERMANENT;

	m_pFlameSprite = CSprite::SpriteCreate( ENV_FIRE_SPRITE, firePosition, FALSE );
	if( !m_pFlameSprite )
	{
		ALERT( at_error, "env_fire: failed to create flame sprite '%s'\n", ENV_FIRE_SPRITE );
		m_flHeatLevel = 0.0f;
		m_flTargetVisualScale = 0.0f;
		SetToOutSize();
		return;
	}

	m_pFlameSprite->pev->owner = edict();
	m_pFlameSprite->pev->framerate = 10.0f;
	m_pFlameSprite->SetTransparency( kRenderTransAdd, 255, 255, 255, 255, 0 );
	m_pFlameSprite->SetScale( 0.01f );
	m_pFlameSprite->TurnOn();

	m_flVisualScale = 0.01f;
	m_flTargetVisualScale = EnvFire_Clamp( m_flHeatLevel / FIRE_MAX_HEAT_LEVEL, 0.0f, 1.0f );
	m_flDamageTime = 0.0f;
	m_flLastThinkTime = gpGlobals->time;
	m_iExtinguishing = FALSE;

	EnvFire_FireOutput( m_iszOnIgnited, this, this );
	StartSmoke();

	SetThink( &CEnvFire::FireThink );
	pev->nextthink = gpGlobals->time + FIRE_THINK_INTERVAL;
}

void CEnvFire::DestroyEffect( void )
{
	if( m_pFlameSprite )
	{
		UTIL_Remove( m_pFlameSprite );
		m_pFlameSprite = NULL;
	}

	m_flVisualScale = 0.0f;
	m_flTargetVisualScale = 0.0f;
}

void CEnvFire::UpdateEffectScale( float simTime, float fadeScale )
{
	if( !m_pFlameSprite )
		return;

	const float strength = EnvFire_Clamp( m_flHeatLevel / FIRE_MAX_HEAT_LEVEL, 0.0f, 1.0f );
	const float target = EnvFire_Clamp( strength * fadeScale, 0.0f, 1.0f );
	m_flTargetVisualScale = target;

	// Source's fire effect interpolates scale over roughly half a second.
	// Smooth the GoldSrc sprite scale at the same rate instead of popping.
	const float blend = EnvFire_Clamp( simTime / 0.5f, 0.0f, 1.0f );
	m_flVisualScale += ( m_flTargetVisualScale - m_flVisualScale ) * blend;

	const float spriteScale = ( m_flFireSize / FIRE_SPRITE_REFERENCE_HEIGHT ) * m_flVisualScale;
	m_pFlameSprite->SetScale( EnvFire_Clamp( spriteScale, 0.001f, 64.0f ) );
	UTIL_SetOrigin( m_pFlameSprite->pev, pev->origin );
}

void CEnvFire::AddHeat( float heat, BOOL selfHeat )
{
	if( !m_iEnabled || heat <= 0.0f )
		return;

	if( !selfHeat && m_flHeatLevel > 0.0f )
		heat *= FIRE_INCOMING_HEAT_SCALE;

	if( m_flHeatAbsorb > 0.0f )
	{
		const float absorbedHeat = heat * FIRE_ABSORPTION_RATE;
		if( absorbedHeat > m_flHeatAbsorb )
		{
			heat -= m_flHeatAbsorb / FIRE_ABSORPTION_RATE;
			m_flHeatAbsorb = 0.0f;
		}
		else
		{
			m_flHeatAbsorb -= absorbedHeat;
			heat = 0.0f;
		}
	}

	const BOOL wasCold = ( m_flHeatLevel <= 0.0f );
	m_flHeatLevel += heat;

	if( m_flHeatLevel > m_flMaxHeat )
		m_flHeatLevel = m_flMaxHeat;

	if( wasCold && m_flHeatLevel > 0.0f && !m_pFlameSprite )
		StartFire();
}

void CEnvFire::Extinguish( float heat )
{
	if( !m_iEnabled || heat <= 0.0f )
		return;

	m_flHeatLevel -= heat;
	m_flHeatAbsorb += FIRE_EXTINGUISH_ABSORPTION * heat;
	if( m_flHeatAbsorb > FIRE_MAX_ABSORPTION )
		m_flHeatAbsorb = FIRE_MAX_ABSORPTION;

	// Source gradually moves heavily scripted fires toward its normal attack
	// time as they are repeatedly hit by an extinguisher.
	const float averageAttackTime = m_flMaxHeat *
		( FIRE_NORMAL_ATTACK_TIME / FIRE_MAX_HEAT_LEVEL );
	const float approachStep = 2.0f * gpGlobals->frametime;
	m_flAttackTime += EnvFire_Clamp(
		averageAttackTime - m_flAttackTime, -approachStep, approachStep );

	if( m_flHeatLevel <= 0.0f )
	{
		GoOut();
		return;
	}

	UpdateEffectScale( FIRE_THINK_INTERVAL );
}

void CEnvFire::GoOutInSeconds( float seconds )
{
	seconds = EnvFire_Clamp( seconds, 0.0f, 65535.0f );
	if( seconds <= 0.0f )
	{
		GoOut();
		return;
	}

	if( !m_pFlameSprite )
	{
		GoOut();
		return;
	}

	m_iExtinguishing = TRUE;
	m_flExtinguishStartTime = gpGlobals->time;
	m_flExtinguishEndTime = gpGlobals->time + seconds;

	SetThink( &CEnvFire::FireThink );
	pev->nextthink = gpGlobals->time + FIRE_THINK_INTERVAL;
}

void CEnvFire::GoOut( void )
{
	const BOOL wasBurning = ( m_pFlameSprite != NULL || m_flHeatLevel > 0.0f );

	StopSmoke();
	DestroyEffect();
	SetToOutSize();
	m_flHeatLevel = 0.0f;
	m_iExtinguishing = FALSE;
	m_flTargetVisualScale = 0.0f;
	SetThink( NULL );
	pev->nextthink = 0.0f;

	if( wasBurning )
		EnvFire_FireOutput( m_iszOnExtinguished, this, this );

	if( pev->spawnflags & SF_FIRE_DIE_PERMANENT )
		UTIL_Remove( this );
}

void CEnvFire::Disable( void )
{
	m_iEnabled = FALSE;
	if( m_flHeatLevel > 0.0f || m_pFlameSprite )
		GoOut();
}

void CEnvFire::FireThink( void )
{
	const float now = gpGlobals->time;
	float simTime = now - m_flLastThinkTime;
	if( simTime <= 0.0f || simTime > 0.25f )
		simTime = FIRE_THINK_INTERVAL;
	m_flLastThinkTime = now;

	pev->nextthink = now + FIRE_THINK_INTERVAL;

	if( !m_pFlameSprite )
	{
		SetThink( NULL );
		pev->nextthink = 0.0f;
		return;
	}

	// ExtinguishTemporary/Extinguish fade the sprite to zero, then perform the
	// same GoOut transition used by the Source implementation.
	if( m_iExtinguishing )
	{
		const float duration = m_flExtinguishEndTime - m_flExtinguishStartTime;
		float fraction = 1.0f;
		if( duration > 0.0f )
			fraction = EnvFire_Clamp( ( now - m_flExtinguishStartTime ) / duration, 0.0f, 1.0f );

		const float fade = 1.0f - fraction;
		UpdateEffectScale( simTime, fade );
		UpdateSmokeState( fade );
		if( now >= m_flExtinguishEndTime )
			GoOut();
		return;
	}

	if( m_flFuel > 0.0f )
	{
		m_flFuel -= simTime;
		if( m_flFuel <= 0.0f )
		{
			m_flFuel = 0.0f;
			GoOutInSeconds( 1.0f );
			return;
		}
	}

	// Source computes the outgoing heat fraction against the fixed 64-unit
	// heat scale, then grows this fire before calculating outgoing heat.
	const float strength = EnvFire_Clamp(
		m_flHeatLevel / FIRE_MAX_HEAT_LEVEL, 0.0f, 1.0f );
	const float addedHeat = ( m_flAttackTime > 0.0f ) ?
		( m_flMaxHeat / m_flAttackTime ) : m_flMaxHeat;
	AddHeat( addedHeat * simTime * FIRE_GROWTH_RATE, TRUE );
	const float outputHeat = strength * m_flHeatLevel;

	Vector fireMins, fireMaxs;
	GetFireDimensions( &fireMins, &fireMaxs );

	Vector fireEntityDamageMins = fireMins / FIRE_SPREAD_DAMAGE_MULTIPLIER;
	Vector fireEntityDamageMaxs = fireMaxs / FIRE_SPREAD_DAMAGE_MULTIPLIER;

	const Vector worldMins = fireMins + pev->origin;
	const Vector worldMaxs = fireMaxs + pev->origin;
	const Vector damageMins = fireEntityDamageMins + pev->origin;
	const Vector damageMaxs = fireEntityDamageMaxs + pev->origin;

	BOOL doDamage = FALSE;
	int outputDamage = 0;
	if( m_flDamageTime <= now )
	{
		m_flDamageTime = now + FIRE_DAMAGE_INTERVAL;
		outputDamage = (int)( ( FIRE_DAMAGE_BASE +
			outputHeat * FIRE_DAMAGE_SCALE * m_flDamageScale ) * FIRE_DAMAGE_INTERVAL );
		doDamage = ( outputDamage != 0 );
	}

	const int damageType = ( m_iFireType == FIRE_PLASMA ) ? DMG_ENERGYBEAM : DMG_BURN;
	CEnvFire *nearbyFires[16];
	int fireCount = 0;

	// Use GoldSrc's bounded entity-box query, matching the Source fire's
	// spatial selection. The 256-entry cap prevents pathological map scans.
	CBaseEntity *nearbyEntities[256];
	int nearbyCount = UTIL_EntitiesInBox( nearbyEntities,
		(int)( sizeof( nearbyEntities ) / sizeof( nearbyEntities[0] ) ),
		worldMins, worldMaxs, 0 );

	for( int i = 0; i < nearbyCount; ++i )
	{
		CBaseEntity *pOther = nearbyEntities[i];
		if( !pOther || pOther == this || !pOther->pev )
			continue;

		if( FClassnameIs( pOther->pev, "env_fire" ) )
		{
			if( fireCount < (int)( sizeof( nearbyFires ) / sizeof( nearbyFires[0] ) ) )
				nearbyFires[fireCount++] = (CEnvFire *)pOther;
			continue;
		}

		if( pOther->pev->takedamage == DAMAGE_NO || !doDamage )
			continue;

		// Source's larger spread box selects fires, while non-player damage
		// uses the tighter box. Players retain the full fire damage volume.
		if( FIRE_SPREAD_DAMAGE_MULTIPLIER != 1.0f && !pOther->IsPlayer() &&
			!EnvFire_BoxesIntersect( damageMins, damageMaxs,
				pOther->pev->absmin, pOther->pev->absmax ) )
			continue;

		// Monsters do not shield targets from the fire. World geometry and
		// glass still block the line, and a brush target at the trace endpoint
		// is treated as visible rather than as an intervening obstruction.
		const Vector fireCenter = pev->origin + Vector( 0.0f, 0.0f, m_flFireSize * 0.5f );
		const Vector targetCenter = ( pOther->pev->absmin + pOther->pev->absmax ) * 0.5f;
		TraceResult tr;
		UTIL_TraceLine( fireCenter, targetCenter, ignore_monsters,
			dont_ignore_glass, edict(), &tr );

		if( ( tr.flFraction == 1.0f && !tr.fStartSolid ) || tr.pHit == pOther->edict() )
			pOther->TakeDamage( pev, pev, (float)outputDamage, damageType );
	}

	// A fire shares its heat output between nearby env_fire entities.
	if( fireCount > 0 )
	{
		const float heatPerFire = outputHeat * FIRE_HEAT_SCALE * simTime / (float)fireCount;
		for( int i = 0; i < fireCount; ++i )
			nearbyFires[i]->AddHeat( heatPerFire, FALSE );
	}
	
	UpdateEffectScale( simTime );
	UpdateSmokeState( 1.0f );
}

void CEnvFire::Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value )
{
	switch( useType )
	{
	case USE_ON:
		m_iEnabled = TRUE;
		StartFire();
		break;

	case USE_OFF:
		Disable();
		break;

	case USE_TOGGLE:
		if( m_iEnabled )
			Disable();
		else
		{
			m_iEnabled = TRUE;
			StartFire();
		}
		break;

	case USE_SET:
		// GoldSrc has one generic Use callback instead of Source's named
		// inputs. USE_SET with a positive value is the Extinguish heat amount;
		// USE_SET with zero starts/keeps the fire enabled.
		if( value > 0.0f )
			Extinguish( value );
		else if( value < 0.0f )
			GoOutInSeconds( (float)fabs( value ) );
		else
		{
			m_iEnabled = TRUE;
			StartFire();
		}
		break;

	default:
		break;
	}
}

void CEnvFire::FireInput( const char *inputName, const char *parameter )
{
	if( !inputName )
		return;

	const float value = parameter ? (float)atof( parameter ) : 0.0f;

	if( FStrEq( inputName, "StartFire" ) )
	{
		if( m_iEnabled )
			StartFire();
	}
	else if( FStrEq( inputName, "Enable" ) )
	{
		m_iEnabled = TRUE;
	}
	else if( FStrEq( inputName, "Disable" ) )
	{
		Disable();
	}
	else if( FStrEq( inputName, "Extinguish" ) )
	{
		pev->spawnflags &= ~SF_FIRE_INFINITE;
		GoOutInSeconds( value );
	}
	else if( FStrEq( inputName, "ExtinguishTemporary" ) )
	{
		GoOutInSeconds( value );
	}
}

static void EnvFire_FireOutput( string_t targetSpec, CBaseEntity *pActivator, CBaseEntity *pCaller )
{
	if( FStringNull( targetSpec ) )
		return;

	// Source serializes output connections as newline-separated
	// targetname,input,parameter,delay,maxfires records. GoldSrc has no
	// named-input dispatcher, so route env_fire's native input names directly
	// and fall back to generic USE_TOGGLE for other GoldSrc target entities.
	const char *source = STRING( targetSpec );
	while( *source )
	{
		char line[512];
		int length = 0;
		while( source[length] && source[length] != '\n' && source[length] != '\r' &&
			length < (int)sizeof( line ) - 1 )
		{
			line[length] = source[length];
			++length;
		}
		line[length] = '\0';

		source += length;
		while( *source == '\n' || *source == '\r' )
			++source;

		char *targetName = line;
		char *inputName = NULL;
		char *parameter = NULL;
		char *comma = strchr( line, ',' );
		if( comma )
		{
			*comma++ = '\0';
			inputName = comma;
			comma = strchr( inputName, ',' );
			if( comma )
			{
				*comma++ = '\0';
				parameter = comma;
				comma = strchr( parameter, ',' );
				if( comma )
					*comma = '\0';
			}
		}

		while( *targetName == ' ' || *targetName == '\t' )
			++targetName;
		char *end = targetName + strlen( targetName );
		while( end > targetName && ( end[-1] == ' ' || end[-1] == '\t' ) )
			*--end = '\0';

		if( *targetName )
		{
			CBaseEntity *pTarget = NULL;
			while( ( pTarget = UTIL_FindEntityByTargetname( pTarget, targetName ) ) != NULL )
			{
				if( inputName && FClassnameIs( pTarget->pev, "env_fire" ) )
					((CEnvFire *)pTarget)->FireInput( inputName, parameter );
				else
					pTarget->Use( pActivator, pCaller, USE_TOGGLE, 0.0f );
			}
		}
	}
}

void CEnvFire::UpdateOnRemove( void )
{
	StopSmoke();
	DestroyEffect();
	CPointEntity::UpdateOnRemove();
}
