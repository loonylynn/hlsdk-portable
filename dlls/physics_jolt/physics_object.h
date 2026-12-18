/*
 * Source-style physics object handle backed by a Jolt rigid body.
 *
 * This is an SDK-local adapter, not a copy of Valve's frozen VPhysics ABI.
 * It provides the common body operations needed by the Xash game DLL while
 * keeping BodyID, shape ownership and entity identity together.
 */

#pragma once

#include "module_api.h"

#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>

namespace JoltPhysicsBackend
{
class PhysicsEnvironment;
class FrictionSnapshot;

static constexpr JPH::ObjectLayer DISABLED_OBJECT_LAYER = 7;

class XASH_JPHYS_MODULE_EXPORT PhysicsObject
{
public:
	JPH::BodyID GetBodyID() const;
	const JPH::Shape *GetCollisionShape() const;
	int GetEntityIndex() const;
	int GetEntitySerial() const;
	float GetMass() const;
	FrictionSnapshot CreateFrictionSnapshot() const;
	bool IsStatic( JPH::BodyInterface &bodyInterface ) const;
	bool IsAsleep( JPH::BodyInterface &bodyInterface ) const;
	bool IsTrigger( JPH::BodyInterface &bodyInterface ) const;
	bool IsCollisionEnabled() const;
	bool IsGravityEnabled() const;
	bool IsMotionEnabled() const;
	bool IsMoveable( JPH::BodyInterface &bodyInterface ) const;

	bool EnableCollisions( JPH::BodyInterface &bodyInterface, bool enabled );
	bool SetCollisionLayer(
		JPH::BodyInterface &bodyInterface,
		JPH::ObjectLayer collisionLayer );
	bool EnableGravity( JPH::BodyInterface &bodyInterface, bool enabled );
	bool EnableMotion( JPH::BodyInterface &bodyInterface, bool enabled );
	bool BecomeTrigger( JPH::BodyInterface &bodyInterface );
	bool RemoveTrigger( JPH::BodyInterface &bodyInterface );
	bool Wake( JPH::BodyInterface &bodyInterface );
	bool Sleep( JPH::BodyInterface &bodyInterface );

	bool GetDamping(
		const JPH::BodyLockInterface &lockInterface,
		float &linearDamping,
		float &angularDamping ) const;
	bool SetDamping(
		const JPH::BodyLockInterface &lockInterface,
		float linearDamping,
		float angularDamping );
	bool SetMass(
		const JPH::BodyLockInterface &lockInterface,
		float mass );

	bool IsAlive() const;
	bool IsAdded( JPH::BodyInterface &bodyInterface ) const;

	bool GetPositionAndRotation(
		JPH::BodyInterface &bodyInterface,
		JPH::RVec3 &position,
		JPH::Quat &rotation ) const;
	bool GetCenterOfMassPosition(
		JPH::BodyInterface &bodyInterface,
		JPH::RVec3 &position ) const;
	bool GetRotation(
		JPH::BodyInterface &bodyInterface,
		JPH::Quat &rotation ) const;
	bool IsActive( JPH::BodyInterface &bodyInterface ) const;
	bool Activate( JPH::BodyInterface &bodyInterface );
	bool Deactivate( JPH::BodyInterface &bodyInterface );
	bool SetPositionAndRotation(
		JPH::BodyInterface &bodyInterface,
		JPH::RVec3Arg position,
		JPH::QuatArg rotation,
		JPH::EActivation activation = JPH::EActivation::Activate );
	bool GetLinearVelocity(
		JPH::BodyInterface &bodyInterface,
		JPH::Vec3 &velocity ) const;
	bool GetAngularVelocity(
		JPH::BodyInterface &bodyInterface,
		JPH::Vec3 &velocity ) const;
	bool GetVelocityAtPoint(
		JPH::BodyInterface &bodyInterface,
		JPH::RVec3Arg worldPoint,
		JPH::Vec3 &velocity ) const;
	bool SetLinearVelocity(
		JPH::BodyInterface &bodyInterface,
		JPH::Vec3Arg velocity,
		bool activate = true );
	bool SetAngularVelocity(
		JPH::BodyInterface &bodyInterface,
		JPH::Vec3Arg velocity,
		bool activate = true );
	bool AddImpulse(
		JPH::BodyInterface &bodyInterface,
		JPH::Vec3Arg impulse,
		JPH::RVec3Arg worldPoint,
		bool activate = true );

private:
	friend class PhysicsEnvironment;

	PhysicsObject(
		PhysicsEnvironment *environment,
		const JPH::BodyID &bodyID,
		JPH::Ref<JPH::Shape> collisionShape,
		int entityIndex,
		int entitySerial,
		float mass,
		bool motionEnabled,
		JPH::ObjectLayer collisionLayer,
		JPH::EMotionType motionType,
		float gravityFactor );

	void MarkForDeletion();
	void MarkDestroyed();

	PhysicsEnvironment *m_environment;
	JPH::BodyID m_bodyID;
	JPH::Ref<JPH::Shape> m_collisionShape;
	int m_entityIndex;
	int m_entitySerial;
	float m_mass;
	bool m_motionEnabled;
	bool m_collisionEnabled;
	JPH::ObjectLayer m_collisionLayer;
	JPH::EMotionType m_originalMotionType;
	float m_gravityFactor;
	bool m_gravityEnabled;
	bool m_alive;
	bool m_deleteQueued;
};
}
