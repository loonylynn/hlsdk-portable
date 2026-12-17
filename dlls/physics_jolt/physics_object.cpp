#include "physics_object.h"

#include <Jolt/Physics/Body/BodyInterface.h>

#include <cmath>

namespace JoltPhysicsBackend
{
namespace
{
	bool IsFinite( JPH::Vec3Arg value )
	{
		return std::isfinite( value.GetX() ) &&
			std::isfinite( value.GetY() ) &&
			std::isfinite( value.GetZ() );
	}
}

PhysicsObject::PhysicsObject(
	const JPH::BodyID &bodyID,
	JPH::Ref<JPH::Shape> collisionShape,
	int entityIndex,
	int entitySerial,
	float mass,
	bool motionEnabled )
	: m_bodyID( bodyID ),
	  m_collisionShape( collisionShape ),
	  m_entityIndex( entityIndex ),
	  m_entitySerial( entitySerial ),
	  m_mass( mass ),
	  m_motionEnabled( motionEnabled ),
	  m_alive( true ),
	  m_deleteQueued( false )
{
}

JPH::BodyID PhysicsObject::GetBodyID() const
{
	return m_alive ? m_bodyID : JPH::BodyID();
}

const JPH::Shape *PhysicsObject::GetCollisionShape() const
{
	return m_alive ? m_collisionShape.GetPtr() : nullptr;
}

int PhysicsObject::GetEntityIndex() const
{
	return m_entityIndex;
}

int PhysicsObject::GetEntitySerial() const
{
	return m_entitySerial;
}

float PhysicsObject::GetMass() const
{
	return m_mass;
}

bool PhysicsObject::IsMotionEnabled() const
{
	return m_motionEnabled;
}

void PhysicsObject::SetMotionEnabled( bool enabled )
{
	m_motionEnabled = enabled;
}

bool PhysicsObject::IsAlive() const
{
	return m_alive && !m_deleteQueued && !m_bodyID.IsInvalid();
}

bool PhysicsObject::IsAdded( JPH::BodyInterface &bodyInterface ) const
{
	return IsAlive() && bodyInterface.IsAdded( m_bodyID );
}

bool PhysicsObject::GetPositionAndRotation(
	JPH::BodyInterface &bodyInterface,
	JPH::RVec3 &position,
	JPH::Quat &rotation ) const
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.GetPositionAndRotation( m_bodyID, position, rotation );
	return true;
}

bool PhysicsObject::GetCenterOfMassPosition(
	JPH::BodyInterface &bodyInterface,
	JPH::RVec3 &position ) const
{
	if( !IsAdded( bodyInterface ) )
		return false;
	position = bodyInterface.GetCenterOfMassPosition( m_bodyID );
	return std::isfinite( float( position.GetX() ) ) &&
		std::isfinite( float( position.GetY() ) ) &&
		std::isfinite( float( position.GetZ() ) );
}

bool PhysicsObject::GetRotation(
	JPH::BodyInterface &bodyInterface,
	JPH::Quat &rotation ) const
{
	if( !IsAdded( bodyInterface ) )
		return false;
	rotation = bodyInterface.GetRotation( m_bodyID );
	return true;
}

bool PhysicsObject::IsActive( JPH::BodyInterface &bodyInterface ) const
{
	return IsAdded( bodyInterface ) && bodyInterface.IsActive( m_bodyID );
}

bool PhysicsObject::Activate( JPH::BodyInterface &bodyInterface )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.ActivateBody( m_bodyID );
	return true;
}

bool PhysicsObject::Deactivate( JPH::BodyInterface &bodyInterface )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.DeactivateBody( m_bodyID );
	return true;
}

bool PhysicsObject::SetPositionAndRotation(
	JPH::BodyInterface &bodyInterface,
	JPH::RVec3Arg position,
	JPH::QuatArg rotation,
	JPH::EActivation activation )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.SetPositionAndRotation( m_bodyID, position, rotation, activation );
	return true;
}

bool PhysicsObject::GetLinearVelocity(
	JPH::BodyInterface &bodyInterface,
	JPH::Vec3 &velocity ) const
{
	if( !IsAdded( bodyInterface ) )
		return false;
	velocity = bodyInterface.GetLinearVelocity( m_bodyID );
	return IsFinite( velocity );
}

bool PhysicsObject::GetAngularVelocity(
	JPH::BodyInterface &bodyInterface,
	JPH::Vec3 &velocity ) const
{
	if( !IsAdded( bodyInterface ) )
		return false;
	velocity = bodyInterface.GetAngularVelocity( m_bodyID );
	return IsFinite( velocity );
}

bool PhysicsObject::GetVelocityAtPoint(
	JPH::BodyInterface &bodyInterface,
	JPH::RVec3Arg worldPoint,
	JPH::Vec3 &velocity ) const
{
	if( !IsAdded( bodyInterface ) )
		return false;
	velocity = bodyInterface.GetPointVelocity( m_bodyID, worldPoint );
	return IsFinite( velocity );
}

bool PhysicsObject::SetLinearVelocity(
	JPH::BodyInterface &bodyInterface,
	JPH::Vec3Arg velocity,
	bool activate )
{
	if( !IsAdded( bodyInterface ) || !IsFinite( velocity ) )
		return false;
	bodyInterface.SetLinearVelocity( m_bodyID, velocity );
	if( activate )
		bodyInterface.ActivateBody( m_bodyID );
	return true;
}

bool PhysicsObject::SetAngularVelocity(
	JPH::BodyInterface &bodyInterface,
	JPH::Vec3Arg velocity,
	bool activate )
{
	if( !IsAdded( bodyInterface ) || !IsFinite( velocity ) )
		return false;
	bodyInterface.SetAngularVelocity( m_bodyID, velocity );
	if( activate )
		bodyInterface.ActivateBody( m_bodyID );
	return true;
}

bool PhysicsObject::AddImpulse(
	JPH::BodyInterface &bodyInterface,
	JPH::Vec3Arg impulse,
	JPH::RVec3Arg worldPoint,
	bool activate )
{
	if( !IsAdded( bodyInterface ) || !IsFinite( impulse ) )
		return false;
	bodyInterface.AddImpulse( m_bodyID, impulse, worldPoint );
	if( activate )
		bodyInterface.ActivateBody( m_bodyID );
	return true;
}

void PhysicsObject::MarkForDeletion()
{
	m_deleteQueued = true;
}

void PhysicsObject::MarkDestroyed()
{
	m_bodyID = JPH::BodyID();
	m_collisionShape = JPH::Ref<JPH::Shape>();
	m_alive = false;
	m_deleteQueued = false;
}
}
