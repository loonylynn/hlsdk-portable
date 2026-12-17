#include "physics_object.h"
#include "physics_environment.h"
#include "friction_snapshot.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/MotionProperties.h>

#include <algorithm>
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

	bool IsFiniteNonNegative( float value )
	{
		return std::isfinite( value ) && value >= 0.0f;
	}
}

PhysicsObject::PhysicsObject(
	PhysicsEnvironment *environment,
	const JPH::BodyID &bodyID,
	JPH::Ref<JPH::Shape> collisionShape,
	int entityIndex,
	int entitySerial,
	float mass,
	bool motionEnabled,
	JPH::ObjectLayer collisionLayer,
	JPH::EMotionType motionType,
	float gravityFactor )
	: m_environment( environment ),
	  m_bodyID( bodyID ),
	  m_collisionShape( collisionShape ),
	  m_entityIndex( entityIndex ),
	  m_entitySerial( entitySerial ),
	  m_mass( mass ),
	  m_motionEnabled( motionEnabled ),
	  m_collisionEnabled( true ),
	  m_collisionLayer( collisionLayer ),
	  m_originalMotionType( motionType ),
	  m_gravityFactor( gravityFactor ),
	  m_gravityEnabled( gravityFactor != 0.0f ),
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

FrictionSnapshot PhysicsObject::CreateFrictionSnapshot() const
{
	return IsAlive() && m_environment
		? m_environment->GetFrictionSnapshot( m_bodyID )
		: FrictionSnapshot();
}

bool PhysicsObject::IsStatic( JPH::BodyInterface &bodyInterface ) const
{
	return IsAdded( bodyInterface ) &&
		bodyInterface.GetMotionType( m_bodyID ) == JPH::EMotionType::Static;
}

bool PhysicsObject::IsAsleep( JPH::BodyInterface &bodyInterface ) const
{
	return IsAdded( bodyInterface ) &&
		bodyInterface.GetMotionType( m_bodyID ) == JPH::EMotionType::Dynamic &&
		!bodyInterface.IsActive( m_bodyID );
}

bool PhysicsObject::IsTrigger( JPH::BodyInterface &bodyInterface ) const
{
	return IsAdded( bodyInterface ) && bodyInterface.IsSensor( m_bodyID );
}

bool PhysicsObject::IsCollisionEnabled() const
{
	return m_collisionEnabled;
}

bool PhysicsObject::IsGravityEnabled() const
{
	return m_gravityEnabled;
}

bool PhysicsObject::IsMotionEnabled() const
{
	return m_motionEnabled;
}

bool PhysicsObject::IsMoveable( JPH::BodyInterface &bodyInterface ) const
{
	return m_motionEnabled && IsAdded( bodyInterface ) &&
		bodyInterface.GetMotionType( m_bodyID ) == JPH::EMotionType::Dynamic;
}

bool PhysicsObject::EnableCollisions(
	JPH::BodyInterface &bodyInterface, bool enabled )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	if( m_collisionEnabled == enabled )
		return true;

	bodyInterface.SetObjectLayer(
		m_bodyID, enabled ? m_collisionLayer : DISABLED_OBJECT_LAYER );
	m_collisionEnabled = enabled;
	return true;
}

bool PhysicsObject::SetCollisionLayer(
	JPH::BodyInterface &bodyInterface,
	JPH::ObjectLayer collisionLayer )
{
	if( !IsAdded( bodyInterface ) ||
		collisionLayer == DISABLED_OBJECT_LAYER )
		return false;

	// Keep the cached layer in sync so a later EnableCollisions(true) restores
	// the currently selected normal/held state rather than a stale layer.
	m_collisionLayer = collisionLayer;
	if( m_collisionEnabled )
		bodyInterface.SetObjectLayer( m_bodyID, collisionLayer );
	return true;
}

bool PhysicsObject::EnableGravity(
	JPH::BodyInterface &bodyInterface, bool enabled )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.SetGravityFactor( m_bodyID, enabled ? m_gravityFactor : 0.0f );
	m_gravityEnabled = enabled;
	return true;
}

