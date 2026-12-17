#include "player_support.h"

#include <Jolt/Math/Quat.h>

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
}

PlayerSupportAnchor::PlayerSupportAnchor()
	: m_bodyID(),
	  m_entityIndex( -1 ),
	  m_serialNumber( 0 ),
	  m_localPosition( JPH::Vec3::sZero() ),
	  m_valid( false )
{
}

void PlayerSupportAnchor::Reset()
{
	m_bodyID = JPH::BodyID();
	m_entityIndex = -1;
	m_serialNumber = 0;
	m_localPosition = JPH::Vec3::sZero();
	m_valid = false;
}

bool PlayerSupportAnchor::IsValid() const
{
	return m_valid;
}

bool PlayerSupportAnchor::Matches(
	const JPH::BodyID &bodyID,
	int entityIndex,
	int serialNumber ) const
{
	return m_valid &&
		m_bodyID == bodyID &&
		m_entityIndex == entityIndex &&
		m_serialNumber == serialNumber;
}

bool PlayerSupportAnchor::Capture(
	const JPH::BodyID &bodyID,
	int entityIndex,
	int serialNumber,
	JPH::Vec3Arg worldPosition,
	JPH::Vec3Arg bodyPosition,
	const JPH::Quat &bodyRotation )
{
	if( bodyID.IsInvalid() || entityIndex <= 0 ||
		!IsFinite( worldPosition ) || !IsFinite( bodyPosition ) )
	{
		Reset();
		return false;
	}

	const JPH::Vec3 localPosition =
		bodyRotation.Conjugated() * ( worldPosition - bodyPosition );
	if( !IsFinite( localPosition ) )
	{
		Reset();
		return false;
	}

	m_bodyID = bodyID;
	m_entityIndex = entityIndex;
	m_serialNumber = serialNumber;
	m_localPosition = localPosition;
	m_valid = true;
	return true;
}

JPH::Vec3 PlayerSupportAnchor::GetLocalPosition() const
{
	return m_valid ? m_localPosition : JPH::Vec3::sZero();
}

JPH::Vec3 PlayerSupportAnchor::GetWorldPosition(
	JPH::Vec3Arg bodyPosition,
	const JPH::Quat &bodyRotation ) const
{
	return m_valid
		? bodyPosition + bodyRotation * m_localPosition
		: bodyPosition;
}

bool IsRideablePlayerSupport( float supportMass, float playerMass )
{
	return std::isfinite( supportMass ) &&
		std::isfinite( playerMass ) &&
		playerMass > 0.0f &&
		supportMass > playerMass * 2.0f;
}
}
