/*
 * Source-style map constraints backed by Jolt.
 *
 * Supported map entities:
 *   phys_constraint, phys_ballsocket, phys_hinge, phys_slideconstraint,
 *   phys_lengthconstraint, phys_pulleyconstraint, phys_ragdollconstraint,
 *   phys_constraintsystem and info_constraint_anchor.
 *
 * Attachment target names resolve to Jolt func_physbox bodies, NPC ragdoll
 * carriers (optionally selecting a physical bone through an anchor), or the
 * immutable world when the attachment is empty / unparented.
 */

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "xash_physint.h"

#include <cmath>
#include <cfloat>
#include <cstring>
#include <cctype>

namespace
{
	enum
	{
		SF_CONSTRAINT_DISABLE_COLLISION = 0x0001,
		SF_SLIDE_LIMIT_ENDS = 0x0002,
		SF_CONSTRAINT_START_INACTIVE = 0x0004,
		SF_CONSTRAINT_NO_CONNECT_UNTIL_ACTIVATED = 0x0010,
		SF_LENGTH_RIGID = 0x0002,
		SF_PULLEY_RIGID = 0x0002,
		SF_RAGDOLL_FREEMOVEMENT = 0x0002
	};

	static bool KeyEqualsIgnoreCase( const char *left, const char *right )
	{
		if( !left || !right )
			return false;
		while( *left && *right )
		{
			const unsigned char a = static_cast<unsigned char>( *left++ );
			const unsigned char b = static_cast<unsigned char>( *right++ );
			if( std::tolower( a ) != std::tolower( b ) )
				return false;
		}
		return *left == *right;
	}

	static Vector ParseVector( const char *text )
	{
		float values[3] = { 0.0f, 0.0f, 0.0f };
		if( text && text[0] )
			UTIL_StringToVector( values, text );
		return Vector( values[0], values[1], values[2] );
	}

	static void StoreVector( const Vector &value, float out[3] )
	{
		out[0] = value.x;
		out[1] = value.y;
		out[2] = value.z;
	}

	static Vector NormalizeAxis( const Vector &value, const Vector &fallback )
	{
		const float length = value.Length();
		if( !std::isfinite( length ) || length < 0.0001f )
			return fallback;
		return value / length;
	}

	static Vector MakePerpendicular( const Vector &axis )
	{
		Vector reference = ( fabs( axis.z ) < 0.8f )
			? Vector( 0.0f, 0.0f, 1.0f )
			: Vector( 0.0f, 1.0f, 0.0f );
		return NormalizeAxis( CrossProduct( axis, reference ), Vector( 0.0f, 1.0f, 0.0f ) );
	}

	static bool IsSupportedConstraintBody( edict_t *entity )
	{
		if( !entity || entity->free || ( entity->v.flags & FL_KILLME ) )
			return false;
		if( FClassnameIs( entity->v, "func_physbox" ) )
			return true;
		return NPCPhysics_IsRagdollEntity( entity ) != 0;
	}
}

class CPhysConstraintSystem : public CPointEntity
{
public:
	CPhysConstraintSystem() : m_iAdditionalIterations( 0 ) {}

	void KeyValue( KeyValueData *pkvd ) override
	{
		if( KeyEqualsIgnoreCase( pkvd->szKeyName, "additionaliterations" ) )
		{
			m_iAdditionalIterations = atoi( pkvd->szValue );
			if( m_iAdditionalIterations < 0 )
				m_iAdditionalIterations = 0;
			if( m_iAdditionalIterations > 32 )
				m_iAdditionalIterations = 32;
			pkvd->fHandled = TRUE;
		}
		else
			CPointEntity::KeyValue( pkvd );
	}

	void Spawn( void ) override
	{
		CPointEntity::Spawn();
		pev->movetype = MOVETYPE_NONE;
		pev->solid = SOLID_NOT;
		pev->effects |= EF_NODRAW;
	}

