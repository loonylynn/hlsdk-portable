/*
 * Player support anchors for the Xash Jolt backend.
 *
 * A support point is captured in the platform's local frame so both PMove
 * base velocity and the Jolt player shadow use the same point velocity.
 */

#pragma once

#include "module_api.h"

#include <Jolt/Jolt.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/BodyID.h>

namespace JPH
{
class Quat;
}

namespace JoltPhysicsBackend
{
class XASH_JPHYS_MODULE_EXPORT PlayerSupportAnchor
{
public:
	PlayerSupportAnchor();

	void Reset();
	bool IsValid() const;

	bool Matches(
		const JPH::BodyID &bodyID,
		int entityIndex,
		int serialNumber ) const;

	bool Capture(
		const JPH::BodyID &bodyID,
		int entityIndex,
		int serialNumber,
		JPH::Vec3Arg worldPosition,
		JPH::Vec3Arg bodyPosition,
		const JPH::Quat &bodyRotation );

	JPH::Vec3 GetWorldPosition(
		JPH::Vec3Arg bodyPosition,
		const JPH::Quat &bodyRotation ) const;

private:
	JPH::BodyID m_bodyID;
	int m_entityIndex;
	int m_serialNumber;
	JPH::Vec3 m_localPosition;
	bool m_valid;
};

// Source CBasePlayer::IsRideablePhysics: platform mass must be strictly
// greater than twice the player's VPhysics mass.
XASH_JPHYS_MODULE_EXPORT bool IsRideablePlayerSupport( float supportMass, float playerMass );
}
