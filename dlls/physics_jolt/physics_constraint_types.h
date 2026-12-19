/*
 * Jolt constraint configuration shared by the game DLL and physics module.
 * Points and axes are expressed in GoldSrc world units / world space.
 */
#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Math/Real.h>

#include <cfloat>
#include <cstdint>

namespace JoltPhysicsBackend
{
enum class ConstraintKind : uint8_t
{
	Fixed,
	Point,
	Hinge,
	Slider,
	Distance,
	Pulley,
	SixDOF
};

struct PhysicsConstraintSettings
{
	ConstraintKind kind = ConstraintKind::Fixed;

	JPH::RVec3 point1 = JPH::RVec3::sZero();
	JPH::RVec3 point2 = JPH::RVec3::sZero();
	JPH::RVec3 fixedPoint1 = JPH::RVec3::sZero();
	JPH::RVec3 fixedPoint2 = JPH::RVec3::sZero();

	JPH::Vec3 axisX1 = JPH::Vec3::sAxisX();
	JPH::Vec3 axisY1 = JPH::Vec3::sAxisY();
	JPH::Vec3 axisX2 = JPH::Vec3::sAxisX();
	JPH::Vec3 axisY2 = JPH::Vec3::sAxisY();

	JPH::Vec3 rotationMin = JPH::Vec3( -JPH_PI, -JPH_PI, -JPH_PI );
	JPH::Vec3 rotationMax = JPH::Vec3( JPH_PI, JPH_PI, JPH_PI );
	JPH::Vec3 rotationFriction = JPH::Vec3::sZero();

	float limitMin = -FLT_MAX;
	float limitMax = FLT_MAX;
	float minDistance = 0.0f;
	float maxDistance = -1.0f;
	float friction = 0.0f;
	float ratio = 1.0f;

	uint8_t velocitySteps = 0;
	uint8_t positionSteps = 0;

	bool autoDetectPoint = true;
	bool useLimits = false;
	bool rigid = false;
	bool freeTranslation = false;
	bool enabled = true;
	bool disableCollision = false;

	float breakForce = 0.0f;
	float breakTorque = 0.0f;
};
}