	static int FindAdditionalIterations( const char *targetName )
	{
		if( !targetName || !targetName[0] )
			return 0;

		CPhysConstraintSystem *match = NULL;
		for( CBaseEntity *candidate = UTIL_FindEntityByTargetname( NULL, targetName );
			candidate; candidate = UTIL_FindEntityByTargetname( candidate, targetName ) )
		{
			if( !candidate->pev ||
				!FClassnameIs( candidate->pev, "phys_constraintsystem" ) )
				continue;
			if( match )
			{
				ALERT( at_error,
					"[Jolt constraint] constraintsystem '%s' is ambiguous.\n",
					targetName );
				return 0;
			}
			match = static_cast<CPhysConstraintSystem *>( candidate );
		}
		return match ? match->m_iAdditionalIterations : 0;
	}

private:
	int m_iAdditionalIterations;
};

class CInfoConstraintAnchor : public CPointEntity
{
public:
	CInfoConstraintAnchor()
		: m_iszParentName( iStringNull ), m_iszBoneName( iStringNull ),
		  m_iParentAttachment( 0 ), m_flMassScale( 1.0f ),
		  m_vecLocalOffset( 0.0f, 0.0f, 0.0f ), m_bHasParentOffset( false )
	{
	}

	void KeyValue( KeyValueData *pkvd ) override
	{
		if( KeyEqualsIgnoreCase( pkvd->szKeyName, "parentname" ) ||
			KeyEqualsIgnoreCase( pkvd->szKeyName, "parent" ) )
		{
			m_iszParentName = ALLOC_STRING( pkvd->szValue );
			pkvd->fHandled = TRUE;
		}
		else if( KeyEqualsIgnoreCase( pkvd->szKeyName, "bone" ) )
		{
			// Optional Xash extension: address a .jrag physical bone by name.
			m_iszBoneName = ALLOC_STRING( pkvd->szValue );
			pkvd->fHandled = TRUE;
		}
		else if( KeyEqualsIgnoreCase( pkvd->szKeyName, "parentattachment" ) )
		{
			m_iParentAttachment = atoi( pkvd->szValue );
			if( m_iParentAttachment < 0 )
				m_iParentAttachment = 0;
			pkvd->fHandled = TRUE;
		}
		else if( KeyEqualsIgnoreCase( pkvd->szKeyName, "massscale" ) )
		{
			m_flMassScale = atof( pkvd->szValue );
			if( !std::isfinite( m_flMassScale ) || m_flMassScale <= 0.0f )
				m_flMassScale = 1.0f;
			pkvd->fHandled = TRUE;
		}
		else
			CPointEntity::KeyValue( pkvd );
	}

	void Spawn( void ) override
	{
		CPointEntity::Spawn();
		pev->movetype = MOVETYPE_NONE;
		pev->solid = SOLID_NOT;
		pev->effects |= EF_NODRAW;

		if( fabs( m_flMassScale - 1.0f ) > 0.0001f )
			ALERT( at_console,
				"[Jolt constraint] info_constraint_anchor '%s' massscale is not supported; using 1.0.\n",
				STRING( pev->targetname ) );

		const char *parentName = STRING( m_iszParentName );
		if( !parentName || !parentName[0] )
			return;

		CBaseEntity *parent = NULL;
		bool ambiguous = false;
		for( CBaseEntity *candidate = UTIL_FindEntityByTargetname( NULL, parentName );
			candidate; candidate = UTIL_FindEntityByTargetname( candidate, parentName ) )
		{
			if( !candidate->pev || candidate == this )
				continue;
			if( parent )
			{
				ambiguous = true;
				break;
			}
			parent = candidate;
		}
		if( !parent || ambiguous )
			return;

		CaptureParentOffset( parent );
	}

	void CaptureParentOffset( CBaseEntity *parent )
	{
		if( m_bHasParentOffset || !parent || !parent->pev )
			return;

		UTIL_MakeVectors( parent->pev->angles );
		const Vector forward( gpGlobals->v_forward[0], gpGlobals->v_forward[1], gpGlobals->v_forward[2] );
		const Vector right( gpGlobals->v_right[0], gpGlobals->v_right[1], gpGlobals->v_right[2] );
		const Vector up( gpGlobals->v_up[0], gpGlobals->v_up[1], gpGlobals->v_up[2] );
		const Vector offset = pev->origin - parent->pev->origin;
		m_vecLocalOffset = Vector(
			DotProduct( offset, forward ),
			DotProduct( offset, right ),
			DotProduct( offset, up ) );
		m_bHasParentOffset = true;
	}

