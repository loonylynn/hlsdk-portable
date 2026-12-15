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

private:
	float m_flMass;
	float m_flDensity;
	float m_flFriction;
	float m_flRestitution;
	float m_flLinearDamping;
	float m_flAngularDamping;
};

LINK_ENTITY_TO_CLASS( func_physbox, CPhysBox );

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

void CPhysBox::Spawn( void )
{
	if( pev->model == iStringNull )
	{
		ALERT( at_error, "[Jolt physbox] func_physbox has no brush model.\n" );
		pev->solid = SOLID_NOT;
		return;
	}

	pev->movetype = MOVETYPE_NONE;
	pev->solid = SOLID_BBOX;
	pev->takedamage = DAMAGE_NO;

	// Load the inline brush model after selecting its initial solid type, so
	// SET_MODEL links it into the server's collision lists with valid bounds.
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
