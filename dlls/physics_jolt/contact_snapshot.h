/*
 * Solver contact snapshots for the Xash Jolt backend.
 *
 * Contact callbacks may run on Jolt worker threads. Records are staged during
 * a physics step and published atomically after PhysicsSystem::Update returns.
 * Game controllers therefore read an immutable snapshot from a completed step,
 * rather than querying broadphase overlaps while applying their response.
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
	struct XASH_JPHYS_MODULE_EXPORT ContactSnapshot
	{
		JPH::BodyID bodyID;
		JPH::BodyID otherBodyID;
		JPH::Vec3 normal;
		float otherMass;

		ContactSnapshot();
		ContactSnapshot(
			const JPH::BodyID &body,
			const JPH::BodyID &otherBody,
			JPH::Vec3Arg contactNormal,
			float mass );
	};

	class XASH_JPHYS_MODULE_EXPORT ContactSnapshotCache
	{
	public:
		explicit ContactSnapshotCache( std::size_t maximumContacts = 8192 );

		// Call immediately before PhysicsSystem::Update.
		void BeginStep();

		// Safe to call from Jolt contact callbacks on worker threads.
		// normal is oriented from the first body (the snapshot owner) into
		// the contacting body.
		void Record(
			const JPH::BodyID &body,
			const JPH::BodyID &otherBody,
			JPH::Vec3Arg normal,
			float otherMass );

		// Call after PhysicsSystem::Update has returned. Readers see either
		// the previous complete step or this complete step, never a partial list.
		void PublishStep();

		std::vector<ContactSnapshot> GetForBody(
			const JPH::BodyID &body ) const;

		void Clear();

	private:
		const std::size_t m_maximumContacts;
		mutable std::mutex m_mutex;
		std::vector<ContactSnapshot> m_pending;
		std::vector<ContactSnapshot> m_published;
	};
}
