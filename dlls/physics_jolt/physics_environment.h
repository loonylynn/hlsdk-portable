/*
 * Per-world object registry and lifetime manager for the Xash Jolt backend.
 *
 * Bodies, constraints and deferred destruction are coordinated here so a
 * solver step never observes a body or constraint being freed underneath it.
 */

#pragma once

#include "module_api.h"
#include "physics_object.h"
#include "friction_snapshot.h"
#include "physics_constraint_types.h"

#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace JoltPhysicsBackend
{
class PhysicsConstraint;

class XASH_JPHYS_MODULE_EXPORT PhysicsEnvironment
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

	PhysicsConstraint *CreateConstraint(
		const JPH::BodyID &firstBodyID,
		const JPH::BodyID &secondBodyID,
		PhysicsObject *firstObject,
		PhysicsObject *secondObject,
		const PhysicsConstraintSettings &settings );
	PhysicsConstraint *CreateFixedConstraint(
		PhysicsObject *firstObject,
		PhysicsObject *secondObject,
		bool autoDetectPoint = true );
	bool DestroyConstraint( PhysicsConstraint *constraint );
	std::size_t GetConstraintCount() const;
	PhysicsConstraint *GetConstraint( std::size_t index ) const;
	bool IsConstraintRegistered( const PhysicsConstraint *constraint ) const;
	void DestroyConstraintsForBody( const JPH::BodyID &bodyID );

	void BeginContactStep();
	void PublishContactStep();
	void RecordFrictionContact(
		const JPH::BodyID &body,
		const JPH::BodyID &otherBody,
		JPH::RVec3Arg contactPoint,
		JPH::Vec3Arg surfaceNormal,
		float normalForce,
		float energyAbsorbed,
		float frictionCoefficient,
		float otherMass );
	FrictionSnapshot GetFrictionSnapshot( const JPH::BodyID &body ) const;
	void InvalidateFrictionContacts( const JPH::BodyID &body );
	FrictionSnapshotCache &GetFrictionSnapshotCache();

	bool DestroyObject( PhysicsObject *object );
	void DestroyAll();

	void BeginSimulation();
	void EndSimulation( float deltaTime );
	bool IsInSimulation() const;

	std::size_t GetObjectCount() const;
	PhysicsObject *GetObject( std::size_t index ) const;

private:
	friend class PhysicsConstraint;

	struct CollisionGroupBackup
	{
		JPH::BodyID bodyID;
		JPH::CollisionGroup group;
	};

	void WakeConstraintBodies( PhysicsConstraint *constraint );
	void RebuildDisabledCollisionGroups();
	void DestroyImmediately( PhysicsObject *object );
	void DestroyConstraintImmediately( PhysicsConstraint *constraint );
	void FlushDeleteQueue();
	bool OwnsObject( const PhysicsObject *object ) const;
	bool OwnsConstraint( const PhysicsConstraint *constraint ) const;
	void DestroyConstraintsForObject( PhysicsObject *object );

	JPH::PhysicsSystem *m_system;
	FrictionSnapshotCache m_frictionSnapshots;
	std::vector<std::unique_ptr<PhysicsObject>> m_objects;
	std::vector<std::unique_ptr<PhysicsConstraint>> m_constraints;
	std::vector<PhysicsObject *> m_deleteQueue;
	std::vector<PhysicsConstraint *> m_constraintDeleteQueue;
	std::vector<CollisionGroupBackup> m_collisionGroupBackups;
	std::vector<JPH::Ref<JPH::GroupFilterTable>> m_collisionFilters;
	JPH::CollisionGroup::GroupID m_nextCollisionGroupID;
	bool m_inSimulation;
};
}