	const char *GetParentName() const { return STRING( m_iszParentName ); }
	const char *GetBoneName() const { return STRING( m_iszBoneName ); }
	int GetParentAttachment() const { return m_iParentAttachment; }
	bool HasParentOffset() const { return m_bHasParentOffset; }
	const Vector &GetLocalOffset() const { return m_vecLocalOffset; }

private:
	string_t m_iszParentName;
	string_t m_iszBoneName;
	int m_iParentAttachment;
	float m_flMassScale;
	Vector m_vecLocalOffset;
	bool m_bHasParentOffset;
};

class CPhysConstraintEntity : public CBaseDelay
{
public:
	CPhysConstraintEntity()
		: m_iszAttach1( iStringNull ), m_iszAttach2( iStringNull ),
		  m_iszConstraintSystem( iStringNull ), m_iszBreakSound( iStringNull ),
		  m_iszOnBreak( iStringNull ), m_iszHingeAxis( iStringNull ),
		  m_iszSlideAxis( iStringNull ), m_iszAttachPoint( iStringNull ),
		  m_iszPosition2( iStringNull ),
		  m_flForceLimit( 0.0f ), m_flTorqueLimit( 0.0f ),
		  m_flAddLength( 0.0f ), m_flMinLength( 0.0f ),
		  m_flGearRatio( 1.0f ), m_flHingeFriction( 0.0f ),
		  m_flSlideFriction( 0.0f ),
		  m_flXMin( 0.0f ), m_flXMax( 0.0f ),
		  m_flYMin( 0.0f ), m_flYMax( 0.0f ),
		  m_flZMin( 0.0f ), m_flZMax( 0.0f ),
		  m_flXFriction( 0.0f ), m_flYFriction( 0.0f ), m_flZFriction( 0.0f ),
		  m_iKind( XASH_JPHYS_CONSTRAINT_FIXED ),
		  m_iAdditionalIterations( 0 ),
		  m_bCreated( false ), m_bEnabled( true ), m_bBroken( false )
	{
	}

	~CPhysConstraintEntity()
	{
		if( pev )
			JPhys_DestroyConstraint( ENT( pev ) );
	}

