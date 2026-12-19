#include "physics_constraint.h"

#include "physics_environment.h"
#include "physics_object.h"

namespace JoltPhysicsBackend
{
PhysicsConstraint::PhysicsConstraint(
	PhysicsEnvironment *environment,
	PhysicsObject *firstObject,
	PhysicsObject *secondObject,
	JPH::Ref<JPH::Constraint> constraint )
	: m_environment( environment ),
	  m_firstObject( firstObject ),
	  m_secondObject( secondObject ),
	  m_constraint( constraint ),
	  m_alive( true ),
	  m_deleteQueued( false )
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
	if( !IsAlive() )
		return false;
	m_constraint->SetEnabled( true );
	if( m_environment )
		m_environment->WakeConstraintBodies( this );
	return true;
}

bool PhysicsConstraint::Deactivate()
{
	if( !IsAlive() )
		return false;
	m_constraint->SetEnabled( false );
	return true;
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
	m_environment = nullptr;
	m_alive = false;
	m_deleteQueued = false;
}
}
