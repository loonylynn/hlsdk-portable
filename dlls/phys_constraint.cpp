/*
 * Source-style fixed constraint for Jolt-backed func_physbox entities.
 * Empty attach1 or attach2 denotes the world; named attachments must resolve
 * to exactly one func_physbox with a registered Jolt body.
 */

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "xash_physint.h"

namespace
{
	static bool ResolvePhysBoxAttachment(
		const char *targetName, edict_t **outEntity, edict_t *constraintEntity )
	{
		if( !outEntity )
			return false;
		*outEntity = NULL;
		if( !targetName || !targetName[0] )
			return true;

		for( CBaseEntity *candidate = UTIL_FindEntityByTargetname( NULL, targetName );
			candidate; candidate = UTIL_FindEntityByTargetname( candidate, targetName ) )
		{
			if( !candidate->pev || !FClassnameIs( candidate->pev, "func_physbox" ) )
				continue;
			if( *outEntity )
			{
				ALERT( at_error,
					"[Jolt constraint] phys_constraint %d: attachment '%s' matches multiple func_physbox entities.\n",
					ENTINDEX( constraintEntity ), targetName );
				return false;
			}
			*outEntity = ENT( candidate->pev );
		}

		if( !*outEntity )
		{
			ALERT( at_error,
				"[Jolt constraint] phys_constraint %d: no func_physbox has targetname '%s'.\n",
				ENTINDEX( constraintEntity ), targetName );
			return false;
		}
		return true;
	}
}

class CPhysFixedConstraint : public CBaseDelay
{
public:
	CPhysFixedConstraint()
		: m_iszAttach1( iStringNull ), m_iszAttach2( iStringNull ),
		  m_bEnabled( true ), m_bCreated( false )
	{
	}

	void KeyValue( KeyValueData *pkvd ) override
	{
		if( FStrEq( pkvd->szKeyName, "attach1" ) )
		{
			m_iszAttach1 = ALLOC_STRING( pkvd->szValue );
			pkvd->fHandled = TRUE;
		}
		else if( FStrEq( pkvd->szKeyName, "attach2" ) )
		{
			m_iszAttach2 = ALLOC_STRING( pkvd->szValue );
			pkvd->fHandled = TRUE;
		}
		else
			CBaseDelay::KeyValue( pkvd );
	}

	void Spawn( void ) override
	{
		pev->movetype = MOVETYPE_NONE;
		pev->solid = SOLID_NOT;
		pev->takedamage = DAMAGE_NO;
		SetThink( &CPhysFixedConstraint::ActivateThink );
		pev->nextthink = gpGlobals->time + 0.1f;
	}

	void ActivateThink( void )
	{
		pev->nextthink = 0.0f;
		ResetThink();
		if( m_bEnabled && !CreateOrEnableConstraint() )
			ALERT( at_error,
				"[Jolt constraint] phys_constraint %d could not be created; verify attach1/attach2 and Jolt-backed func_physbox targets.\n",
				ENTINDEX( ENT( pev ) ) );
	}

	void Use( CBaseEntity *, CBaseEntity *, USE_TYPE useType, float value ) override
	{
		bool enable = m_bEnabled;
		if( useType == USE_ON )
			enable = true;
		else if( useType == USE_OFF )
			enable = false;
		else if( useType == USE_TOGGLE )
			enable = !m_bEnabled;
		else if( useType == USE_SET )
			enable = value > 0.0f;

		if( enable == m_bEnabled && ( !enable || m_bCreated ) )
			return;
		if( !enable )
		{
			m_bEnabled = false;
			JPhys_SetFixedConstraintEnabled( ENT( pev ), FALSE );
			return;
		}
		if( CreateOrEnableConstraint() )
			m_bEnabled = true;
	}

private:
	bool CreateOrEnableConstraint( void )
	{
		const char *attach1 = STRING( m_iszAttach1 );
		const char *attach2 = STRING( m_iszAttach2 );
		if( ( !attach1 || !attach1[0] ) && ( !attach2 || !attach2[0] ) )
		{
			ALERT( at_error,
				"[Jolt constraint] phys_constraint %d has neither attach1 nor attach2.\n",
				ENTINDEX( ENT( pev ) ) );
			return false;
		}

		edict_t *firstEntity = NULL;
		edict_t *secondEntity = NULL;
		if( !ResolvePhysBoxAttachment( attach1, &firstEntity, ENT( pev ) ) ||
			!ResolvePhysBoxAttachment( attach2, &secondEntity, ENT( pev ) ) )
			return false;
		if( firstEntity && secondEntity && firstEntity == secondEntity )
		{
			ALERT( at_error,
				"[Jolt constraint] phys_constraint %d cannot attach a func_physbox to itself.\n",
				ENTINDEX( ENT( pev ) ) );
			return false;
		}

		if( !JPhys_CreateFixedConstraint( ENT( pev ), firstEntity, secondEntity ) )
			return false;
		if( !JPhys_SetFixedConstraintEnabled( ENT( pev ), TRUE ) )
		{
			JPhys_DestroyFixedConstraint( ENT( pev ) );
			return false;
		}
		m_bCreated = true;
		return true;
	}

	string_t m_iszAttach1;
	string_t m_iszAttach2;
	bool m_bEnabled;
	bool m_bCreated;
};

LINK_ENTITY_TO_CLASS( phys_constraint, CPhysFixedConstraint );
