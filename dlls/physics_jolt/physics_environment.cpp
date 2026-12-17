#include "physics_environment.h"

#include <Jolt/Physics/Body/BodyInterface.h>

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
	if( !m_system || bodyID.IsInvalid() || entityIndex <= 0 ||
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
			bodyID, collisionShape, entityIndex, entitySerial, mass, motionEnabled,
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

bool PhysicsEnvironment::OwnsObject( const PhysicsObject *object ) const
{
	if( !object )
		return false;
	for( const std::unique_ptr<PhysicsObject> &entry : m_objects )
		if( entry.get() == object )
			return true;
	return false;
}

bool PhysicsEnvironment::DestroyObject( PhysicsObject *object )
{
	if( !OwnsObject( object ) || !object->IsAlive() )
		return false;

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

	const JPH::BodyID bodyID = object->GetBodyID();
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

	for( size_t i = 0; i < m_deleteQueue.size(); ++i )
		DestroyImmediately( m_deleteQueue[i] );
	m_deleteQueue.clear();
}

void PhysicsEnvironment::DestroyAll()
{
	m_inSimulation = false;
	m_deleteQueue.clear();

	while( !m_objects.empty() )
		DestroyImmediately( m_objects.back().get() );
}

void PhysicsEnvironment::BeginSimulation()
{
	m_inSimulation = true;
}

void PhysicsEnvironment::EndSimulation()
{
	m_inSimulation = false;
	FlushDeleteQueue();
}

bool PhysicsEnvironment::IsInSimulation() const
{
	return m_inSimulation;
}

size_t PhysicsEnvironment::GetObjectCount() const
{
	return m_objects.size();
}

PhysicsObject *PhysicsEnvironment::GetObject( std::size_t index ) const
{
	return index < m_objects.size() ? m_objects[index].get() : nullptr;
}
}
