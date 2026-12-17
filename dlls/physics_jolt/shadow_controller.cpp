#include "shadow_controller.h"

#include <algorithm>
#include <cmath>

namespace JoltPhysicsBackend
{
namespace
{
	constexpr float kPi = 3.14159265358979323846f;
	constexpr float kTwoPi = 6.28318530717958647692f;

	bool IsFinite( JPH::Vec3Arg value )
	{
		return std::isfinite( value.GetX() ) &&
			std::isfinite( value.GetY() ) &&
			std::isfinite( value.GetZ() );
	}

	void ClampMagnitude( JPH::Vec3 &value, float maximum )
	{
		if( !std::isfinite( maximum ) || maximum <= 0.0f )
		{
			value = JPH::Vec3::sZero();
			return;
		}

		const float lengthSquared = value.LengthSq();
		if( !std::isfinite( lengthSquared ) )
		{
			value = JPH::Vec3::sZero();
			return;
		}

		const float maximumSquared = maximum * maximum;
		if( lengthSquared > maximumSquared && lengthSquared > 1.0e-12f )
			value *= maximum / std::sqrt( lengthSquared );
	}

	void ComputeControllerVelocity(
		JPH::Vec3 &currentVelocity,
		JPH::Vec3Arg targetDelta,
		float maximumSpeed,
		float maximumDampSpeed,
		float scaleDelta,
		float damping,
		JPH::Vec3 *lastCorrection )
	{
		if( currentVelocity.LengthSq() < 1.0e-6f )
			currentVelocity = JPH::Vec3::sZero();

		JPH::Vec3 correction = targetDelta * scaleDelta;
		ClampMagnitude( correction, maximumSpeed );

		JPH::Vec3 dampingCorrection = currentVelocity * -damping;
		ClampMagnitude( dampingCorrection, maximumDampSpeed );

		currentVelocity += dampingCorrection + correction;
		if( lastCorrection )
			*lastCorrection = correction;
	}

	JPH::Vec3 QuaternionDeltaAngles(
		JPH::QuatArg target,
		JPH::QuatArg current )
	{
		// Use a world-space delta because Jolt exposes world angular velocity.
		// This is the same convention used by the VJolt shadow controller.
		JPH::Quat delta = ( target * current.Conjugated() ).Normalized();
		const float cosine = std::clamp( delta.GetW(), -1.0f, 1.0f );
		float angle = 2.0f * std::acos( cosine );
		if( angle > kPi )
			angle -= kTwoPi;

		const JPH::Vec3 axis(
			delta.GetX(), delta.GetY(), delta.GetZ() );
		const float axisLengthSquared = axis.LengthSq();
		if( !std::isfinite( axisLengthSquared ) ||
			axisLengthSquared <= 1.0e-12f )
			return JPH::Vec3::sZero();

		return axis * ( angle / std::sqrt( axisLengthSquared ) );
	}
}

bool ComputeShadowControl(
	JPH::Vec3Arg currentPosition,
	JPH::QuatArg currentRotation,
	JPH::Vec3Arg targetPosition,
	JPH::QuatArg targetRotation,
	float &secondsToArrival,
	float deltaTime,
	const ShadowControlParams &params,
	JPH::Vec3 &linearVelocity,
	JPH::Vec3 &angularVelocity,
	JPH::Vec3 *lastLinearCorrection )
{
	if( !std::isfinite( deltaTime ) || deltaTime <= 0.0f ||
		!IsFinite( currentPosition ) || !IsFinite( targetPosition ) ||
		!IsFinite( linearVelocity ) || !IsFinite( angularVelocity ) )
		return false;

	float arrivalTime = std::isfinite( secondsToArrival )
		? std::max( secondsToArrival, 0.0f ) : 0.0f;
	const float fraction = arrivalTime > 0.0f
		? std::min( deltaTime / arrivalTime, 1.0f ) : 1.0f;
	arrivalTime = std::max( arrivalTime - deltaTime, 0.0f );
	secondsToArrival = arrivalTime;

	if( !std::isfinite( fraction ) || fraction <= 0.0f )
		return false;

	const float scaleDelta = fraction / deltaTime;
	const float damping = std::isfinite( params.dampFactor )
		? std::max( params.dampFactor, 0.0f ) : 0.0f;

	JPH::Vec3 nextLinearVelocity = linearVelocity;
	JPH::Vec3 nextAngularVelocity = angularVelocity;
	JPH::Vec3 linearCorrection = JPH::Vec3::sZero();

	ComputeControllerVelocity(
		nextLinearVelocity,
		targetPosition - currentPosition,
		params.maxSpeed,
		params.maxDampSpeed,
		scaleDelta,
		damping,
		&linearCorrection );

	const JPH::Vec3 deltaAngles =
		QuaternionDeltaAngles( targetRotation, currentRotation );
	ComputeControllerVelocity(
		nextAngularVelocity,
		deltaAngles,
		params.maxAngular,
		params.maxDampAngular,
		scaleDelta,
		damping,
		nullptr );

	if( !IsFinite( nextLinearVelocity ) ||
		!IsFinite( nextAngularVelocity ) ||
		!IsFinite( linearCorrection ) )
		return false;

	linearVelocity = nextLinearVelocity;
	angularVelocity = nextAngularVelocity;
	if( lastLinearCorrection )
		*lastLinearCorrection = linearCorrection;
	return true;
}
}