	void KeyValue( KeyValueData *pkvd ) override
	{
		const char *key = pkvd->szKeyName;
		if( KeyEqualsIgnoreCase( key, "attach1" ) )
			m_iszAttach1 = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "attach2" ) )
			m_iszAttach2 = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "constraintsystem" ) )
			m_iszConstraintSystem = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "breaksound" ) )
			m_iszBreakSound = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "onbreak" ) || KeyEqualsIgnoreCase( key, "OnBreak" ) )
			m_iszOnBreak = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "hingeaxis" ) )
			m_iszHingeAxis = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "slideaxis" ) )
			m_iszSlideAxis = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "attachpoint" ) )
			m_iszAttachPoint = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "position2" ) )
			m_iszPosition2 = ALLOC_STRING( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "forcelimit" ) )
			m_flForceLimit = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "torquelimit" ) )
			m_flTorqueLimit = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "addlength" ) )
			m_flAddLength = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "minlength" ) )
			m_flMinLength = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "gearratio" ) )
			m_flGearRatio = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "hingefriction" ) )
			m_flHingeFriction = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "slidefriction" ) )
			m_flSlideFriction = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "xmin" ) )
			m_flXMin = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "xmax" ) )
			m_flXMax = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "ymin" ) )
			m_flYMin = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "ymax" ) )
			m_flYMax = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "zmin" ) )
			m_flZMin = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "zmax" ) )
			m_flZMax = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "xfriction" ) )
			m_flXFriction = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "yfriction" ) )
			m_flYFriction = (float)atof( pkvd->szValue );
		else if( KeyEqualsIgnoreCase( key, "zfriction" ) )
			m_flZFriction = (float)atof( pkvd->szValue );
		else
		{
			CBaseDelay::KeyValue( pkvd );
			return;
		}
		pkvd->fHandled = TRUE;
	}

	void Spawn( void ) override
	{
		CBaseDelay::Spawn();
		pev->movetype = MOVETYPE_NONE;
		pev->solid = SOLID_NOT;
		pev->takedamage = DAMAGE_NO;

		if( FStrEq( STRING( pev->classname ), "phys_constraint" ) )
			m_iKind = XASH_JPHYS_CONSTRAINT_FIXED;
		else if( FStrEq( STRING( pev->classname ), "phys_ballsocket" ) )
			m_iKind = XASH_JPHYS_CONSTRAINT_POINT;
		else if( FStrEq( STRING( pev->classname ), "phys_hinge" ) )
			m_iKind = XASH_JPHYS_CONSTRAINT_HINGE;
		else if( FStrEq( STRING( pev->classname ), "phys_slideconstraint" ) )
			m_iKind = XASH_JPHYS_CONSTRAINT_SLIDER;
		else if( FStrEq( STRING( pev->classname ), "phys_lengthconstraint" ) )
			m_iKind = XASH_JPHYS_CONSTRAINT_DISTANCE;
		else if( FStrEq( STRING( pev->classname ), "phys_pulleyconstraint" ) )
			m_iKind = XASH_JPHYS_CONSTRAINT_PULLEY;
		else if( FStrEq( STRING( pev->classname ), "phys_ragdollconstraint" ) )
			m_iKind = XASH_JPHYS_CONSTRAINT_SIXDOF;

		m_bEnabled = ( pev->spawnflags & SF_CONSTRAINT_START_INACTIVE ) == 0;
		if( m_iszBreakSound != iStringNull && STRING( m_iszBreakSound )[0] )
			PRECACHE_SOUND( STRING( m_iszBreakSound ) );

		if( !( pev->spawnflags & SF_CONSTRAINT_NO_CONNECT_UNTIL_ACTIVATED ) )
		{
			SetThink( &CPhysConstraintEntity::ActivateThink );
			pev->nextthink = gpGlobals->time + 0.1f;
		}
	}

	void ActivateThink( void )
	{
		pev->nextthink = 0.0f;
		ResetThink();
		if( !CreateOrEnableConstraint() )
		{
			ALERT( at_error,
				"[Jolt constraint] entity %d (%s) could not be created. Check target names, anchor parent and Jolt-backed body registrations.\n",
				ENTINDEX( ENT( pev ) ), STRING( pev->classname ) );
			return;
		}
		if( m_flForceLimit > 0.0f || m_flTorqueLimit > 0.0f )
		{
			SetThink( &CPhysConstraintEntity::BreakThink );
			pev->nextthink = gpGlobals->time + 0.05f;
		}
	}

	void BreakThink( void )
	{
		if( m_bCreated && !JPhys_IsConstraintAlive( ENT( pev ) ) )
		{
			// The attached body/ragdoll was destroyed independently of the
			// constraint. Drop the stale map-side handle without reporting a
			// solver break event.
			m_bCreated = false;
			pev->nextthink = 0.0f;
			ResetThink();
			return;
		}
		if( m_bCreated && JPhys_IsConstraintBroken( ENT( pev ) ) )
		{
			OnConstraintBreak();
			return;
		}
		if( !m_bCreated )
		{
			pev->nextthink = 0.0f;
			ResetThink();
			return;
		}
		pev->nextthink = gpGlobals->time + 0.05f;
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
			if( m_bCreated &&
				!JPhys_SetConstraintEnabled( ENT( pev ), FALSE ) )
				m_bCreated = false;
			return;
		}

		const bool previousEnabled = m_bEnabled;
		m_bEnabled = true;
		if( CreateOrEnableConstraint() )
		{
			// Constraints that are connected later through Use still need
			// break monitoring; they may not have gone through ActivateThink.
			if( ( m_flForceLimit > 0.0f || m_flTorqueLimit > 0.0f ) &&
				m_bCreated )
			{
				SetThink( &CPhysConstraintEntity::BreakThink );
				pev->nextthink = gpGlobals->time + 0.05f;
			}
		}
		else
			m_bEnabled = previousEnabled;
	}

