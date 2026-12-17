#include "contact_snapshot.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace JoltPhysicsBackend
{
ContactSnapshot::ContactSnapshot()
	: bodyID(),
	  otherBodyID(),
	  normal( JPH::Vec3::sZero() ),
	  otherMass( FLT_MAX )
{
}

ContactSnapshot::ContactSnapshot(
	const JPH::BodyID &body,
	const JPH::BodyID &otherBody,
	JPH::Vec3Arg contactNormal,
	float mass )
	: bodyID( body ),
	  otherBodyID( otherBody ),
	  normal( contactNormal ),
	  otherMass( mass )
{
}

ContactSnapshotCache::ContactSnapshotCache( std::size_t maximumContacts )
	: m_maximumContacts( std::max<std::size_t>( maximumContacts, 1 ) )
{
	m_pending.reserve( m_maximumContacts );
	m_published.reserve( m_maximumContacts );
}

void ContactSnapshotCache::BeginStep()
{
	std::lock_guard<std::mutex> lock( m_mutex );
	m_pending.clear();
}

void ContactSnapshotCache::Record(
	const JPH::BodyID &body,
	const JPH::BodyID &otherBody,
	JPH::Vec3Arg normal,
	float otherMass )
{
	if( body.IsInvalid() || otherBody.IsInvalid() )
		return;

	const float normalLengthSquared = normal.LengthSq();
	if( !std::isfinite( normalLengthSquared ) ||
		normalLengthSquared <= 1.0e-8f )
		return;

	float mass = otherMass;
	if( !std::isfinite( mass ) || mass <= 0.0f )
		mass = FLT_MAX;

	const JPH::Vec3 unitNormal = normal / std::sqrt( normalLengthSquared );
	std::lock_guard<std::mutex> lock( m_mutex );
	if( m_pending.size() >= m_maximumContacts )
		return;

	m_pending.emplace_back( body, otherBody, unitNormal, mass );
}

void ContactSnapshotCache::PublishStep()
{
	std::lock_guard<std::mutex> lock( m_mutex );
	m_published.swap( m_pending );
	m_pending.clear();
}

std::vector<ContactSnapshot> ContactSnapshotCache::GetForBody(
	const JPH::BodyID &body ) const
{
	std::vector<ContactSnapshot> result;
	std::lock_guard<std::mutex> lock( m_mutex );
	for( const ContactSnapshot &contact : m_published )
	{
		if( contact.bodyID == body )
			result.push_back( contact );
	}
	return result;
}

void ContactSnapshotCache::Clear()
{
	std::lock_guard<std::mutex> lock( m_mutex );
	m_pending.clear();
	m_published.clear();
}
}
