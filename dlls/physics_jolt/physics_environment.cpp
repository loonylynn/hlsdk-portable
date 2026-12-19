#include "physics_environment.h"
#include "physics_constraint.h"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>

#include <new>

namespace JoltPhysicsBackend
{
PhysicsEnvironment::PhysicsEnvironment( JPH::PhysicsSystem &system )
	: m_system( &system ),
	  m_inSimulation( false )
{
}

PhysicsEnvironment::~PhysicsEnvironment()
{
	DestroyAll();
}

PhysicsObject *PhysicsEnvironment::RegisterObject(
	const JPH::BodyID &bodyID,
	JPH::Ref<JPH::Shape> collisionShape,
	int entityIndex,
	int entitySerial,
	float mass,
	bool motionEnabled )
{
	if( m_inSimulation || !m_system || bodyID.IsInvalid() || entityIndex <= 0 ||
		!collisionShape.GetPtr() )
		return nullptr;

	JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();
	if( !bodyInterface.IsAdded( bodyID ) || FindObject( bodyID ) )
		return nullptr;

	const JPH::ObjectLayer collisionLayer = bodyInterface.GetObjectLayer( bodyID );
	const JPH::EMotionType motionType = bodyInterface.GetMotionType( bodyID );
	const float gravityFactor = bodyInterface.GetGravityFactor( bodyID );
	std::unique_ptr<PhysicsObject> object(
		new( std::nothrow ) PhysicsObject(
			this, bodyID, collisionShape, entityIndex, entitySerial, mass, motionEnabled,
			collisionLayer, motionType, gravityFactor ) );
	if( !object )
		return nullptr;

	PhysicsObject *result = object.get();
	m_objects.push_back( std::move( object ) );
	return result;
}

PhysicsObject *PhysicsEnvironment::FindObject( const JPH::BodyID &bodyID ) const
{
	if( bodyID.IsInvalid() )
		return nullptr;

	for( const std::unique_ptr<PhysicsObject> &object : m_objects )
		if( object && object->IsAlive() && object->GetBodyID() == bodyID )
			return object.get();
	return nullptr;
}

PhysicsObject *PhysicsEnvironment::FindObjectByEntity(
	int entityIndex, int entitySerial ) const
{
	if( entityIndex <= 0 )
		return nullptr;

	for( const std::unique_ptr<PhysicsObject> &object : m_objects )
		if( object && object->IsAlive() &&
			object->GetEntityIndex() == entityIndex &&
			object->GetEntitySerial() == entitySerial )
			return object.get();
	return nullptr;
}

void PhysicsEnvironment::BeginContactStep()
{
	m_frictionSnapshots.BeginStep();
}

void PhysicsEnvironment::PublishContactStep()
{
	m_frictionSnapshots.PublishStep();
}

void PhysicsEnvironment::RecordFrictionContact(
	const JPH::BodyID &body,
	const JPH::BodyID &otherBody,
	JPH::RVec3Arg contactPoint,
	JPH::Vec3Arg surfaceNormal,
	float normalForce,
	float energyAbsorbed,
	float frictionCoefficient,
	float otherMass )
{
	m_frictionSnapshots.Record(
		body, otherBody, contactPoint, surfaceNormal,
		normalForce, energyAbsorbed, frictionCoefficient, otherMass );
}

FrictionSnapshot PhysicsEnvironment::GetFrictionSnapshot(
	const JPH::BodyID &body ) const
{
	return m_frictionSnapshots.GetForBody( body );
}

void PhysicsEnvironment::InvalidateFrictionContacts( const JPH::BodyID &body )
{
	m_frictionSnapshots.InvalidateBody( body );
}

FrictionSnapshotCache &PhysicsEnvironment::GetFrictionSnapshotCache()
{
	return m_frictionSnapshots;
}

bool PhysicsEnvironment::OwnsObject( const PhysicsObject *object ) const
{
	if( !object )
		return false;
	for( const std::unique_ptr<PhysicsObject> &entry : m_objects )
		if( entry.get() == object )
			return true;
	return false;
}

bool PhysicsEnvironment::OwnsConstraint(
	const PhysicsConstraint *constraint ) const
{
	if( !constraint )
		return false;
	for( const std::unique_ptr<PhysicsConstraint> &entry : m_constraints )
		if( entry.get() == constraint )
			return true;
	return false;
}

PhysicsConstraint *PhysicsEnvironment::CreateFixedConstraint(
	PhysicsObject *firstObject,
	PhysicsObject *secondObject,
	bool autoDetectPoint )
{
	// A null first object represents Jolt's immutable world body. The second
	// object must always be a registered game-owned body.
	if( m_inSimulation || !m_system || !secondObject ||
		!OwnsObject( secondObject ) || !secondObject->IsAlive() ||
		( firstObject &&
			( !OwnsObject( firstObject ) || firstObject == secondObject ||
			  !firstObject->IsAlive() ) ) )
		return nullptr;

	const JPH::BodyID secondBodyID = secondObject->GetBodyID();
	if( secondBodyID.IsInvalid() )
		return nullptr;

	const JPH::BodyLockInterfaceNoLock &lockInterface =
		m_system->GetBodyLockInterfaceNoLock();

	JPH::FixedConstraintSettings settings;
	settings.mSpace = JPH::EConstraintSpace::WorldSpace;
	settings.mAutoDetectPoint = autoDetectPoint;

	JPH::Ref<JPH::Constraint> nativeConstraint;
	if( firstObject )
	{
		const JPH::BodyID firstBodyID = firstObject->GetBodyID();
		if( firstBodyID.IsInvalid() )
			return nullptr;

		// FixedConstraintSettings::Create requires mutable Body references.
		// Creation is rejected while the physics environment is simulating.
		JPH::BodyLockWrite firstLock( lockInterface, firstBodyID );
		JPH::BodyLockWrite secondLock( lockInterface, secondBodyID );
		if( !firstLock.Succeeded() || !secondLock.Succeeded() ||
			( firstLock.GetBody().IsStatic() && secondLock.GetBody().IsStatic() ) )
			return nullptr;

		nativeConstraint = settings.Create(
			firstLock.GetBody(), secondLock.GetBody() );
	}
	else
	{
		JPH::BodyLockWrite secondLock( lockInterface, secondBodyID );
		if( !secondLock.Succeeded() || secondLock.GetBody().IsStatic() )
			return nullptr;

		// Keep world in slot zero, matching Source's reference/attached order.
		nativeConstraint = settings.Create(
			JPH::Body::sFixedToWorld, secondLock.GetBody() );
	}

	if( !nativeConstraint.GetPtr() )
		return nullptr;

	std::unique_ptr<PhysicsConstraint> constraint(
		new( std::nothrow ) PhysicsConstraint(
			this, firstObject, secondObject, nativeConstraint ) );
	if( !constraint )
		return nullptr;

	PhysicsConstraint *result = constraint.get();
	m_constraints.push_back( std::move( constraint ) );
	m_system->AddConstraint( nativeConstraint.GetPtr() );
	WakeConstraintBodies( result );
	return result;
}

void PhysicsEnvironment::WakeConstraintBodies( PhysicsConstraint *constraint )
{
	if( m_inSimulation || !m_system || !constraint ||
		!OwnsConstraint( constraint ) || !constraint->IsAlive() )
		return;

	JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();
	if( constraint->m_firstObject )
		constraint->m_firstObject->Wake( bodyInterface );
	if( constraint->m_secondObject )
		constraint->m_secondObject->Wake( bodyInterface );
}

bool PhysicsEnvironment::DestroyConstraint( PhysicsConstraint *constraint )
{
	if( !OwnsConstraint( constraint ) || !constraint->IsAlive() )
		return false;

	constraint->MarkForDeletion();
	if( m_inSimulation )
	{
		m_constraintDeleteQueue.push_back( constraint );
		return true;
	}

	DestroyConstraintImmediately( constraint );
	return true;
}

void PhysicsEnvironment::DestroyConstraintImmediately(
	PhysicsConstraint *constraint )
{
	if( !OwnsConstraint( constraint ) )
		return;

	JPH::Constraint *nativeConstraint = constraint->GetNativeConstraint();
	if( m_system && nativeConstraint )
		m_system->RemoveConstraint( nativeConstraint );

	constraint->MarkDestroyed();
	for( std::size_t i = 0; i < m_constraints.size(); ++i )
	{
		if( m_constraints[i].get() == constraint )
		{
			m_constraints.erase( m_constraints.begin() + i );
			break;
		}
	}
}

std::size_t PhysicsEnvironment::GetConstraintCount() const
{
	return m_constraints.size();
}

PhysicsConstraint *PhysicsEnvironment::GetConstraint( std::size_t index ) const
{
	return index < m_constraints.size() ? m_constraints[index].get() : nullptr;
}

void PhysicsEnvironment::DestroyConstraintsForObject( PhysicsObject *object )
{
	if( !object )
		return;

	for( std::size_t i = m_constraints.size(); i > 0; --i )
	{
		PhysicsConstraint *constraint = m_constraints[i - 1].get();
		if( constraint &&
			( constraint->GetFirstObject() == object ||
			  constraint->GetSecondObject() == object ) )
			DestroyConstraint( constraint );
	}
}

bool PhysicsEnvironment::DestroyObject( PhysicsObject *object )
{
	if( !OwnsObject( object ) || !object->IsAlive() )
		return false;

	// Constraints must leave the Jolt solver before either connected body
	// can be removed. The queues are flushed in that same dependency order.
	DestroyConstraintsForObject( object );
	object->MarkForDeletion();
	if( m_inSimulation )
	{
		m_deleteQueue.push_back( object );
		return true;
	}

	DestroyImmediately( object );
	return true;
}

void PhysicsEnvironment::DestroyImmediately( PhysicsObject *object )
{
	if( !OwnsObject( object ) )
		return;

	DestroyConstraintsForObject( object );
	const JPH::BodyID bodyID = object->GetBodyID();
	m_frictionSnapshots.InvalidateBody( bodyID );
	if( m_system && !bodyID.IsInvalid() )
	{
		JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();
		if( bodyInterface.IsAdded( bodyID ) )
			bodyInterface.RemoveBody( bodyID );
		bodyInterface.DestroyBody( bodyID );
	}

	object->MarkDestroyed();
	for( std::size_t i = 0; i < m_objects.size(); ++i )
	{
		if( m_objects[i].get() == object )
		{
			m_objects.erase( m_objects.begin() + i );
			break;
		}
	}
}

void PhysicsEnvironment::FlushDeleteQueue()
{
	if( m_inSimulation )
		return;

	for( std::size_t i = 0; i < m_constraintDeleteQueue.size(); ++i )
		DestroyConstraintImmediately( m_constraintDeleteQueue[i] );
	m_constraintDeleteQueue.clear();

	for( std::size_t i = 0; i < m_deleteQueue.size(); ++i )
		DestroyImmediately( m_deleteQueue[i] );
	m_deleteQueue.clear();
}

void PhysicsEnvironment::DestroyAll()
{
	m_inSimulation = false;
	m_frictionSnapshots.Clear();
	m_constraintDeleteQueue.clear();
	m_deleteQueue.clear();

	while( !m_constraints.empty() )
		DestroyConstraintImmediately( m_constraints.back().get() );

	while( !m_objects.empty() )
		DestroyImmediately( m_objects.back().get() );
}

void PhysicsEnvironment::BeginSimulation()
{
	// Start a fresh immutable friction-snapshot batch for this exact solver
	// substep. Contact callbacks append to the pending batch during Update().
	BeginContactStep();
	m_inSimulation = true;
}

void PhysicsEnvironment::EndSimulation()
{
	m_inSimulation = false;

	// PhysicsSystem::Update has returned, so all solved-contact callbacks are
	// complete. Publish before flushing deferred body deletions; destruction
	// then invalidates any snapshots that reference removed bodies.
	PublishContactStep();
	FlushDeleteQueue();
}

bool PhysicsEnvironment::IsInSimulation() const
{
	return m_inSimulation;
}

std::size_t PhysicsEnvironment::GetObjectCount() const
{
	return m_objects.size();
}

PhysicsObject *PhysicsEnvironment::GetObject( std::size_t index ) const
{
	return index < m_objects.size() ? m_objects[index].get() : nullptr;
}
}