private:
	struct Attachment
	{
		edict_t *entity;
		const char *boneName;
		int parentAttachment;
		Vector worldPoint;
		Attachment()
			: entity( NULL ), boneName( NULL ), parentAttachment( 0 ),
			  worldPoint( 0.0f, 0.0f, 0.0f )
		{
		}
	};

	bool ResolveAttachment( const char *targetName, Attachment *out )
	{
		if( !out )
			return false;
		*out = Attachment();
		if( !targetName || !targetName[0] )
		{
			out->worldPoint = pev->origin;
			return true;
		}

		CBaseEntity *match = NULL;
		for( CBaseEntity *candidate = UTIL_FindEntityByTargetname( NULL, targetName );
			candidate; candidate = UTIL_FindEntityByTargetname( candidate, targetName ) )
		{
			if( !candidate->pev )
				continue;
			if( match )
			{
				ALERT( at_error,
					"[Jolt constraint] attachment target '%s' is ambiguous.\n",
					targetName );
				return false;
			}
			match = candidate;
		}

		if( !match )
		{
			ALERT( at_error,
				"[Jolt constraint] no entity has attachment targetname '%s'.\n",
				targetName );
			return false;
		}

		if( FClassnameIs( match->pev, "info_constraint_anchor" ) )
		{
			CInfoConstraintAnchor *anchor = static_cast<CInfoConstraintAnchor *>( match );
			out->worldPoint = anchor->pev->origin;
			out->boneName = anchor->GetBoneName();
			out->parentAttachment = anchor->GetParentAttachment();
			const char *parentName = anchor->GetParentName();
			if( !parentName || !parentName[0] )
				return true;

			CBaseEntity *parentMatch = NULL;
			for( CBaseEntity *candidate = UTIL_FindEntityByTargetname( NULL, parentName );
				candidate; candidate = UTIL_FindEntityByTargetname( candidate, parentName ) )
			{
				if( !candidate->pev )
					continue;
				if( parentMatch )
				{
					ALERT( at_error,
						"[Jolt constraint] anchor parent '%s' is ambiguous.\n",
						parentName );
					return false;
				}
				parentMatch = candidate;
			}
			if( !parentMatch ||
				!IsSupportedConstraintBody( ENT( parentMatch->pev ) ) )
			{
				ALERT( at_error,
					"[Jolt constraint] anchor '%s' parent '%s' is not a registered Jolt body or NPC ragdoll.\n",
					targetName, parentName );
				return false;
			}
			out->entity = ENT( parentMatch->pev );
			// If the parent appeared later in the map entity list, capture the
			// anchor offset now that both entities are available.
			anchor->CaptureParentOffset( parentMatch );
			if( anchor->HasParentOffset() )
			{
				UTIL_MakeVectors( parentMatch->pev->angles );
				const Vector forward( gpGlobals->v_forward[0], gpGlobals->v_forward[1], gpGlobals->v_forward[2] );
				const Vector right( gpGlobals->v_right[0], gpGlobals->v_right[1], gpGlobals->v_right[2] );
				const Vector up( gpGlobals->v_up[0], gpGlobals->v_up[1], gpGlobals->v_up[2] );
				const Vector &local = anchor->GetLocalOffset();
				out->worldPoint = parentMatch->pev->origin +
					forward * local.x + right * local.y + up * local.z;
			}
			if( out->boneName && out->boneName[0] &&
				!NPCPhysics_IsRagdollEntity( out->entity ) )
			{
				ALERT( at_error,
					"[Jolt constraint] anchor '%s' specifies a bone on a non-ragdoll entity.\n",
					targetName );
				return false;
			}
			return true;
		}

		edict_t *entity = ENT( match->pev );
		if( !IsSupportedConstraintBody( entity ) )
		{
			ALERT( at_error,
				"[Jolt constraint] target '%s' is not a Jolt func_physbox or active NPC ragdoll.\n",
				targetName );
			return false;
		}
		out->entity = entity;
		out->worldPoint = entity->v.origin;
		return true;
	}

	bool CreateOrEnableConstraint( void )
	{
		if( m_bCreated )
		{
			if( !JPhys_IsConstraintAlive( ENT( pev ) ) )
				m_bCreated = false;
			else
			{
				if( m_bEnabled )
					return JPhys_SetConstraintEnabled( ENT( pev ), TRUE ) != 0;
				return true;
			}
		}

		const char *attach1 = STRING( m_iszAttach1 );
		const char *attach2 = STRING( m_iszAttach2 );
		if( ( !attach1 || !attach1[0] ) && ( !attach2 || !attach2[0] ) )
		{
			ALERT( at_error,
				"[Jolt constraint] entity %d has neither attach1 nor attach2.\n",
				ENTINDEX( ENT( pev ) ) );
			return false;
		}

		Attachment first;
		Attachment second;
		if( !ResolveAttachment( attach1, &first ) ||
			!ResolveAttachment( attach2, &second ) )
			return false;
		if( first.entity && second.entity && first.entity == second.entity &&
			first.parentAttachment == second.parentAttachment &&
			( !first.boneName || !second.boneName ||
			  KeyEqualsIgnoreCase( first.boneName, second.boneName ) ) )
		{
			ALERT( at_error,
				"[Jolt constraint] entity %d cannot attach a body to itself.\n",
				ENTINDEX( ENT( pev ) ) );
			return false;
		}

		xash_jphys_constraint_params_t params;
		memset( &params, 0, sizeof( params ) );
		params.kind = m_iKind;
		params.flags = m_bEnabled ? XASH_JPHYS_CONSTRAINT_ENABLED : 0;
		if( pev->spawnflags & SF_CONSTRAINT_DISABLE_COLLISION )
			params.flags |= XASH_JPHYS_CONSTRAINT_DISABLE_COLLISION;
		if( m_iKind == XASH_JPHYS_CONSTRAINT_FIXED ||
			m_iKind == XASH_JPHYS_CONSTRAINT_SLIDER )
			params.flags |= XASH_JPHYS_CONSTRAINT_AUTODETECT_POINT;
		if( m_iKind == XASH_JPHYS_CONSTRAINT_DISTANCE &&
			( pev->spawnflags & SF_LENGTH_RIGID ) )
			params.flags |= XASH_JPHYS_CONSTRAINT_RIGID;
		if( m_iKind == XASH_JPHYS_CONSTRAINT_PULLEY &&
			( pev->spawnflags & SF_PULLEY_RIGID ) )
			params.flags |= XASH_JPHYS_CONSTRAINT_RIGID;
		if( m_iKind == XASH_JPHYS_CONSTRAINT_SIXDOF &&
			( pev->spawnflags & SF_RAGDOLL_FREEMOVEMENT ) )
			params.flags |= XASH_JPHYS_CONSTRAINT_FREE_TRANSLATION;

		StoreVector( first.worldPoint, params.point1 );
		StoreVector( second.worldPoint, params.point2 );
		params.ratio = ( m_flGearRatio > 0.0f ) ? m_flGearRatio : 1.0f;
		params.breakForce = ( m_flForceLimit > 0.0f ) ? m_flForceLimit : 0.0f;
		params.breakTorque = ( m_flTorqueLimit > 0.0f ) ? m_flTorqueLimit : 0.0f;
		params.velocitySteps = CPhysConstraintSystem::FindAdditionalIterations(
			STRING( m_iszConstraintSystem ) );

		const Vector defaultAxis( 1.0f, 0.0f, 0.0f );
		if( m_iKind == XASH_JPHYS_CONSTRAINT_POINT )
		{
			// phys_ballsocket's pivot is the constraint entity origin.
			StoreVector( pev->origin, params.point1 );
			StoreVector( pev->origin, params.point2 );
		}
		else if( m_iKind == XASH_JPHYS_CONSTRAINT_HINGE )
		{
			const Vector axisEnd = ParseVector( STRING( m_iszHingeAxis ) );
			const Vector axis = NormalizeAxis( axisEnd - pev->origin, Vector( 0.0f, 0.0f, 1.0f ) );
			const Vector normal = MakePerpendicular( axis );
			StoreVector( axis, params.axisX1 );
			StoreVector( axis, params.axisX2 );
			StoreVector( normal, params.axisY1 );
			StoreVector( normal, params.axisY2 );
			StoreVector( pev->origin, params.point1 );
			StoreVector( pev->origin, params.point2 );
			params.friction = ( m_flHingeFriction > 0.0f ) ? m_flHingeFriction * 1000.0f : 0.0f;
			params.limitMin = -3.14159265f;
			params.limitMax = 3.14159265f;
		}
		else if( m_iKind == XASH_JPHYS_CONSTRAINT_SLIDER )
		{
			const Vector axisEnd = ParseVector( STRING( m_iszSlideAxis ) );
			const Vector axis = NormalizeAxis( axisEnd - pev->origin, defaultAxis );
			const Vector normal = MakePerpendicular( axis );
			StoreVector( axis, params.axisX1 );
			StoreVector( axis, params.axisX2 );
			StoreVector( normal, params.axisY1 );
			StoreVector( normal, params.axisY2 );
			params.friction = ( m_flSlideFriction > 0.0f ) ? m_flSlideFriction : 0.0f;
			if( pev->spawnflags & SF_SLIDE_LIMIT_ENDS )
			{
				params.limitMin = DotProduct( axis, pev->origin );
				params.limitMax = DotProduct( axis, axisEnd );
				if( params.limitMax < params.limitMin )
				{
					const float oldMin = params.limitMin;
					params.limitMin = params.limitMax;
					params.limitMax = oldMin;
				}
			}
			else
			{
				params.limitMin = -FLT_MAX;
				params.limitMax = FLT_MAX;
			}
		}
		else if( m_iKind == XASH_JPHYS_CONSTRAINT_DISTANCE )
		{
			// Source's length constraint uses two explicit world-space points:
			// the entity origin and its attachpoint key (not the body origins).
			const Vector attachPoint = ParseVector( STRING( m_iszAttachPoint ) );
			StoreVector( pev->origin, params.point1 );
			StoreVector( attachPoint, params.point2 );
			float length = ( attachPoint - pev->origin ).Length() + m_flAddLength;
			if( length < 0.0f )
				length = 0.0f;
			params.minDistance = ( pev->spawnflags & SF_LENGTH_RIGID )
				? length : (m_flMinLength > 0.0f ? m_flMinLength : 0.0f);
			params.maxDistance = length;
		}
		else if( m_iKind == XASH_JPHYS_CONSTRAINT_PULLEY )
		{
			const Vector pulleyPoint2 = ParseVector( STRING( m_iszPosition2 ) );
			const Vector pulleyPoint1 = pev->origin;
			StoreVector( pulleyPoint1, params.fixedPoint1 );
			StoreVector( pulleyPoint2, params.fixedPoint2 );
			StoreVector( first.worldPoint, params.point1 );
			StoreVector( second.worldPoint, params.point2 );
			float length = ( first.worldPoint - pulleyPoint1 ).Length() +
				params.ratio * ( second.worldPoint - pulleyPoint2 ).Length() +
				m_flAddLength;
			if( length < 0.0f )
				length = 0.0f;
			params.minDistance = ( pev->spawnflags & SF_PULLEY_RIGID ) ? length : 0.0f;
			params.maxDistance = length;
		}
		else if( m_iKind == XASH_JPHYS_CONSTRAINT_SIXDOF )
		{
			const float radians = 0.017453292519943295f;
			params.rotationMin[0] = m_flXMin * radians;
			params.rotationMax[0] = m_flXMax * radians;
			params.rotationMin[1] = m_flYMin * radians;
			params.rotationMax[1] = m_flYMax * radians;
			params.rotationMin[2] = m_flZMin * radians;
			params.rotationMax[2] = m_flZMax * radians;
			params.rotationFriction[0] = ( m_flXFriction > 0.0f ) ? m_flXFriction : 0.0f;
			params.rotationFriction[1] = ( m_flYFriction > 0.0f ) ? m_flYFriction : 0.0f;
			params.rotationFriction[2] = ( m_flZFriction > 0.0f ) ? m_flZFriction : 0.0f;
			// Source builds the angular frame from the constraint entity's
			// complete world orientation, not fixed global XYZ axes.
			UTIL_MakeVectors( pev->angles );
			const Vector axisX(
				gpGlobals->v_forward[0], gpGlobals->v_forward[1], gpGlobals->v_forward[2] );
			const Vector axisY(
				gpGlobals->v_up[0], gpGlobals->v_up[1], gpGlobals->v_up[2] );
			StoreVector( axisX, params.axisX1 );
			StoreVector( axisY, params.axisY1 );
			StoreVector( axisX, params.axisX2 );
			StoreVector( axisY, params.axisY2 );
			StoreVector( pev->origin, params.point1 );
			StoreVector( pev->origin, params.point2 );
		}

		if( !JPhys_CreateConstraint(
				ENT( pev ), first.entity, second.entity, &params,
				first.parentAttachment, second.parentAttachment,
				first.boneName, second.boneName ) )
			return false;

		m_bCreated = true;
		if( !m_bEnabled && !JPhys_SetConstraintEnabled( ENT( pev ), FALSE ) )
		{
			JPhys_DestroyConstraint( ENT( pev ) );
			m_bCreated = false;
			return false;
		}
		return true;
	}

	void OnConstraintBreak( void )
	{
		if( m_bBroken )
			return;
		m_bBroken = true;
		pev->nextthink = 0.0f;
		ResetThink();

		if( m_iszBreakSound != iStringNull && STRING( m_iszBreakSound )[0] )
			EMIT_SOUND( ENT( pev ), CHAN_AUTO, STRING( m_iszBreakSound ), VOL_NORM, ATTN_NORM );
		if( m_iszOnBreak != iStringNull && STRING( m_iszOnBreak )[0] )
			FireTargets( STRING( m_iszOnBreak ), this, this, USE_TOGGLE, 0.0f );

		JPhys_DestroyConstraint( ENT( pev ) );
		m_bCreated = false;
		UTIL_Remove( this );
	}

	string_t m_iszAttach1;
	string_t m_iszAttach2;
	string_t m_iszConstraintSystem;
	string_t m_iszBreakSound;
	string_t m_iszOnBreak;
	string_t m_iszHingeAxis;
	string_t m_iszSlideAxis;
	string_t m_iszAttachPoint;
	string_t m_iszPosition2;

	float m_flForceLimit;
	float m_flTorqueLimit;
	float m_flAddLength;
	float m_flMinLength;
	float m_flGearRatio;
	float m_flHingeFriction;
	float m_flSlideFriction;
	float m_flXMin, m_flXMax;
	float m_flYMin, m_flYMax;
	float m_flZMin, m_flZMax;
	float m_flXFriction, m_flYFriction, m_flZFriction;

	int m_iKind;
	int m_iAdditionalIterations;
	bool m_bCreated;
	bool m_bEnabled;
	bool m_bBroken;
};

LINK_ENTITY_TO_CLASS( phys_constraint, CPhysConstraintEntity );
LINK_ENTITY_TO_CLASS( phys_ballsocket, CPhysConstraintEntity );
LINK_ENTITY_TO_CLASS( phys_hinge, CPhysConstraintEntity );
LINK_ENTITY_TO_CLASS( phys_slideconstraint, CPhysConstraintEntity );
LINK_ENTITY_TO_CLASS( phys_lengthconstraint, CPhysConstraintEntity );
LINK_ENTITY_TO_CLASS( phys_pulleyconstraint, CPhysConstraintEntity );
LINK_ENTITY_TO_CLASS( phys_ragdollconstraint, CPhysConstraintEntity );
LINK_ENTITY_TO_CLASS( phys_constraintsystem, CPhysConstraintSystem );
LINK_ENTITY_TO_CLASS( info_constraint_anchor, CInfoConstraintAnchor );
