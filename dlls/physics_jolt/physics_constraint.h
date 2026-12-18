/*
 * Source-style constraint handle for the Xash Jolt backend.
 *
 * The handle owns the Jolt constraint reference while PhysicsEnvironment
 * controls its registration and destruction order relative to connected bodies.
 */

#pragma once

#include "module_api.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Constraints/Constraint.h>

namespace JoltPhysicsBackend
{
class PhysicsObject;
class PhysicsEnvironment;

class XASH_JPHYS_MODULE_EXPORT PhysicsConstraint
{
public:
	bool IsAlive() const;
	bool IsEnabled() const;
	bool Activate();
	bool Deactivate();

	PhysicsObject *GetFirstObject() const;
	PhysicsObject *GetSecondObject() const;
	JPH::Constraint *GetNativeConstraint() const;

private:
	friend class PhysicsEnvironment;

	PhysicsConstraint(
		PhysicsEnvironment *environment,
		PhysicsObject *firstObject,
		PhysicsObject *secondObject,
		JPH::Ref<JPH::Constraint> constraint );

	void MarkForDeletion();
	void MarkDestroyed();

	PhysicsEnvironment *m_environment;
	PhysicsObject *m_firstObject;
	PhysicsObject *m_secondObject;
	JPH::Ref<JPH::Constraint> m_constraint;
	bool m_alive;
	bool m_deleteQueued;
};
}
