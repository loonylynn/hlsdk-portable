#include "physics_environment.h"
#include "physics_constraint.h"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/PulleyConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>

#include <algorithm>
#include <cmath>

#include <new>

namespace JoltPhysicsBackend
{
PhysicsEnvironment::PhysicsEnvironment( JPH::PhysicsSystem &system )
	: m_system( &system ),
	  m_nextCollisionGroupID( 0x80000000u ),
	  m_inSimulation( false )
{
}

PhysicsEnvironment::~PhysicsEnvironment()
{
	DestroyAll();
}

PhysicsObject *PhysicsEnvironment::RegisterObject(
	const JPH::BodyID &bodyID,
	JPH::Ref<JPH::Shape> collisionShape,
	int entityIndex,
	int entitySerial,
	float mass,
	bool motionEnabled )
{
	if( m_inSimulation || !m_system || bodyID.IsInvalid() || entityIndex <= 0 ||
		!collisionShape.GetPtr() )
		return nullptr;

	JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();
	if( !bodyInterface.IsAdded( bodyID ) || FindObject( bodyID ) )
		return nullptr;

	const JPH::ObjectLayer collisionLayer = bodyInterface.GetObjectLayer( bodyID );
	const JPH::EMotionType motionType = bodyInterface.GetMotionType( bodyID );
	const float gravityFactor = bodyInterface.GetGravityFactor( bodyID );
	std::unique_ptr<PhysicsObject> object(
		new( std::nothrow ) PhysicsObject(
			this, bodyID, collisionShape, entityIndex, entitySerial, mass, motionEnabled,
			collisionLayer, motionType, gravityFactor ) );
	if( !object )
		return nullptr;

	PhysicsObject *result = object.get();
	m_objects.push_back( std::move( object ) );
	return result;
}

PhysicsObject *PhysicsEnvironment::FindObject( const JPH::BodyID &bodyID ) const
{
	if( bodyID.IsInvalid() )
		return nullptr;

	for( const std::unique_ptr<PhysicsObject> &object : m_objects )
		if( object && object->IsAlive() && object->GetBodyID() == bodyID )
			return object.get();
	return nullptr;
}

PhysicsObject *PhysicsEnvironment::FindObjectByEntity(
	int entityIndex, int entitySerial ) const
{
	if( entityIndex <= 0 )
		return nullptr;

	for( const std::unique_ptr<PhysicsObject> &object : m_objects )
		if( object && object->IsAlive() &&
			object->GetEntityIndex() == entityIndex &&
			object->GetEntitySerial() == entitySerial )
			return object.get();
	return nullptr;
}

void PhysicsEnvironment::BeginContactStep()
{
	m_frictionSnapshots.BeginStep();
}

void PhysicsEnvironment::PublishContactStep()
{
	m_frictionSnapshots.PublishStep();
}

void PhysicsEnvironment::RecordFrictionContact(
	const JPH::BodyID &body,
	const JPH::BodyID &otherBody,
	JPH::RVec3Arg contactPoint,
	JPH::Vec3Arg surfaceNormal,
	float normalForce,
	float energyAbsorbed,
	float frictionCoefficient,
	float otherMass )
{
	m_frictionSnapshots.Record(
		body, otherBody, contactPoint, surfaceNormal,
		normalForce, energyAbsorbed, frictionCoefficient, otherMass );
}

FrictionSnapshot PhysicsEnvironment::GetFrictionSnapshot(
	const JPH::BodyID &body ) const
{
	return m_frictionSnapshots.GetForBody( body );
}

void PhysicsEnvironment::InvalidateFrictionContacts( const JPH::BodyID &body )
{
	m_frictionSnapshots.InvalidateBody( body );
}

FrictionSnapshotCache &PhysicsEnvironment::GetFrictionSnapshotCache()
{
	return m_frictionSnapshots;
}

bool PhysicsEnvironment::OwnsObject( const PhysicsObject *object ) const
{
	if( !object )
		return false;
	for( const std::unique_ptr<PhysicsObject> &entry : m_objects )
		if( entry.get() == object )
			return true;
	return false;
}

bool PhysicsEnvironment::OwnsConstraint(
	const PhysicsConstraint *constraint ) const
{
	if( !constraint )
		return false;
	for( const std::unique_ptr<PhysicsConstraint> &entry : m_constraints )
		if( entry.get() == constraint )
			return true;
	return false;
}

bool PhysicsEnvironment::IsConstraintRegistered(
	const PhysicsConstraint *constraint ) const
{
	// Compare opaque addresses only. The caller may be holding a stale handle,
	// so this function must not dereference it.
	return OwnsConstraint( constraint );
}

PhysicsConstraint *PhysicsEnvironment::CreateFixedConstraint(
	PhysicsObject *firstObject,
	PhysicsObject *secondObject,
	bool autoDetectPoint )
{
	if( !secondObject || !secondObject->IsAlive() ||
		( firstObject && !firstObject->IsAlive() ) )
		return nullptr;

	PhysicsConstraintSettings settings;
	settings.kind = ConstraintKind::Fixed;
	settings.autoDetectPoint = autoDetectPoint;
	return CreateConstraint(
		firstObject ? firstObject->GetBodyID() : JPH::BodyID(),
		secondObject->GetBodyID(), firstObject, secondObject, settings );
}

PhysicsConstraint *PhysicsEnvironment::CreateConstraint(
	const JPH::BodyID &firstBodyID,
	const JPH::BodyID &secondBodyID,
	PhysicsObject *firstObject,
	PhysicsObject *secondObject,
	const PhysicsConstraintSettings &constraintSettings )
{
	// An invalid first BodyID means Jolt's immutable world body. All other
	// bodies must already be in the physics system and may belong either to
	// the prop registry or to an articulated Jolt ragdoll.
	if( m_inSimulation || !m_system || secondBodyID.IsInvalid() ||
		( !firstBodyID.IsInvalid() && firstBodyID == secondBodyID ) )
		return nullptr;

	if( firstObject && ( !OwnsObject( firstObject ) ||
		!firstObject->IsAlive() || firstObject->GetBodyID() != firstBodyID ) )
		return nullptr;
	if( secondObject && ( !OwnsObject( secondObject ) ||
		!secondObject->IsAlive() || secondObject->GetBodyID() != secondBodyID ) )
		return nullptr;

	JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();
	if( !bodyInterface.IsAdded( secondBodyID ) ||
		( !firstBodyID.IsInvalid() && !bodyInterface.IsAdded( firstBodyID ) ) )
		return nullptr;

	const JPH::BodyLockInterfaceNoLock &lockInterface =
		m_system->GetBodyLockInterfaceNoLock();
	JPH::BodyLockWrite secondLock( lockInterface, secondBodyID );
	if( !secondLock.Succeeded() || secondLock.GetBody().IsStatic() )
		return nullptr;

	JPH::Ref<JPH::Constraint> nativeConstraint;
	if( firstBodyID.IsInvalid() )
	{
		switch( constraintSettings.kind )
		{
		case ConstraintKind::Fixed:
		{
			JPH::FixedConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mAutoDetectPoint = constraintSettings.autoDetectPoint;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( JPH::Body::sFixedToWorld, secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Point:
		{
			JPH::PointConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( JPH::Body::sFixedToWorld, secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Hinge:
		{
			JPH::HingeConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mHingeAxis1 = constraintSettings.axisX1;
			settings.mHingeAxis2 = constraintSettings.axisX2;
			settings.mNormalAxis1 = constraintSettings.axisY1;
			settings.mNormalAxis2 = constraintSettings.axisY2;
			settings.mLimitsMin = constraintSettings.limitMin;
			settings.mLimitsMax = constraintSettings.limitMax;
			settings.mMaxFrictionTorque = constraintSettings.friction;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( JPH::Body::sFixedToWorld, secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Slider:
		{
			JPH::SliderConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mAutoDetectPoint = constraintSettings.autoDetectPoint;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mSliderAxis1 = constraintSettings.axisX1;
			settings.mSliderAxis2 = constraintSettings.axisX2;
			settings.mNormalAxis1 = constraintSettings.axisY1;
			settings.mNormalAxis2 = constraintSettings.axisY2;
			settings.mLimitsMin = constraintSettings.limitMin;
			settings.mLimitsMax = constraintSettings.limitMax;
			settings.mMaxFrictionForce = constraintSettings.friction;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( JPH::Body::sFixedToWorld, secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Distance:
		{
			JPH::DistanceConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mMinDistance = constraintSettings.minDistance;
			settings.mMaxDistance = constraintSettings.maxDistance;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( JPH::Body::sFixedToWorld, secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Pulley:
		{
			JPH::PulleyConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mBodyPoint1 = constraintSettings.point1;
			settings.mFixedPoint1 = constraintSettings.fixedPoint1;
			settings.mBodyPoint2 = constraintSettings.point2;
			settings.mFixedPoint2 = constraintSettings.fixedPoint2;
			settings.mRatio = constraintSettings.ratio;
			settings.mMinLength = constraintSettings.minDistance;
			settings.mMaxLength = constraintSettings.maxDistance;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( JPH::Body::sFixedToWorld, secondLock.GetBody() );
			break;
		}
		case ConstraintKind::SixDOF:
		{
			JPH::SixDOFConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPosition1 = constraintSettings.point1;
			settings.mPosition2 = constraintSettings.point2;
			settings.mAxisX1 = constraintSettings.axisX1;
			settings.mAxisY1 = constraintSettings.axisY1;
			settings.mAxisX2 = constraintSettings.axisX2;
			settings.mAxisY2 = constraintSettings.axisY2;
			if( constraintSettings.freeTranslation )
			{
				settings.MakeFreeAxis( JPH::SixDOFConstraintSettings::TranslationX );
				settings.MakeFreeAxis( JPH::SixDOFConstraintSettings::TranslationY );
				settings.MakeFreeAxis( JPH::SixDOFConstraintSettings::TranslationZ );
			}
			else
			{
				settings.MakeFixedAxis( JPH::SixDOFConstraintSettings::TranslationX );
				settings.MakeFixedAxis( JPH::SixDOFConstraintSettings::TranslationY );
				settings.MakeFixedAxis( JPH::SixDOFConstraintSettings::TranslationZ );
			}
			settings.SetLimitedAxis( JPH::SixDOFConstraintSettings::RotationX, constraintSettings.rotationMin.GetX(), constraintSettings.rotationMax.GetX() );
			settings.SetLimitedAxis( JPH::SixDOFConstraintSettings::RotationY, constraintSettings.rotationMin.GetY(), constraintSettings.rotationMax.GetY() );
			settings.SetLimitedAxis( JPH::SixDOFConstraintSettings::RotationZ, constraintSettings.rotationMin.GetZ(), constraintSettings.rotationMax.GetZ() );
			settings.mSwingType = JPH::ESwingType::Pyramid;
			settings.mMaxFriction[JPH::SixDOFConstraintSettings::RotationX] = constraintSettings.rotationFriction.GetX();
			settings.mMaxFriction[JPH::SixDOFConstraintSettings::RotationY] = constraintSettings.rotationFriction.GetY();
			settings.mMaxFriction[JPH::SixDOFConstraintSettings::RotationZ] = constraintSettings.rotationFriction.GetZ();
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( JPH::Body::sFixedToWorld, secondLock.GetBody() );
			break;
		}
		}
	}
	else
	{
		JPH::BodyLockWrite firstLock( lockInterface, firstBodyID );
		if( !firstLock.Succeeded() ||
			( firstLock.GetBody().IsStatic() && secondLock.GetBody().IsStatic() ) )
			return nullptr;

		switch( constraintSettings.kind )
		{
		case ConstraintKind::Fixed:
		{
			JPH::FixedConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mAutoDetectPoint = constraintSettings.autoDetectPoint;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( firstLock.GetBody(), secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Point:
		{
			JPH::PointConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( firstLock.GetBody(), secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Hinge:
		{
			JPH::HingeConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mHingeAxis1 = constraintSettings.axisX1;
			settings.mHingeAxis2 = constraintSettings.axisX2;
			settings.mNormalAxis1 = constraintSettings.axisY1;
			settings.mNormalAxis2 = constraintSettings.axisY2;
			settings.mLimitsMin = constraintSettings.limitMin;
			settings.mLimitsMax = constraintSettings.limitMax;
			settings.mMaxFrictionTorque = constraintSettings.friction;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( firstLock.GetBody(), secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Slider:
		{
			JPH::SliderConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mAutoDetectPoint = constraintSettings.autoDetectPoint;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mSliderAxis1 = constraintSettings.axisX1;
			settings.mSliderAxis2 = constraintSettings.axisX2;
			settings.mNormalAxis1 = constraintSettings.axisY1;
			settings.mNormalAxis2 = constraintSettings.axisY2;
			settings.mLimitsMin = constraintSettings.limitMin;
			settings.mLimitsMax = constraintSettings.limitMax;
			settings.mMaxFrictionForce = constraintSettings.friction;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( firstLock.GetBody(), secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Distance:
		{
			JPH::DistanceConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPoint1 = constraintSettings.point1;
			settings.mPoint2 = constraintSettings.point2;
			settings.mMinDistance = constraintSettings.minDistance;
			settings.mMaxDistance = constraintSettings.maxDistance;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( firstLock.GetBody(), secondLock.GetBody() );
			break;
		}
		case ConstraintKind::Pulley:
		{
			JPH::PulleyConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mBodyPoint1 = constraintSettings.point1;
			settings.mFixedPoint1 = constraintSettings.fixedPoint1;
			settings.mBodyPoint2 = constraintSettings.point2;
			settings.mFixedPoint2 = constraintSettings.fixedPoint2;
			settings.mRatio = constraintSettings.ratio;
			settings.mMinLength = constraintSettings.minDistance;
			settings.mMaxLength = constraintSettings.maxDistance;
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( firstLock.GetBody(), secondLock.GetBody() );
			break;
		}
		case ConstraintKind::SixDOF:
		{
			JPH::SixDOFConstraintSettings settings;
			settings.mSpace = JPH::EConstraintSpace::WorldSpace;
			settings.mPosition1 = constraintSettings.point1;
			settings.mPosition2 = constraintSettings.point2;
			settings.mAxisX1 = constraintSettings.axisX1;
			settings.mAxisY1 = constraintSettings.axisY1;
			settings.mAxisX2 = constraintSettings.axisX2;
			settings.mAxisY2 = constraintSettings.axisY2;
			if( constraintSettings.freeTranslation )
			{
				settings.MakeFreeAxis( JPH::SixDOFConstraintSettings::TranslationX );
				settings.MakeFreeAxis( JPH::SixDOFConstraintSettings::TranslationY );
				settings.MakeFreeAxis( JPH::SixDOFConstraintSettings::TranslationZ );
			}
			else
			{
				settings.MakeFixedAxis( JPH::SixDOFConstraintSettings::TranslationX );
				settings.MakeFixedAxis( JPH::SixDOFConstraintSettings::TranslationY );
				settings.MakeFixedAxis( JPH::SixDOFConstraintSettings::TranslationZ );
			}
			settings.SetLimitedAxis( JPH::SixDOFConstraintSettings::RotationX, constraintSettings.rotationMin.GetX(), constraintSettings.rotationMax.GetX() );
			settings.SetLimitedAxis( JPH::SixDOFConstraintSettings::RotationY, constraintSettings.rotationMin.GetY(), constraintSettings.rotationMax.GetY() );
			settings.SetLimitedAxis( JPH::SixDOFConstraintSettings::RotationZ, constraintSettings.rotationMin.GetZ(), constraintSettings.rotationMax.GetZ() );
			settings.mEnabled = constraintSettings.enabled;
			settings.mNumVelocityStepsOverride = constraintSettings.velocitySteps;
			settings.mNumPositionStepsOverride = constraintSettings.positionSteps;
			nativeConstraint = settings.Create( firstLock.GetBody(), secondLock.GetBody() );
			break;
		}
		}
	}

	if( !nativeConstraint.GetPtr() )
		return nullptr;

	std::unique_ptr<PhysicsConstraint> constraint(
		new( std::nothrow ) PhysicsConstraint(
			this, firstObject, secondObject, firstBodyID, secondBodyID,
			constraintSettings, nativeConstraint ) );
	if( !constraint )
		return nullptr;

	PhysicsConstraint *result = constraint.get();
	m_constraints.push_back( std::move( constraint ) );
	m_system->AddConstraint( nativeConstraint.GetPtr() );
	WakeConstraintBodies( result );
	RebuildDisabledCollisionGroups();
	return result;
}

void PhysicsEnvironment::WakeConstraintBodies( PhysicsConstraint *constraint )
{
	if( m_inSimulation || !m_system || !constraint ||
		!OwnsConstraint( constraint ) || !constraint->IsAlive() )
		return;

	JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();
	const JPH::BodyID &firstBodyID = constraint->GetFirstBodyID();
	const JPH::BodyID &secondBodyID = constraint->GetSecondBodyID();
	if( !firstBodyID.IsInvalid() && bodyInterface.IsAdded( firstBodyID ) )
		bodyInterface.ActivateBody( firstBodyID );
	if( !secondBodyID.IsInvalid() && bodyInterface.IsAdded( secondBodyID ) )
		bodyInterface.ActivateBody( secondBodyID );
}

bool PhysicsEnvironment::DestroyConstraint( PhysicsConstraint *constraint )
{
	if( !OwnsConstraint( constraint ) || !constraint->IsAlive() )
		return false;

	constraint->MarkForDeletion();
	if( m_inSimulation )
	{
		m_constraintDeleteQueue.push_back( constraint );
		return true;
	}

	DestroyConstraintImmediately( constraint );
	return true;
}

void PhysicsEnvironment::DestroyConstraintImmediately(
	PhysicsConstraint *constraint )
{
	if( !OwnsConstraint( constraint ) )
		return;

	JPH::Constraint *nativeConstraint = constraint->GetNativeConstraint();
	if( m_system && nativeConstraint )
		m_system->RemoveConstraint( nativeConstraint );

	constraint->MarkDestroyed();
	for( std::size_t i = 0; i < m_constraints.size(); ++i )
	{
		if( m_constraints[i].get() == constraint )
		{
			m_constraints.erase( m_constraints.begin() + i );
			break;
		}
	}
	RebuildDisabledCollisionGroups();
}

std::size_t PhysicsEnvironment::GetConstraintCount() const
{
	return m_constraints.size();
}

PhysicsConstraint *PhysicsEnvironment::GetConstraint( std::size_t index ) const
{
	return index < m_constraints.size() ? m_constraints[index].get() : nullptr;
}

void PhysicsEnvironment::DestroyConstraintsForObject( PhysicsObject *object )
{
	if( object )
		DestroyConstraintsForBody( object->GetBodyID() );
}

void PhysicsEnvironment::DestroyConstraintsForBody( const JPH::BodyID &bodyID )
{
	if( bodyID.IsInvalid() )
		return;

	for( std::size_t i = m_constraints.size(); i > 0; --i )
	{
		PhysicsConstraint *constraint = m_constraints[i - 1].get();
		if( constraint &&
			( constraint->GetFirstBodyID() == bodyID ||
			  constraint->GetSecondBodyID() == bodyID ) )
			DestroyConstraint( constraint );
	}
}

bool PhysicsEnvironment::DestroyObject( PhysicsObject *object )
{
	if( !OwnsObject( object ) || !object->IsAlive() )
		return false;

	// Constraints must leave the Jolt solver before either connected body
	// can be removed. The queues are flushed in that same dependency order.
	DestroyConstraintsForObject( object );
	object->MarkForDeletion();
	if( m_inSimulation )
	{
		m_deleteQueue.push_back( object );
		return true;
	}

	DestroyImmediately( object );
	return true;
}

void PhysicsEnvironment::DestroyImmediately( PhysicsObject *object )
{
	if( !OwnsObject( object ) )
		return;

	DestroyConstraintsForObject( object );
	const JPH::BodyID bodyID = object->GetBodyID();
	m_frictionSnapshots.InvalidateBody( bodyID );
	if( m_system && !bodyID.IsInvalid() )
	{
		JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();
		if( bodyInterface.IsAdded( bodyID ) )
			bodyInterface.RemoveBody( bodyID );
		bodyInterface.DestroyBody( bodyID );
	}

	object->MarkDestroyed();
	for( std::size_t i = 0; i < m_objects.size(); ++i )
	{
		if( m_objects[i].get() == object )
		{
			m_objects.erase( m_objects.begin() + i );
			break;
		}
	}
}

void PhysicsEnvironment::FlushDeleteQueue()
{
	if( m_inSimulation )
		return;

	for( std::size_t i = 0; i < m_constraintDeleteQueue.size(); ++i )
		DestroyConstraintImmediately( m_constraintDeleteQueue[i] );
	m_constraintDeleteQueue.clear();

	for( std::size_t i = 0; i < m_deleteQueue.size(); ++i )
		DestroyImmediately( m_deleteQueue[i] );
	m_deleteQueue.clear();
}

void PhysicsEnvironment::DestroyAll()
{
	m_inSimulation = false;
	m_frictionSnapshots.Clear();
	m_constraintDeleteQueue.clear();
	m_deleteQueue.clear();
	RebuildDisabledCollisionGroups();

	while( !m_constraints.empty() )
		DestroyConstraintImmediately( m_constraints.back().get() );

	while( !m_objects.empty() )
		DestroyImmediately( m_objects.back().get() );
}

void PhysicsEnvironment::RebuildDisabledCollisionGroups()
{
	if( m_inSimulation || !m_system )
		return;

	JPH::BodyInterface &bodyInterface = m_system->GetBodyInterface();

	// Restore the original collision groups before constructing the new
	// connected components. Bodies already using a non-default group are left
	// alone: replacing an articulated ragdoll's authored group filter would
	// silently change its internal collision policy.
	for( std::size_t i = 0; i < m_collisionGroupBackups.size(); ++i )
	{
		const CollisionGroupBackup &backup = m_collisionGroupBackups[i];
		if( bodyInterface.IsAdded( backup.bodyID ) )
			bodyInterface.SetCollisionGroup( backup.bodyID, backup.group );
	}
	m_collisionGroupBackups.clear();
	m_collisionFilters.clear();

	struct Pair
	{
		JPH::BodyID first;
		JPH::BodyID second;
	};
	std::vector<Pair> pairs;
	std::vector<JPH::BodyID> bodies;

	for( std::size_t i = 0; i < m_constraints.size(); ++i )
	{
		PhysicsConstraint *constraint = m_constraints[i].get();
		if( !constraint || !constraint->DisablesCollision() )
			continue;

		const JPH::BodyID first = constraint->GetFirstBodyID();
		const JPH::BodyID second = constraint->GetSecondBodyID();
		if( first.IsInvalid() || second.IsInvalid() ||
			!bodyInterface.IsAdded( first ) || !bodyInterface.IsAdded( second ) )
			continue;

		// Collision-group replacement is safe for the default group used by
		// dynamic props. Preserve existing ragdoll and custom group filters.
		if( bodyInterface.GetCollisionGroup( first ).GetGroupID() !=
				JPH::CollisionGroup::cInvalidGroup ||
			bodyInterface.GetCollisionGroup( second ).GetGroupID() !=
				JPH::CollisionGroup::cInvalidGroup )
			continue;

		pairs.push_back( Pair{ first, second } );
		if( std::find( bodies.begin(), bodies.end(), first ) == bodies.end() )
			bodies.push_back( first );
		if( std::find( bodies.begin(), bodies.end(), second ) == bodies.end() )
			bodies.push_back( second );
	}

	if( pairs.empty() )
		return;

	std::vector<int> parent( bodies.size() );
	for( std::size_t i = 0; i < parent.size(); ++i )
		parent[i] = static_cast<int>( i );

	auto findRoot = [&parent]( int index )
	{
		while( parent[index] != index )
		{
			parent[index] = parent[parent[index]];
			index = parent[index];
		}
		return index;
	};

	for( std::size_t i = 0; i < pairs.size(); ++i )
	{
		const int first = static_cast<int>(
			std::find( bodies.begin(), bodies.end(), pairs[i].first ) - bodies.begin() );
		const int second = static_cast<int>(
			std::find( bodies.begin(), bodies.end(), pairs[i].second ) - bodies.begin() );
		const int firstRoot = findRoot( first );
		const int secondRoot = findRoot( second );
		if( firstRoot != secondRoot )
			parent[secondRoot] = firstRoot;
	}

	std::vector<int> roots;
	for( std::size_t i = 0; i < bodies.size(); ++i )
	{
		const int root = findRoot( static_cast<int>( i ) );
		if( std::find( roots.begin(), roots.end(), root ) == roots.end() )
			roots.push_back( root );
	}

	for( std::size_t component = 0; component < roots.size(); ++component )
	{
		std::vector<int> members;
		for( std::size_t i = 0; i < bodies.size(); ++i )
			if( findRoot( static_cast<int>( i ) ) == roots[component] )
				members.push_back( static_cast<int>( i ) );
		if( members.size() < 2 )
			continue;

		JPH::Ref<JPH::GroupFilterTable> filter =
			new JPH::GroupFilterTable( static_cast<JPH::uint>( members.size() ) );
		for( std::size_t pairIndex = 0; pairIndex < pairs.size(); ++pairIndex )
		{
			const int firstGlobal = static_cast<int>(
				std::find( bodies.begin(), bodies.end(), pairs[pairIndex].first ) - bodies.begin() );
			const int secondGlobal = static_cast<int>(
				std::find( bodies.begin(), bodies.end(), pairs[pairIndex].second ) - bodies.begin() );
			if( findRoot( firstGlobal ) != roots[component] ||
				findRoot( secondGlobal ) != roots[component] )
				continue;
			const int firstLocal = static_cast<int>(
				std::find( members.begin(), members.end(), firstGlobal ) - members.begin() );
			const int secondLocal = static_cast<int>(
				std::find( members.begin(), members.end(), secondGlobal ) - members.begin() );
			filter->DisableCollision(
				static_cast<JPH::uint>( firstLocal ),
				static_cast<JPH::uint>( secondLocal ) );
		}

		JPH::CollisionGroup::GroupID groupID = m_nextCollisionGroupID++;
		if( groupID == JPH::CollisionGroup::cInvalidGroup )
			groupID = m_nextCollisionGroupID++;

		for( std::size_t local = 0; local < members.size(); ++local )
		{
			const JPH::BodyID bodyID = bodies[members[local]];
			CollisionGroupBackup backup;
			backup.bodyID = bodyID;
			backup.group = bodyInterface.GetCollisionGroup( bodyID );
			m_collisionGroupBackups.push_back( backup );
			bodyInterface.SetCollisionGroup(
				bodyID,
				JPH::CollisionGroup( filter.GetPtr(), groupID,
					static_cast<JPH::uint>( local ) ) );
		}
		m_collisionFilters.push_back( filter );
	}
}

void PhysicsEnvironment::BeginSimulation()
{
	// Start a fresh immutable friction-snapshot batch for this exact solver
	// substep. Contact callbacks append to the pending batch during Update().
	BeginContactStep();
	m_inSimulation = true;
}

void PhysicsEnvironment::EndSimulation( float deltaTime )
{
	m_inSimulation = false;

	// Break thresholds are evaluated only after the solver has completed a
	// full substep, when Jolt's accumulated constraint impulses are final.
	for( std::size_t i = 0; i < m_constraints.size(); ++i )
		if( m_constraints[i] )
			m_constraints[i]->CheckBreak( deltaTime );

	// Publish before deferred body deletions; destruction invalidates snapshots
	// that reference removed bodies.
	PublishContactStep();
	FlushDeleteQueue();
}

bool PhysicsEnvironment::IsInSimulation() const
{
	return m_inSimulation;
}

std::size_t PhysicsEnvironment::GetObjectCount() const
{
	return m_objects.size();
}

PhysicsObject *PhysicsEnvironment::GetObject( std::size_t index ) const
{
	return index < m_objects.size() ? m_objects[index].get() : nullptr;
}
}
