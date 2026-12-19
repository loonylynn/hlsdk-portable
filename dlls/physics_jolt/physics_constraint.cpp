#include "physics_constraint.h"

#include "physics_environment.h"
#include "physics_object.h"

#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/PulleyConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>

#include <cmath>

namespace JoltPhysicsBackend
{
PhysicsConstraint::PhysicsConstraint(
	PhysicsEnvironment *environment,
	PhysicsObject *firstObject,
	PhysicsObject *secondObject,
	const JPH::BodyID &firstBodyID,
	const JPH::BodyID &secondBodyID,
	const PhysicsConstraintSettings &settings,
	JPH::Ref<JPH::Constraint> constraint )
	: m_environment( environment ),
	  m_firstObject( firstObject ),
	  m_secondObject( secondObject ),
	  m_firstBodyID( firstBodyID ),
	  m_secondBodyID( secondBodyID ),
	  m_settings( settings ),
	  m_constraint( constraint ),
	  m_alive( true ),
	  m_deleteQueued( false ),
	  m_broken( false )
{
}

bool PhysicsConstraint::IsAlive() const
{
	return m_alive && !m_deleteQueued && m_constraint.GetPtr() != nullptr;
}

bool PhysicsConstraint::IsEnabled() const
{
	return IsAlive() && m_constraint->GetEnabled();
}

bool PhysicsConstraint::Activate()
{
	if( !IsAlive() || m_broken )
		return false;
	m_constraint->SetEnabled( true );
	if( m_environment )
	{
		m_environment->WakeConstraintBodies( this );
		m_environment->RebuildDisabledCollisionGroups();
	}
	return true;
}

bool PhysicsConstraint::Deactivate()
{
	if( !IsAlive() )
		return false;
	m_constraint->SetEnabled( false );
	if( m_environment )
		m_environment->RebuildDisabledCollisionGroups();
	return true;
}

bool PhysicsConstraint::CheckBreak( float deltaTime )
{
	if( !IsAlive() || m_broken || !m_constraint->GetEnabled() ||
		deltaTime <= 0.0f ||
		( m_settings.breakForce <= 0.0f && m_settings.breakTorque <= 0.0f ) )
		return false;

	float forceImpulse = 0.0f;
	float torqueImpulse = 0.0f;

	switch( m_settings.kind )
	{
	case ConstraintKind::Fixed:
	{
		JPH::FixedConstraint *constraint =
			static_cast<JPH::FixedConstraint *>( m_constraint.GetPtr() );
		forceImpulse = constraint->GetTotalLambdaPosition().Length();
		torqueImpulse = constraint->GetTotalLambdaRotation().Length();
		break;
	}
	case ConstraintKind::Point:
	{
		JPH::PointConstraint *constraint =
			static_cast<JPH::PointConstraint *>( m_constraint.GetPtr() );
		forceImpulse = constraint->GetTotalLambdaPosition().Length();
		break;
	}
	case ConstraintKind::Hinge:
	{
		JPH::HingeConstraint *constraint =
			static_cast<JPH::HingeConstraint *>( m_constraint.GetPtr() );
		forceImpulse = constraint->GetTotalLambdaPosition().Length();
		const JPH::Vector<2> rotation = constraint->GetTotalLambdaRotation();
		const float limitLambda = constraint->GetTotalLambdaRotationLimits();
		const float motorLambda = constraint->GetTotalLambdaMotor();
		torqueImpulse = std::sqrt(
			rotation.GetX() * rotation.GetX() +
			rotation.GetY() * rotation.GetY() +
			limitLambda * limitLambda + motorLambda * motorLambda );
		break;
	}
	case ConstraintKind::Slider:
	{
		JPH::SliderConstraint *constraint =
			static_cast<JPH::SliderConstraint *>( m_constraint.GetPtr() );
		const JPH::Vector<2> position = constraint->GetTotalLambdaPosition();
		const float limitsLambda = constraint->GetTotalLambdaPositionLimits();
		const float motorLambda = constraint->GetTotalLambdaMotor();
		forceImpulse = std::sqrt(
			position.GetX() * position.GetX() +
			position.GetY() * position.GetY() +
			limitsLambda * limitsLambda + motorLambda * motorLambda );
		torqueImpulse = constraint->GetTotalLambdaRotation().Length();
		break;
	}
	case ConstraintKind::Distance:
	{
		JPH::DistanceConstraint *constraint =
			static_cast<JPH::DistanceConstraint *>( m_constraint.GetPtr() );
		forceImpulse = std::fabs( constraint->GetTotalLambdaPosition() );
		break;
	}
	case ConstraintKind::Pulley:
	{
		JPH::PulleyConstraint *constraint =
			static_cast<JPH::PulleyConstraint *>( m_constraint.GetPtr() );
		forceImpulse = std::fabs( constraint->GetTotalLambdaPosition() );
		break;
	}
	case ConstraintKind::SixDOF:
	{
		JPH::SixDOFConstraint *constraint =
			static_cast<JPH::SixDOFConstraint *>( m_constraint.GetPtr() );
		forceImpulse = constraint->GetTotalLambdaPosition().Length();
		torqueImpulse = constraint->GetTotalLambdaRotation().Length();
		break;
	}
	}

	const float appliedForce = forceImpulse / deltaTime;
	const float appliedTorque = torqueImpulse / deltaTime;
	if( ( m_settings.breakForce > 0.0f &&
		  appliedForce > m_settings.breakForce ) ||
		( m_settings.breakTorque > 0.0f &&
		  appliedTorque > m_settings.breakTorque ) )
	{
		m_broken = true;
		m_constraint->SetEnabled( false );
		if( m_environment )
			m_environment->RebuildDisabledCollisionGroups();
		return true;
	}
	return false;
}

bool PhysicsConstraint::IsBroken() const
{
	return m_broken;
}

bool PhysicsConstraint::DisablesCollision() const
{
	return IsAlive() && m_settings.disableCollision &&
		m_constraint->GetEnabled() && !m_broken;
}

const JPH::BodyID &PhysicsConstraint::GetFirstBodyID() const
{
	return m_firstBodyID;
}

const JPH::BodyID &PhysicsConstraint::GetSecondBodyID() const
{
	return m_secondBodyID;
}

PhysicsObject *PhysicsConstraint::GetFirstObject() const
{
	return m_alive ? m_firstObject : nullptr;
}

PhysicsObject *PhysicsConstraint::GetSecondObject() const
{
	return m_alive ? m_secondObject : nullptr;
}

JPH::Constraint *PhysicsConstraint::GetNativeConstraint() const
{
	return m_alive ? m_constraint.GetPtr() : nullptr;
}

void PhysicsConstraint::MarkForDeletion()
{
	m_deleteQueued = true;
}

void PhysicsConstraint::MarkDestroyed()
{
	m_constraint = JPH::Ref<JPH::Constraint>();
	m_firstObject = nullptr;
	m_secondObject = nullptr;
	m_firstBodyID = JPH::BodyID();
	m_secondBodyID = JPH::BodyID();
	m_environment = nullptr;
	m_alive = false;
	m_deleteQueued = false;
}
}