bool PhysicsObject::EnableMotion(
	JPH::BodyInterface &bodyInterface, bool enabled )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	if( m_motionEnabled == enabled )
		return true;

	const JPH::EMotionType currentType = bodyInterface.GetMotionType( m_bodyID );
	if( !enabled )
	{
		if( currentType == JPH::EMotionType::Dynamic )
		{
			bodyInterface.SetMotionType(
				m_bodyID, JPH::EMotionType::Kinematic, JPH::EActivation::DontActivate );
			bodyInterface.DeactivateBody( m_bodyID );
		}
	}
	else if( m_originalMotionType == JPH::EMotionType::Dynamic &&
		currentType != JPH::EMotionType::Dynamic )
	{
		bodyInterface.SetMotionType(
			m_bodyID, JPH::EMotionType::Dynamic, JPH::EActivation::Activate );
	}
	m_motionEnabled = enabled;
	return true;
}

bool PhysicsObject::BecomeTrigger( JPH::BodyInterface &bodyInterface )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.SetIsSensor( m_bodyID, true );
	return true;
}

bool PhysicsObject::RemoveTrigger( JPH::BodyInterface &bodyInterface )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.SetIsSensor( m_bodyID, false );
	return true;
}

bool PhysicsObject::Wake( JPH::BodyInterface &bodyInterface )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.ActivateBody( m_bodyID );
	return true;
}

bool PhysicsObject::Sleep( JPH::BodyInterface &bodyInterface )
{
	if( !IsAdded( bodyInterface ) )
		return false;
	bodyInterface.DeactivateBody( m_bodyID );
	return true;
}

bool PhysicsObject::GetDamping(
	const JPH::BodyLockInterface &lockInterface,
	float &linearDamping,
	float &angularDamping ) const
{
	if( !IsAlive() )
		return false;
	JPH::BodyLockRead lock( lockInterface, m_bodyID );
	if( !lock.Succeeded() ||
		lock.GetBody().GetMotionType() == JPH::EMotionType::Static )
		return false;
	const JPH::MotionProperties *motion = lock.GetBody().GetMotionProperties();
	if( !motion )
		return false;
	linearDamping = motion->GetLinearDamping();
	angularDamping = motion->GetAngularDamping();
	return std::isfinite( linearDamping ) && std::isfinite( angularDamping );
}

bool PhysicsObject::SetDamping(
	const JPH::BodyLockInterface &lockInterface,
	float linearDamping,
	float angularDamping )
{
	if( !IsAlive() || !IsFiniteNonNegative( linearDamping ) ||
		!IsFiniteNonNegative( angularDamping ) )
		return false;
	JPH::BodyLockWrite lock( lockInterface, m_bodyID );
	if( !lock.Succeeded() ||
		lock.GetBody().GetMotionType() == JPH::EMotionType::Static )
		return false;
	JPH::MotionProperties *motion = lock.GetBody().GetMotionProperties();
	if( !motion )
		return false;
	motion->SetLinearDamping( linearDamping );
	motion->SetAngularDamping( angularDamping );
	return true;
}

bool PhysicsObject::SetMass(
	const JPH::BodyLockInterface &lockInterface,
	float mass )
{
	if( !IsAlive() || !std::isfinite( mass ) || mass <= 0.0f )
		return false;
	JPH::BodyLockWrite lock( lockInterface, m_bodyID );
	if( !lock.Succeeded() )
		return false;
	if( lock.GetBody().GetMotionType() != JPH::EMotionType::Dynamic )
		return false;
	JPH::MotionProperties *motion = lock.GetBody().GetMotionProperties();
	if( !motion || motion->GetInverseMass() <= 0.0f )
		return false;
	motion->ScaleToMass( mass );
	m_mass = mass;
	return true;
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
	return Wake( bodyInterface );
}

bool PhysicsObject::Deactivate( JPH::BodyInterface &bodyInterface )
{
	return Sleep( bodyInterface );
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
	m_environment = nullptr;
	m_bodyID = JPH::BodyID();
	m_collisionShape = JPH::Ref<JPH::Shape>();
	m_alive = false;
	m_deleteQueued = false;
}
}
