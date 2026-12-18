/*
 * First Jolt-backed func_physbox implementation.
 *
 * The physics-owned body is created by npc_physics.cpp. This entity supplies
 * map keys and selects a conservative GoldSrc BBOX for legacy traces.
 */

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "xash_physint.h"

class CPhysBox : public CBaseDelay
{
public:
	CPhysBox();

	void KeyValue( KeyValueData *pkvd ) override;
	void Spawn( void ) override;
	int ObjectCaps( void ) override;
	void Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value ) override;
	void TraceAttack(
		entvars_t *pevAttacker,
		float flDamage,
		Vector vecDir,
		TraceResult *ptr,
		int bitsDamageType ) override;
	int TakeDamage(
		entvars_t *pevInflictor,
		entvars_t *pevAttacker,
		float flDamage,
		int bitsDamageType ) override;
	int TakeDamage(
		entvars_t *pevInflictor,
		entvars_t *pevAttacker,
		float flDamage,
		int bitsDamageType,
		int bitsDamageTypeMod ) override;

private:
	float m_flMass;
	float m_flDensity;
	float m_flFriction;
	float m_flRestitution;
	float m_flLinearDamping;
	float m_flAngularDamping;
};

LINK_ENTITY_TO_CLASS( func_physbox, CPhysBox );

int CPhysBox::ObjectCaps( void )
{
	return CBaseDelay::ObjectCaps() | FCAP_IMPULSE_USE;
}

void CPhysBox::Use(
	CBaseEntity *pActivator,
	CBaseEntity *,
	USE_TYPE useType,
	float value )
{
	if( useType == USE_OFF || value <= 0.0f ||
		!pActivator || !pActivator->IsPlayer() )
		return;

	if( !NPCPhysics_ToggleGrabDynamicProp( ENT( pev ), ENT( pActivator->pev ) ) )
		EMIT_SOUND( ENT( pev ), CHAN_ITEM, "common/wpn_denyselect.wav", 0.4, ATTN_NORM );
}

CPhysBox::CPhysBox()
	: m_flMass( 0.0f ),
	  m_flDensity( 100.0f ),
	  m_flFriction( 0.65f ),
	  m_flRestitution( 0.0f ),
	  m_flLinearDamping( 0.05f ),
	  m_flAngularDamping( 0.10f )
{
}

void CPhysBox::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "mass" ) )
	{
		m_flMass = static_cast<float>( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "density" ) )
	{
		m_flDensity = static_cast<float>( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "friction" ) )
	{
		m_flFriction = static_cast<float>( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "restitution" ) )
	{
		m_flRestitution = static_cast<float>( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "lineardamping" ) )
	{
		m_flLinearDamping = static_cast<float>( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "angulardamping" ) )
	{
		m_flAngularDamping = static_cast<float>( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else
	{
		CBaseDelay::KeyValue( pkvd );
	}
}

void CPhysBox::TraceAttack(
	entvars_t *pevAttacker,
	float flDamage,
	Vector vecDir,
	TraceResult *ptr,
	int bitsDamageType )
{
	if( ptr )
	{
		float impulseScale = 0.0f;
		if( bitsDamageType & DMG_CLUB )
			impulseScale = 4000.0f;
		else if( bitsDamageType & DMG_BULLET )
			impulseScale = 1000.0f;
		else if( bitsDamageType & DMG_BLAST )
			impulseScale = 30000.0f;

		if( impulseScale > 0.0f )
		{
			const Vector impactPosition = ptr->vecEndPos - vecDir;
			const Vector impulse = vecDir * impulseScale;
			NPCPhysics_ApplyImpulseToDynamicProp(
				ENT( pev ),
				&impactPosition[0],
				&impulse[0] );
		}
	}

	// Keep the normal GoldSrc trace-attack dispatch for decals and mod logic.
	CBaseEntity::TraceAttack(
		pevAttacker, flDamage, vecDir, ptr, bitsDamageType );
}

int CPhysBox::TakeDamage(
	entvars_t *,
	entvars_t *,
	float,
	int )
{
	// func_physbox receives impact traces for Jolt impulses, not health damage.
	return TRUE;
}

int CPhysBox::TakeDamage(
	entvars_t *,
	entvars_t *,
	float,
	int,
	int )
{
	// Keep the secondary-damage path consistent with the legacy overload.
	return TRUE;
}

void CPhysBox::Spawn( void )
{
	if( pev->model == iStringNull )
	{
		ALERT( at_error, "[Jolt physbox] func_physbox has no brush model.\n" );
		pev->solid = SOLID_NOT;
		return;
	}

	pev->movetype = MOVETYPE_NONE;
	pev->solid = SOLID_CUSTOM;
	pev->takedamage = DAMAGE_YES;

	// Register as a custom solid before linking the inline model. Xash routes
	// server traces and PMove traces through the callbacks installed below.
	SET_MODEL( ENT( pev ), STRING( pev->model ) );
	if( pev->modelindex <= 1 )
	{
		ALERT(
			at_error,
			"[Jolt physbox] func_physbox did not resolve to an inline brush model (entity %d).\n",
			ENTINDEX( ENT( pev ) )
		);
		pev->solid = SOLID_NOT;
		return;
	}

	if( NPCPhysics_CreateDynamicProp(
		ENT( pev ),
		m_flMass,
		m_flDensity,
		m_flFriction,
		m_flRestitution,
		m_flLinearDamping,
		m_flAngularDamping ) )
	{
		ALERT(
			at_console,
			"[Jolt physbox] func_physbox entity %d is now Jolt-owned.\n",
			ENTINDEX( ENT( pev ) )
		);
		return;
	}

	// Failure must not leave an invisible or non-solid map entity. Keep the
	// original GoldSrc brush behavior as a safe fallback.
	pev->movetype = MOVETYPE_PUSH;
	pev->solid = SOLID_BSP;
	SET_MODEL( ENT( pev ), STRING( pev->model ) );
	ALERT(
		at_console,
		"[Jolt physbox] Entity %d fell back to a stationary GoldSrc brush.\n",
		ENTINDEX( ENT( pev ) )
	);
}
