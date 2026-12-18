#include "player_controller.h"

#include <algorithm>
#include <cmath>

namespace JoltPhysicsBackend
{
namespace
{
	bool IsFinite( JPH::Vec3Arg value )
	{
		return std::isfinite( value.GetX() ) &&
			std::isfinite( value.GetY() ) &&
			std::isfinite( value.GetZ() );
	}

	float GetComponent( JPH::Vec3Arg value, int axis )
	{
		if( axis == 0 ) return value.GetX();
		if( axis == 1 ) return value.GetY();
		return value.GetZ();
	}

	void SetComponent( JPH::Vec3 &value, int axis, float component )
	{
		if( axis == 0 ) value.SetX( component );
		else if( axis == 1 ) value.SetY( component );
		else value.SetZ( component );
	}
}

bool ComputePlayerController(
	JPH::Vec3 &currentVelocity,
	JPH::Vec3Arg targetDelta,
	JPH::Vec3Arg maximumSpeed,
	float scaleDelta,
	float damping,
	JPH::Vec3 *outImpulse )
{
	if( !IsFinite( currentVelocity ) || !IsFinite( targetDelta ) ||
		!IsFinite( maximumSpeed ) || !std::isfinite( scaleDelta ) ||
		!std::isfinite( damping ) )
		return false;

	if( currentVelocity.LengthSq() < 1.0e-6f )
		currentVelocity = JPH::Vec3::sZero();

	const JPH::Vec3 dampingAcceleration = currentVelocity * -damping;
	const JPH::Vec3 targetAcceleration = targetDelta * scaleDelta;
	JPH::Vec3 acceleration = dampingAcceleration + targetAcceleration;

	for( int axis = 0; axis < 3; ++axis )
	{
		const float limit = std::max( GetComponent( maximumSpeed, axis ), 0.0f );
		const float component = std::clamp(
			GetComponent( acceleration, axis ), -limit, limit );
		SetComponent( acceleration, axis, component );
	}

	const JPH::Vec3 nextVelocity = currentVelocity + acceleration;
	if( !IsFinite( nextVelocity ) || !IsFinite( acceleration ) )
		return false;

	currentVelocity = nextVelocity;
	if( outImpulse )
		*outImpulse = acceleration;
	return true;
}
}
