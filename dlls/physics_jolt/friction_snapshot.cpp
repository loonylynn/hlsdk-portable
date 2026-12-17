#include "friction_snapshot.h"

#include <algorithm>
#include <cfloat>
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

	bool IsFinite( JPH::RVec3Arg value )
	{
		return std::isfinite( double( value.GetX() ) ) &&
			std::isfinite( double( value.GetY() ) ) &&
			std::isfinite( double( value.GetZ() ) );
	}
}

FrictionContact::FrictionContact()
	: bodyID(),
	  otherBodyID(),
	  contactPoint( JPH::RVec3::sZero() ),
	  surfaceNormal( JPH::Vec3::sZero() ),
	  normalForce( 0.0f ),
	  energyAbsorbed( 0.0f ),
	  frictionCoefficient( 0.0f ),
	  otherMass( FLT_MAX )
{
}

FrictionContact::FrictionContact(
	const JPH::BodyID &body,
	const JPH::BodyID &otherBody,
	JPH::RVec3Arg point,
	JPH::Vec3Arg normal,
	float force,
	float energy,
	float friction,
	float mass )
	: bodyID( body ),
	  otherBodyID( otherBody ),
	  contactPoint( point ),
	  surfaceNormal( normal ),
	  normalForce( force ),
	  energyAbsorbed( energy ),
	  frictionCoefficient( friction ),
	  otherMass( mass )
{
}

FrictionSnapshot::FrictionSnapshot()
	: m_index( static_cast<std::size_t>( -1 ) )
{
}

FrictionSnapshot::FrictionSnapshot( std::vector<FrictionContact> contacts )
	: m_contacts( std::move( contacts ) ),
	  m_index( static_cast<std::size_t>( -1 ) )
{
}

bool FrictionSnapshot::IsValid() const
{
	return m_index < m_contacts.size();
}

bool FrictionSnapshot::NextFrictionData()
{
	if( m_index < m_contacts.size() )
		++m_index;
	else if( m_index == static_cast<std::size_t>( -1 ) )
		m_index = 0;
	return IsValid();
}

JPH::BodyID FrictionSnapshot::GetOtherBodyID() const
{
	return IsValid() ? m_contacts[m_index].otherBodyID : JPH::BodyID();
}

bool FrictionSnapshot::GetContactPoint( JPH::RVec3 &point ) const
{
	if( !IsValid() )
		return false;
	point = m_contacts[m_index].contactPoint;
	return true;
}

bool FrictionSnapshot::GetSurfaceNormal( JPH::Vec3 &normal ) const
{
	if( !IsValid() )
		return false;
	normal = m_contacts[m_index].surfaceNormal;
	return true;
}

float FrictionSnapshot::GetNormalForce() const
{
	return IsValid() ? m_contacts[m_index].normalForce : 0.0f;
}

float FrictionSnapshot::GetEnergyAbsorbed() const
{
	return IsValid() ? m_contacts[m_index].energyAbsorbed : 0.0f;
}

float FrictionSnapshot::GetFrictionCoefficient() const
{
	return IsValid() ? m_contacts[m_index].frictionCoefficient : 0.0f;
}

float FrictionSnapshot::GetOtherMass() const
{
	return IsValid() ? m_contacts[m_index].otherMass : FLT_MAX;
}

FrictionSnapshotCache::FrictionSnapshotCache( std::size_t maximumContacts )
	: m_maximumContacts( std::max<std::size_t>( maximumContacts, 1 ) )
{
	m_pending.reserve( m_maximumContacts );
	m_published.reserve( m_maximumContacts );
}

void FrictionSnapshotCache::BeginStep()
{
	std::lock_guard<std::mutex> lock( m_mutex );
	m_pending.clear();
}

void FrictionSnapshotCache::Record(
	const JPH::BodyID &body,
	const JPH::BodyID &otherBody,
	JPH::RVec3Arg contactPoint,
	JPH::Vec3Arg surfaceNormal,
	float normalForce,
	float energyAbsorbed,
	float frictionCoefficient,
	float otherMass )
{
	if( body.IsInvalid() || otherBody.IsInvalid() ||
		!IsFinite( contactPoint ) || !IsFinite( surfaceNormal ) )
		return;

	const float normalLengthSquared = surfaceNormal.LengthSq();
	if( !std::isfinite( normalLengthSquared ) ||
		normalLengthSquared <= 1.0e-8f )
		return;

	if( !std::isfinite( normalForce ) || normalForce < 0.0f ||
		!std::isfinite( energyAbsorbed ) || energyAbsorbed < 0.0f ||
		!std::isfinite( frictionCoefficient ) || frictionCoefficient < 0.0f )
		return;

	float mass = otherMass;
	if( !std::isfinite( mass ) || mass <= 0.0f )
		mass = FLT_MAX;

	const JPH::Vec3 unitNormal =
		surfaceNormal / std::sqrt( normalLengthSquared );
	std::lock_guard<std::mutex> lock( m_mutex );
	if( m_pending.size() >= m_maximumContacts )
		return;

	m_pending.emplace_back(
		body, otherBody, contactPoint, unitNormal,
		normalForce, energyAbsorbed, frictionCoefficient, mass );
}

void FrictionSnapshotCache::PublishStep()
{
	std::lock_guard<std::mutex> lock( m_mutex );
	m_published.swap( m_pending );
	m_pending.clear();
}

FrictionSnapshot FrictionSnapshotCache::GetForBody(
	const JPH::BodyID &body ) const
{
	std::vector<FrictionContact> contacts;
	if( body.IsInvalid() )
		return FrictionSnapshot();

	std::lock_guard<std::mutex> lock( m_mutex );
	for( const FrictionContact &contact : m_published )
		if( contact.bodyID == body )
			contacts.push_back( contact );
	return FrictionSnapshot( std::move( contacts ) );
}

void FrictionSnapshotCache::InvalidateBody( const JPH::BodyID &body )
{
	if( body.IsInvalid() )
		return;

	std::lock_guard<std::mutex> lock( m_mutex );
	const auto referencesBody = [&body]( const FrictionContact &contact )
	{
		return contact.bodyID == body || contact.otherBodyID == body;
	};
	m_pending.erase(
		std::remove_if( m_pending.begin(), m_pending.end(), referencesBody ),
		m_pending.end() );
	m_published.erase(
		std::remove_if( m_published.begin(), m_published.end(), referencesBody ),
		m_published.end() );
}

void FrictionSnapshotCache::Clear()
{
	std::lock_guard<std::mutex> lock( m_mutex );
	m_pending.clear();
	m_published.clear();
}
}
