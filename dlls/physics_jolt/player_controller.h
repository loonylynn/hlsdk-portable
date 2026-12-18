/*
 * Source/VPhysics-style player shadow-controller math.
 *
 * This controller adjusts an existing GoldSrc PMove velocity. It does not
 * own player locomotion, ground selection or contact-plane clipping.
 */

#pragma once

#include "module_api.h"

#include <Jolt/Jolt.h>
#include <Jolt/Math/Vec3.h>

namespace JoltPhysicsBackend
{
	/*
	 * Applies Source's CPlayerController::ComputeController calculation:
	 * combine bounded target correction and damping, then clamp each axis
	 * independently to the configured maximum-speed vector.
	 *
	 * currentVelocity is relative to the moving ground support. On success it
	 * is updated in place; outImpulse receives the controller-only velocity
	 * correction before the physics contact plane pass.
	 */
	XASH_JPHYS_MODULE_EXPORT bool ComputePlayerController(
		JPH::Vec3 &currentVelocity,
		JPH::Vec3Arg targetDelta,
		JPH::Vec3Arg maximumSpeed,
		float scaleDelta,
		float damping,
		JPH::Vec3 *outImpulse = nullptr );
}
