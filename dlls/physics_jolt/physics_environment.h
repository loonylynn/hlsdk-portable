/*
 * Per-world object registry and lifetime manager for the Xash Jolt backend.
 *
 * It mirrors the ownership responsibilities of Source's IPhysicsEnvironment:
 * body wrappers are registered centrally, entity lookups are serial-safe,
 * and destruction requested during a simulation step is deferred until the
 * solver has returned.
 */

#pragma once

#include "physics_object.h"

#include <Jolt/Physics/PhysicsSystem.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace JoltPhysicsBackend
{
class PhysicsEnvironment
{
public:
	explicit PhysicsEnvironment( JPH::PhysicsSystem &system );
	~PhysicsEnvironment();

	PhysicsEnvironment( const PhysicsEnvironment & ) = delete;
	PhysicsEnvironment &operator=( const PhysicsEnvironment & ) = delete;

	PhysicsObject *RegisterObject(
		const JPH::BodyID &bodyID,
		JPH::Ref<JPH::Shape> collisionShape,
		int entityIndex,
		int entitySerial,
		float mass,
		bool motionEnabled = true );

	PhysicsObject *FindObject( const JPH::BodyID &bodyID ) const;
	PhysicsObject *FindObjectByEntity( int entityIndex, int entitySerial ) const;

	bool DestroyObject( PhysicsObject *object );
	void DestroyAll();

	void BeginSimulation();
	void EndSimulation();
	bool IsInSimulation() const;

	std::size_t GetObjectCount() const;
	PhysicsObject *GetObject( std::size_t index ) const;

private:
	void DestroyImmediately( PhysicsObject *object );
	void FlushDeleteQueue();
	bool OwnsObject( const PhysicsObject *object ) const;

	JPH::PhysicsSystem *m_system;
	std::vector<std::unique_ptr<PhysicsObject>> m_objects;
	std::vector<PhysicsObject *> m_deleteQueue;
	bool m_inSimulation;
};
}
