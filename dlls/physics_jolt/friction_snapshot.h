/*
 * Source-style friction snapshot over the contacts solved by the Jolt backend.
 *
 * Snapshots are immutable copies of the last completed solver step. They can
 * safely be consumed by game-side code without querying live Jolt manifolds.
 */

#pragma once

#include "module_api.h"

#include <Jolt/Jolt.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/BodyID.h>

#include <cstddef>
#include <mutex>
#include <vector>

namespace JoltPhysicsBackend
{
struct XASH_JPHYS_MODULE_EXPORT FrictionContact
{
	JPH::BodyID bodyID;
	JPH::BodyID otherBodyID;
	JPH::RVec3 contactPoint;
	JPH::Vec3 surfaceNormal;
	float normalForce;
	float energyAbsorbed;
	float frictionCoefficient;
	float otherMass;

	FrictionContact();
	FrictionContact(
		const JPH::BodyID &body,
		const JPH::BodyID &otherBody,
		JPH::RVec3Arg point,
		JPH::Vec3Arg normal,
		float force,
		float energy,
		float friction,
		float mass );
};

class XASH_JPHYS_MODULE_EXPORT FrictionSnapshot
{
public:
	FrictionSnapshot();

	bool IsValid() const;
	bool NextFrictionData();

	JPH::BodyID GetOtherBodyID() const;
	bool GetContactPoint( JPH::RVec3 &point ) const;
	bool GetSurfaceNormal( JPH::Vec3 &normal ) const;
	float GetNormalForce() const;
	float GetEnergyAbsorbed() const;
	float GetFrictionCoefficient() const;
	float GetOtherMass() const;

private:
	friend class FrictionSnapshotCache;

	explicit FrictionSnapshot( std::vector<FrictionContact> contacts );

	std::vector<FrictionContact> m_contacts;
	std::size_t m_index;
};

class XASH_JPHYS_MODULE_EXPORT FrictionSnapshotCache
{
public:
	explicit FrictionSnapshotCache( std::size_t maximumContacts = 16384 );

	void BeginStep();
	void Record(
		const JPH::BodyID &body,
		const JPH::BodyID &otherBody,
		JPH::RVec3Arg contactPoint,
		JPH::Vec3Arg surfaceNormal,
		float normalForce,
		float energyAbsorbed,
		float frictionCoefficient,
		float otherMass );
	void PublishStep();

	FrictionSnapshot GetForBody( const JPH::BodyID &body ) const;
	void InvalidateBody( const JPH::BodyID &body );
	void Clear();

private:
	const std::size_t m_maximumContacts;
	mutable std::mutex m_mutex;
	std::vector<FrictionContact> m_pending;
	std::vector<FrictionContact> m_published;
};
}
