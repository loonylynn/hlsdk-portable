/*
 * Source-style Jolt shadow-control math for the Xash physics backend.
 *
 * The values passed to this component use GoldSrc world units (inches),
 * units/second for linear speeds, and radians/second for angular speeds.
 * This is the dynamic-body controller used by carried props. Player movement
 * has a separate controller because PMove owns its base velocity.
 */

#pragma once

#include "module_api.h"

#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Vec3.h>

namespace JoltPhysicsBackend
{
	struct ShadowControlParams
	{
		float maxSpeed = 1000.0f;
		float maxDampSpeed = 2000.0f;
		float maxAngular = 62.8318530718f;
		float maxDampAngular = 62.8318530718f;
		float dampFactor = 1.0f;
	};

	/*
	 * Advances a Source/VPhysics-style shadow controller by one physics step.
	 *
	 * The target is a body-origin position and world-space rotation. Linear
	 * and angular velocities are world-space Jolt velocities. secondsToArrival
	 * is consumed across fixed physics substeps; callers should only refresh
	 * the target once per game frame.
	 *
	 * Returns false for a non-positive step or non-finite result and leaves the
	 * supplied velocities untouched in that case.
	 */
	XASH_JPHYS_MODULE_EXPORT bool ComputeShadowControl(
		JPH::Vec3Arg currentPosition,
		JPH::QuatArg currentRotation,
		JPH::Vec3Arg targetPosition,
		JPH::QuatArg targetRotation,
		float &secondsToArrival,
		float deltaTime,
		const ShadowControlParams &params,
		JPH::Vec3 &linearVelocity,
		JPH::Vec3 &angularVelocity,
		JPH::Vec3 *lastLinearCorrection = nullptr );
}
