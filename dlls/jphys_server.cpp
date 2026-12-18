/*
 * File-authored NPC ragdolls using Jolt as the rigid-body backend.
 * Each model supplies a sibling .jrag definition; this file contains only
 * the generic loader, validation, Jolt construction and runtime simulation.
 * GoldSrc owns living NPCs; Jolt owns a corpse only after successful handoff.
 */

#include "extdll.h"
#include "util.h"
#include "eiface.h"
#include "enginecallback.h"
#include "xash_physint.h"
#include "xash_jphys.h"
#include "xash_jphys_builder.h"
#include "physics_jolt/shadow_controller.h"
#include "physics_jolt/contact_snapshot.h"
#include "physics_jolt/friction_snapshot.h"
#include "physics_jolt/player_controller.h"
#include "physics_jolt/player_support.h"
#include "physics_jolt/physics_environment.h"
#include "physics_jolt/physics_constraint.h"
#include "physics_jolt/module_api.h"
#include "studio.h"
#include "cbase.h"
#include "monsters.h"
#include "basemonster.h"
#include "pm_defs.h"


#include <Jolt/Jolt.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/PhysicsMaterial.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Geometry/AABox.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/SkeletonMapper.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <cfloat>
#include <iomanip>
#include <mutex>
#include <memory>
#include <sstream>
#include <string>
#include <cstdint>
#include <utility>
#include <vector>

extern enginefuncs_t g_engfuncs;
extern globalvars_t *gpGlobals;

namespace
{
	using namespace JPH;

	static constexpr ObjectLayer RAGDOLL_OBJECT_LAYER = 0;
	static constexpr ObjectLayer WORLD_STATIC_OBJECT_LAYER = 1;
	// Shared by moving BSP brushes and the living-actor hull proxies.
	static constexpr ObjectLayer BRUSH_KINEMATIC_OBJECT_LAYER = 2;
	static constexpr ObjectLayer PUSHABLE_KINEMATIC_OBJECT_LAYER = 3;
	static constexpr ObjectLayer MOVABLE_KINEMATIC_OBJECT_LAYER = 4;
	// Dynamic props are owned by Jolt, unlike GoldSrc-driven kinematic proxies.
	static constexpr ObjectLayer DYNAMIC_PROP_OBJECT_LAYER = 5;
	// Held props use a separate layer so they can ignore the player shadow
	// body without disabling collisions against world geometry or other props.
	static constexpr ObjectLayer HELD_DYNAMIC_PROP_OBJECT_LAYER = 8;
	// GoldSrc players are mirrored by dynamic, rotation-locked Jolt shadow bodies.
	static constexpr ObjectLayer PLAYER_CONTROLLER_OBJECT_LAYER = 6;
	// Source CBasePlayer::IsRideablePhysics uses a strict 2x player-mass threshold.
	static constexpr float NPC_PHYSICS_PLAYER_CONTROLLER_MASS = 85.0f;
	static constexpr uint32_t RAGDOLL_MAX_BODIES = 4096;
	static constexpr uint32_t RAGDOLL_MAX_BODY_PAIRS = 8192;
	static constexpr uint32_t RAGDOLL_MAX_CONTACT_CONSTRAINTS = 8192;
	// The bridge keeps geometry, gravity and velocities in GoldSrc map units
	// (1 unit = 1 inch). Jolt's absolute PhysicsSettings defaults are in meters,
	// so convert those distances/speeds instead of using SI-sized tolerances
	// against inch-scaled world geometry.
	static constexpr float RAGDOLL_SOURCE_UNITS_PER_METER = 39.3700787f;
	static constexpr float RAGDOLL_FIXED_STEP = 1.0f / 120.0f;
	static constexpr int RAGDOLL_MAX_STEPS_PER_FRAME = 16;
	// Require a joint to remain separated and blocked for several frames
	// before invoking Source-style articulated separation recovery.
	static constexpr float RAGDOLL_SEPARATION_PERSISTENCE = 0.20f;
	static constexpr float RAGDOLL_JOINT_SEPARATION_DISTANCE = 1.0f;
	// Never snap an articulated part across a large gap or while the pair is
	// still moving quickly. The solver must first be given a chance to settle.
	static constexpr float RAGDOLL_MAX_JOINT_RECOVERY_DISTANCE = 4.0f;
	static constexpr float RAGDOLL_RECOVERY_MAX_LINEAR_SPEED = 50.0f;
	static constexpr float RAGDOLL_RECOVERY_MAX_ANGULAR_SPEED = 5.0f;
	// Forced sleep is based on every linked body, not just the root carrier.
	static constexpr float RAGDOLL_SLEEP_LINEAR_SPEED_SQ = 4.0f;
	static constexpr float RAGDOLL_SLEEP_ANGULAR_SPEED_SQ = 0.01f;
	static constexpr int RAGDOLL_FRICTION_NONE = 0;
	static constexpr int RAGDOLL_FRICTION_IN = 1;
	static constexpr int RAGDOLL_FRICTION_HOLD = 2;
	static constexpr int RAGDOLL_FRICTION_OUT = 3;
	static constexpr int RAGDOLL_FRICTION_OFF = 4;
	static constexpr float RAGDOLL_ACTIVE_POSE_INTERVAL = 0.05f;
	static constexpr float RAGDOLL_SLEEPING_POSE_INTERVAL = 0.20f;
	static constexpr int RAGDOLL_NETWORK_BODIES_PER_CHUNK = 10;
	static constexpr float RAGDOLL_DEGREES_TO_RADIANS = 0.01745329251994329577f;
	static constexpr float RAGDOLL_VELOCITY_LIMIT = 2000.0f;
	// Above Source SDK's strongest supported ammo impulse (XBowBolt: ~17.4k kg*in/s).
	static constexpr float RAGDOLL_WEAPON_IMPULSE_LIMIT = 20000.0f;
	static constexpr float RAGDOLL_ANGULAR_VELOCITY_LIMIT = 35.0f;
	static constexpr int RAGDOLL_DEFINITION_VERSION = 1;
	static constexpr int RAGDOLL_DEFINITION_MAX_BODIES = 64;
	static constexpr int RAGDOLL_DEFINITION_MAX_BODY_PAIRS =
		RAGDOLL_DEFINITION_MAX_BODIES * ( RAGDOLL_DEFINITION_MAX_BODIES - 1 ) / 2;
	static constexpr int RAGDOLL_DEFINITION_MAX_HULL_POINTS = 32;
	static constexpr int RAGDOLL_DEFINITION_MAX_FILE_BYTES = 1024 * 1024;
	static constexpr uint32_t JPHYS_MAX_SURFACE_MATERIALS = 32;

	class NPCPhysicsSurfaceMaterial final : public PhysicsMaterial
	{
	public:
		std::string name;
		float friction;
		float elasticity;

		NPCPhysicsSurfaceMaterial(
			const std::string &materialName,
			float materialFriction,
			float materialElasticity )
			: name( materialName ),
			  friction( materialFriction ),
			  elasticity( materialElasticity )
		{
		}

		const char *GetDebugName() const override { return name.c_str(); }
	};

	struct NPCPhysicsSurfaceMaterialRule
	{
		std::string prefix;
		uint8_t materialIndex;
	};

	static PhysicsMaterialList g_jphysSurfaceMaterialList;
	static std::vector<Ref<NPCPhysicsSurfaceMaterial> > g_jphysSurfaceMaterialObjects;
	static std::vector<NPCPhysicsSurfaceMaterialRule> g_jphysSurfaceMaterialRules;
	static bool g_jphysSurfaceMaterialsLoaded = false;

	// Sampled on the main thread before each Jolt frame; declared before the
	// contact listener that reads it during Jolt callbacks.
	static bool g_jphysContactDebugEnabled = false;

	// Set only while validating a Jolt player shadow against GoldSrc-owned
	// collision. Its own dynamic-physbox contacts have already been solved by Jolt.
	static bool g_playerControllerReconciliationTrace = false;

	class RagdollBroadPhaseLayers final : public BroadPhaseLayerInterface
	{
	public:
		uint GetNumBroadPhaseLayers() const override { return 1; }
		BroadPhaseLayer GetBroadPhaseLayer( ObjectLayer ) const override { return BroadPhaseLayer( 0 ); }
	};

	class RagdollEnvironmentObjectLayerFilter final : public ObjectLayerFilter
	{
	public:
		bool ShouldCollide( ObjectLayer layer ) const override
		{
			if( layer == JoltPhysicsBackend::DISABLED_OBJECT_LAYER )
				return false;
			return layer == WORLD_STATIC_OBJECT_LAYER ||
				layer == BRUSH_KINEMATIC_OBJECT_LAYER ||
				layer == PUSHABLE_KINEMATIC_OBJECT_LAYER ||
				layer == MOVABLE_KINEMATIC_OBJECT_LAYER ||
				layer == DYNAMIC_PROP_OBJECT_LAYER ||
				layer == HELD_DYNAMIC_PROP_OBJECT_LAYER ||
				layer == PLAYER_CONTROLLER_OBJECT_LAYER ||
				layer == RAGDOLL_OBJECT_LAYER;
		}
	};

	class NPCPhysicsSingleBodyFilter final : public BodyFilter
	{
	public:
		explicit NPCPhysicsSingleBodyFilter( const BodyID &bodyID )
			: m_bodyID( bodyID )
		{
		}

		bool ShouldCollide( const BodyID &bodyID ) const override
		{
			return bodyID == m_bodyID;
		}

	private:
		BodyID m_bodyID;
	};

	class NPCPhysicsExcludeBodyFilter final : public BodyFilter
	{
	public:
		explicit NPCPhysicsExcludeBodyFilter( const BodyID &bodyID )
			: m_bodyID( bodyID )
		{
		}

		bool ShouldCollide( const BodyID &bodyID ) const override
		{
			return bodyID != m_bodyID;
		}

	private:
		BodyID m_bodyID;
	};

	// Source's player carry trace ignores dynamic props and actor hulls except
	// for the player performing the pickup. Only world and inline BSP brushes
	// should shorten the carry distance.
	class NPCPhysicsCarryTraceObjectLayerFilter final : public ObjectLayerFilter
	{
	public:
		bool ShouldCollide( ObjectLayer layer ) const override
		{
			return layer == WORLD_STATIC_OBJECT_LAYER ||
				layer == BRUSH_KINEMATIC_OBJECT_LAYER;
		}
	};

	class NPCPhysicsCarryTraceBodyFilter final : public BodyFilter
	{
	public:
		NPCPhysicsCarryTraceBodyFilter(
			const BodyID &heldBody,
			const std::vector<BodyID> &ignoredActorBodies )
			: m_heldBody( heldBody ), m_ignoredActorBodies( ignoredActorBodies )
		{
		}

		bool ShouldCollide( const BodyID &bodyID ) const override
		{
			if( bodyID == m_heldBody )
				return false;
			for( size_t i = 0; i < m_ignoredActorBodies.size(); ++i )
				if( bodyID == m_ignoredActorBodies[i] )
					return false;
			return true;
		}

	private:
		BodyID m_heldBody;
		const std::vector<BodyID> &m_ignoredActorBodies;
	};

	class RagdollObjectLayerFilter final : public ObjectLayerPairFilter
	{
	public:
		bool ShouldCollide( ObjectLayer layer1, ObjectLayer layer2 ) const override
		{
			if( layer1 == JoltPhysicsBackend::DISABLED_OBJECT_LAYER ||
				layer2 == JoltPhysicsBackend::DISABLED_OBJECT_LAYER )
				return false;

			// Source skips collision between two shadow-controlled bodies.
			// The player shadow and a held prop are both driven by controllers;
			// allowing their solver contact transfers the prop's carry velocity
			// straight into the player and can launch the player across the map.
			if( ( layer1 == HELD_DYNAMIC_PROP_OBJECT_LAYER &&
				  layer2 == PLAYER_CONTROLLER_OBJECT_LAYER ) ||
				( layer2 == HELD_DYNAMIC_PROP_OBJECT_LAYER &&
				  layer1 == PLAYER_CONTROLLER_OBJECT_LAYER ) )
				return false;

			// World and inline brush models are triangle meshes. Keep
			// kinematic-proxy pairs filtered out, but let physics-owned
			// convex bodies (ragdolls and dynamic props) collide with the
			// world, moving brushes, actor hulls and one another.
			const bool layer1IsDynamic =
				layer1 == RAGDOLL_OBJECT_LAYER ||
				layer1 == DYNAMIC_PROP_OBJECT_LAYER ||
				layer1 == HELD_DYNAMIC_PROP_OBJECT_LAYER ||
				layer1 == PLAYER_CONTROLLER_OBJECT_LAYER;
			const bool layer2IsDynamic =
				layer2 == RAGDOLL_OBJECT_LAYER ||
				layer2 == DYNAMIC_PROP_OBJECT_LAYER ||
				layer2 == HELD_DYNAMIC_PROP_OBJECT_LAYER ||
				layer2 == PLAYER_CONTROLLER_OBJECT_LAYER;
			return layer1IsDynamic || layer2IsDynamic;
		}
	};

	class RagdollBroadPhaseFilter final : public ObjectVsBroadPhaseLayerFilter
	{
	public:
		bool ShouldCollide( ObjectLayer, BroadPhaseLayer ) const override { return true; }
	};

	struct NPCPhysicsLivePose
	{
		int serialNumber;
		int boneCount;
		float sampleTime;
		::Vector entityOrigin;
		::Vector entityAngles;
		std::vector<Vec3> positions;
		std::vector<Quat> rotations;

		NPCPhysicsLivePose()
			: serialNumber( -1 ), boneCount( 0 ), sampleTime( 0.0f )
		{
		}
	};

	struct RagdollBone
	{
		int studioBoneIndex;
		int parentElementIndex;
		Vec3 localShapeCenter;
		// Joint anchor expressed in the parent's center-of-mass frame. Source
		// uses this relationship to detect and repair separated ragdoll links.
		Vec3 parentLocalJointAnchor;
	};

	struct NPCPhysicsRagdollPoint
	{
		float x, y, z;
	};

	struct NPCPhysicsRagdollBodyDefinition
	{
		std::string boneName;
		int parentBody;
		NPCPhysicsRagdollPoint localShapeCenter;
		std::vector<NPCPhysicsRagdollPoint> points;
		float jointMinDegrees[3];
		float jointMaxDegrees[3];
		float angularDampingOverride;
	};

	struct NPCPhysicsRagdollDefinition
	{
		float totalMass;
		float inertiaMultiplier;
		float linearDamping;
		float angularDamping;
		float friction;
		float restitution;
		bool selfCollisions;
		bool hasExplicitCollisionRules;
		std::vector<std::pair<int, int>> collisionPairs;
		float animatedFrictionMinimum;
		float animatedFrictionMaximum;
		float animatedFrictionTimeIn;
		float animatedFrictionTimeHold;
		float animatedFrictionTimeOut;
		std::vector<NPCPhysicsRagdollBodyDefinition> bodies;
	};

	struct NPCPhysicsCachedRagdollDefinition
	{
		std::string path;
		NPCPhysicsRagdollDefinition definition;
		std::string error;
		bool loaded;
		bool errorReported;

		NPCPhysicsCachedRagdollDefinition()
			: loaded( false ), errorReported( false )
		{
		}
	};

	struct NPCPhysicsBrushModelShape
	{
		int modelIndex;
		Ref<Shape> shape;
	};

	struct NPCPhysicsBSPBrushModelShape
	{
		int modelIndex;
		Ref<Shape> shape;
		Vec3 centerOfMass;
	};

	struct NPCPhysicsBrushCollider
	{
		int entityIndex;
		int modelIndex;
		BodyID bodyID;
		Vec3 position;
		Quat rotation;
		bool isKinematic;
		bool wasMoving;
		bool pendingStaticTransition;

		NPCPhysicsBrushCollider()
			: entityIndex( -1 ),
			  modelIndex( 0 ),
			  bodyID(),
			  position( 0.0f, 0.0f, 0.0f ),
			  rotation( Quat::sIdentity() ),
			  isKinematic( false ),
			  wasMoving( false ),
			  pendingStaticTransition( false )
		{
		}
	};

	struct NPCPhysicsRetiringCorpse
	{
		edict_t *entity;
		int serialNumber;
		float startTime;
		float duration;

		NPCPhysicsRetiringCorpse()
			: entity( NULL ),
			  serialNumber( 0 ),
			  startTime( 0.0f ),
			  duration( 0.0f )
		{
		}
	};

	struct NPCPhysicsPlayerContactPlane
	{
		Vec3 normal;
		float speedLimit;
	};

	struct NPCPhysicsActorCollider
	{
		int entityIndex;
		int serialNumber;
		BodyID bodyID;
		Vec3 position;
		Vec3 centerOffset;
		Vec3 halfExtents;
		Vec3 lastValidOrigin;
		Vec3 targetPosition;
		Vec3 targetVelocity;
		Vec3 maximumSpeed;
		Vec3 lastImpulse;
		Vec3 preContactShadowVelocity;
		JoltPhysicsBackend::PlayerSupportAnchor groundAnchor;
		float secondsToArrival;
		float nextPushDebugTime;
		bool wasMoving;
		bool isPushable;
		bool isMovableObject;
		bool isPlayerController;
		bool controllerEnabled;
		bool updatedSinceLast;
		bool touchedPhysics;
		bool hasLastValidOrigin;
		std::vector<NPCPhysicsPlayerContactPlane> contactPlanes;

		NPCPhysicsActorCollider()
			: entityIndex( -1 ),
			  serialNumber( 0 ),
			  bodyID(),
			  position( 0.0f, 0.0f, 0.0f ),
			  centerOffset( 0.0f, 0.0f, 0.0f ),
			  halfExtents( 0.0f, 0.0f, 0.0f ),
			  lastValidOrigin( 0.0f, 0.0f, 0.0f ),
			  targetPosition( 0.0f, 0.0f, 0.0f ),
			  targetVelocity( 0.0f, 0.0f, 0.0f ),
			  maximumSpeed( 0.0f, 0.0f, 0.0f ),
			  lastImpulse( 0.0f, 0.0f, 0.0f ),
			  preContactShadowVelocity( 0.0f, 0.0f, 0.0f ),
			  secondsToArrival( 0.0f ),
			  nextPushDebugTime( 0.0f ),
			  wasMoving( false ),
			  isPushable( false ),
			  isMovableObject( false ),
			  isPlayerController( false ),
			  controllerEnabled( false ),
			  updatedSinceLast( false ),
			  touchedPhysics( false ),
			  hasLastValidOrigin( false )
		{
		}
	};

	struct NPCPhysicsDynamicProp
	{
		edict_t *entity;
		int entityIndex;
		int serialNumber;
		int modelIndex;
		JoltPhysicsBackend::PhysicsObject *physicsObject;
		float nextPlayerPushDebugTime;

		NPCPhysicsDynamicProp()
			: entity( NULL ),
			  entityIndex( -1 ),
			  serialNumber( 0 ),
			  modelIndex( 0 ),
			  physicsObject( NULL ),
			  nextPlayerPushDebugTime( 0.0f )
		{
		}

		BodyID GetBodyID() const
		{
			return physicsObject ? physicsObject->GetBodyID() : BodyID();
		}

		const Shape *GetCollisionShape() const
		{
			return physicsObject ? physicsObject->GetCollisionShape() : NULL;
		}

		float GetMass() const
		{
			return physicsObject ? physicsObject->GetMass() : 0.0f;
		}

		bool IsAlive() const
		{
			return physicsObject && physicsObject->IsAlive();
		}

		bool IsMotionEnabled() const
		{
			return physicsObject && physicsObject->IsMotionEnabled();
		}

	};

	struct NPCPhysicsPlayerGrab
	{
		int playerEntityIndex;
		int playerSerialNumber;
		int propEntityIndex;
		int propSerialNumber;
		BodyID bodyID;
		float holdDistance;
		Quat relativeRotation;
		Vec3 localCenterFromOrigin;
		Vec3 localHalfExtents;
		Vec3 targetPosition;
		Quat targetRotation;
		float timeToArrive;
		float lastTargetUpdateTime;
		float errorTime;
		float error;
		float contactAmount;
		float nextDebugTime;
		float savedMass;
		float savedAngularDamping;
		float savedMaxLinearVelocity;
		float savedMaxAngularVelocity;
		bool massOverrideApplied;
		bool velocityLimitsOverrideApplied;
		bool hasPreviousTarget;

		NPCPhysicsPlayerGrab()
			: playerEntityIndex( -1 ),
			  playerSerialNumber( 0 ),
			  propEntityIndex( -1 ),
			  propSerialNumber( 0 ),
			  bodyID(),
			  holdDistance( 56.0f ),
			  relativeRotation( Quat::sIdentity() ),
			  localCenterFromOrigin( Vec3::sZero() ),
			  localHalfExtents( Vec3::sZero() ),
			  targetPosition( Vec3::sZero() ),
			  targetRotation( Quat::sIdentity() ),
			  timeToArrive( 0.0f ),
			  lastTargetUpdateTime( -1.0f ),
			  errorTime( -1.0f ),
			  error( 0.0f ),
			  contactAmount( 0.0f ),
			  nextDebugTime( 0.0f ),
			  savedMass( 0.0f ),
			  savedAngularDamping( 0.0f ),
			  savedMaxLinearVelocity( 0.0f ),
			  savedMaxAngularVelocity( 0.0f ),
			  massOverrideApplied( false ),
			  velocityLimitsOverrideApplied( false ),
			  hasPreviousTarget( false )
		{
		}
	};

	struct NPCPhysicsPlayerGrabInputBlock
	{
		int playerEntityIndex;
		int playerSerialNumber;
		int blockedButtons;

		NPCPhysicsPlayerGrabInputBlock()
			: playerEntityIndex( -1 ),
			  playerSerialNumber( 0 ),
			  blockedButtons( 0 )
		{
		}
	};

	struct NPCPhysicsTraceHullShape
	{
		Vec3 halfExtents;
		Ref<Shape> shape;

		NPCPhysicsTraceHullShape()
			: halfExtents( 0.0f, 0.0f, 0.0f )
		{
		}
	};

	struct NPCPhysicsRagdoll
	{
		edict_t *entity;
		int serialNumber;
		int networkID;
		int studioBoneCount;
		int bodyCount;
		int rootElement;
		float nextPoseTime;
		float nextCollisionDamageTime;
		float animatedFrictionMinimum;
		float animatedFrictionMaximum;
		float animatedFrictionTimeIn;
		float animatedFrictionTimeHold;
		float animatedFrictionTimeOut;
		float animatedFrictionCurrent;
		float animatedFrictionModTime;
		float animatedFrictionEndTime;
		int animatedFrictionState;
		Vec3 lastSleepOrigin;
		float lastOriginChangeTime;
		float nextPlayerPushDebugTime;
		bool firstPoseSendReported;
		bool important;
		::Vector entityOriginOffset;
		std::vector<RagdollBone> bones;
		std::vector<float> bodyMasses;
		std::vector<float> jointErrorSince;
		BodyID blastDebugBodyID;
		int blastDebugBodyIndex;
		Vec3 blastDebugBodyStartPosition;
		Vec3 blastDebugRootStartPosition;
		float blastDebugTime;
		bool blastDebugPending;
		Ref<Ragdoll> physicsRagdoll;
		Ref<Skeleton> physicsSkeleton;
		Ref<Skeleton> studioSkeleton;
		Ref<SkeletonMapper> skeletonMapper;
		std::vector<Mat44> studioDeathLocalPose;
		std::vector<Mat44> physicsPoseModelSpace;
		std::vector<Mat44> studioPoseModelSpace;
		bool addedToPhysicsSystem;

		NPCPhysicsRagdoll()
			: entity( NULL ),
			  serialNumber( 0 ),
			  networkID( 0 ),
			  studioBoneCount( 0 ),
			  bodyCount( 0 ),
			  rootElement( -1 ),
			  nextPoseTime( 0.0f ),
			  nextCollisionDamageTime( 0.0f ),
			  animatedFrictionMinimum( 0.0f ),
			  animatedFrictionMaximum( 0.0f ),
			  animatedFrictionTimeIn( 0.0f ),
			  animatedFrictionTimeHold( 0.0f ),
			  animatedFrictionTimeOut( 0.0f ),
			  animatedFrictionCurrent( 0.0f ),
			  animatedFrictionModTime( 0.0f ),
			  animatedFrictionEndTime( 0.0f ),
			  animatedFrictionState( RAGDOLL_FRICTION_NONE ),
			  lastSleepOrigin( 0.0f, 0.0f, 0.0f ),
			  lastOriginChangeTime( 0.0f ),
			  nextPlayerPushDebugTime( 0.0f ),
			  firstPoseSendReported( false ),
			  important( false ),
			  blastDebugBodyID(),
			  blastDebugBodyIndex( -1 ),
			  blastDebugBodyStartPosition( 0.0f, 0.0f, 0.0f ),
			  blastDebugRootStartPosition( 0.0f, 0.0f, 0.0f ),
			  blastDebugTime( 0.0f ),
			  blastDebugPending( false ),
			  addedToPhysicsSystem( false )
		{
		}
	};

	struct NPCPhysicsPendingCollisionDamage
	{
		uint64_t ragdollID;
		BodyID ragdollBodyID;
		uint64_t otherRagdollID;
		int otherEntityIndex;
		float velocityLoss;
		Vec3 contactPoint;

		NPCPhysicsPendingCollisionDamage()
			: ragdollID( 0 ),
			  ragdollBodyID(),
			  otherRagdollID( 0 ),
			  otherEntityIndex( 0 ),
			  velocityLoss( 0.0f ),
			  contactPoint( 0.0f, 0.0f, 0.0f )
		{
		}
	};

	struct NPCPhysicsPendingContactDiagnostic
	{
		uint64_t ragdollID;
		BodyID ragdollBodyID;
		uint64_t otherRagdollID;
		int otherLayer;
		int otherEntityIndex;
		float penetrationDepth;
		float closingSpeed;
		unsigned int sampleCount;
		BodyID body1ID;
		BodyID body2ID;
		uint32_t body1SubShapeID;
		uint32_t body2SubShapeID;
		bool removed;
		Vec3 contactPoint;
		Vec3 normal;
		Vec3 ragdollCenterOfMass;
		Quat ragdollRotation;
		Vec3 ragdollBoundsMin;
		Vec3 ragdollBoundsMax;
		int ragdollShapeSubType;
		Vec3 otherCenterOfMass;
		Quat otherRotation;
		Vec3 otherBoundsMin;
		Vec3 otherBoundsMax;
		int otherShapeSubType;
		uint32_t ragdollSubShapeID;
		uint32_t otherSubShapeID;

		NPCPhysicsPendingContactDiagnostic()
			: ragdollID( 0 ),
			  ragdollBodyID(),
			  otherRagdollID( 0 ),
			  otherLayer( 0 ),
			  otherEntityIndex( 0 ),
			  penetrationDepth( 0.0f ),
			  closingSpeed( 0.0f ),
			  sampleCount( 0 ),
			  body1ID(),
			  body2ID(),
			  body1SubShapeID( 0xFFFFFFFFu ),
			  body2SubShapeID( 0xFFFFFFFFu ),
			  removed( false ),
			  contactPoint( 0.0f, 0.0f, 0.0f ),
			  normal( 0.0f, 0.0f, 0.0f ),
			  ragdollCenterOfMass( 0.0f, 0.0f, 0.0f ),
			  ragdollRotation( Quat::sIdentity() ),
			  ragdollBoundsMin( 0.0f, 0.0f, 0.0f ),
			  ragdollBoundsMax( 0.0f, 0.0f, 0.0f ),
			  ragdollShapeSubType( -1 ),
			  otherCenterOfMass( 0.0f, 0.0f, 0.0f ),
			  otherRotation( Quat::sIdentity() ),
			  otherBoundsMin( 0.0f, 0.0f, 0.0f ),
			  otherBoundsMax( 0.0f, 0.0f, 0.0f ),
			  otherShapeSubType( -1 ),
			  ragdollSubShapeID( 0xFFFFFFFFu ),
			  otherSubShapeID( 0xFFFFFFFFu )
		{
		}
	};

	static const char *JPhys_ShapeSubTypeName( int shapeSubType )
	{
		switch( static_cast<EShapeSubType>( shapeSubType ) )
		{
		case EShapeSubType::Sphere: return "sphere";
		case EShapeSubType::Box: return "box";
		case EShapeSubType::Triangle: return "triangle";
		case EShapeSubType::Capsule: return "capsule";
		case EShapeSubType::TaperedCapsule: return "tapered-capsule";
		case EShapeSubType::Cylinder: return "cylinder";
		case EShapeSubType::ConvexHull: return "convex-hull";
		case EShapeSubType::StaticCompound: return "static-compound";
		case EShapeSubType::MutableCompound: return "mutable-compound";
		case EShapeSubType::RotatedTranslated: return "rotated-translated";
		case EShapeSubType::Scaled: return "scaled";
		case EShapeSubType::OffsetCenterOfMass: return "offset-center-of-mass";
		case EShapeSubType::Mesh: return "mesh";
		case EShapeSubType::HeightField: return "heightfield";
		case EShapeSubType::SoftBody: return "soft-body";
		default: return "other";
		}
	}

	static void JPhys_CaptureContactShapeData(
		const Body &body, Vec3 &centerOfMass, Quat &rotation,
		Vec3 &boundsMin, Vec3 &boundsMax, int &shapeSubType )
	{
		const RVec3 position = body.GetCenterOfMassPosition();
		centerOfMass = Vec3( float(position.GetX()), float(position.GetY()), float(position.GetZ()) );
		rotation = body.GetRotation();
		const Shape *shape = body.GetShape();
		if( !shape )
		{
			boundsMin = Vec3::sZero();
			boundsMax = Vec3::sZero();
			shapeSubType = -1;
			return;
		}
		shapeSubType = static_cast<int>( shape->GetSubType() );
		// Jolt local bounds are expressed relative to the shape's center of mass.
		const AABox bounds = shape->GetLocalBounds();
		boundsMin = bounds.mMin;
		boundsMax = bounds.mMax;
	}

	struct NPCPhysicsPendingPlayerControllerContact
	{
		int playerEntityIndex;
		BodyID playerBodyID;
		BodyID otherBodyID;
		Vec3 pushDirection;
		float playerInverseMass;
		float normalImpulse;
		float frictionImpulse1;
		float frictionImpulse2;
		float angularFrictionImpulse;
		uint32_t numContactPoints;
		bool isSimulatedPhysicsContact;

		NPCPhysicsPendingPlayerControllerContact()
			: playerEntityIndex( 0 ),
			  playerBodyID(),
			  otherBodyID(),
			  pushDirection( 0.0f, 0.0f, 0.0f ),
			  playerInverseMass( 0.0f ),
			  normalImpulse( 0.0f ),
			  frictionImpulse1( 0.0f ),
			  frictionImpulse2( 0.0f ),
			  angularFrictionImpulse( 0.0f ),
			  numContactPoints( 0 ),
			  isSimulatedPhysicsContact( false )
		{
		}
	};

	struct NPCPhysicsPendingMovableImpact
	{
		int entityIndex;
		BodyID bodyID;
		Vec3 ragdollPointVelocity;
		Vec3 pushDirection;
		Vec3 contactArm;
		float approachSpeed;

		NPCPhysicsPendingMovableImpact()
			: entityIndex( 0 ),
			  bodyID(),
			  ragdollPointVelocity( 0.0f, 0.0f, 0.0f ),
			  pushDirection( 0.0f, 0.0f, 0.0f ),
			  contactArm( 0.0f, 0.0f, 0.0f ),
			  approachSpeed( 0.0f )
		{
		}
	};

	struct NPCPhysicsProjectileSweep
	{
		int entityIndex;
		int serialNumber;
		Vec3 lastOrigin;

		NPCPhysicsProjectileSweep()
			: entityIndex( -1 ),
			  serialNumber( 0 ),
			  lastOrigin( 0.0f, 0.0f, 0.0f )
		{
		}
	};

	struct NPCPhysicsPendingSeparationContact
	{
		uint64_t ragdollID;
		BodyID bodyID;
		Vec3 outwardNormal;

		NPCPhysicsPendingSeparationContact()
			: ragdollID( 0 ),
			  bodyID(),
			  outwardNormal( 0.0f, 0.0f, 0.0f )
		{
		}
	};

	static std::string JPhys_Uppercase( const std::string &value )
	{
		std::string result = value;
		for( size_t i = 0; i < result.size(); ++i )
			result[i] = static_cast<char>(
				std::toupper( static_cast<unsigned char>( result[i] ) ) );
		return result;
	}

	static void JPhys_AddSurfaceMaterialRule(
		const std::string &texturePrefix,
		const std::string &materialName,
		float friction,
		float elasticity )
	{
		if( !std::isfinite( friction ) || !std::isfinite( elasticity ) )
			return;
		friction = (std::max)( 0.0f, (std::min)( friction, 1.0f ) );
		elasticity = (std::max)( 0.0f, (std::min)( elasticity, 1.0f ) );

		const std::string prefix = texturePrefix == "*"
			? std::string() : JPhys_Uppercase( texturePrefix );
		if( prefix.size() >= XASH_COLLISION_TEXTURE_NAME_LENGTH )
			return;

		for( size_t i = 0; i < g_jphysSurfaceMaterialRules.size(); ++i )
		{
			if( g_jphysSurfaceMaterialRules[i].prefix != prefix )
				continue;
			NPCPhysicsSurfaceMaterial *material =
				g_jphysSurfaceMaterialObjects[g_jphysSurfaceMaterialRules[i].materialIndex].GetPtr();
			material->name = materialName;
			material->friction = friction;
			material->elasticity = elasticity;
			return;
		}

		if( g_jphysSurfaceMaterialObjects.size() >= JPHYS_MAX_SURFACE_MATERIALS )
		{
			ALERT(
				at_console,
				"[Jolt physics] Surface material limit (%u) reached; ignoring texture prefix '%s'.\n",
				JPHYS_MAX_SURFACE_MATERIALS, texturePrefix.c_str() );
			return;
		}

		const uint8_t materialIndex =
			static_cast<uint8_t>( g_jphysSurfaceMaterialObjects.size() );
		Ref<NPCPhysicsSurfaceMaterial> material =
			new NPCPhysicsSurfaceMaterial( materialName, friction, elasticity );
		g_jphysSurfaceMaterialObjects.push_back( material );
		g_jphysSurfaceMaterialList.push_back(
			RefConst<PhysicsMaterial>(
				static_cast<const PhysicsMaterial *>( material.GetPtr() ) ) );

		NPCPhysicsSurfaceMaterialRule rule;
		rule.prefix = prefix;
		rule.materialIndex = materialIndex;
		g_jphysSurfaceMaterialRules.push_back( rule );
	}

	static void JPhys_EnsureSurfaceMaterials()
	{
		if( g_jphysSurfaceMaterialsLoaded )
			return;
		g_jphysSurfaceMaterialsLoaded = true;

		// GoldSrc BSPs retain the legacy texture first-character categories.
		// These are conservative fallback coefficients, not a claim that
		// HL1 contains Source's external surfacedata database. Mod authors
		// can override or extend them through scripts/jphys_surfaceprops.txt.
		JPhys_AddSurfaceMaterialRule( "*", "default", 0.90f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "C", "concrete", 0.90f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "M", "metal", 0.65f, 0.05f );
		JPhys_AddSurfaceMaterialRule( "D", "dirt", 0.75f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "V", "vent", 0.60f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "G", "grate", 0.60f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "T", "tile", 0.80f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "S", "slosh", 0.35f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "W", "wood", 0.75f, 0.02f );
		JPhys_AddSurfaceMaterialRule( "P", "computer", 0.65f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "Y", "glass", 0.45f, 0.02f );
		JPhys_AddSurfaceMaterialRule( "F", "flesh", 0.45f, 0.00f );
		JPhys_AddSurfaceMaterialRule( "N", "snow", 0.35f, 0.00f );

		if( !g_engfuncs.pfnLoadFileForMe || !g_engfuncs.pfnFreeFile )
		{
			ALERT( at_console,
				"[Jolt physics] Surface properties use built-in GoldSrc fallback values; VFS loading is unavailable.\n" );
			return;
		}

		int fileLength = 0;
		byte *fileBytes = LOAD_FILE_FOR_ME(
			const_cast<char *>( "scripts/jphys_surfaceprops.txt" ), &fileLength );
		if( !fileBytes )
		{
			ALERT( at_console,
				"[Jolt physics] Surface properties: using built-in GoldSrc texture categories (no scripts/jphys_surfaceprops.txt found).\n" );
			return;
		}

		if( fileLength <= 0 || fileLength > 65536 )
		{
			FREE_FILE( fileBytes );
			ALERT( at_console,
				"[Jolt physics] Surface properties file is empty or exceeds 64 KiB; using built-in values.\n" );
			return;
		}

		std::istringstream input( std::string(
			reinterpret_cast<const char *>( fileBytes ),
			static_cast<size_t>( fileLength ) ) );
		FREE_FILE( fileBytes );

		std::string line;
		int lineNumber = 0;
		uint32_t loadedRules = 0;
		while( std::getline( input, line ) )
		{
			++lineNumber;
			const size_t comment = line.find( '#' );
			if( comment != std::string::npos )
				line.resize( comment );
			std::istringstream fields( line );
			std::string prefix;
			std::string name;
			float friction = 0.0f;
			float elasticity = 0.0f;
			if( !( fields >> prefix >> friction >> elasticity ) )
				continue;
			if( !( fields >> name ) )
				name = prefix;

			if( prefix.empty() || prefix.size() >= XASH_COLLISION_TEXTURE_NAME_LENGTH ||
				!std::isfinite( friction ) || !std::isfinite( elasticity ) ||
				friction < 0.0f || friction > 1.0f ||
				elasticity < 0.0f || elasticity > 1.0f )
			{
				ALERT(
					at_console,
					"[Jolt physics] Ignoring invalid surface property at line %d.\n",
					lineNumber );
				continue;
			}

			JPhys_AddSurfaceMaterialRule( prefix, name, friction, elasticity );
			++loadedRules;
		}

		ALERT(
			at_console,
			"[Jolt physics] Loaded surface properties: %u file rules, %u Jolt materials available.\n",
			loadedRules,
			static_cast<unsigned int>( g_jphysSurfaceMaterialObjects.size() ) );
	}

	static uint8_t JPhys_GetSurfaceMaterialIndex( const char *textureName )
	{
		JPhys_EnsureSurfaceMaterials();
		const std::string texture = JPhys_Uppercase(
			textureName ? textureName : "" );
		size_t bestPrefixLength = 0;
		uint8_t bestMaterialIndex = 0;
		for( size_t i = 0; i < g_jphysSurfaceMaterialRules.size(); ++i )
		{
			const NPCPhysicsSurfaceMaterialRule &rule =
				g_jphysSurfaceMaterialRules[i];
			if( rule.prefix.size() > texture.size() ||
				texture.compare( 0, rule.prefix.size(), rule.prefix ) != 0 )
				continue;
			if( rule.prefix.size() >= bestPrefixLength )
			{
				bestPrefixLength = rule.prefix.size();
				bestMaterialIndex = rule.materialIndex;
			}
		}
		return bestMaterialIndex;
	}

	static void JPhys_GetContactMaterialCoefficients(
		const Body &body,
		const SubShapeID &subShapeID,
		float &friction,
		float &elasticity )
	{
		friction = body.GetFriction();
		elasticity = body.GetRestitution();
		const Shape *shape = body.GetShape();
		const PhysicsMaterial *material =
			shape ? shape->GetMaterial( subShapeID ) : NULL;
		if( !material )
			return;

		// The server target disables RTTI. Identify our materials by pointer
		// membership in the immutable Jolt material table before casting.
		for( size_t i = 0; i < g_jphysSurfaceMaterialObjects.size(); ++i )
		{
			const NPCPhysicsSurfaceMaterial *candidate =
				g_jphysSurfaceMaterialObjects[i].GetPtr();
			if( candidate != material )
				continue;
			friction = candidate->friction;
			elasticity = candidate->elasticity;
			return;
		}
	}

	static void JPhys_ApplySourceMaterialCombination(
		const Body &body1,
		const Body &body2,
		const ContactManifold &manifold,
		ContactSettings &settings )
	{
		float friction1 = 0.0f, elasticity1 = 0.0f;
		float friction2 = 0.0f, elasticity2 = 0.0f;
		JPhys_GetContactMaterialCoefficients(
			body1, manifold.mSubShapeID1, friction1, elasticity1 );
		JPhys_GetContactMaterialCoefficients(
			body2, manifold.mSubShapeID2, friction2, elasticity2 );

		friction1 = (std::max)( 0.0f, (std::min)( friction1, 1.0f ) );
		friction2 = (std::max)( 0.0f, (std::min)( friction2, 1.0f ) );
		elasticity1 = (std::max)( 0.0f, (std::min)( elasticity1, 1.0f ) );
		elasticity2 = (std::max)( 0.0f, (std::min)( elasticity2, 1.0f ) );

		// IVP_Material_Manager multiplies the two surface coefficients.
		// Override Jolt's geometric-mean friction and max restitution rules.
		settings.mCombinedFriction = friction1 * friction2;
		settings.mCombinedRestitution = elasticity1 * elasticity2;
	}

	class NPCPhysicsContactListener final : public ContactListener
	{
	public:
		void OnContactAdded(
			const Body &body1,
			const Body &body2,
			const ContactManifold &manifold,
			ContactSettings &settings ) override
		{
			JPhys_ApplySourceMaterialCombination( body1, body2, manifold, settings );
			QueueSeparationContacts( body1, body2, manifold );
			QueueGrabContacts( body1, body2, manifold );
			RequestSolvedContactReporting( body1, body2, settings );
			const ObjectLayer layer1 = body1.GetObjectLayer();
			const ObjectLayer layer2 = body2.GetObjectLayer();
			const bool body1IsRagdoll = layer1 == RAGDOLL_OBJECT_LAYER;
			const bool body2IsRagdoll = layer2 == RAGDOLL_OBJECT_LAYER;

			// Handle articulated-ragdoll pairs separately from world/brush
			// impacts. Bodies from the same ragdoll share one user-data ID;
			// those are self-collisions, not inter-ragdoll gameplay impacts.
			if( body1IsRagdoll && body2IsRagdoll )
			{
				const uint64_t ragdollID1 = body1.GetUserData();
				const uint64_t ragdollID2 = body2.GetUserData();
				if( ragdollID1 == 0 || ragdollID2 == 0 ||
					ragdollID1 == ragdollID2 ||
					body1.GetMotionType() != EMotionType::Dynamic ||
					body2.GetMotionType() != EMotionType::Dynamic ||
					manifold.mRelativeContactPointsOn1.empty() )
					return;

				QueueContactDiagnostic( body1, body2, manifold );

				const RVec3 contact = manifold.GetWorldSpaceContactPointOn1( 0 );
				const Vec3 normal = manifold.mWorldSpaceNormal;
				const Vec3 velocity1Before = body1.GetPointVelocity( contact );
				const Vec3 velocity2Before = body2.GetPointVelocity( contact );
				const Vec3 relativeVelocityBefore = velocity2Before - velocity1Before;
				const float closingSpeedBefore =
					(std::max)( 0.0f, -relativeVelocityBefore.Dot( normal ) );
				if( manifold.mPenetrationDepth < 0.0f || closingSpeedBefore < 1.0f )
					return;

				CollisionEstimationResult estimate;
				EstimateCollisionResponse(
					body1, body2, manifold, estimate,
					settings.mCombinedFriction, settings.mCombinedRestitution,
					1.0f, 2 );

				const RVec3 center1 = body1.GetCenterOfMassPosition();
				const RVec3 center2 = body2.GetCenterOfMassPosition();
				const Vec3 offset1(
					float( contact.GetX() - center1.GetX() ),
					float( contact.GetY() - center1.GetY() ),
					float( contact.GetZ() - center1.GetZ() ) );
				const Vec3 offset2(
					float( contact.GetX() - center2.GetX() ),
					float( contact.GetY() - center2.GetY() ),
					float( contact.GetZ() - center2.GetZ() ) );
				const Vec3 velocity1After = estimate.mLinearVelocity1 +
					estimate.mAngularVelocity1.Cross( offset1 );
				const Vec3 velocity2After = estimate.mLinearVelocity2 +
					estimate.mAngularVelocity2.Cross( offset2 );

				// Measure each corpse's own normal velocity change. A fast,
				// heavy corpse can transfer very little speed loss to itself
				// while sharply decelerating a lighter corpse, so do not apply
				// one shared relative-speed value to both victims.
				const float velocityLoss1 = (std::max)(
					0.0f, ( velocity1Before - velocity1After ).Dot( normal ) );
				const float velocityLoss2 = (std::max)(
					0.0f, ( velocity2After - velocity2Before ).Dot( normal ) );
				if( !std::isfinite( velocityLoss1 ) ||
					!std::isfinite( velocityLoss2 ) ||
					( velocityLoss1 < 1.0f && velocityLoss2 < 1.0f ) )
					return;

				NPCPhysicsPendingCollisionDamage event1;
				event1.ragdollID = ragdollID1;
				event1.ragdollBodyID = body1.GetID();
				event1.otherRagdollID = ragdollID2;
				event1.velocityLoss = velocityLoss1;
				event1.contactPoint = Vec3(
					float( contact.GetX() ),
					float( contact.GetY() ),
					float( contact.GetZ() ) );

				NPCPhysicsPendingCollisionDamage event2;
				event2.ragdollID = ragdollID2;
				event2.ragdollBodyID = body2.GetID();
				event2.otherRagdollID = ragdollID1;
				event2.velocityLoss = velocityLoss2;
				event2.contactPoint = event1.contactPoint;

				std::lock_guard<std::mutex> lock( m_mutex );
				if( velocityLoss1 >= 1.0f )
					m_pending.push_back( event1 );
				if( velocityLoss2 >= 1.0f )
					m_pending.push_back( event2 );
				return;
			}

			if( !body1IsRagdoll && !body2IsRagdoll )
				return;

			const Body &ragdollBody = body1IsRagdoll ? body1 : body2;
			const Body &otherBody = body1IsRagdoll ? body2 : body1;
			const ObjectLayer otherLayer = body1IsRagdoll ? layer2 : layer1;
			if( otherLayer != WORLD_STATIC_OBJECT_LAYER &&
				otherLayer != BRUSH_KINEMATIC_OBJECT_LAYER &&
				otherLayer != PUSHABLE_KINEMATIC_OBJECT_LAYER &&
				otherLayer != MOVABLE_KINEMATIC_OBJECT_LAYER )
				return;
			if( ragdollBody.GetMotionType() != EMotionType::Dynamic ||
				manifold.mRelativeContactPointsOn1.size() == 0 )
				return;

			const uint64_t ragdollID = ragdollBody.GetUserData();
			if( ragdollID == 0 )
				return;

			
			QueueMovableObjectImpact( body1, body2, manifold );
			QueueContactDiagnostic( body1, body2, manifold );

			const RVec3 contact = body1IsRagdoll
				? manifold.GetWorldSpaceContactPointOn1( 0 )
				: manifold.GetWorldSpaceContactPointOn2( 0 );
			const Vec3 normal = manifold.mWorldSpaceNormal;
			const Vec3 relativeVelocityBefore =
				body2.GetPointVelocity( contact ) - body1.GetPointVelocity( contact );
			const float closingSpeedBefore =
				(std::max)( 0.0f, -relativeVelocityBefore.Dot( normal ) );

			// Collision damage is reserved for actual closing impacts with a
			// usable manifold. Diagnostic contacts above also include slow or
			// resting contacts, which are useful when investigating wall clips.
			if( manifold.mPenetrationDepth < 0.0f || closingSpeedBefore < 1.0f )
				return;

			CollisionEstimationResult estimate;
			EstimateCollisionResponse(
				body1, body2, manifold, estimate,
				settings.mCombinedFriction, settings.mCombinedRestitution,
				1.0f, 2 );

			const RVec3 center1 = body1.GetCenterOfMassPosition();
			const RVec3 center2 = body2.GetCenterOfMassPosition();
			const Vec3 offset1(
				float( contact.GetX() - center1.GetX() ),
				float( contact.GetY() - center1.GetY() ),
				float( contact.GetZ() - center1.GetZ() ) );
			const Vec3 offset2(
				float( contact.GetX() - center2.GetX() ),
				float( contact.GetY() - center2.GetY() ),
				float( contact.GetZ() - center2.GetZ() ) );

			const Vec3 velocity1After = estimate.mLinearVelocity1 +
				estimate.mAngularVelocity1.Cross( offset1 );
			const Vec3 velocity2After = estimate.mLinearVelocity2 +
				estimate.mAngularVelocity2.Cross( offset2 );
			const Vec3 relativeVelocityAfter = velocity2After - velocity1After;
			const float closingSpeedAfter =
				(std::max)( 0.0f, -relativeVelocityAfter.Dot( normal ) );
			const float velocityLoss = closingSpeedBefore - closingSpeedAfter;
			if( !std::isfinite( velocityLoss ) || velocityLoss < 1.0f )
				return;

			NPCPhysicsPendingCollisionDamage event;
			event.ragdollID = ragdollID;
			event.ragdollBodyID = ragdollBody.GetID();
			event.otherEntityIndex =
				( otherLayer == BRUSH_KINEMATIC_OBJECT_LAYER ||
				  otherLayer == PUSHABLE_KINEMATIC_OBJECT_LAYER ||
				  otherLayer == MOVABLE_KINEMATIC_OBJECT_LAYER )
				? static_cast<int>( otherBody.GetUserData() ) : 0;
			event.velocityLoss = velocityLoss;
			event.contactPoint = Vec3(
				float( contact.GetX() ),
				float( contact.GetY() ),
				float( contact.GetZ() ) );

			std::lock_guard<std::mutex> lock( m_mutex );
			m_pending.push_back( event );
		}

		void OnContactPersisted(
			const Body &body1,
			const Body &body2,
			const ContactManifold &manifold,
			ContactSettings &settings ) override
		{
			JPhys_ApplySourceMaterialCombination( body1, body2, manifold, settings );
			QueueSeparationContacts( body1, body2, manifold );
			QueueGrabContacts( body1, body2, manifold );
			RequestSolvedContactReporting( body1, body2, settings );
			QueueMovableObjectImpact( body1, body2, manifold );
			QueueContactDiagnostic( body1, body2, manifold );
		}

		void OnContactSolved(
			const Body &body1,
			const Body &body2,
			const SubShapeIDPair &,
			const ContactImpulses &impulses ) override
		{
			QueueFrictionContacts( body1, body2, impulses );
			QueuePlayerControllerSolvedContact( body1, body2, impulses );
		}

		void OnContactRemoved( const SubShapeIDPair &pair ) override
		{
			QueueRemovedContactDiagnostic( pair );
		}

		std::vector<NPCPhysicsPendingPlayerControllerContact> DrainPlayerControllerContacts()
		{
			std::lock_guard<std::mutex> lock( m_mutex );
			std::vector<NPCPhysicsPendingPlayerControllerContact> result;
			result.swap( m_playerControllerContacts );
			return result;
		}

		void SetFrictionSnapshotCache(
			JoltPhysicsBackend::FrictionSnapshotCache *cache )
		{
			m_frictionSnapshots = cache;
		}

		void BeginGrabContactStep()
		{
			m_grabContactSnapshots.BeginStep();
		}

		void PublishGrabContactStep()
		{
			m_grabContactSnapshots.PublishStep();
		}

		std::vector<JoltPhysicsBackend::ContactSnapshot> GetGrabContacts(
			const BodyID &heldBodyID ) const
		{
			return m_grabContactSnapshots.GetForBody( heldBodyID );
		}

		std::vector<NPCPhysicsPendingMovableImpact> DrainMovableImpacts()
		{
			std::lock_guard<std::mutex> lock( m_mutex );
			std::vector<NPCPhysicsPendingMovableImpact> result;
			result.swap( m_movableImpacts );
			return result;
		}

		std::vector<NPCPhysicsPendingCollisionDamage> Drain()
		{
			std::lock_guard<std::mutex> lock( m_mutex );
			std::vector<NPCPhysicsPendingCollisionDamage> result;
			result.swap( m_pending );
			return result;
		}

		void BeginSeparationContactFrame()
		{
			std::lock_guard<std::mutex> lock( m_mutex );
			m_separationContacts.clear();
		}

		bool HasContactInDirection(
			uint64_t ragdollID, BodyID bodyID, const Vec3 &direction )
		{
			if( direction.LengthSq() <= 0.0001f )
				return false;

			std::lock_guard<std::mutex> lock( m_mutex );
			for( size_t i = 0; i < m_separationContacts.size(); ++i )
			{
				const NPCPhysicsPendingSeparationContact &contact = m_separationContacts[i];
				if( contact.ragdollID == ragdollID &&
					contact.bodyID == bodyID &&
					contact.outwardNormal.Dot( direction ) > 0.0f )
					return true;
			}
			return false;
		}

		std::vector<NPCPhysicsPendingContactDiagnostic> DrainDiagnostics()
		{
			std::lock_guard<std::mutex> lock( m_mutex );
			std::vector<NPCPhysicsPendingContactDiagnostic> result;
			result.swap( m_contactDiagnostics );
			return result;
		}

		void Clear()
		{
			std::lock_guard<std::mutex> lock( m_mutex );
			m_pending.clear();
			m_separationContacts.clear();
			m_contactDiagnostics.clear();
			m_activeContactDiagnostics.clear();
			m_playerControllerContacts.clear();
			m_grabContactSnapshots.Clear();
			m_movableImpacts.clear();
		}

	private:
		static float GetContactBodyMass( const Body &body )
		{
			if( body.GetMotionType() != EMotionType::Dynamic )
				return FLT_MAX;
			const MotionProperties *motion = body.GetMotionProperties();
			const float inverseMass = motion ? motion->GetInverseMass() : 0.0f;
			return std::isfinite( inverseMass ) && inverseMass > 0.0f
				? 1.0f / inverseMass : FLT_MAX;
		}

		void QueueFrictionContacts(
			const Body &body1,
			const Body &body2,
			const ContactImpulses &impulses )
		{
			const uint32_t contactCount = (std::min)(
				impulses.mNumContactPoints,
				static_cast<uint32_t>( ContactImpulses::cMaxContactPoints ) );
			if( contactCount == 0 )
				return;

			const Vec3 normal = impulses.mWorldSpaceNormal;
			const float normalLengthSquared = normal.LengthSq();
			if( !std::isfinite( normalLengthSquared ) ||
				normalLengthSquared <= 1.0e-8f )
				return;

			const Vec3 unitNormal = normal / std::sqrt( normalLengthSquared );
			const float friction = std::isfinite( impulses.mFrictionCoefficient )
				? (std::max)( 0.0f, impulses.mFrictionCoefficient ) : 0.0f;
			const float body1Mass = GetContactBodyMass( body1 );
			const float body2Mass = GetContactBodyMass( body2 );
			const float inverseStep = 1.0f / RAGDOLL_FIXED_STEP;
			const float manifoldFrictionEnergy =
				std::isfinite( impulses.mFrictionEnergyAbsorbed )
				? (std::max)( 0.0f, impulses.mFrictionEnergyAbsorbed ) : 0.0f;

			// Jolt applies its linear friction constraints at the averaged
			// manifold friction center. Publish one snapshot there with the
			// aggregate solved normal load and measured manifold friction work.
			float totalNormalImpulse = 0.0f;
			for( uint32_t i = 0; i < contactCount; ++i )
			{
				const float impulse = std::isfinite( impulses.mNormalImpulses[i] )
					? (std::max)( 0.0f, impulses.mNormalImpulses[i] ) : 0.0f;
				totalNormalImpulse += impulse;
			}

			const float normalForce = totalNormalImpulse * inverseStep;
			if( !std::isfinite( normalForce ) ||
				!std::isfinite( manifoldFrictionEnergy ) ||
				!m_frictionSnapshots )
				return;

			m_frictionSnapshots->Record(
				body1.GetID(), body2.GetID(), impulses.mFrictionCenter, unitNormal,
				normalForce, manifoldFrictionEnergy, friction, body2Mass );
			m_frictionSnapshots->Record(
				body2.GetID(), body1.GetID(), impulses.mFrictionCenter, -unitNormal,
				normalForce, manifoldFrictionEnergy, friction, body1Mass );
		}

		void QueueSingleGrabContact( const Body &heldBody, const Body &otherBody,
			const Vec3 &intoContactNormal )
		{
			if( ( heldBody.GetObjectLayer() != DYNAMIC_PROP_OBJECT_LAYER &&
				  heldBody.GetObjectLayer() != HELD_DYNAMIC_PROP_OBJECT_LAYER ) ||
				heldBody.GetMotionType() != EMotionType::Dynamic ||
				otherBody.GetObjectLayer() == PLAYER_CONTROLLER_OBJECT_LAYER )
				return;
			const float normalLength = intoContactNormal.Length();
			if( !std::isfinite( normalLength ) || normalLength <= 0.0001f )
				return;

			float otherMass = FLT_MAX;
			if( otherBody.GetMotionType() == EMotionType::Dynamic )
			{
				const MotionProperties *motion = otherBody.GetMotionProperties();
				const float inverseMass = motion ? motion->GetInverseMass() : 0.0f;
				if( std::isfinite( inverseMass ) && inverseMass > 0.0f )
					otherMass = 1.0f / inverseMass;
			}
			m_grabContactSnapshots.Record(
				heldBody.GetID(), otherBody.GetID(),
				intoContactNormal / normalLength, otherMass );
		}

		void QueueGrabContacts( const Body &body1, const Body &body2,
			const ContactManifold &manifold )
		{
			if( manifold.mRelativeContactPointsOn1.empty() )
				return;
			// Jolt's manifold normal points from body 1 toward body 2.
			if( body1.GetObjectLayer() == DYNAMIC_PROP_OBJECT_LAYER ||
				body1.GetObjectLayer() == HELD_DYNAMIC_PROP_OBJECT_LAYER )
				QueueSingleGrabContact( body1, body2, manifold.mWorldSpaceNormal );
			if( body2.GetObjectLayer() == DYNAMIC_PROP_OBJECT_LAYER ||
				body2.GetObjectLayer() == HELD_DYNAMIC_PROP_OBJECT_LAYER )
				QueueSingleGrabContact( body2, body1, -manifold.mWorldSpaceNormal );
		}

		void QueueSeparationContactForBody(
			const Body &ragdollBody,
			const Body &otherBody,
			const Vec3 &outwardNormal )
		{
			const float normalLengthSq = outwardNormal.LengthSq();
			if( ragdollBody.GetMotionType() != EMotionType::Dynamic ||
				!std::isfinite( normalLengthSq ) || normalLengthSq < 0.5f )
				return;

			const uint64_t ragdollID = ragdollBody.GetUserData();
			if( ragdollID == 0 )
				return;
			if( otherBody.GetObjectLayer() == RAGDOLL_OBJECT_LAYER &&
				otherBody.GetUserData() == ragdollID )
				return;

			std::lock_guard<std::mutex> lock( m_mutex );
			if( m_separationContacts.size() >= RAGDOLL_MAX_CONTACT_CONSTRAINTS )
				return;

			NPCPhysicsPendingSeparationContact contact;
			contact.ragdollID = ragdollID;
			contact.bodyID = ragdollBody.GetID();
			contact.outwardNormal = outwardNormal;
			m_separationContacts.push_back( contact );
		}

		void QueueSeparationContacts(
			const Body &body1,
			const Body &body2,
			const ContactManifold &manifold )
		{
			if( manifold.mRelativeContactPointsOn1.empty() )
				return;

			const bool body1IsRagdoll =
				body1.GetObjectLayer() == RAGDOLL_OBJECT_LAYER;
			const bool body2IsRagdoll =
				body2.GetObjectLayer() == RAGDOLL_OBJECT_LAYER;
			if( body1IsRagdoll && body2IsRagdoll )
			{
				if( body1.GetUserData() == body2.GetUserData() )
					return;
				// Jolt's normal moves body 2 out of body 1. Invert it for
				// body 1, and keep it for body 2, so both records point outward.
				QueueSeparationContactForBody( body1, body2, -manifold.mWorldSpaceNormal );
				QueueSeparationContactForBody( body2, body1, manifold.mWorldSpaceNormal );
			}
			else if( body1IsRagdoll )
				QueueSeparationContactForBody( body1, body2, -manifold.mWorldSpaceNormal );
			else if( body2IsRagdoll )
				QueueSeparationContactForBody( body2, body1, manifold.mWorldSpaceNormal );
		}

		static bool IsContactDiagnosticMoreSevere(
			const NPCPhysicsPendingContactDiagnostic &a,
			const NPCPhysicsPendingContactDiagnostic &b )
		{
			if( a.penetrationDepth != b.penetrationDepth )
				return a.penetrationDepth > b.penetrationDepth;
			return a.closingSpeed > b.closingSpeed;
		}

		static bool IsSameContactDiagnostic(
			const NPCPhysicsPendingContactDiagnostic &contact,
			const BodyID &body1ID, const BodyID &body2ID,
			uint32_t subShapeID1, uint32_t subShapeID2 )
		{
			return contact.body1ID == body1ID &&
				contact.body2ID == body2ID &&
				contact.body1SubShapeID == subShapeID1 &&
				contact.body2SubShapeID == subShapeID2;
		}

		void QueuePendingContactDiagnostic(
			const NPCPhysicsPendingContactDiagnostic &diagnostic )
		{
			const size_t maxPendingContactDiagnostics = 512;
			if( m_contactDiagnostics.size() >= maxPendingContactDiagnostics )
				m_contactDiagnostics.erase( m_contactDiagnostics.begin() );
			m_contactDiagnostics.push_back( diagnostic );
		}

		void QueueRemovedContactDiagnostic( const SubShapeIDPair &pair )
		{
			const BodyID &body1ID = pair.GetBody1ID();
			const BodyID &body2ID = pair.GetBody2ID();
			const uint32_t subShapeID1 = pair.GetSubShapeID1().GetValue();
			const uint32_t subShapeID2 = pair.GetSubShapeID2().GetValue();

			std::lock_guard<std::mutex> lock( m_mutex );
			for( size_t i = 0; i < m_activeContactDiagnostics.size(); ++i )
			{
				NPCPhysicsPendingContactDiagnostic &active =
					m_activeContactDiagnostics[i];
				if( !IsSameContactDiagnostic(
						active, body1ID, body2ID, subShapeID1, subShapeID2 ) )
					continue;

				NPCPhysicsPendingContactDiagnostic ended = active;
				ended.removed = true;
				QueuePendingContactDiagnostic( ended );
				m_activeContactDiagnostics.erase(
					m_activeContactDiagnostics.begin() + i );
				return;
			}
		}

		void QueueContactDiagnostic(
			const Body &body1,
			const Body &body2,
			const ContactManifold &manifold )
		{
			const ObjectLayer layer1 = body1.GetObjectLayer();
			const ObjectLayer layer2 = body2.GetObjectLayer();
			const bool body1IsRagdoll = layer1 == RAGDOLL_OBJECT_LAYER;
			const bool body2IsRagdoll = layer2 == RAGDOLL_OBJECT_LAYER;
			if( !body1IsRagdoll && !body2IsRagdoll )
				return;

			const bool ragdollPair = body1IsRagdoll && body2IsRagdoll;
			const Body &ragdollBody = body1IsRagdoll ? body1 : body2;
			const Body &otherBody = body1IsRagdoll ? body2 : body1;
			const ObjectLayer otherLayer = body1IsRagdoll ? layer2 : layer1;
			if( ( !ragdollPair &&
				  otherLayer != WORLD_STATIC_OBJECT_LAYER &&
				  otherLayer != BRUSH_KINEMATIC_OBJECT_LAYER &&
				  otherLayer != PUSHABLE_KINEMATIC_OBJECT_LAYER &&
				  otherLayer != MOVABLE_KINEMATIC_OBJECT_LAYER ) ||
				ragdollBody.GetMotionType() != EMotionType::Dynamic ||
				( ragdollPair && otherBody.GetMotionType() != EMotionType::Dynamic ) ||
				manifold.mRelativeContactPointsOn1.empty() )
				return;

			const uint64_t ragdollID = ragdollBody.GetUserData();
			const uint64_t otherRagdollID = ragdollPair ? otherBody.GetUserData() : 0;
			if( ragdollID == 0 ||
				( ragdollPair && ( otherRagdollID == 0 || otherRagdollID == ragdollID ) ) ||
				!g_jphysContactDebugEnabled )
				return;

			const RVec3 contact = body1IsRagdoll
				? manifold.GetWorldSpaceContactPointOn1( 0 )
				: manifold.GetWorldSpaceContactPointOn2( 0 );
			const Vec3 manifoldNormal = manifold.mWorldSpaceNormal;
			const Vec3 relativeVelocity =
				body2.GetPointVelocity( contact ) - body1.GetPointVelocity( contact );
			const float closingSpeed =
				(std::max)( 0.0f, -relativeVelocity.Dot( manifoldNormal ) );
			if( !std::isfinite( manifold.mPenetrationDepth ) ||
				!std::isfinite( closingSpeed ) )
				return;

			NPCPhysicsPendingContactDiagnostic diagnostic;
			diagnostic.ragdollID = ragdollID;
			diagnostic.ragdollBodyID = ragdollBody.GetID();
			diagnostic.otherRagdollID = otherRagdollID;
			diagnostic.otherLayer = static_cast<int>( otherLayer );
			diagnostic.otherEntityIndex = !ragdollPair &&
				( otherLayer == BRUSH_KINEMATIC_OBJECT_LAYER ||
				  otherLayer == PUSHABLE_KINEMATIC_OBJECT_LAYER ||
				  otherLayer == MOVABLE_KINEMATIC_OBJECT_LAYER )
				? static_cast<int>( otherBody.GetUserData() ) : 0;
			diagnostic.penetrationDepth = manifold.mPenetrationDepth;
			diagnostic.closingSpeed = closingSpeed;
			diagnostic.sampleCount = 1;
			diagnostic.body1ID = body1.GetID();
			diagnostic.body2ID = body2.GetID();
			diagnostic.body1SubShapeID = manifold.mSubShapeID1.GetValue();
			diagnostic.body2SubShapeID = manifold.mSubShapeID2.GetValue();
			diagnostic.removed = false;
			diagnostic.contactPoint = Vec3(
				float( contact.GetX() ),
				float( contact.GetY() ),
				float( contact.GetZ() ) );
			// Jolt's manifold normal points in the direction that moves body 2
			// out of the collision. Orient this diagnostic normal toward the
			// ragdoll so its meaning is stable regardless of body ordering.
			diagnostic.normal = body1IsRagdoll ? -manifoldNormal : manifoldNormal;
			diagnostic.ragdollSubShapeID = body1IsRagdoll
				? manifold.mSubShapeID1.GetValue() : manifold.mSubShapeID2.GetValue();
			diagnostic.otherSubShapeID = body1IsRagdoll
				? manifold.mSubShapeID2.GetValue() : manifold.mSubShapeID1.GetValue();

			// Source's player shadow update checks the penetrating state and
			// inspects intersecting entities before reconciling movement.
			// Capture both Jolt bodies so we can diagnose overlap without
			// changing collision response.
			JPhys_CaptureContactShapeData(
				ragdollBody, diagnostic.ragdollCenterOfMass, diagnostic.ragdollRotation,
				diagnostic.ragdollBoundsMin, diagnostic.ragdollBoundsMax,
				diagnostic.ragdollShapeSubType );
			JPhys_CaptureContactShapeData(
				otherBody, diagnostic.otherCenterOfMass, diagnostic.otherRotation,
				diagnostic.otherBoundsMin, diagnostic.otherBoundsMax,
				diagnostic.otherShapeSubType );

			// Track one record per exact body/subshape contact. Persisted callbacks
			// refresh the last-known details and sample count without printing;
			// OnContactRemoved emits the matching end transition.
			const size_t maxActiveContactDiagnostics = 4096;
			std::lock_guard<std::mutex> lock( m_mutex );
			for( size_t i = 0; i < m_activeContactDiagnostics.size(); ++i )
			{
				NPCPhysicsPendingContactDiagnostic &active =
					m_activeContactDiagnostics[i];
				if( !IsSameContactDiagnostic(
						active, diagnostic.body1ID, diagnostic.body2ID,
						diagnostic.body1SubShapeID, diagnostic.body2SubShapeID ) )
					continue;

				if( active.sampleCount < 0xFFFFFFFFu )
					++active.sampleCount;
				if( IsContactDiagnosticMoreSevere( diagnostic, active ) )
				{
					diagnostic.sampleCount = active.sampleCount;
					active = diagnostic;
				}
				return;
			}

			if( m_activeContactDiagnostics.size() < maxActiveContactDiagnostics )
				m_activeContactDiagnostics.push_back( diagnostic );

			// A persisted callback can be the first one observed after debugging
			// is enabled mid-contact, so treat that first observation as a begin.
			QueuePendingContactDiagnostic( diagnostic );
		}

		void QueueMovableObjectImpact(
			const Body &body1,
			const Body &body2,
			const ContactManifold &manifold )
		{
			const ObjectLayer layer1 = body1.GetObjectLayer();
			const ObjectLayer layer2 = body2.GetObjectLayer();
			const bool body1IsRagdoll = layer1 == RAGDOLL_OBJECT_LAYER;
			const bool body2IsRagdoll = layer2 == RAGDOLL_OBJECT_LAYER;
			if( body1IsRagdoll == body2IsRagdoll )
				return;

			const Body &ragdollBody = body1IsRagdoll ? body1 : body2;
			const Body &movableBody = body1IsRagdoll ? body2 : body1;
			const ObjectLayer movableLayer = movableBody.GetObjectLayer();
			if( ( movableLayer != PUSHABLE_KINEMATIC_OBJECT_LAYER &&
				  movableLayer != MOVABLE_KINEMATIC_OBJECT_LAYER ) ||
				ragdollBody.GetMotionType() != EMotionType::Dynamic ||
				movableBody.GetMotionType() != EMotionType::Kinematic ||
				manifold.mRelativeContactPointsOn1.empty() )
				return;

			const int entityIndex = static_cast<int>( movableBody.GetUserData() );
			if( entityIndex <= 0 || !gpGlobals ||
				entityIndex >= gpGlobals->maxEntities )
				return;

			const RVec3 contact = body1IsRagdoll
				? manifold.GetWorldSpaceContactPointOn1( 0 )
				: manifold.GetWorldSpaceContactPointOn2( 0 );
			// The manifold normal points from body 1 to body 2. Orient it
			// from the ragdoll toward the GoldSrc-owned movable entity.
			const Vec3 pushDirection = body1IsRagdoll
				? manifold.mWorldSpaceNormal
				: -manifold.mWorldSpaceNormal;
			const Vec3 ragdollVelocity = ragdollBody.GetPointVelocity( contact );
			const Vec3 movableVelocity = movableBody.GetPointVelocity( contact );
			const float approachSpeed =
				( ragdollVelocity - movableVelocity ).Dot( pushDirection );
			if( !std::isfinite( approachSpeed ) || approachSpeed < 1.0f )
				return;

			NPCPhysicsPendingMovableImpact event;
			event.entityIndex = entityIndex;
			event.bodyID = movableBody.GetID();
			const RVec3 movableCenter = movableBody.GetCenterOfMassPosition();
			event.ragdollPointVelocity = ragdollVelocity;
			event.pushDirection = pushDirection;
			event.contactArm = Vec3(
				float( contact.GetX() - movableCenter.GetX() ),
				float( contact.GetY() - movableCenter.GetY() ),
				float( contact.GetZ() - movableCenter.GetZ() ) );
			event.approachSpeed = approachSpeed;

			std::lock_guard<std::mutex> lock( m_mutex );
			m_movableImpacts.push_back( event );
		}



		void RequestSolvedContactReporting(
			const Body &body1,
			const Body &body2,
			ContactSettings &settings ) const
		{
			const bool body1IsPlayer =
				body1.GetObjectLayer() == PLAYER_CONTROLLER_OBJECT_LAYER;
			const bool body2IsPlayer =
				body2.GetObjectLayer() == PLAYER_CONTROLLER_OBJECT_LAYER;
			if( body1IsPlayer != body2IsPlayer )
			{
				const Body &playerBody = body1IsPlayer ? body1 : body2;
				if( playerBody.GetMotionType() == EMotionType::Dynamic )
					settings.mReportContactSolved = true;
			}

			// General friction snapshots are needed by every Jolt-owned
			// dynamic object, including contacts against static world geometry.
			const ObjectLayer layer1 = body1.GetObjectLayer();
			const ObjectLayer layer2 = body2.GetObjectLayer();
			const bool body1IsJoltObject =
				layer1 == DYNAMIC_PROP_OBJECT_LAYER ||
				layer1 == HELD_DYNAMIC_PROP_OBJECT_LAYER ||
				layer1 == RAGDOLL_OBJECT_LAYER;
			const bool body2IsJoltObject =
				layer2 == DYNAMIC_PROP_OBJECT_LAYER ||
				layer2 == HELD_DYNAMIC_PROP_OBJECT_LAYER ||
				layer2 == RAGDOLL_OBJECT_LAYER;
			if( ( body1IsJoltObject && body1.GetMotionType() == EMotionType::Dynamic ) ||
				( body2IsJoltObject && body2.GetMotionType() == EMotionType::Dynamic ) )
				settings.mReportContactSolved = true;
		}

		void QueuePlayerControllerSolvedContact(
			const Body &body1,
			const Body &body2,
			const ContactImpulses &impulses )
		{
			const bool body1IsPlayer =
				body1.GetObjectLayer() == PLAYER_CONTROLLER_OBJECT_LAYER;
			const bool body2IsPlayer =
				body2.GetObjectLayer() == PLAYER_CONTROLLER_OBJECT_LAYER;
			if( body1IsPlayer == body2IsPlayer )
				return;

			const Body &playerBody = body1IsPlayer ? body1 : body2;
			const Body &otherBody = body1IsPlayer ? body2 : body1;
			if( playerBody.GetMotionType() != EMotionType::Dynamic )
				return;

			// Queue every solved player contact for Source-style controller
			// impulse clipping. Only genuinely simulated, independently moving
			// physboxes/ragdolls satisfy Source's IsInContact() policy and may
			// request player-shadow reconciliation.
			const ObjectLayer otherLayer = otherBody.GetObjectLayer();
			const bool isSimulatedPhysicsContact =
				otherBody.GetMotionType() == EMotionType::Dynamic &&
				( otherLayer == DYNAMIC_PROP_OBJECT_LAYER ||
				  otherLayer == HELD_DYNAMIC_PROP_OBJECT_LAYER ||
				  otherLayer == RAGDOLL_OBJECT_LAYER );

			const int playerEntityIndex = static_cast<int>( playerBody.GetUserData() );
			if( playerEntityIndex <= 0 || !gpGlobals ||
				playerEntityIndex >= gpGlobals->maxEntities )
				return;
			edict_t *player = INDEXENT( playerEntityIndex );
			if( !player || player->free ||
				!( player->v.flags & FL_CLIENT ) )
				return;


			// The manifold normal points from body 1 toward body 2. Orient it
			// from the player shadow into the contacted object, as Source's
			// CPlayerController does for each friction snapshot.
			Vec3 pushDirection = body1IsPlayer
				? impulses.mWorldSpaceNormal : -impulses.mWorldSpaceNormal;
			const float normalLength = pushDirection.Length();
			if( !std::isfinite( normalLength ) || normalLength < 0.5f )
				return;
			pushDirection /= normalLength;

			NPCPhysicsPendingPlayerControllerContact event;
			event.playerEntityIndex = playerEntityIndex;
			event.playerBodyID = playerBody.GetID();
			event.otherBodyID = otherBody.GetID();
			event.pushDirection = pushDirection;
			event.isSimulatedPhysicsContact = isSimulatedPhysicsContact;
			const MotionProperties *playerMotion = playerBody.GetMotionProperties();
			if( !playerMotion )
				return;
			event.playerInverseMass = playerMotion->GetInverseMass();
			event.numContactPoints = impulses.mNumContactPoints;
			for( uint32_t i = 0; i < impulses.mNumContactPoints &&
				i < ContactImpulses::cMaxContactPoints; ++i )
			{
				const float impulse = impulses.mNormalImpulses[i];
				if( std::isfinite( impulse ) )
					event.normalImpulse = (std::max)( event.normalImpulse, (std::max)( 0.0f, impulse ) );
			}
			event.frictionImpulse1 = std::isfinite( impulses.mFrictionImpulse1 )
				? impulses.mFrictionImpulse1 : 0.0f;
			event.frictionImpulse2 = std::isfinite( impulses.mFrictionImpulse2 )
				? impulses.mFrictionImpulse2 : 0.0f;
			event.angularFrictionImpulse = std::isfinite( impulses.mAngularFrictionImpulse )
			? impulses.mAngularFrictionImpulse : 0.0f;

			if( !std::isfinite( event.playerInverseMass ) ||
				event.playerInverseMass <= 0.0f )
				return;

			std::lock_guard<std::mutex> lock( m_mutex );
			if( m_playerControllerContacts.size() < RAGDOLL_MAX_CONTACT_CONSTRAINTS )
				m_playerControllerContacts.push_back( event );
		}

		std::mutex m_mutex;
		std::vector<NPCPhysicsPendingCollisionDamage> m_pending;
		std::vector<NPCPhysicsPendingSeparationContact> m_separationContacts;
		std::vector<NPCPhysicsPendingContactDiagnostic> m_contactDiagnostics;
		std::vector<NPCPhysicsPendingContactDiagnostic> m_activeContactDiagnostics;
		std::vector<NPCPhysicsPendingPlayerControllerContact> m_playerControllerContacts;
		JoltPhysicsBackend::ContactSnapshotCache m_grabContactSnapshots;
		JoltPhysicsBackend::FrictionSnapshotCache *m_frictionSnapshots = nullptr;

		std::vector<NPCPhysicsPendingMovableImpact> m_movableImpacts;
	};

	// The creation path logs restored velocities before the diagnostic helper's
	// implementation later in this file.
	static void NPCPhysics_LogRagdollVelocitySummary(
		const char *stage,
		edict_t *ent,
		const NPCPhysicsRagdoll &ragdoll );

	struct JoltPhysicsWorld
	{
		RagdollBroadPhaseLayers broadPhaseLayers;
		RagdollObjectLayerFilter objectLayerFilter;
		RagdollBroadPhaseFilter broadPhaseFilter;
		NPCPhysicsContactListener contactListener;
		PhysicsSystem *system;
		std::unique_ptr<JoltPhysicsBackend::PhysicsEnvironment> environment;
		JobSystemSingleThreaded *jobs;
		TempAllocatorImpl *tempAllocator;
		void *runtime;
		float fixedAccumulator;
		float nextActiveReportTime;
		float nextSpeedsReportTime;
		float nextConstraintReportTime;
		bool initialized;

		JoltPhysicsWorld()
			: system( NULL ),
			  jobs( NULL ),
			  tempAllocator( NULL ),
			  runtime( NULL ),
			  fixedAccumulator( 0.0f ),
			  nextActiveReportTime( 0.0f ),
			  nextSpeedsReportTime( 0.0f ),
			  nextConstraintReportTime( 0.0f ),
			  initialized( false )
		{
		}
	};

	static JoltPhysicsWorld g_jphysWorld;
	static std::vector<NPCPhysicsRagdoll> g_ragdolls;
	static std::vector<NPCPhysicsRetiringCorpse> g_retiringCorpses;
	static std::vector<NPCPhysicsCachedRagdollDefinition> g_ragdollDefinitionCache;
	static std::vector<NPCPhysicsLivePose> g_livePoses;
	static std::vector<NPCPhysicsProjectileSweep> g_projectileSweeps;
	static int g_nextRagdollID = 1;
	static int g_msgRagdollPose = 0;
	static int g_msgRagdollImpact = 0;
	static xash_server_physics_api_s *g_serverPhysicsAPI = NULL;
	static xash_jphys_module_api_t *g_jphysModule = NULL;
	static xash_world_collision_mesh_api_s *g_worldCollisionMeshAPI = NULL;
	static xash_brush_collision_mesh_api_s *g_brushCollisionMeshAPI = NULL;
	static xash_world_collision_mesh_material_api_s *g_worldCollisionMeshMaterialAPI = NULL;
	static xash_brush_collision_mesh_material_api_s *g_brushCollisionMeshMaterialAPI = NULL;
	static std::vector<unsigned char> g_jphysSidecarData;
	static bool g_jphysSidecarLoadAttempted = false;
	static std::vector<NPCPhysicsBrushModelShape> g_brushModelShapes;
	static std::vector<NPCPhysicsBSPBrushModelShape> g_dynamicPropModelShapes;
	static std::vector<NPCPhysicsBrushCollider> g_brushColliders;
	static std::vector<NPCPhysicsActorCollider> g_actorColliders;
	static std::vector<NPCPhysicsDynamicProp> g_dynamicProps;
	static std::vector<NPCPhysicsPlayerGrab> g_playerGrabs;
	static std::vector<NPCPhysicsPlayerGrabInputBlock> g_playerGrabInputBlocks;
	static std::vector<NPCPhysicsTraceHullShape> g_traceHullShapes;
	static bool g_brushCollisionUnavailableLogged = false;
	static bool g_brushCollisionStatusLogged = false;
	static BodyID g_worldCollisionBodyID;
	static Ref<Shape> g_worldCollisionShape;
	static bool g_worldCollisionReady = false;

	static cvar_t g_svJPhysGameplayEnabled = { "sv_jphys_gameplay_enabled", "1", FCVAR_SERVER | FCVAR_ARCHIVE };
	static cvar_t g_svJPhysRagdollMass = { "sv_jphys_ragdoll_mass", "0", FCVAR_SERVER };
	static cvar_t g_svJPhysBulletScale = { "sv_jphys_bullet_scale", "1.0", FCVAR_SERVER };
	static cvar_t g_svJPhysCrowbarScale = { "sv_jphys_crowbar_scale", "1.0", FCVAR_SERVER };
	static cvar_t g_svJPhysCrossbowScale = { "sv_jphys_crossbow_scale", "1.0", FCVAR_SERVER };
	static cvar_t g_svJPhysBlastScale = { "sv_jphys_blast_scale", "1.0", FCVAR_SERVER };
	static cvar_t g_svJPhysImpactDamageScale = { "sv_jphys_impact_damage_scale", "0.25", FCVAR_SERVER };
	static cvar_t g_svJPhysPlayerPushMass = { "sv_jphys_player_push_mass", "350", FCVAR_SERVER };
	static cvar_t g_svJPhysPlayerPushSpeed = { "sv_jphys_player_push_speed", "50", FCVAR_SERVER };
	static cvar_t g_svJPhysPushScale = { "sv_jphys_push_scale", "1.0", FCVAR_SERVER };
	static cvar_t g_svJPhysRagdollImpactScale = { "sv_jphys_ragdoll_impact_scale", "1.0", FCVAR_SERVER };
	static cvar_t g_svJPhysPlayerThrowForce = { "sv_jphys_player_throw_force", "1000", FCVAR_SERVER | FCVAR_ARCHIVE };
	static cvar_t g_svJPhysRagdollSleepAfterTime = { "sv_jphys_ragdoll_sleep_after_time", "5.0", FCVAR_SERVER };
	static cvar_t g_svJPhysMaxRagdolls = { "sv_jphys_max_ragdolls", "8", FCVAR_SERVER | FCVAR_ARCHIVE };
	static cvar_t g_svJPhysMaxImportantRagdolls = { "sv_jphys_max_important_ragdolls", "2", FCVAR_SERVER };
	static cvar_t g_svJPhysFadeOnRetire = { "sv_jphys_fade_on_retire", "1", FCVAR_SERVER };
	static cvar_t g_svJPhysLowViolence = { "sv_jphys_low_violence", "0", FCVAR_SERVER | FCVAR_ARCHIVE };
	static cvar_t g_svJPhysFadeTime = { "sv_jphys_fade_time", "2.0", FCVAR_SERVER };
	static cvar_t g_svJPhysDebug = { "sv_jphys_debug", "0", FCVAR_SERVER };

	// Source-style controls backed by the current Jolt integration.
	static cvar_t g_svJPhysTimeScale = { "sv_jphys_timescale", "1.0", FCVAR_SERVER };
	static cvar_t g_svJPhysMaxSubsteps = { "sv_jphys_max_substeps", "8", FCVAR_SERVER };
	static cvar_t g_svJPhysPositionSteps = { "sv_jphys_position_steps", "8", FCVAR_SERVER };
	static cvar_t g_svJPhysVelocitySteps = { "sv_jphys_velocity_steps", "10", FCVAR_SERVER };
	static cvar_t g_svJPhysSleep = { "sv_jphys_sleep", "1", FCVAR_SERVER };
	static cvar_t g_svJPhysDebugContacts = { "sv_jphys_debug_contacts", "0", FCVAR_SERVER };
	static cvar_t g_svJPhysDebugGrabs = { "sv_jphys_debug_grabs", "0", FCVAR_SERVER };
	static cvar_t g_svJPhysPlayerGrabFullRadius = { "sv_jphys_player_grab_full_radius", "0", FCVAR_SERVER | FCVAR_ARCHIVE };
	static cvar_t g_svJPhysDebugPlayers = { "sv_jphys_debug_players", "0", FCVAR_SERVER };
	static cvar_t g_svJPhysDebugConstraints = { "sv_jphys_debug_constraints", "0", FCVAR_SERVER };
	static cvar_t g_svJPhysShowActive = { "sv_jphys_show_active", "0", FCVAR_SERVER };
	static cvar_t g_svJPhysSpeeds = { "sv_jphys_speeds", "0", FCVAR_SERVER };

	static float JPhys_GetCvar( const char *name, float fallback )
	{
		if( !g_engfuncs.pfnCVarGetFloat )
			return fallback;

		return g_engfuncs.pfnCVarGetFloat( name );
	}

	static float JPhys_GetRagdollImpactScale()
	{
		float scale = JPhys_GetCvar( "sv_jphys_ragdoll_impact_scale", 1.0f );
		if( !std::isfinite( scale ) )
			scale = 1.0f;
		return (std::max)( 0.0f, (std::min)( scale, 4.0f ) );
	}

	static int JPhys_GetBoundedCvarInt(
		const char *name, float fallback, int minimum, int maximum )
	{
		float value = JPhys_GetCvar( name, fallback );
		if( !std::isfinite( value ) )
			value = fallback;
		value = (std::max)(
			static_cast<float>( minimum ),
			(std::min)( static_cast<float>( maximum ), value ) );
		return static_cast<int>( value );
	}

	static void JPhys_UpdateSolverSettings()
	{
		if( !g_jphysWorld.system )
			return;

		PhysicsSettings settings = g_jphysWorld.system->GetPhysicsSettings();
		const uint32_t positionSteps = static_cast<uint32_t>(
			JPhys_GetBoundedCvarInt( "sv_jphys_position_steps", 8.0f, 1, 16 ) );
		const uint32_t velocitySteps = static_cast<uint32_t>(
			JPhys_GetBoundedCvarInt( "sv_jphys_velocity_steps", 10.0f, 2, 20 ) );
		const bool allowSleeping =
			JPhys_GetCvar( "sv_jphys_sleep", 1.0f ) >= 0.5f;

		if( settings.mNumPositionSteps != positionSteps ||
			settings.mNumVelocitySteps != velocitySteps ||
			settings.mAllowSleeping != allowSleeping )
		{
			const bool wasSleepingAllowed = settings.mAllowSleeping;
			settings.mNumPositionSteps = positionSteps;
			settings.mNumVelocitySteps = velocitySteps;
			settings.mAllowSleeping = allowSleeping;
			g_jphysWorld.system->SetPhysicsSettings( settings );

			if( wasSleepingAllowed && !allowSleeping )
			{
				BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
				for( size_t r = 0; r < g_ragdolls.size(); ++r )
				{
					if( !g_ragdolls[r].physicsRagdoll.GetPtr() )
						continue;
					for( int body = 0; body < g_ragdolls[r].bodyCount; ++body )
					{
						const BodyID id = g_ragdolls[r].physicsRagdoll->GetBodyID( body );
						if( !id.IsInvalid() && bodyInterface.IsAdded( id ) )
							bodyInterface.ActivateBody( id );
					}
				}
				for( size_t p = 0; p < g_dynamicProps.size(); ++p )
				{
					const BodyID id = g_dynamicProps[p].GetBodyID();
					if( !id.IsInvalid() && bodyInterface.IsAdded( id ) )
						bodyInterface.ActivateBody( id );
				}
			}

			ALERT(
				at_console,
				"[Jolt physics] Solver settings: position-steps=%u velocity-steps=%u sleeping=%s.\n",
				positionSteps, velocitySteps, allowSleeping ? "enabled" : "disabled"
			);
		}
	}

	static bool JPhysGameplayEnabled()
	{
		return JPhys_GetCvar( "sv_jphys_gameplay_enabled", 1.0f ) >= 0.5f;
	}

	// Source's default NPC physics impact table is keyed by squared velocity
	// lost during contact. Keep its thresholds with a conservative scale so
	// ordinary corpse settling does not repeatedly cause damage.
	static float NPCPhysics_CalculateCollisionDamage( float velocityLoss )
	{
		const float scale = JPhys_GetCvar(
			"sv_jphys_impact_damage_scale", 0.25f );
		if( !std::isfinite( velocityLoss ) || velocityLoss <= 0.0f ||
			!std::isfinite( scale ) || scale <= 0.0f )
			return 0.0f;

		const float impactEnergy = velocityLoss * velocityLoss * scale;
		if( impactEnergy < 150.0f * 150.0f )
			return 0.0f;
		if( impactEnergy < 250.0f * 250.0f )
			return 5.0f;
		if( impactEnergy < 350.0f * 350.0f )
			return 10.0f;
		if( impactEnergy < 500.0f * 500.0f )
			return 50.0f;
		if( impactEnergy < 1000.0f * 1000.0f )
			return 100.0f;
		return 500.0f;
	}

	static bool NPCPhysics_RagdollSetupFailed( const char *reason )
	{
		ALERT( at_console, "[Jolt physics] Ragdoll setup failed: %s.\n", reason );
		return false;
	}

	static bool NPCPhysics_IsEligibleMonster( edict_t *ent )
	{
		return ent && !ent->free &&
			( ent->v.flags & FL_MONSTER ) != 0 &&
			( ent->v.flags & ( FL_CLIENT | FL_KILLME | FL_DORMANT ) ) == 0;
	}

	// Half-Life's CLASS_PLAYER_ALLY is the closest equivalent to Source's
	// important-NPC classification. Keep those corpses in their own LRU pool.
	static bool NPCPhysics_IsImportantRagdollEntity( edict_t *ent )
	{
		if( !ent || ent->free )
			return false;
		CBaseMonster *monster = static_cast<CBaseMonster *>( CBaseEntity::Instance( ent ) );
		return monster && monster->Classify() == CLASS_PLAYER_ALLY;
	}

	static const NPCPhysicsRagdollDefinition *NPCPhysics_GetRagdollDefinition(
		edict_t *ent, bool reportErrors );

	static bool JPhys_Initialize()
	{
		if( g_jphysWorld.initialized )
			return true;

		// The engine owns libjphys and supplies its versioned factory through
		// pfnGetNativeObject. The module creates and owns the Jolt runtime.
		if( !g_jphysModule || !g_jphysModule->CreateRuntime ||
			!g_jphysModule->SetContactListener || !g_jphysModule->DestroyRuntime )
		{
			ALERT( at_console, "[Jolt physics] Engine-loaded libjphys module is unavailable.\n" );
			return false;
		}

		xash_jphys_runtime_desc_t runtimeDesc = {};
		runtimeDesc.struct_size = sizeof( runtimeDesc );
		runtimeDesc.max_bodies = RAGDOLL_MAX_BODIES;
		runtimeDesc.max_body_pairs = RAGDOLL_MAX_BODY_PAIRS;
		runtimeDesc.max_contact_constraints = RAGDOLL_MAX_CONTACT_CONSTRAINTS;
		runtimeDesc.broad_phase_layer_interface = &g_jphysWorld.broadPhaseLayers;
		runtimeDesc.object_vs_broad_phase_filter = &g_jphysWorld.broadPhaseFilter;
		runtimeDesc.object_layer_pair_filter = &g_jphysWorld.objectLayerFilter;

		xash_jphys_runtime_handles_t runtimeHandles = {};
		runtimeHandles.struct_size = sizeof( runtimeHandles );
		if( !g_jphysModule->CreateRuntime( &runtimeDesc, &runtimeHandles ) ||
			!runtimeHandles.runtime || !runtimeHandles.physics_system ||
			!runtimeHandles.temp_allocator || !runtimeHandles.job_system )
		{
			if( runtimeHandles.runtime )
				g_jphysModule->DestroyRuntime( runtimeHandles.runtime );
			ALERT( at_console, "[Jolt physics] libjphys could not create a Jolt runtime.\n" );
			return false;
		}

		g_jphysWorld.runtime = runtimeHandles.runtime;
		g_jphysWorld.system = static_cast<PhysicsSystem *>( runtimeHandles.physics_system );
		g_jphysWorld.tempAllocator = static_cast<TempAllocatorImpl *>( runtimeHandles.temp_allocator );
		g_jphysWorld.jobs = static_cast<JobSystemSingleThreaded *>( runtimeHandles.job_system );

		// Jolt's documented defaults assume meters. The bridge intentionally
		// uses GoldSrc inches throughout (including sv_gravity=800), so scale
		// every linear tolerance and squared-distance threshold to that space.
		PhysicsSettings sourceUnitSettings = g_jphysWorld.system->GetPhysicsSettings();
		const float sourceScale = RAGDOLL_SOURCE_UNITS_PER_METER;
		const float sourceScaleSquared = sourceScale * sourceScale;
		sourceUnitSettings.mSpeculativeContactDistance *= sourceScale;
		sourceUnitSettings.mPenetrationSlop *= sourceScale;
		sourceUnitSettings.mManifoldTolerance *= sourceScale;
		sourceUnitSettings.mMaxPenetrationDistance *= sourceScale;
		sourceUnitSettings.mMinVelocityForRestitution *= sourceScale;
		sourceUnitSettings.mPointVelocitySleepThreshold *= sourceScale;
		sourceUnitSettings.mBodyPairCacheMaxDeltaPositionSq *= sourceScaleSquared;
		sourceUnitSettings.mContactPointPreserveLambdaMaxDistSq *= sourceScaleSquared;
		sourceUnitSettings.mInternalEdgeRemovalVertexToleranceSq *= sourceScaleSquared;

		// GoldSrc ragdolls use relatively small convex hulls in inch-sized
		// coordinates. Tighten Jolt's default penetration allowance (0.02 m)
		// so resting bodies do not visibly sink almost 0.8 inches into walls.
		sourceUnitSettings.mPenetrationSlop = 0.005f * sourceScale;
		// Apply a little more of each residual contact error per update. Keep
		// this below 1.0 so corner contacts still converge over solver steps.
		sourceUnitSettings.mBaumgarte = 0.3f;
		// LinearCast bodies should not be allowed to travel as deeply into a
		// surface before the cast is considered penetrative.
		sourceUnitSettings.mLinearCastMaxPenetration = 0.10f;
		// Ragdoll joint constraints also request 8 steps; match the global
		// setting so contacts without an active joint override get the same
		// position-solver budget.
		sourceUnitSettings.mNumPositionSteps = static_cast<uint32_t>(
			JPhys_GetBoundedCvarInt( "sv_jphys_position_steps", 8.0f, 1, 16 ) );
		sourceUnitSettings.mNumVelocitySteps = static_cast<uint32_t>(
			JPhys_GetBoundedCvarInt( "sv_jphys_velocity_steps", 10.0f, 2, 20 ) );
		sourceUnitSettings.mAllowSleeping =
			JPhys_GetCvar( "sv_jphys_sleep", 1.0f ) >= 0.5f;
		g_jphysWorld.system->SetPhysicsSettings( sourceUnitSettings );
		g_jphysModule->SetContactListener( g_jphysWorld.runtime, &g_jphysWorld.contactListener );

		g_jphysWorld.system->SetGravity( Vec3( 0.0f, 0.0f, -800.0f ) );
		g_jphysWorld.environment.reset(
			new JoltPhysicsBackend::PhysicsEnvironment( *g_jphysWorld.system ) );
		g_jphysWorld.contactListener.SetFrictionSnapshotCache(
			&g_jphysWorld.environment->GetFrictionSnapshotCache() );
		ALERT(
			at_console,
			"[Jolt physics] Jolt GoldSrc-unit scaling: units/m=%.3f max-penetration-correction=%.2f penetration-slop=%.2f speculative-distance=%.2f baumgarte=%.2f linear-cast-max-penetration=%.2f position-steps=%u velocity-steps=%u.\n",
			sourceScale,
			sourceUnitSettings.mMaxPenetrationDistance,
			sourceUnitSettings.mPenetrationSlop,
			sourceUnitSettings.mSpeculativeContactDistance,
			sourceUnitSettings.mBaumgarte,
			sourceUnitSettings.mLinearCastMaxPenetration,
			sourceUnitSettings.mNumPositionSteps,
			sourceUnitSettings.mNumVelocitySteps
		);
		g_jphysWorld.fixedAccumulator = 0.0f;
		g_jphysWorld.nextActiveReportTime = 0.0f;
		g_jphysWorld.nextSpeedsReportTime = 0.0f;
		g_jphysWorld.nextConstraintReportTime = 0.0f;
		g_jphysWorld.initialized = true;
		return true;
	}

	static Quat JPhys_AnglesToQuaternion( const ::Vector &angles )
	{
		const float halfPitch = angles[0] * RAGDOLL_DEGREES_TO_RADIANS * 0.5f;
		const float halfYaw = angles[1] * RAGDOLL_DEGREES_TO_RADIANS * 0.5f;
		const float halfRoll = angles[2] * RAGDOLL_DEGREES_TO_RADIANS * 0.5f;

		const float sp = sinf( halfPitch );
		const float cp = cosf( halfPitch );
		const float sy = sinf( halfYaw );
		const float cy = cosf( halfYaw );
		const float sr = sinf( halfRoll );
		const float cr = cosf( halfRoll );

		// GoldSrc AngleQuaternion order: pitch, yaw, roll.
		Quat result(
			sr * cp * cy - cr * sp * sy,
			cr * sp * cy + sr * cp * sy,
			cr * cp * sy - sr * sp * cy,
			cr * cp * cy + sr * sp * sy
		);
		return result.Normalized();
	}

	static Vec3 JPhys_CrossProduct( const Vec3 &a, const Vec3 &b )
	{
		return Vec3(
			a.GetY() * b.GetZ() - a.GetZ() * b.GetY(),
			a.GetZ() * b.GetX() - a.GetX() * b.GetZ(),
			a.GetX() * b.GetY() - a.GetY() * b.GetX()
		);
	}

	static float JPhys_RotationComponent( const Vec3 &value, int axis )
	{
		switch( axis )
		{
		case 0: return value.GetX();
		case 1: return value.GetY();
		default: return value.GetZ();
		}
	}

	static void JPhys_OrthogonalizeRotationBasis(
		Vec3 basis[3],
		int column )
	{
		const int index0 = column;
		const int index1 = ( column + 1 ) % 3;
		const int index2 = ( column + 2 ) % 3;

		// This is Valve's MatrixOrthogonalize ordering. The column being
		// aligned is preserved; the other two are rebuilt around it.
		basis[index2] = JPhys_CrossProduct(
			basis[index0], basis[index1] );
		basis[index1] = JPhys_CrossProduct(
			basis[index2], basis[index0] );

		const float length2 = basis[index2].Length();
		const float length1 = basis[index1].Length();
		if( length2 > 0.000001f && std::isfinite( length2 ) )
			basis[index2] *= 1.0f / length2;
		if( length1 > 0.000001f && std::isfinite( length1 ) )
			basis[index1] *= 1.0f / length1;
	}

	static Quat JPhys_QuaternionFromRotationBasis( const Vec3 basis[3] )
	{
		// The three vectors are the matrix columns, matching AngleMatrix.
		const float m00 = basis[0].GetX();
		const float m01 = basis[1].GetX();
		const float m02 = basis[2].GetX();
		const float m10 = basis[0].GetY();
		const float m11 = basis[1].GetY();
		const float m12 = basis[2].GetY();
		const float m20 = basis[0].GetZ();
		const float m21 = basis[1].GetZ();
		const float m22 = basis[2].GetZ();

		const float trace = m00 + m11 + m22;
		float x, y, z, w;
		if( trace > 0.0f )
		{
			const float scale = sqrtf( trace + 1.0f ) * 2.0f;
			w = 0.25f * scale;
			x = ( m21 - m12 ) / scale;
			y = ( m02 - m20 ) / scale;
			z = ( m10 - m01 ) / scale;
		}
		else if( m00 > m11 && m00 > m22 )
		{
			const float scale = sqrtf( (std::max)( 0.0f,
				1.0f + m00 - m11 - m22 ) ) * 2.0f;
			if( scale <= 0.000001f )
				return Quat::sIdentity();
			w = ( m21 - m12 ) / scale;
			x = 0.25f * scale;
			y = ( m01 + m10 ) / scale;
			z = ( m02 + m20 ) / scale;
		}
		else if( m11 > m22 )
		{
			const float scale = sqrtf( (std::max)( 0.0f,
				1.0f + m11 - m00 - m22 ) ) * 2.0f;
			if( scale <= 0.000001f )
				return Quat::sIdentity();
			w = ( m02 - m20 ) / scale;
			x = ( m01 + m10 ) / scale;
			y = 0.25f * scale;
			z = ( m12 + m21 ) / scale;
		}
		else
		{
			const float scale = sqrtf( (std::max)( 0.0f,
				1.0f + m22 - m00 - m11 ) ) * 2.0f;
			if( scale <= 0.000001f )
				return Quat::sIdentity();
			w = ( m10 - m01 ) / scale;
			x = ( m02 + m20 ) / scale;
			y = ( m12 + m21 ) / scale;
			z = 0.25f * scale;
		}

		return Quat( x, y, z, w ).Normalized();
	}

	static Quat JPhys_AlignCarryRotation(
		const Quat &rotationInPlayerSpace )
	{
		const float cosineAlignAngle = 0.866025403784f; // DOT_30DEGREE
		Vec3 basis[3] =
		{
			rotationInPlayerSpace * Vec3( 1.0f, 0.0f, 0.0f ),
			rotationInPlayerSpace * Vec3( 0.0f, 1.0f, 0.0f ),
			rotationInPlayerSpace * Vec3( 0.0f, 0.0f, 1.0f )
		};

		// Exact AlignAngles traversal: align Z first, then Y, then X.
		for( int column = 2; column >= 0; --column )
		{
			for( int axis = 0; axis < 3; ++axis )
			{
				const float component =
					JPhys_RotationComponent( basis[column], axis );
				if( fabsf( component ) > cosineAlignAngle )
				{
					const float sign = component < 0.0f ? -1.0f : 1.0f;
					if( axis == 0 )
						basis[column] = Vec3( sign, 0.0f, 0.0f );
					else if( axis == 1 )
						basis[column] = Vec3( 0.0f, sign, 0.0f );
					else
						basis[column] = Vec3( 0.0f, 0.0f, sign );

					JPhys_OrthogonalizeRotationBasis( basis, column );
					break;
				}
			}
		}

		return JPhys_QuaternionFromRotationBasis( basis );
	}

	static bool NPCPhysics_GetStudioHeader( edict_t *ent, studiohdr_t **headerOut, bool reportErrors = false )
	{
		if( !ent || !headerOut || !g_engfuncs.pfnGetModelPtr )
			return reportErrors ? NPCPhysics_RagdollSetupFailed( "studio model lookup is unavailable" ) : false;

		studiohdr_t *header = reinterpret_cast<studiohdr_t *>( GET_MODEL_PTR( ent ) );
		if( !header )
			return reportErrors ? NPCPhysics_RagdollSetupFailed( "NPC has no loaded studio model" ) : false;

		if( header->ident != IDSTUDIOHEADER || header->version != STUDIO_VERSION )
			return reportErrors ? NPCPhysics_RagdollSetupFailed( "NPC studio model has an unsupported header or version" ) : false;

		if( header->length < (int)sizeof( studiohdr_t ) ||
			header->numbones < 1 ||
			header->numbones > MAXSTUDIOBONES ||
			header->boneindex < (int)sizeof( studiohdr_t ) )
			return reportErrors ? NPCPhysics_RagdollSetupFailed( "NPC studio bone table is invalid" ) : false;

		const size_t length = static_cast<size_t>( header->length );
		const size_t boneOffset = static_cast<size_t>( header->boneindex );
		const size_t boneBytes = static_cast<size_t>( header->numbones ) * sizeof( mstudiobone_t );
		if( boneOffset > length || boneBytes > length - boneOffset )
			return reportErrors ? NPCPhysics_RagdollSetupFailed( "NPC studio bone table exceeds model bounds" ) : false;

		*headerOut = header;
		return true;
	}

	static int NPCPhysics_AllocateRagdollID()
	{
		int result = g_nextRagdollID++;
		if( g_nextRagdollID > 30000 )
			g_nextRagdollID = 1;
		if( result <= 0 )
			result = 1;
		return result;
	}

	static void NPCPhysics_DestroyRagdoll( NPCPhysicsRagdoll &ragdoll )
	{
		if( ragdoll.physicsRagdoll.GetPtr() )
		{
			if( ragdoll.addedToPhysicsSystem && g_jphysWorld.initialized )
				ragdoll.physicsRagdoll->RemoveFromPhysicsSystem();
			ragdoll.addedToPhysicsSystem = false;
			ragdoll.physicsRagdoll = nullptr;
		}
		ragdoll.skeletonMapper = nullptr;
		ragdoll.physicsSkeleton = nullptr;
		ragdoll.studioSkeleton = nullptr;
		ragdoll.studioDeathLocalPose.clear();
		ragdoll.physicsPoseModelSpace.clear();
		ragdoll.studioPoseModelSpace.clear();
		ragdoll.bones.clear();
		ragdoll.bodyCount = 0;
	}

	static void NPCPhysics_DestroyAllRagdolls()
	{
		for( size_t i = 0; i < g_ragdolls.size(); ++i )
			NPCPhysics_DestroyRagdoll( g_ragdolls[i] );
		g_ragdolls.clear();
	}

	// A Save operation may leave a portable snapshot in memory while play
	// continues. Clear every field when that corpse is gibbed, hidden, or
	// retired so a later transition cannot resurrect the stale pose.
	static void NPCPhysics_ClearPersistentRagdollState( edict_t *entity, int serialNumber )
	{
		if( !entity || entity->free || entity->serialnumber != serialNumber )
			return;

		CBaseEntity *baseEntity = CBaseEntity::Instance( entity );
		CBaseMonster *monster = baseEntity ? baseEntity->MyMonsterPointer() : NULL;
		if( !monster )
			return;

		monster->m_iNpcRagdollPersistVersion = 0;
		monster->m_iNpcRagdollPersistBoneCount = 0;
		monster->m_iNpcRagdollPersistBodyCount = 0;
		memset( monster->m_flNpcRagdollPersistStudioPose, 0,
			sizeof( monster->m_flNpcRagdollPersistStudioPose ) );
		memset( monster->m_flNpcRagdollPersistBodyVelocity, 0,
			sizeof( monster->m_flNpcRagdollPersistBodyVelocity ) );
	}

	static bool NPCPhysics_IsRagdollVisibleToClient( const NPCPhysicsRagdoll &ragdoll )
	{
		if( !ragdoll.entity || ragdoll.entity->free )
			return false;

		// Without the engine's PVS query, be conservative and retain the corpse
		// as visible rather than evicting it based on an incomplete guess.
		if( !g_engfuncs.pfnFindClientInPVS )
			return true;

		edict_t *client = FIND_CLIENT_IN_PVS( ragdoll.entity );
		if( !client || client->free || !( client->v.flags & FL_CLIENT ) )
			return false;

		CBaseEntity *clientEntity = CBaseEntity::Instance( client );
		CBaseMonster *player = clientEntity
			? clientEntity->MyMonsterPointer() : NULL;
		CBaseEntity *corpse = CBaseEntity::Instance( ragdoll.entity );
		if( !player || !corpse )
			return true;

		return player->FInViewCone( corpse ) ? true : false;
	}

	static size_t NPCPhysics_FindOldestRagdollToRetire( bool important )
	{
		size_t oldestIndex = g_ragdolls.size();
		size_t oldestInvisibleIndex = g_ragdolls.size();
		for( size_t i = 0; i < g_ragdolls.size(); ++i )
		{
			const NPCPhysicsRagdoll &ragdoll = g_ragdolls[i];
			if( ragdoll.important != important )
				continue;

			if( oldestIndex == g_ragdolls.size() )
				oldestIndex = i;

			// Like Source's server LRU, prefer a corpse outside the player's
			// PVS or view cone, but retain oldest-first fallback when every
			// corpse in the pool is currently visible.
			if( oldestInvisibleIndex == g_ragdolls.size() &&
				!NPCPhysics_IsRagdollVisibleToClient( ragdoll ) )
				oldestInvisibleIndex = i;
		}
		return oldestInvisibleIndex != g_ragdolls.size()
			? oldestInvisibleIndex : oldestIndex;
	}

	static bool NPCPhysics_StartRagdollFade( edict_t *entity, int serialNumber )
	{
		const float fadeEnabled =
			JPhys_GetCvar( "sv_jphys_fade_on_retire", 1.0f );
		if( !entity || entity->free || entity->serialnumber != serialNumber ||
			!std::isfinite( fadeEnabled ) || fadeEnabled < 0.5f )
			return false;

		float duration = JPhys_GetCvar( "sv_jphys_fade_time", 2.0f );
		if( !std::isfinite( duration ) || duration <= 0.0f )
			return false;
		duration = (std::min)( duration, 30.0f );

		NPCPhysicsRetiringCorpse retiring;
		retiring.entity = entity;
		retiring.serialNumber = serialNumber;
		retiring.startTime = gpGlobals ? gpGlobals->time : 0.0f;
		retiring.duration = duration;

		// The Jolt articulated body group is already detached. Keep only the
		// frozen GoldSrc carrier visible while its networked alpha is reduced.
		entity->v.effects &= ~EF_NODRAW;
		entity->v.solid = SOLID_NOT;
		entity->v.movetype = MOVETYPE_NONE;
		entity->v.takedamage = DAMAGE_NO;
		entity->v.nextthink = -1.0f;
		entity->v.rendermode = kRenderTransTexture;
		entity->v.renderfx = 0;
		entity->v.renderamt = 255.0f;
		g_retiringCorpses.push_back( retiring );
		return true;
	}

	static void NPCPhysics_UpdateRetiringCorpses()
	{
		if( !gpGlobals || g_retiringCorpses.empty() )
			return;

		for( size_t i = g_retiringCorpses.size(); i > 0; --i )
		{
			NPCPhysicsRetiringCorpse &retiring = g_retiringCorpses[i - 1];
			edict_t *entity = retiring.entity;
			if( !entity || entity->free ||
				entity->serialnumber != retiring.serialNumber ||
				( entity->v.flags & FL_KILLME ) )
			{
				g_retiringCorpses.erase( g_retiringCorpses.begin() + ( i - 1 ) );
				continue;
			}

			const float elapsed = gpGlobals->time - retiring.startTime;
			const float fraction = retiring.duration > 0.0f
				? (std::max)( 0.0f, (std::min)( 1.0f, elapsed / retiring.duration ) )
				: 1.0f;
			entity->v.renderamt = 255.0f * ( 1.0f - fraction );
			if( fraction >= 1.0f )
			{
				CBaseEntity *baseEntity = CBaseEntity::Instance( entity );
				if( baseEntity )
					UTIL_Remove( baseEntity );
				g_retiringCorpses.erase( g_retiringCorpses.begin() + ( i - 1 ) );
			}
		}
	}

	static int NPCPhysics_GetRagdollLimit( const char *cvarName, float fallback )
	{
		float value = JPhys_GetCvar( cvarName, fallback );
		if( !std::isfinite( value ) )
			value = fallback;
		if( value < 0.0f )
			return -1; // Negative means unlimited.
		if( value > static_cast<float>( RAGDOLL_MAX_BODIES ) )
			return static_cast<int>( RAGDOLL_MAX_BODIES );
		return static_cast<int>( value );
	}

	// The vector is kept in creation order, matching Source's LRU insertion
	// policy. Retire the oldest corpse from the selected importance pool.
	static bool NPCPhysics_RetireOldestRagdoll( bool important )
	{
		const size_t oldestIndex = NPCPhysics_FindOldestRagdollToRetire( important );
		if( oldestIndex == g_ragdolls.size() )
			return false;

		NPCPhysicsRagdoll &ragdoll = g_ragdolls[oldestIndex];
		edict_t *entity = ragdoll.entity;
		const int entityIndex = entity && !entity->free ? ENTINDEX( entity ) : -1;
		const int networkID = ragdoll.networkID;
		const int bodyCount = ragdoll.bodyCount;
		// Retired corpses must not be reconstructed after a level transition.
		NPCPhysics_ClearPersistentRagdollState( entity, ragdoll.serialNumber );

		// Release Jolt before any GoldSrc removal callback. A visible corpse
		// can remain as a frozen render-only carrier during the optional fade.
		NPCPhysics_DestroyRagdoll( ragdoll );
		const bool fading = entity && !entity->free &&
			entity->serialnumber == ragdoll.serialNumber &&
			NPCPhysics_StartRagdollFade( entity, ragdoll.serialNumber );
		if( entity && !entity->free && entity->serialnumber == ragdoll.serialNumber &&
			!fading )
		{
			entity->v.effects |= EF_NODRAW;
			entity->v.solid = SOLID_NOT;
			entity->v.movetype = MOVETYPE_NONE;
			entity->v.takedamage = DAMAGE_NO;
			entity->v.nextthink = -1.0f;
			CBaseEntity *baseEntity = CBaseEntity::Instance( entity );
			if( baseEntity )
				UTIL_Remove( baseEntity );
		}
		g_ragdolls.erase( g_ragdolls.begin() + oldestIndex );
		ALERT(
			at_console,
			"[Jolt physics] LRU retired %s ragdoll: entity=%d id=%d bodies=%d mode=%s.\n",
			important ? "important" : "ordinary",
			entityIndex, networkID, bodyCount, fading ? "fade" : "remove"
		);
		return true;
	}

	static int NPCPhysics_CountRagdolls( bool important )
	{
		int count = 0;
		for( size_t i = 0; i < g_ragdolls.size(); ++i )
			if( g_ragdolls[i].important == important )
				++count;
		return count;
	}

	static void NPCPhysics_EnforceRagdollLimits()
	{
		int ordinaryLimit = NPCPhysics_GetRagdollLimit(
			"sv_jphys_max_ragdolls", 8.0f );
		int importantLimit = NPCPhysics_GetRagdollLimit(
			"sv_jphys_max_important_ragdolls", 2.0f );

		// Source low-violence mode fades every server ragdoll instead of
		// retaining a physics corpse. Force both pools to zero, even when
		// the ordinary per-pool limits have been configured as unlimited.
		if( JPhys_GetCvar( "sv_jphys_low_violence", 0.0f ) >= 0.5f )
		{
			ordinaryLimit = 0;
			importantLimit = 0;
		}

		while( ordinaryLimit >= 0 &&
			NPCPhysics_CountRagdolls( false ) > ordinaryLimit )
			if( !NPCPhysics_RetireOldestRagdoll( false ) )
				break;

		while( importantLimit >= 0 &&
			NPCPhysics_CountRagdolls( true ) > importantLimit )
			if( !NPCPhysics_RetireOldestRagdoll( true ) )
				break;
	}

	static void NPCPhysics_CaptureLivePose( edict_t *ent )
	{
		if( !g_serverPhysicsAPI || !JPhysGameplayEnabled() || !NPCPhysics_IsEligibleMonster( ent ) ||
			ent->v.deadflag != DEAD_NO || !gpGlobals ||
			!g_engfuncs.pfnGetBonePosition )
			return;

		// Only retain animation history for NPC models that actually opt in
		// through a sibling .jrag definition. Missing definitions are cached.
		if( !NPCPhysics_GetRagdollDefinition( ent, false ) )
			return;

		const int entityIndex = ENTINDEX( ent );
		if( entityIndex < 0 || entityIndex >= (int)g_livePoses.size() )
			return;

		studiohdr_t *header = NULL;
		if( !NPCPhysics_GetStudioHeader( ent, &header ) )
			return;

		NPCPhysicsLivePose &pose = g_livePoses[entityIndex];
		if( pose.serialNumber != ent->serialnumber || pose.boneCount != header->numbones )
		{
			pose.serialNumber = ent->serialnumber;
			pose.boneCount = header->numbones;
			pose.positions.resize( pose.boneCount );
			pose.rotations.resize( pose.boneCount );
			pose.sampleTime = gpGlobals->time;
		}
		else if( gpGlobals->time <= pose.sampleTime + 0.0001f )
		{
			// Do not overwrite the previous frame's useful sample multiple times
			// during one server tick.
			return;
		}

		for( int i = 0; i < pose.boneCount; ++i )
		{
			::Vector position;
			::Vector angles;
			g_engfuncs.pfnGetBonePosition( ent, i, &position[0], &angles[0] );
			pose.positions[i] = Vec3( position[0], position[1], position[2] );
			pose.rotations[i] = JPhys_AnglesToQuaternion( angles );
		}

		pose.entityOrigin = ent->v.origin;
		pose.entityAngles = ent->v.angles;
		pose.sampleTime = gpGlobals->time;
	}

	static void JPhys_DestroyWorldCollider()
	{
		if( g_jphysWorld.initialized && !g_worldCollisionBodyID.IsInvalid() )
		{
			BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
			if( bodyInterface.IsAdded( g_worldCollisionBodyID ) )
				bodyInterface.RemoveBody( g_worldCollisionBodyID );
			bodyInterface.DestroyBody( g_worldCollisionBodyID );
		}

		g_worldCollisionBodyID = BodyID();
		g_worldCollisionShape = Ref<Shape>();
		g_worldCollisionReady = false;
	}

	static bool JPhys_EnsureWorldCollider()
	{
		if( g_worldCollisionReady &&
			g_jphysWorld.initialized &&
			!g_worldCollisionBodyID.IsInvalid() &&
			g_jphysWorld.system->GetBodyInterface().IsAdded( g_worldCollisionBodyID ) )
			return true;

		const bool hasMaterialAPI =
			g_worldCollisionMeshMaterialAPI &&
			g_worldCollisionMeshMaterialAPI->version == XASH_WORLD_COLLISION_MATERIAL_API_VERSION &&
			g_worldCollisionMeshMaterialAPI->GetMeshInfo &&
			g_worldCollisionMeshMaterialAPI->GetMeshData;
		const bool hasLegacyAPI =
			g_worldCollisionMeshAPI &&
			g_worldCollisionMeshAPI->version == XASH_WORLD_COLLISION_MESH_API_VERSION &&
			g_worldCollisionMeshAPI->GetMeshInfo &&
			g_worldCollisionMeshAPI->GetMeshData;
		if( !g_jphysWorld.initialized || ( !hasMaterialAPI && !hasLegacyAPI ) )
		{
			ALERT( at_console, "[Jolt physics] Native Xash BSP collision mesh API is unavailable.\n" );
			return false;
		}

		uint32_t vertexCount = 0;
		uint32_t indexCount = 0;
		uint32_t triangleCount = 0;
		const bool meshInfoOK = hasMaterialAPI
			? g_worldCollisionMeshMaterialAPI->GetMeshInfo(
				&vertexCount, &indexCount, &triangleCount )
			: g_worldCollisionMeshAPI->GetMeshInfo( &vertexCount, &indexCount );
		if( !meshInfoOK || vertexCount < 3 || indexCount < 3 ||
			( indexCount % 3 ) != 0 ||
			( hasMaterialAPI && triangleCount != indexCount / 3u ) )
		{
			ALERT( at_console, "[Jolt physics] Xash did not provide a valid solid BSP mesh.\n" );
			return false;
		}

		// Bound temporary allocations on unusually large or malformed BSPs.
		// Normal Half-Life maps are well below these limits.
		if( vertexCount > 2000000u || indexCount > 12000000u )
		{
			ALERT(
				at_console,
				"[Jolt physics] BSP collision mesh is too large (%u vertices, %u indices).\n",
				vertexCount,
				indexCount
			);
			return false;
		}

		std::vector<float> sourceVertices( static_cast<size_t>( vertexCount ) * 3 );
		std::vector<uint32_t> sourceIndices( indexCount );
		std::vector<char> sourceTextureNames;
		bool meshDataOK = false;
		if( hasMaterialAPI )
		{
			sourceTextureNames.resize(
				static_cast<size_t>( triangleCount ) * XASH_COLLISION_TEXTURE_NAME_LENGTH, 0 );
			meshDataOK = g_worldCollisionMeshMaterialAPI->GetMeshData(
				sourceVertices.data(), vertexCount,
				sourceIndices.data(), indexCount,
				sourceTextureNames.data(), triangleCount );
		}
		else
		{
			meshDataOK = g_worldCollisionMeshAPI->GetMeshData(
				sourceVertices.data(), vertexCount,
				sourceIndices.data(), indexCount );
		}
		if( !meshDataOK )
		{
			ALERT( at_console, "[Jolt physics] Failed to read native Xash BSP collision mesh.\n" );
			return false;
		}

		JPhys_EnsureSurfaceMaterials();

		VertexList vertices;
		IndexedTriangleList triangles;
		vertices.reserve( vertexCount );
		triangles.reserve( indexCount / 3 );

		for( uint32_t i = 0; i < vertexCount; ++i )
		{
			const float x = sourceVertices[i * 3 + 0];
			const float y = sourceVertices[i * 3 + 1];
			const float z = sourceVertices[i * 3 + 2];
			if( !std::isfinite( x ) || !std::isfinite( y ) || !std::isfinite( z ) )
			{
				ALERT( at_console, "[Jolt physics] BSP collision mesh contains a non-finite vertex.\n" );
				return false;
			}
			vertices.emplace_back( x, y, z );
		}

		for( uint32_t i = 0; i < indexCount; i += 3 )
		{
			const uint32_t i0 = sourceIndices[i + 0];
			const uint32_t i1 = sourceIndices[i + 1];
			const uint32_t i2 = sourceIndices[i + 2];
			if( i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount )
			{
				ALERT( at_console, "[Jolt physics] BSP collision mesh contains an invalid triangle index.\n" );
				return false;
			}

			uint8_t materialIndex = 0;
			if( hasMaterialAPI )
			{
				const char *textureName = sourceTextureNames.data() +
					static_cast<size_t>( i / 3u ) * XASH_COLLISION_TEXTURE_NAME_LENGTH;
				materialIndex = JPhys_GetSurfaceMaterialIndex( textureName );
			}
			triangles.emplace_back( i0, i1, i2, materialIndex );
		}

		// Shared BSP vertex indices preserve adjacency for Jolt's internal
		// edge handling. Per-triangle material indices retain the face texture.
		MeshShapeSettings meshSettings( std::move( vertices ), std::move( triangles ) );
		meshSettings.mMaterials = g_jphysSurfaceMaterialList;
		meshSettings.mMaxTrianglesPerLeaf = 8;
		meshSettings.mBuildQuality = MeshShapeSettings::EBuildQuality::FavorRuntimePerformance;

		Shape::ShapeResult shapeResult = meshSettings.Create();
		if( !shapeResult.IsValid() )
		{
			ALERT(
				at_console,
				"[Jolt physics] Jolt could not build the native BSP mesh: %s\n",
				"mesh shape creation failed"
			);
			return false;
		}

		Ref<Shape> worldShape = shapeResult.Get();
		BodyCreationSettings bodySettings(
			worldShape.GetPtr(),
			RVec3( 0.0f, 0.0f, 0.0f ),
			Quat::sIdentity(),
			EMotionType::Static,
			WORLD_STATIC_OBJECT_LAYER
		);
		// This is only the fallback for surfaces that have no assigned
		// material; actual BSP faces use their triangle material above.
		bodySettings.mFriction = 0.9f;
		bodySettings.mRestitution = 0.0f;
		// Preserve triangle SubShapeIDs so coplanar BSP faces with different
		// texture materials do not collapse into one material-less manifold.
		bodySettings.mUseManifoldReduction = !hasMaterialAPI;

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		const BodyID worldBody = bodyInterface.CreateAndAddBody(
			bodySettings,
			EActivation::DontActivate
		);
		if( worldBody.IsInvalid() )
		{
			ALERT( at_console, "[Jolt physics] Jolt could not create the native BSP body.\n" );
			return false;
		}

		g_worldCollisionShape = worldShape;
		g_worldCollisionBodyID = worldBody;
		g_worldCollisionReady = true;
		ALERT(
			at_console,
			"[Jolt physics] Native BSP collision loaded: %u vertices, %u triangles, %u surface materials (%s).\n",
			vertexCount,
			indexCount / 3,
			static_cast<unsigned int>( g_jphysSurfaceMaterialObjects.size() ),
			hasMaterialAPI ? "per-face texture metadata" : "legacy uniform fallback"
		);
		return true;
	}

	static void JPhys_DestroyBrushCollider( NPCPhysicsBrushCollider &collider )
	{
		if( !g_jphysWorld.initialized || collider.bodyID.IsInvalid() )
			return;

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		if( bodyInterface.IsAdded( collider.bodyID ) )
			bodyInterface.RemoveBody( collider.bodyID );
		bodyInterface.DestroyBody( collider.bodyID );
		collider.bodyID = BodyID();
	}

	static void JPhys_DestroyBrushColliders()
	{
		for( size_t i = 0; i < g_brushColliders.size(); ++i )
			JPhys_DestroyBrushCollider( g_brushColliders[i] );
		g_brushColliders.clear();
		g_brushModelShapes.clear();
		g_dynamicPropModelShapes.clear();
	}

	static int JPhys_FindBrushCollider( int entityIndex )
	{
		for( size_t i = 0; i < g_brushColliders.size(); ++i )
			if( g_brushColliders[i].entityIndex == entityIndex )
				return static_cast<int>( i );
		return -1;
	}

	static Ref<Shape> JPhys_GetBrushModelShape( int modelIndex )
	{
		for( size_t i = 0; i < g_brushModelShapes.size(); ++i )
			if( g_brushModelShapes[i].modelIndex == modelIndex )
				return g_brushModelShapes[i].shape;

		const bool hasMaterialAPI =
			g_brushCollisionMeshMaterialAPI &&
			g_brushCollisionMeshMaterialAPI->version == XASH_BRUSH_COLLISION_MATERIAL_API_VERSION &&
			g_brushCollisionMeshMaterialAPI->GetMeshInfo &&
			g_brushCollisionMeshMaterialAPI->GetMeshData;
		const bool hasLegacyAPI =
			g_brushCollisionMeshAPI &&
			g_brushCollisionMeshAPI->version == XASH_BRUSH_COLLISION_MESH_API_VERSION &&
			g_brushCollisionMeshAPI->GetMeshInfo &&
			g_brushCollisionMeshAPI->GetMeshData;
		if( !hasMaterialAPI && !hasLegacyAPI )
			return Ref<Shape>();

		uint32_t vertexCount = 0;
		uint32_t indexCount = 0;
		uint32_t triangleCount = 0;
		const bool meshInfoOK = hasMaterialAPI
			? g_brushCollisionMeshMaterialAPI->GetMeshInfo(
				modelIndex, &vertexCount, &indexCount, &triangleCount )
			: g_brushCollisionMeshAPI->GetMeshInfo(
				modelIndex, &vertexCount, &indexCount );
		if( !meshInfoOK || vertexCount < 3 || indexCount < 3 ||
			( indexCount % 3 ) != 0 ||
			( hasMaterialAPI && triangleCount != indexCount / 3u ) ||
			vertexCount > 500000u || indexCount > 3000000u )
			return Ref<Shape>();

		std::vector<float> sourceVertices( static_cast<size_t>( vertexCount ) * 3 );
		std::vector<uint32_t> sourceIndices( indexCount );
		std::vector<char> sourceTextureNames;
		bool meshDataOK = false;
		if( hasMaterialAPI )
		{
			sourceTextureNames.resize(
				static_cast<size_t>( triangleCount ) * XASH_COLLISION_TEXTURE_NAME_LENGTH, 0 );
			meshDataOK = g_brushCollisionMeshMaterialAPI->GetMeshData(
				modelIndex,
				sourceVertices.data(), vertexCount,
				sourceIndices.data(), indexCount,
				sourceTextureNames.data(), triangleCount );
		}
		else
		{
			meshDataOK = g_brushCollisionMeshAPI->GetMeshData(
				modelIndex,
				sourceVertices.data(), vertexCount,
				sourceIndices.data(), indexCount );
		}
		if( !meshDataOK )
			return Ref<Shape>();

		JPhys_EnsureSurfaceMaterials();

		VertexList vertices;
		IndexedTriangleList triangles;
		vertices.reserve( vertexCount );
		triangles.reserve( indexCount / 3 );

		for( uint32_t i = 0; i < vertexCount; ++i )
		{
			const float x = sourceVertices[i * 3 + 0];
			const float y = sourceVertices[i * 3 + 1];
			const float z = sourceVertices[i * 3 + 2];
			if( !std::isfinite( x ) || !std::isfinite( y ) || !std::isfinite( z ) )
				return Ref<Shape>();
			vertices.emplace_back( x, y, z );
		}

		for( uint32_t i = 0; i < indexCount; i += 3 )
		{
			const uint32_t i0 = sourceIndices[i + 0];
			const uint32_t i1 = sourceIndices[i + 1];
			const uint32_t i2 = sourceIndices[i + 2];
			if( i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount )
				return Ref<Shape>();

			uint8_t materialIndex = 0;
			if( hasMaterialAPI )
			{
				const char *textureName = sourceTextureNames.data() +
					static_cast<size_t>( i / 3u ) * XASH_COLLISION_TEXTURE_NAME_LENGTH;
				materialIndex = JPhys_GetSurfaceMaterialIndex( textureName );
			}
			triangles.emplace_back( i0, i1, i2, materialIndex );
		}

		MeshShapeSettings meshSettings( std::move( vertices ), std::move( triangles ) );
		meshSettings.mMaterials = g_jphysSurfaceMaterialList;
		meshSettings.mMaxTrianglesPerLeaf = 8;
		meshSettings.mBuildQuality = MeshShapeSettings::EBuildQuality::FavorRuntimePerformance;

		Shape::ShapeResult shapeResult = meshSettings.Create();
		if( !shapeResult.IsValid() )
		{
			ALERT(
				at_console,
				"[Jolt physics] Jolt could not build inline brush model %d collision mesh.\n",
				modelIndex
			);
			return Ref<Shape>();
		}

		NPCPhysicsBrushModelShape cachedShape;
		cachedShape.modelIndex = modelIndex;
		cachedShape.shape = shapeResult.Get();
		g_brushModelShapes.push_back( cachedShape );

		ALERT(
			at_console,
			"[Jolt physics] Cached inline brush model %d: %u vertices, %u triangles (%s).\n",
			modelIndex,
			vertexCount,
			indexCount / 3,
			hasMaterialAPI ? "per-face materials" : "legacy fallback materials"
		);
		return cachedShape.shape;
	}


	static bool JPhys_TryLoadJphysFile(
		const char *path,
		uint32_t bspLength,
		uint32_t bspCRC )
	{
		if( !g_engfuncs.pfnLoadFileForMe || !g_engfuncs.pfnFreeFile )
			return false;

		int sidecarLength = 0;
		byte *sidecarBytes = LOAD_FILE_FOR_ME( const_cast<char *>( path ), &sidecarLength );
		if( !sidecarBytes )
			return false;
		if( sidecarLength < static_cast<int>( XASH_JPHYS_HEADER_SIZE ) ||
			static_cast<uint32_t>( sidecarLength ) > XASH_JPHYS_MAX_FILE_BYTES )
		{
			FREE_FILE( sidecarBytes );
			ALERT( at_console, "[Jolt physbox] Ignoring invalid collision cache %s.\n", path );
			return false;
		}

		std::vector<unsigned char> candidate(
			sidecarBytes, sidecarBytes + static_cast<size_t>( sidecarLength ) );
		FREE_FILE( sidecarBytes );
		if( !XASH_Jphys_Validate(
			candidate.data(), candidate.size(), bspLength, bspCRC ) )
		{
			ALERT(
				at_console,
				"[Jolt physbox] Ignoring stale/incompatible collision cache %s.\n",
				path
			);
			return false;
		}

		g_jphysSidecarData.swap( candidate );
		ALERT(
			at_console,
			"[Jolt physbox] Loaded collision data %s (%d bytes; BSP CRC 0x%08x).\n",
			path, sidecarLength, bspCRC
		);
		return true;
	}

	static bool JPhys_LoadJphysSidecar()
	{
		if( !g_jphysSidecarData.empty() )
			return true;
		if( g_jphysSidecarLoadAttempted )
			return false;
		g_jphysSidecarLoadAttempted = true;

		if( !gpGlobals || !g_engfuncs.pfnLoadFileForMe || !g_engfuncs.pfnFreeFile )
		{
			ALERT( at_console, "[Jolt physbox] Map-file loading callbacks are unavailable.\n" );
			return false;
		}

		const char *mapNameText = STRING( gpGlobals->mapname );
		if( !mapNameText || !mapNameText[0] )
		{
			ALERT( at_console, "[Jolt physbox] Current map name is unavailable.\n" );
			return false;
		}

		std::string mapName( mapNameText );
		const size_t separator = mapName.find_last_of( "/\\" );
		if( separator != std::string::npos )
			mapName = mapName.substr( separator + 1 );
		const size_t extension = mapName.find_last_of( '.' );
		if( extension != std::string::npos )
			mapName.resize( extension );
		if( mapName.empty() || mapName.size() >= 64 )
			return false;
		for( size_t i = 0; i < mapName.size(); ++i )
		{
			const unsigned char c = static_cast<unsigned char>( mapName[i] );
			if( !( ( c >= 'a' && c <= 'z' ) ||
				( c >= 'A' && c <= 'Z' ) ||
				( c >= '0' && c <= '9' ) ||
				c == '_' || c == '-' ) )
			{
				ALERT( at_console, "[Jolt physbox] Refusing unsafe map name for collision cache.\n" );
				return false;
			}
		}

		char bspPath[96];
		char sidecarPath[96];
		char cachePath[112];
		snprintf( bspPath, sizeof( bspPath ), "maps/%s.bsp", mapName.c_str() );
		snprintf( sidecarPath, sizeof( sidecarPath ), "maps/%s.jphys", mapName.c_str() );
		snprintf( cachePath, sizeof( cachePath ), "cache/maps/%s.jphys", mapName.c_str() );

		int bspLength = 0;
		byte *bspBytes = LOAD_FILE_FOR_ME( bspPath, &bspLength );
		if( !bspBytes || bspLength <= 0 ||
			static_cast<uint64_t>( bspLength ) > 0xFFFFFFFFu )
		{
			if( bspBytes )
				FREE_FILE( bspBytes );
			ALERT(
				at_console,
				"[Jolt physbox] Could not read %s; automatic collision generation is unavailable.\n",
				bspPath
			);
			return false;
		}

		const uint32_t bspByteSize = static_cast<uint32_t>( bspLength );
		const uint32_t bspCRC = XASH_Jphys_CRC32(
			bspBytes, static_cast<size_t>( bspLength ) );

		/* Prefer packaged data, then reuse the writable cache. */
		if( JPhys_TryLoadJphysFile( sidecarPath, bspByteSize, bspCRC ) ||
			JPhys_TryLoadJphysFile( cachePath, bspByteSize, bspCRC ) )
		{
			FREE_FILE( bspBytes );
			return true;
		}

		std::vector<unsigned char> generatedData;
		std::string diagnostic;
		const bool generated = XASH_Jphys_BuildFromBSP(
			bspBytes, static_cast<size_t>( bspLength ), generatedData, diagnostic );
		FREE_FILE( bspBytes );
		if( !generated ||
			!XASH_Jphys_Validate(
				generatedData.data(), generatedData.size(), bspByteSize, bspCRC ) )
		{
			ALERT(
				at_console,
				"[Jolt physbox] Automatic BSP collision generation failed; dynamic brush physics will fall back.\n%s",
				diagnostic.empty() ? "No builder diagnostic was returned.\n" : diagnostic.c_str()
			);
			return false;
		}

		g_jphysSidecarData.swap( generatedData );
		bool cached = false;
		if( g_serverPhysicsAPI && g_serverPhysicsAPI->pfnSaveFile &&
			g_jphysSidecarData.size() <= 0x7FFFFFFFu )
		{
			cached = g_serverPhysicsAPI->pfnSaveFile(
				cachePath,
				g_jphysSidecarData.data(),
				static_cast<int>( g_jphysSidecarData.size() ) ) != 0;
		}

		ALERT(
			at_console,
			"[Jolt physbox] Generated collision data from BSP30 (%u bytes, BSP CRC 0x%08x); persistent cache %s at %s.\n",
			static_cast<unsigned int>( g_jphysSidecarData.size() ),
			bspCRC, cached ? "written" : "unavailable", cachePath
		);
		return true;
	}

	static Ref<Shape> JPhys_GetDynamicPropShape( int modelIndex )
	{
		for( size_t i = 0; i < g_dynamicPropModelShapes.size(); ++i )
			if( g_dynamicPropModelShapes[i].modelIndex == modelIndex )
				return g_dynamicPropModelShapes[i].shape;

		if( modelIndex <= 0 || !JPhys_LoadJphysSidecar() )
			return Ref<Shape>();

		uint32_t pieceCount = 0;
		const unsigned char *modelHeader = NULL;
		const unsigned char *pieceData = XASH_Jphys_FindModel(
			g_jphysSidecarData.data(),
			g_jphysSidecarData.size(),
			static_cast<uint32_t>( modelIndex ),
			&pieceCount,
			&modelHeader
		);
		if( !pieceData || !modelHeader || pieceCount == 0 ||
			pieceCount > XASH_JPHYS_MAX_PIECES_PER_MODEL )
		{
			ALERT(
				at_console,
				"[Jolt physbox] Sidecar contains no valid convex collision for inline model *%d.\n",
				modelIndex
			);
			return Ref<Shape>();
		}

		StaticCompoundShapeSettings compoundSettings;
		const unsigned char *cursor = pieceData;
		for( uint32_t pieceIndex = 0; pieceIndex < pieceCount; ++pieceIndex )
		{
			const uint32_t pointCount = XASH_Jphys_ReadU32LE( cursor );
			const uint32_t faceCount = XASH_Jphys_ReadU32LE( cursor + 4 );
			cursor += XASH_JPHYS_PIECE_HEADER_SIZE;

			std::vector<Vec3> points;
			points.reserve( pointCount );
			for( uint32_t pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				points.emplace_back(
					XASH_Jphys_ReadF32LE( cursor + static_cast<size_t>( pointIndex ) * 12 + 0 ),
					XASH_Jphys_ReadF32LE( cursor + static_cast<size_t>( pointIndex ) * 12 + 4 ),
					XASH_Jphys_ReadF32LE( cursor + static_cast<size_t>( pointIndex ) * 12 + 8 )
				);
			}
			cursor += static_cast<size_t>( pointCount ) * 12u;

			ConvexHullShapeSettings hullSettings(
				points.data(), static_cast<int>( points.size() ), 0.01f );
			Shape::ShapeResult hullResult = hullSettings.Create();
			if( !hullResult.IsValid() || !hullResult.Get() ||
				!std::isfinite( hullResult.Get()->GetVolume() ) ||
				hullResult.Get()->GetVolume() <= 0.0001f )
			{
				ALERT(
					at_console,
					"[Jolt physbox] Jolt rejected baked convex %u/%u for model *%d.\n",
					pieceIndex + 1, pieceCount, modelIndex
				);
				return Ref<Shape>();
			}

			/*
			 * Jolt's convex shape retains its source-space COM offset. A
			 * zero-position child preserves the baked vertices in model space;
			 * StaticCompoundShape then computes and recentres the complete
			 * disconnected/concave assembly around its weighted COM.
			 */
			compoundSettings.AddShape(
				Vec3::sZero(), Quat::sIdentity(), hullResult.Get().GetPtr() );

			for( uint32_t faceIndex = 0; faceIndex < faceCount; ++faceIndex )
			{
				const uint32_t faceVertexCount = XASH_Jphys_ReadU32LE( cursor );
				cursor += XASH_JPHYS_FACE_HEADER_SIZE +
					static_cast<size_t>( faceVertexCount ) * 4u;
			}
		}

		Shape::ShapeResult compoundResult = compoundSettings.Create();
		if( !compoundResult.IsValid() || !compoundResult.Get() ||
			!std::isfinite( compoundResult.Get()->GetVolume() ) ||
			compoundResult.Get()->GetVolume() <= 0.0001f )
		{
			ALERT(
				at_console,
				"[Jolt physbox] Jolt could not create prebuilt compound for model *%d.\n",
				modelIndex
			);
			return Ref<Shape>();
		}

		const Vec3 centerOfMass = compoundResult.Get()->GetCenterOfMass();
		if( !std::isfinite( centerOfMass.GetX() ) ||
			!std::isfinite( centerOfMass.GetY() ) ||
			!std::isfinite( centerOfMass.GetZ() ) )
			return Ref<Shape>();

		const Vec3 bakedCenterOfMass(
			XASH_Jphys_ReadF32LE( modelHeader + 44 ),
			XASH_Jphys_ReadF32LE( modelHeader + 48 ),
			XASH_Jphys_ReadF32LE( modelHeader + 52 ) );
		const float centerDifference = ( centerOfMass - bakedCenterOfMass ).Length();
		if( !std::isfinite( centerDifference ) || centerDifference > 1.0f )
		{
			ALERT(
				at_console,
				"[Jolt physbox] Baked COM mismatch for model *%d (Jolt %.2f %.2f %.2f; bake %.2f %.2f %.2f).\n",
				modelIndex,
				centerOfMass.GetX(), centerOfMass.GetY(), centerOfMass.GetZ(),
				bakedCenterOfMass.GetX(), bakedCenterOfMass.GetY(), bakedCenterOfMass.GetZ()
			);
		}

		NPCPhysicsBSPBrushModelShape cachedShape;
		cachedShape.modelIndex = modelIndex;
		cachedShape.shape = compoundResult.Get();
		cachedShape.centerOfMass = centerOfMass;
		g_dynamicPropModelShapes.push_back( cachedShape );

		ALERT(
			at_console,
			"[Jolt physbox] Loaded baked model *%d: %u convex pieces, volume %.2f, COM (%.2f %.2f %.2f).\n",
			modelIndex,
			pieceCount,
			cachedShape.shape->GetVolume(),
			centerOfMass.GetX(), centerOfMass.GetY(), centerOfMass.GetZ()
		);
		return cachedShape.shape;
	}
	static bool JPhys_QuaternionsDiffer( const Quat &a, const Quat &b )
	{
		const float epsilon = 0.0001f;
		return fabsf( a.GetX() - b.GetX() ) > epsilon ||
			fabsf( a.GetY() - b.GetY() ) > epsilon ||
			fabsf( a.GetZ() - b.GetZ() ) > epsilon ||
			fabsf( a.GetW() - b.GetW() ) > epsilon;
	}

	static void JPhys_UpdateBrushColliders()
	{
		if( !g_jphysWorld.initialized || !g_brushCollisionMeshAPI ||
			g_brushCollisionMeshAPI->version != XASH_BRUSH_COLLISION_MESH_API_VERSION ||
			!g_brushCollisionMeshAPI->GetEntityCount ||
			!g_brushCollisionMeshAPI->GetEntityInfo )
		{
			if( !g_brushCollisionUnavailableLogged )
			{
				ALERT(
					at_console,
					"[Jolt physics] Inline BSP entity collision API is unavailable; func_wall and other brush entities will not collide.\n"
				);
				g_brushCollisionUnavailableLogged = true;
			}
			return;
		}

		const int entityCount = g_brushCollisionMeshAPI->GetEntityCount();
		if( entityCount < 0 || entityCount > 8192 )
			return;
		if( !g_brushCollisionStatusLogged )
		{
			ALERT( at_console, "[Jolt physics] Found %d inline SOLID_BSP entity colliders.\n", entityCount );
			g_brushCollisionStatusLogged = true;
		}

		std::vector<int> presentEntities;
		presentEntities.reserve( entityCount );
		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();

		for( int ordinal = 0; ordinal < entityCount; ++ordinal )
		{
			xash_brush_collision_entity_s entityInfo;
			if( !g_brushCollisionMeshAPI->GetEntityInfo( ordinal, &entityInfo ) ||
				entityInfo.entityIndex <= 0 || entityInfo.modelIndex <= 1 )
				continue;

			const Vec3 position(
				entityInfo.origin[0], entityInfo.origin[1], entityInfo.origin[2] );
			const Quat rotation = JPhys_AnglesToQuaternion( ::Vector(
				entityInfo.angles[0], entityInfo.angles[1], entityInfo.angles[2] ) );
			if( !std::isfinite( position.GetX() ) ||
				!std::isfinite( position.GetY() ) ||
				!std::isfinite( position.GetZ() ) )
				continue;

			presentEntities.push_back( entityInfo.entityIndex );
			Ref<Shape> shape = JPhys_GetBrushModelShape( entityInfo.modelIndex );
			if( !shape.GetPtr() )
				continue;
			int colliderIndex = JPhys_FindBrushCollider( entityInfo.entityIndex );
			if( colliderIndex >= 0 &&
				g_brushColliders[colliderIndex].modelIndex != entityInfo.modelIndex )
			{
				JPhys_DestroyBrushCollider( g_brushColliders[colliderIndex] );
				g_brushColliders.erase( g_brushColliders.begin() + colliderIndex );
				colliderIndex = -1;
			}

			if( colliderIndex < 0 )
			{
				// Most inline BSP entities are stationary. Create them as static
				// bodies first; only promote a body to kinematic when its actual
				// transform changes. Reserve motion properties so Jolt can switch
				// the same body to kinematic without rebuilding its mesh shape.
				BodyCreationSettings bodySettings(
					shape.GetPtr(),
					RVec3( position.GetX(), position.GetY(), position.GetZ() ),
					rotation,
					EMotionType::Static,
					BRUSH_KINEMATIC_OBJECT_LAYER
				);
				bodySettings.mAllowDynamicOrKinematic = true;
				// Mesh shapes do not have a closed volume from which to derive
				// mass properties. Supply valid values for the optional kinematic
				// motion properties; static bodies do not use these values.
				bodySettings.mOverrideMassProperties = EOverrideMassProperties::MassAndInertiaProvided;
				bodySettings.mMassPropertiesOverride.mMass = 1.0f;
				bodySettings.mMassPropertiesOverride.mInertia = Mat44::sIdentity();
				bodySettings.mUserData = static_cast<uint64_t>( entityInfo.entityIndex );
				bodySettings.mFriction = 0.9f;
				bodySettings.mRestitution = 0.0f;
				// Keep material boundaries distinct in the contact cache.
				bodySettings.mUseManifoldReduction =
					!g_brushCollisionMeshMaterialAPI;

				const BodyID bodyID = bodyInterface.CreateAndAddBody(
					bodySettings,
					EActivation::DontActivate
				);
				if( bodyID.IsInvalid() )
				{
					ALERT(
						at_console,
						"[Jolt physics] Could not create inline brush collider for entity %d.\n",
						entityInfo.entityIndex
					);
					continue;
				}

				NPCPhysicsBrushCollider collider;
				collider.entityIndex = entityInfo.entityIndex;
				collider.modelIndex = entityInfo.modelIndex;
				collider.bodyID = bodyID;
				collider.position = position;
				collider.rotation = rotation;
				g_brushColliders.push_back( collider );
				ALERT(
					at_console,
					"[Jolt physics] Added static inline BSP collider: entity %d, model %d.\n",
					entityInfo.entityIndex,
					entityInfo.modelIndex
				);
				continue;
			}

			NPCPhysicsBrushCollider &collider = g_brushColliders[colliderIndex];
			const Vec3 positionDelta = position - collider.position;
			const bool transformChanged = positionDelta.LengthSq() > 0.0001f ||
				JPhys_QuaternionsDiffer( rotation, collider.rotation );

			float frameTime = gpGlobals ? gpGlobals->frametime : 0.0f;
			if( frameTime < 0.0f )
				frameTime = 0.0f;
			if( frameTime > 0.1f )
				frameTime = 0.1f;

			// Only entities whose transforms actually change need a kinematic
			// surface velocity. This avoids keeping every stationary func_wall
			// and other inline BSP entity in the moving broadphase.
			if( frameTime > 0.0001f && transformChanged )
			{
				if( !collider.isKinematic )
				{
					bodyInterface.SetMotionType(
						collider.bodyID, EMotionType::Kinematic, EActivation::Activate );
					collider.isKinematic = true;
					ALERT(
						at_console,
						"[Jolt physics] Promoted inline BSP collider to kinematic: entity %d, model %d.\n",
						collider.entityIndex, collider.modelIndex
					);
				}

				// MoveKinematic derives linear/angular surface velocity from the
				// transform delta so moving doors and platforms can push ragdolls.
				bodyInterface.MoveKinematic(
					collider.bodyID,
					RVec3( position.GetX(), position.GetY(), position.GetZ() ),
					rotation,
					frameTime
				);
				collider.position = position;
				collider.rotation = rotation;
				collider.wasMoving = true;
				collider.pendingStaticTransition = false;
			}
			else if( frameTime > 0.0001f && collider.wasMoving )
			{
				// Give the kinematic body one unchanged target to clear the
				// velocity calculated on its last moving frame. Switch it back
				// to static on the following frame, after that final step.
				bodyInterface.MoveKinematic(
					collider.bodyID,
					RVec3( position.GetX(), position.GetY(), position.GetZ() ),
					rotation,
					frameTime
				);
				collider.wasMoving = false;
				collider.pendingStaticTransition = true;
			}
			else if( collider.pendingStaticTransition )
			{
				bodyInterface.SetMotionType(
					collider.bodyID, EMotionType::Static, EActivation::DontActivate );
				collider.isKinematic = false;
				collider.pendingStaticTransition = false;
				ALERT(
					at_console,
					"[Jolt physics] Settled inline BSP collider to static: entity %d, model %d.\n",
					collider.entityIndex, collider.modelIndex
				);
			}
		}

		for( size_t i = g_brushColliders.size(); i > 0; --i )
		{
			const int entityIndex = g_brushColliders[i - 1].entityIndex;
			if( std::find( presentEntities.begin(), presentEntities.end(), entityIndex ) == presentEntities.end() )
			{
				JPhys_DestroyBrushCollider( g_brushColliders[i - 1] );
				g_brushColliders.erase( g_brushColliders.begin() + ( i - 1 ) );
			}
		}
	}

	static void JPhys_DestroyActorCollider( NPCPhysicsActorCollider &collider )
	{
		if( !g_jphysWorld.initialized || collider.bodyID.IsInvalid() )
			return;

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		if( bodyInterface.IsAdded( collider.bodyID ) )
			bodyInterface.RemoveBody( collider.bodyID );
		bodyInterface.DestroyBody( collider.bodyID );
		collider.bodyID = BodyID();
	}

	static void JPhys_DestroyActorColliders()
	{
		for( size_t i = 0; i < g_actorColliders.size(); ++i )
			JPhys_DestroyActorCollider( g_actorColliders[i] );
		g_actorColliders.clear();
	}

	static void JPhys_DestroyDynamicProp( NPCPhysicsDynamicProp &prop )
	{
		if( !prop.physicsObject )
			return;

		if( g_jphysWorld.environment )
		{
			g_jphysWorld.environment->DestroyObject( prop.physicsObject );
		}
		else if( g_jphysWorld.initialized && g_jphysWorld.system )
		{
			const BodyID bodyID = prop.GetBodyID();
			if( !bodyID.IsInvalid() )
			{
				BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
				if( bodyInterface.IsAdded( bodyID ) )
					bodyInterface.RemoveBody( bodyID );
				bodyInterface.DestroyBody( bodyID );
			}
		}

		prop.physicsObject = NULL;
	}

	static void JPhys_DestroyDynamicProps()
	{
		for( size_t i = 0; i < g_dynamicProps.size(); ++i )
			JPhys_DestroyDynamicProp( g_dynamicProps[i] );
		g_dynamicProps.clear();
		g_playerGrabs.clear();
		g_playerGrabInputBlocks.clear();
	}

	static void JPhys_RemoveInvalidDynamicProps()
	{
		for( size_t i = g_dynamicProps.size(); i > 0; --i )
		{
			NPCPhysicsDynamicProp &prop = g_dynamicProps[i - 1];
			const bool entityInvalid = !prop.entity || prop.entity->free ||
				prop.entity->serialnumber != prop.serialNumber ||
				( prop.entity->v.flags & FL_KILLME );

			if( !entityInvalid )
				continue;

			// A removed physbox must not leave a player holding a stale handle.
			for( size_t grab = g_playerGrabs.size(); grab > 0; --grab )
			{
				const NPCPhysicsPlayerGrab &held = g_playerGrabs[grab - 1];
				if( held.propEntityIndex == prop.entityIndex &&
					held.propSerialNumber == prop.serialNumber )
					g_playerGrabs.erase( g_playerGrabs.begin() + ( grab - 1 ) );
			}

			JPhys_DestroyDynamicProp( prop );
			g_dynamicProps.erase( g_dynamicProps.begin() + ( i - 1 ) );
		}
	}

	static int JPhys_FindActorCollider( int entityIndex )
	{
		for( size_t i = 0; i < g_actorColliders.size(); ++i )
			if( g_actorColliders[i].entityIndex == entityIndex )
				return static_cast<int>( i );
		return -1;
	}

	static int JPhys_FindDynamicProp( edict_t *ent )
	{
		if( !ent || ent->free )
			return -1;

		const int entityIndex = ENTINDEX( ent );
		for( size_t i = 0; i < g_dynamicProps.size(); ++i )
		{
			const NPCPhysicsDynamicProp &prop = g_dynamicProps[i];
			if( prop.entityIndex == entityIndex &&
				prop.entity == ent &&
				prop.serialNumber == ent->serialnumber &&
				prop.IsAlive() &&
				!prop.GetBodyID().IsInvalid() )
				return static_cast<int>( i );
		}
		return -1;
	}

	static int JPhys_FindDynamicPropByIndex( int entityIndex )
	{
		if( entityIndex <= 0 )
			return -1;

		for( size_t i = 0; i < g_dynamicProps.size(); ++i )
		{
			const NPCPhysicsDynamicProp &prop = g_dynamicProps[i];
			if( prop.entityIndex == entityIndex &&
				prop.entity && !prop.entity->free &&
				prop.entity->serialnumber == prop.serialNumber &&
				prop.IsAlive() &&
				!prop.GetBodyID().IsInvalid() )
				return static_cast<int>( i );
		}
		return -1;
	}

	struct NPCPhysicsTraceResult
	{
		bool hit;
		bool startSolid;
		bool allSolid;
		float fraction;
		Vec3 endPosition;
		Vec3 planeNormal;
		float planeDistance;
		Vec3 contactPoint;

		NPCPhysicsTraceResult()
			: hit( false ),
			  startSolid( false ),
			  allSolid( false ),
			  fraction( 1.0f ),
			  endPosition( 0.0f, 0.0f, 0.0f ),
			  planeNormal( 0.0f, 0.0f, 0.0f ),
			  planeDistance( 0.0f ),
			  contactPoint( 0.0f, 0.0f, 0.0f )
		{
		}
	};

	static Ref<Shape> JPhys_GetTraceHullShape( const Vec3 &requestedHalfExtents )
	{
		const Vec3 halfExtents(
			(std::max)( 0.02f, (std::min)( requestedHalfExtents.GetX(), 2048.0f ) ),
			(std::max)( 0.02f, (std::min)( requestedHalfExtents.GetY(), 2048.0f ) ),
			(std::max)( 0.02f, (std::min)( requestedHalfExtents.GetZ(), 2048.0f ) )
		);
		if( !std::isfinite( halfExtents.GetX() ) ||
			!std::isfinite( halfExtents.GetY() ) ||
			!std::isfinite( halfExtents.GetZ() ) )
			return Ref<Shape>();

		for( size_t i = 0; i < g_traceHullShapes.size(); ++i )
		{
			const NPCPhysicsTraceHullShape &cached = g_traceHullShapes[i];
			if( fabsf( cached.halfExtents.GetX() - halfExtents.GetX() ) < 0.001f &&
				fabsf( cached.halfExtents.GetY() - halfExtents.GetY() ) < 0.001f &&
				fabsf( cached.halfExtents.GetZ() - halfExtents.GetZ() ) < 0.001f )
				return cached.shape;
		}

		BoxShapeSettings settings( halfExtents, 0.01f );
		Shape::ShapeResult shapeResult = settings.Create();
		if( !shapeResult.IsValid() || !shapeResult.Get() )
			return Ref<Shape>();

		NPCPhysicsTraceHullShape cached;
		cached.halfExtents = halfExtents;
		cached.shape = shapeResult.Get();
		g_traceHullShapes.push_back( cached );
		return cached.shape;
	}

	static Vec3 JPhys_TraceContactNormal( const Vec3 &penetrationAxis, const Vec3 &displacement )
	{
		Vec3 normal = -penetrationAxis;
		const float normalLength = normal.Length();
		if( std::isfinite( normalLength ) && normalLength > 0.0001f )
			return normal / normalLength;

		const float movementLength = displacement.Length();
		if( std::isfinite( movementLength ) && movementLength > 0.0001f )
			return ( -displacement ) / movementLength;

		return Vec3( 0.0f, 0.0f, 1.0f );
	}

	static bool JPhys_TraceDynamicProp(
		const NPCPhysicsDynamicProp &prop,
		const float *start,
		const float *mins,
		const float *maxs,
		const float *end,
		NPCPhysicsTraceResult &trace )
	{
		if( !g_jphysWorld.initialized || !g_jphysWorld.system ||
			!prop.IsAlive() || prop.GetBodyID().IsInvalid() ||
			!prop.physicsObject || !prop.physicsObject->IsCollisionEnabled() ||
			!start || !mins || !maxs || !end )
			return false;

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		if( !bodyInterface.IsAdded( prop.GetBodyID() ) )
			return false;

		float center[3];
		for( int axis = 0; axis < 3; ++axis )
		{
			if( !std::isfinite( start[axis] ) ||
				!std::isfinite( end[axis] ) ||
				!std::isfinite( mins[axis] ) ||
				!std::isfinite( maxs[axis] ) ||
				maxs[axis] < mins[axis] )
				return false;

			center[axis] = ( mins[axis] + maxs[axis] ) * 0.5f;
		}
		const Vec3 halfExtents(
			( maxs[0] - mins[0] ) * 0.5f,
			( maxs[1] - mins[1] ) * 0.5f,
			( maxs[2] - mins[2] ) * 0.5f
		);

		Ref<Shape> movingShape = JPhys_GetTraceHullShape( halfExtents );
		if( !movingShape.GetPtr() )
			return false;

		const Vec3 displacement(
			end[0] - start[0], end[1] - start[1], end[2] - start[2] );
		const RVec3 startCenter(
			start[0] + center[0], start[1] + center[1], start[2] + center[2] );
		const RVec3 endCenter(
			end[0] + center[0], end[1] + center[1], end[2] + center[2] );
		const RMat44 startTransform =
			RMat44::sRotationTranslation( Quat::sIdentity(), startCenter );
		const RMat44 endTransform =
			RMat44::sRotationTranslation( Quat::sIdentity(), endCenter );
		const NPCPhysicsSingleBodyFilter bodyFilter( prop.GetBodyID() );
		const NarrowPhaseQuery &query = g_jphysWorld.system->GetNarrowPhaseQuery();

		// GoldSrc PMove deliberately traces the player hull down to stay
		// grounded. Its next horizontal move (and stationary endpoint re-test)
		// can start a few units inside a Jolt physbox. Treat a shallow upward
		// support overlap as ground, not as a startsolid/allsolid player trap.
		CollideShapeSettings overlapSettings;
		overlapSettings.mBackFaceMode = EBackFaceMode::CollideWithBackFaces;
		AllHitCollisionCollector<CollideShapeCollector> startOverlap;
		const RVec3 startBaseOffset = startTransform.GetTranslation();
		query.CollideShape(
			movingShape.GetPtr(), Vec3::sReplicate( 1.0f ),
			startTransform, overlapSettings, startBaseOffset,
			startOverlap, BroadPhaseLayerFilter(), ObjectLayerFilter(), bodyFilter
		);

		RVec3 castStartCenter = startCenter;
		const CollideShapeResult *deepestOverlap = NULL;
		const CollideShapeResult *supportOverlap = NULL;
		float deepestDepth = 0.0f;
		float supportDepth = 0.0f;
		Vec3 supportNormal = Vec3::sZero();
		for( size_t i = 0; i < startOverlap.mHits.size(); ++i )
		{
			const CollideShapeResult &hit = startOverlap.mHits[i];
			if( hit.mPenetrationDepth <= 0.001f )
				continue;
			if( hit.mPenetrationDepth > deepestDepth )
			{
				deepestDepth = hit.mPenetrationDepth;
				deepestOverlap = &hit;
			}
			const Vec3 normal = JPhys_TraceContactNormal(
				hit.mPenetrationAxis, displacement );
			if( normal.GetZ() > 0.70f && hit.mPenetrationDepth > supportDepth )
			{
				supportDepth = hit.mPenetrationDepth;
				supportOverlap = &hit;
				supportNormal = normal;
			}
		}

		const bool shallowSupport = supportOverlap && supportDepth <= 4.0f &&
			( !deepestOverlap || deepestDepth <= supportDepth + 0.001f );
		if( shallowSupport )
		{
			const Vec3 contactPoint(
				float( startBaseOffset.GetX() ) + supportOverlap->mContactPointOn2.GetX(),
				float( startBaseOffset.GetY() ) + supportOverlap->mContactPointOn2.GetY(),
				float( startBaseOffset.GetZ() ) + supportOverlap->mContactPointOn2.GetZ() );
			if( displacement.GetZ() < -0.001f )
			{
				// A downward support probe should hit the top at fraction zero,
				// but must not report the player as trapped in an allsolid volume.
				trace.hit = true;
				trace.startSolid = true;
				trace.allSolid = false;
				trace.fraction = 0.0f;
				trace.endPosition = Vec3( start[0], start[1], start[2] );
				trace.planeNormal = supportNormal;
				trace.planeDistance = supportNormal.Dot( contactPoint );
				trace.contactPoint = contactPoint;
				return true;
			}
			// For horizontal, upward and stationary re-tests, move only the
			// temporary sweep origin beyond the support plane. Keep the trace
			// end position measured from the original GoldSrc start.
			const float correction = supportDepth + 0.02f;
			castStartCenter = RVec3(
				startCenter.GetX() + supportNormal.GetX() * correction,
				startCenter.GetY() + supportNormal.GetY() * correction,
				startCenter.GetZ() + supportNormal.GetZ() * correction
			);
		}
		else if( deepestOverlap )
		{
			const Vec3 normal = JPhys_TraceContactNormal(
				deepestOverlap->mPenetrationAxis, displacement );
			const Vec3 contactPoint(
				float( startBaseOffset.GetX() ) + deepestOverlap->mContactPointOn2.GetX(),
				float( startBaseOffset.GetY() ) + deepestOverlap->mContactPointOn2.GetY(),
				float( startBaseOffset.GetZ() ) + deepestOverlap->mContactPointOn2.GetZ() );
			if( deepestDepth > 1.0f )
			{
				trace.startSolid = true;
				trace.fraction = 1.0f;
				trace.endPosition = Vec3( end[0], end[1], end[2] );
				trace.planeNormal = normal;
				trace.planeDistance = normal.Dot( contactPoint );
				trace.contactPoint = contactPoint;

				AnyHitCollisionCollector<CollideShapeCollector> endOverlap;
				const RVec3 endBaseOffset = endTransform.GetTranslation();
				query.CollideShape(
					movingShape.GetPtr(), Vec3::sReplicate( 1.0f ),
					endTransform, overlapSettings, endBaseOffset,
					endOverlap, BroadPhaseLayerFilter(), ObjectLayerFilter(), bodyFilter
				);
				trace.allSolid = endOverlap.HadHit() &&
					endOverlap.mHit.mPenetrationDepth > 0.001f;
				trace.hit = trace.allSolid;
				if( trace.allSolid )
				{
					trace.fraction = 0.0f;
					trace.endPosition = Vec3( start[0], start[1], start[2] );
				}
				return true;
			}
			const float correction = deepestDepth + 0.02f;
			castStartCenter = RVec3(
				startCenter.GetX() + normal.GetX() * correction,
				startCenter.GetY() + normal.GetY() * correction,
				startCenter.GetZ() + normal.GetZ() * correction
			);
		}

		const RMat44 castStartTransform =
			RMat44::sRotationTranslation( Quat::sIdentity(), castStartCenter );
		const RVec3 castStartBaseOffset = castStartTransform.GetTranslation();

		// Match VPhysics-Jolt's Source-compatible sweep defaults. A moving
		// player hull should stop at the first front-face contact; back-face
		// and deepest-point hits can snag the hull around convex prop edges.
		ShapeCastSettings castSettings;
		castSettings.SetBackFaceMode( EBackFaceMode::IgnoreBackFaces );
		castSettings.mUseShrunkenShapeAndConvexRadius = false;
		castSettings.mReturnDeepestPoint = false;
		const RShapeCast shapeCast(
			movingShape.GetPtr(),
			Vec3::sReplicate( 1.0f ),
			castStartTransform,
			displacement
		);
		ClosestHitCollisionCollector<CastShapeCollector> collector;
		query.CastShape(
			shapeCast,
			castSettings,
			castStartBaseOffset,
			collector,
			BroadPhaseLayerFilter(),
			ObjectLayerFilter(),
			bodyFilter
		);

		if( !collector.HadHit() )
			return true;

		const ShapeCastResult &hit = collector.mHit;
		if( !std::isfinite( hit.mFraction ) )
			return true;

		trace.hit = true;
		trace.fraction = (std::max)( 0.0f, (std::min)( hit.mFraction, 1.0f ) );
		trace.endPosition = Vec3(
			start[0] + displacement.GetX() * trace.fraction,
			start[1] + displacement.GetY() * trace.fraction,
			start[2] + displacement.GetZ() * trace.fraction );
		trace.planeNormal = JPhys_TraceContactNormal(
			hit.mPenetrationAxis, displacement );

		const Vec3 contactPoint(
			float( castStartBaseOffset.GetX() ) + hit.mContactPointOn2.GetX(),
			float( castStartBaseOffset.GetY() ) + hit.mContactPointOn2.GetY(),
			float( castStartBaseOffset.GetZ() ) + hit.mContactPointOn2.GetZ() );
		trace.planeDistance = trace.planeNormal.Dot( contactPoint );
		trace.contactPoint = contactPoint;
		return true;
	}

	static bool JPhys_TraceAABB(
		const float *targetMins,
		const float *targetMaxs,
		const float *start,
		const float *mins,
		const float *maxs,
		const float *end,
		NPCPhysicsTraceResult &trace )
	{
		if( !targetMins || !targetMaxs || !start || !mins || !maxs || !end )
			return false;

		float expandedMins[3];
		float expandedMaxs[3];
		float delta[3];
		bool startInside = true;
		bool endInside = true;
		for( int axis = 0; axis < 3; ++axis )
		{
			if( !std::isfinite( targetMins[axis] ) ||
				!std::isfinite( targetMaxs[axis] ) ||
				!std::isfinite( start[axis] ) ||
				!std::isfinite( end[axis] ) ||
				!std::isfinite( mins[axis] ) ||
				!std::isfinite( maxs[axis] ) ||
				targetMaxs[axis] < targetMins[axis] ||
				maxs[axis] < mins[axis] )
				return false;

			expandedMins[axis] = targetMins[axis] - maxs[axis];
			expandedMaxs[axis] = targetMaxs[axis] - mins[axis];
			delta[axis] = end[axis] - start[axis];
			if( start[axis] <= expandedMins[axis] + 0.0001f ||
				start[axis] >= expandedMaxs[axis] - 0.0001f )
				startInside = false;
			if( end[axis] <= expandedMins[axis] + 0.0001f ||
				end[axis] >= expandedMaxs[axis] - 0.0001f )
				endInside = false;
		}

		if( startInside )
		{
			trace.startSolid = true;
			trace.allSolid = endInside;
			trace.hit = endInside;
			trace.fraction = endInside ? 0.0f : 1.0f;
			trace.endPosition = endInside
				? Vec3( start[0], start[1], start[2] )
				: Vec3( end[0], end[1], end[2] );

			int nearestAxis = 0;
			bool nearestIsMin = true;
			float nearestDistance = FLT_MAX;
			for( int axis = 0; axis < 3; ++axis )
			{
				const float toMin = start[axis] - expandedMins[axis];
				const float toMax = expandedMaxs[axis] - start[axis];
				if( toMin < nearestDistance )
				{
					nearestDistance = toMin;
					nearestAxis = axis;
					nearestIsMin = true;
				}
				if( toMax < nearestDistance )
				{
					nearestDistance = toMax;
					nearestAxis = axis;
					nearestIsMin = false;
				}
			}
			trace.planeNormal = Vec3(
				nearestAxis == 0 ? ( nearestIsMin ? -1.0f : 1.0f ) : 0.0f,
				nearestAxis == 1 ? ( nearestIsMin ? -1.0f : 1.0f ) : 0.0f,
				nearestAxis == 2 ? ( nearestIsMin ? -1.0f : 1.0f ) : 0.0f
			);
			trace.planeDistance = nearestIsMin
				? -targetMins[nearestAxis] : targetMaxs[nearestAxis];
			return true;
		}

		float enterFraction = -FLT_MAX;
		float leaveFraction = FLT_MAX;
		int enterAxis = -1;
		float enterNormal = 0.0f;
		for( int axis = 0; axis < 3; ++axis )
		{
			if( fabsf( delta[axis] ) < 0.000001f )
			{
				if( start[axis] < expandedMins[axis] ||
					start[axis] > expandedMaxs[axis] )
					return true;
				continue;
			}

			float nearFraction;
			float farFraction;
			float nearNormal;
			if( delta[axis] > 0.0f )
			{
				nearFraction = ( expandedMins[axis] - start[axis] ) / delta[axis];
				farFraction = ( expandedMaxs[axis] - start[axis] ) / delta[axis];
				nearNormal = -1.0f;
			}
			else
			{
				nearFraction = ( expandedMaxs[axis] - start[axis] ) / delta[axis];
				farFraction = ( expandedMins[axis] - start[axis] ) / delta[axis];
				nearNormal = 1.0f;
			}

			if( nearFraction > enterFraction )
			{
				enterFraction = nearFraction;
				enterAxis = axis;
				enterNormal = nearNormal;
			}
			leaveFraction = (std::min)( leaveFraction, farFraction );
			if( enterFraction > leaveFraction )
				return true;
		}

		if( enterAxis >= 0 && enterFraction >= 0.0f &&
			enterFraction <= 1.0f && leaveFraction >= enterFraction )
		{
			trace.hit = true;
			trace.fraction = enterFraction;
			trace.endPosition = Vec3(
				start[0] + delta[0] * enterFraction,
				start[1] + delta[1] * enterFraction,
				start[2] + delta[2] * enterFraction );
			trace.planeNormal = Vec3(
				enterAxis == 0 ? enterNormal : 0.0f,
				enterAxis == 1 ? enterNormal : 0.0f,
				enterAxis == 2 ? enterNormal : 0.0f
			);
			trace.planeDistance = enterNormal < 0.0f
				? -targetMins[enterAxis] : targetMaxs[enterAxis];
		}
		return true;
	}

	static void JPhys_WriteServerTrace(
		xash_trace_s *trace,
		edict_t *ent,
		const NPCPhysicsTraceResult &result )
	{
		if( !trace )
			return;

		trace->allsolid = result.allSolid ? TRUE : FALSE;
		trace->startsolid = result.startSolid ? TRUE : FALSE;
		trace->inopen = result.allSolid ? FALSE : TRUE;
		trace->inwater = FALSE;
		trace->fraction = result.fraction;
		trace->endpos[0] = result.endPosition.GetX();
		trace->endpos[1] = result.endPosition.GetY();
		trace->endpos[2] = result.endPosition.GetZ();
		trace->plane.normal[0] = result.planeNormal.GetX();
		trace->plane.normal[1] = result.planeNormal.GetY();
		trace->plane.normal[2] = result.planeNormal.GetZ();
		trace->plane.dist = result.planeDistance;
		trace->ent = ( result.hit || result.startSolid ) ? ent : NULL;
		trace->hitgroup = 0;
	}

	static void JPhys_WritePMTrace(
		pmtrace_t *trace,
		const NPCPhysicsTraceResult &result )
	{
		if( !trace )
			return;

		trace->allsolid = result.allSolid ? TRUE : FALSE;
		trace->startsolid = result.startSolid ? TRUE : FALSE;
		trace->inopen = result.allSolid ? FALSE : TRUE;
		trace->inwater = FALSE;
		trace->fraction = result.fraction;
		trace->endpos[0] = result.endPosition.GetX();
		trace->endpos[1] = result.endPosition.GetY();
		trace->endpos[2] = result.endPosition.GetZ();
		trace->plane.normal[0] = result.planeNormal.GetX();
		trace->plane.normal[1] = result.planeNormal.GetY();
		trace->plane.normal[2] = result.planeNormal.GetZ();
		trace->plane.dist = result.planeDistance;
		trace->deltavelocity[0] = 0.0f;
		trace->deltavelocity[1] = 0.0f;
		trace->deltavelocity[2] = 0.0f;
		trace->hitgroup = 0;
		// The engine assigns pmtrace_t::ent as the physent-array ordinal.
	}

	static void JPhys_ClipMoveToEntity(
		edict_t *ent,
		const float *start,
		float *mins,
		float *maxs,
		const float *end,
		xash_trace_s *trace )
	{
		NPCPhysicsTraceResult result;
		if( start )
			result.endPosition = Vec3( start[0], start[1], start[2] );
		if( end )
			result.endPosition = Vec3( end[0], end[1], end[2] );

		bool traced = false;
		if( ent && !ent->free && start && mins && maxs && end )
		{
			const int propIndex = JPhys_FindDynamicProp( ent );
			if( propIndex >= 0 )
			{
				if( g_playerControllerReconciliationTrace )
				{
					// Jolt has already resolved this player/physbox contact. Do not
					// let a second zero-length GoldSrc trace veto the same result.
					traced = true;
				}
				else
					traced = JPhys_TraceDynamicProp(
						g_dynamicProps[propIndex], start, mins, maxs, end, result );
			}

			if( !traced )
				traced = JPhys_TraceAABB(
					&ent->v.absmin[0], &ent->v.absmax[0],
					start, mins, maxs, end, result );
		}
		JPhys_WriteServerTrace( trace, ent, result );
	}

	static void JPhys_ClipPMoveToEntity(
		physent_t *pe,
		const float *start,
		float *mins,
		float *maxs,
		const float *end,
		pmtrace_t *trace )
	{
		NPCPhysicsTraceResult result;
		if( start )
			result.endPosition = Vec3( start[0], start[1], start[2] );
		if( end )
			result.endPosition = Vec3( end[0], end[1], end[2] );

		bool traced = false;
		if( pe && start && mins && maxs && end )
		{
			const int propIndex = JPhys_FindDynamicPropByIndex( pe->info );
			if( propIndex >= 0 )
			{
				NPCPhysicsDynamicProp &prop = g_dynamicProps[propIndex];
				traced = JPhys_TraceDynamicProp(
					prop, start, mins, maxs, end, result );
			}

			if( !traced )
			{
				float targetMins[3];
				float targetMaxs[3];
				for( int axis = 0; axis < 3; ++axis )
				{
					targetMins[axis] = pe->origin[axis] + pe->mins[axis];
					targetMaxs[axis] = pe->origin[axis] + pe->maxs[axis];
				}
				traced = JPhys_TraceAABB(
					targetMins, targetMaxs,
					start, mins, maxs, end, result );
			}
		}
		JPhys_WritePMTrace( trace, result );
	}

	/*
	 * GoldSrc PMove treats the dynamic physbox as a blocking trace target.
	 * Source's player controller would transfer this attempted movement into
	 * the contacted VPhysics body, subject to a mass and push-speed limit.
	 * We preserve GoldSrc's normal trace/slide response, but apply the same
	 * bounded push to the Jolt-owned prop before returning the trace.
	 */

	static bool JPhys_IsActorColliderCandidate( edict_t *ent )
	{
		if( !ent || ent->free )
			return false;

		const int flags = ent->v.flags;
		if( ( flags & ( FL_KILLME | FL_DORMANT ) ) ||
			NPCPhysics_IsRagdollEntity( ent ) )
			return false;

		// Keep func_pushable under GoldSrc movement ownership while mirroring
		// its box as a kinematic Jolt surface for reciprocal ragdoll contacts.
		if( FClassnameIs( &ent->v, "func_pushable" ) )
			return ent->v.movetype == MOVETYPE_PUSHSTEP &&
				ent->v.solid == SOLID_BBOX;

		// Tossed and bouncing bbox entities (dropped items, weapon boxes and
		// similar props) remain GoldSrc-owned. Only bounded, non-actor entities
		// are mirrored; arbitrary custom movement types are deliberately excluded.
		if( !( flags & ( FL_CLIENT | FL_MONSTER ) ) &&
			( ent->v.movetype == MOVETYPE_TOSS ||
			  ent->v.movetype == MOVETYPE_BOUNCE ) )
			return ent->v.solid == SOLID_BBOX ||
				ent->v.solid == SOLID_SLIDEBOX;

		if( !( flags & ( FL_CLIENT | FL_MONSTER ) ) ||
			ent->v.deadflag != DEAD_NO || ent->v.health <= 0.0f )
			return false;

		if( ent->v.movetype != MOVETYPE_WALK &&
			ent->v.movetype != MOVETYPE_STEP &&
			ent->v.movetype != MOVETYPE_FLY )
			return false;

		return ent->v.solid == SOLID_SLIDEBOX || ent->v.solid == SOLID_BBOX;
	}

	static Vec3 JPhys_ClampPlayerVelocityToContactPlanes(
		const Vec3 &velocity,
		const std::vector<NPCPhysicsPlayerContactPlane> &planes );

	static Vec3 JPhys_GetPlayerDynamicGroundVelocity(
		edict_t *player,
		BodyInterface &bodyInterface,
		const Vec3 &origin )
	{
		const int colliderIndex = player && !player->free
			? JPhys_FindActorCollider( ENTINDEX( player ) ) : -1;
		NPCPhysicsActorCollider *playerCollider =
			colliderIndex >= 0 ? &g_actorColliders[colliderIndex] : NULL;

		if( !player || player->free ||
			!( player->v.flags & FL_ONGROUND ) ||
			!player->v.groundentity || player->v.groundentity->free )
		{
			if( playerCollider && playerCollider->isPlayerController )
				playerCollider->groundAnchor.Reset();
			return Vec3::sZero();
		}

		edict_t *ground = player->v.groundentity;
		Vec3 groundVelocity = Vec3::sZero();
		const int propIndex = JPhys_FindDynamicProp( ground );
		const NPCPhysicsDynamicProp *rideableProp = propIndex >= 0
			? &g_dynamicProps[propIndex] : NULL;
		const bool hasRideableDynamicGround = rideableProp &&
			rideableProp->physicsObject &&
			rideableProp->physicsObject->IsCollisionEnabled() &&
			JoltPhysicsBackend::IsRideablePlayerSupport(
				rideableProp->GetMass(), NPC_PHYSICS_PLAYER_CONTROLLER_MASS ) &&
			!rideableProp->GetBodyID().IsInvalid() &&
			bodyInterface.IsAdded( rideableProp->GetBodyID() );
		if( hasRideableDynamicGround )
		{
			const NPCPhysicsDynamicProp &prop = *rideableProp;
			if( !prop.GetBodyID().IsInvalid() && bodyInterface.IsAdded( prop.GetBodyID() ) )
			{
				RVec3 bodyPosition;
				Quat bodyRotation;
				bodyInterface.GetPositionAndRotation(
					prop.GetBodyID(), bodyPosition, bodyRotation );

				const Vec3 bodyOrigin(
					float( bodyPosition.GetX() ),
					float( bodyPosition.GetY() ),
					float( bodyPosition.GetZ() ) );
				Vec3 worldAnchor = bodyOrigin;
				const bool anchorMatches =
					playerCollider && playerCollider->isPlayerController &&
					playerCollider->groundAnchor.Matches(
						prop.GetBodyID(), ENTINDEX( ground ), ground->serialnumber );
				if( anchorMatches )
				{
					worldAnchor = playerCollider->groundAnchor.GetWorldPosition(
						bodyOrigin, bodyRotation );
				}
				else
				{
					// Source stores the player's support position in the platform's
					// local frame. Use the player-shadow centre, not a guessed point
					// a fixed distance below the feet.
					const Vec3 shadowPosition = origin +
						( playerCollider && playerCollider->isPlayerController
							? playerCollider->centerOffset : Vec3::sZero() );
					const Vec3 localAnchor = bodyRotation.Conjugated() *
						( shadowPosition - bodyOrigin );
					worldAnchor = bodyOrigin + bodyRotation * localAnchor;
					if( playerCollider && playerCollider->isPlayerController )
						playerCollider->groundAnchor.Capture(
							prop.GetBodyID(), ENTINDEX( ground ), ground->serialnumber,
							shadowPosition, bodyOrigin, bodyRotation );
				}
				if( prop.physicsObject )
					prop.physicsObject->GetVelocityAtPoint(
						bodyInterface,
						RVec3( worldAnchor.GetX(), worldAnchor.GetY(), worldAnchor.GetZ() ),
						groundVelocity );
			}
		}

		if( playerCollider && playerCollider->isPlayerController &&
			( !hasRideableDynamicGround ||
			  !playerCollider->groundAnchor.Matches(
				rideableProp->GetBodyID(), ENTINDEX( ground ), ground->serialnumber ) ) )
			playerCollider->groundAnchor.Reset();

		if( ground->v.flags & FL_CONVEYOR )
		{
			groundVelocity += Vec3(
				ground->v.movedir[0] * ground->v.speed,
				ground->v.movedir[1] * ground->v.speed,
				ground->v.movedir[2] * ground->v.speed );
		}

		if( !std::isfinite( groundVelocity.GetX() ) ||
			!std::isfinite( groundVelocity.GetY() ) ||
			!std::isfinite( groundVelocity.GetZ() ) )
			return Vec3::sZero();

		return groundVelocity;
	}

	static void JPhys_RefreshPlayerGroundAnchor(
		edict_t *player,
		BodyInterface &bodyInterface,
		const Vec3 &shadowPosition,
		NPCPhysicsActorCollider &collider )
	{
		collider.groundAnchor.Reset();

		if( !player || player->free ||
			!( player->v.flags & FL_ONGROUND ) ||
			!player->v.groundentity || player->v.groundentity->free )
			return;

		edict_t *ground = player->v.groundentity;
		const int propIndex = JPhys_FindDynamicProp( ground );
		if( propIndex < 0 )
			return;

		const NPCPhysicsDynamicProp &prop = g_dynamicProps[propIndex];
		if( !prop.physicsObject || !prop.physicsObject->IsCollisionEnabled() ||
			!JoltPhysicsBackend::IsRideablePlayerSupport(
				prop.GetMass(), NPC_PHYSICS_PLAYER_CONTROLLER_MASS ) ||
			prop.GetBodyID().IsInvalid() || !bodyInterface.IsAdded( prop.GetBodyID() ) )
			return;

		RVec3 bodyPosition;
		Quat bodyRotation;
		if( !prop.physicsObject ||
			!prop.physicsObject->GetPositionAndRotation(
				bodyInterface, bodyPosition, bodyRotation ) )
			return;
		const Vec3 bodyOrigin(
			float( bodyPosition.GetX() ),
			float( bodyPosition.GetY() ),
			float( bodyPosition.GetZ() ) );
		collider.groundAnchor.Capture(
			prop.GetBodyID(), ENTINDEX( ground ), ground->serialnumber,
			shadowPosition, bodyOrigin, bodyRotation );
	}

	static void JPhys_UpdateActorColliders()
	{
		if( !g_jphysWorld.initialized || !gpGlobals )
			return;

		std::vector<int> presentEntities;
		presentEntities.reserve( 32 );
		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();

		float frameTime = gpGlobals->frametime;
		if( frameTime < 0.0f )
			frameTime = 0.0f;
		if( frameTime > 0.1f )
			frameTime = 0.1f;

		for( int entityIndex = 1; entityIndex < gpGlobals->maxEntities; ++entityIndex )
		{
			edict_t *ent = INDEXENT( entityIndex );
			if( !JPhys_IsActorColliderCandidate( ent ) )
				continue;

			const bool isPlayerController = ( ent->v.flags & FL_CLIENT ) != 0;
			const bool isPushable = FClassnameIs( &ent->v, "func_pushable" );
			const bool isMovableObject = !isPushable &&
				( ent->v.movetype == MOVETYPE_TOSS ||
				  ent->v.movetype == MOVETYPE_BOUNCE );
			const float minimumHalfExtent = isMovableObject ? 0.5f : 1.0f;
			const Vec3 mins( ent->v.mins[0], ent->v.mins[1], ent->v.mins[2] );
			const Vec3 maxs( ent->v.maxs[0], ent->v.maxs[1], ent->v.maxs[2] );
			const Vec3 halfExtents = ( maxs - mins ) * 0.5f;
			const Vec3 centerOffset = ( maxs + mins ) * 0.5f;
			if( !std::isfinite( halfExtents.GetX() ) ||
				!std::isfinite( halfExtents.GetY() ) ||
				!std::isfinite( halfExtents.GetZ() ) ||
				!std::isfinite( centerOffset.GetX() ) ||
				!std::isfinite( centerOffset.GetY() ) ||
				!std::isfinite( centerOffset.GetZ() ) ||
				halfExtents.GetX() < minimumHalfExtent ||
				halfExtents.GetY() < minimumHalfExtent ||
				halfExtents.GetZ() < minimumHalfExtent ||
				halfExtents.GetX() > 128.0f || halfExtents.GetY() > 128.0f ||
				halfExtents.GetZ() > 128.0f )
				continue;

			presentEntities.push_back( entityIndex );
			const Vec3 position(
				ent->v.origin[0] + centerOffset.GetX(),
				ent->v.origin[1] + centerOffset.GetY(),
				ent->v.origin[2] + centerOffset.GetZ() );

			int colliderIndex = JPhys_FindActorCollider( entityIndex );
			bool playerHullResized = false;
			if( colliderIndex >= 0 )
			{
				NPCPhysicsActorCollider &existing = g_actorColliders[colliderIndex];
				const Vec3 extentDelta = halfExtents - existing.halfExtents;
				playerHullResized = isPlayerController &&
					extentDelta.LengthSq() > 0.0001f;
				if( existing.serialNumber != ent->serialnumber ||
					existing.isPlayerController != isPlayerController ||
					existing.isPushable != isPushable ||
					existing.isMovableObject != isMovableObject ||
					extentDelta.LengthSq() > 0.0001f )
				{
					JPhys_DestroyActorCollider( existing );
					g_actorColliders.erase( g_actorColliders.begin() + colliderIndex );
					colliderIndex = -1;
				}
			}

			if( colliderIndex < 0 )
			{
				BoxShapeSettings shapeSettings( halfExtents );
				Shape::ShapeResult shapeResult = shapeSettings.Create();
				if( !shapeResult.IsValid() )
					continue;

				const EMotionType motionType = isPlayerController
					? EMotionType::Dynamic : EMotionType::Kinematic;
				const ObjectLayer objectLayer = isPlayerController
					? PLAYER_CONTROLLER_OBJECT_LAYER
					: ( isPushable ? PUSHABLE_KINEMATIC_OBJECT_LAYER :
						( isMovableObject ? MOVABLE_KINEMATIC_OBJECT_LAYER
							: BRUSH_KINEMATIC_OBJECT_LAYER ) );
				BodyCreationSettings bodySettings(
					shapeResult.Get(),
					RVec3( position.GetX(), position.GetY(), position.GetZ() ),
					Quat::sIdentity(),
					motionType,
					objectLayer
				);
				bodySettings.mUserData = static_cast<uint64_t>( entityIndex );
				bodySettings.mFriction = 0.65f;
				bodySettings.mRestitution = 0.0f;

				if( isPlayerController )
				{
					// Source SetupVPhysicsShadow: 85 kg, no gravity, no drag,
					// and effectively infinite inertia. Locking all rotations
					// gives Jolt the same translation-only shadow body.
					bodySettings.mAllowedDOFs =
						EAllowedDOFs::TranslationX |
						EAllowedDOFs::TranslationY |
						EAllowedDOFs::TranslationZ;
					bodySettings.mOverrideMassProperties =
						EOverrideMassProperties::CalculateInertia;
					bodySettings.mMassPropertiesOverride.mMass = NPC_PHYSICS_PLAYER_CONTROLLER_MASS;
					bodySettings.mGravityFactor = 0.0f;
					bodySettings.mLinearDamping = 0.0f;
					bodySettings.mAngularDamping = 100.0f;
					bodySettings.mAllowSleeping = false;
					bodySettings.mMaxLinearVelocity = RAGDOLL_VELOCITY_LIMIT;
				}

				const BodyID bodyID = bodyInterface.CreateAndAddBody(
					bodySettings, EActivation::Activate );
				if( bodyID.IsInvalid() )
					continue;

				NPCPhysicsActorCollider collider;
				collider.entityIndex = entityIndex;
				collider.serialNumber = ent->serialnumber;
				collider.bodyID = bodyID;
				collider.position = position;
				collider.centerOffset = centerOffset;
				collider.halfExtents = halfExtents;
				if( isPlayerController )
				{
					collider.lastValidOrigin = Vec3(
						ent->v.origin[0], ent->v.origin[1], ent->v.origin[2] );
					collider.hasLastValidOrigin = true;
				}
				collider.isPushable = isPushable;
				collider.isMovableObject = isMovableObject;
				collider.isPlayerController = isPlayerController;
				collider.targetPosition = position;
				collider.targetVelocity = Vec3(
					ent->v.velocity[0], ent->v.velocity[1], ent->v.velocity[2] );
				collider.maximumSpeed = collider.targetVelocity;
				g_actorColliders.push_back( collider );

				if( playerHullResized )
				{
					for( size_t p = 0; p < g_dynamicProps.size(); ++p )
					{
						NPCPhysicsDynamicProp &dynamicProp = g_dynamicProps[p];
						if( dynamicProp.physicsObject )
							dynamicProp.physicsObject->Activate( bodyInterface );
					}
				}

				ALERT(
					at_console,
					"[Jolt physics] Added %s hull: entity=%d half=(%.1f %.1f %.1f) mass=%.1f.\n",
					isPlayerController ? "dynamic player-shadow" : "kinematic actor",
					entityIndex, halfExtents.GetX(), halfExtents.GetY(),
					halfExtents.GetZ(), isPlayerController ? NPC_PHYSICS_PLAYER_CONTROLLER_MASS : 0.0f
				);
				continue;
			}

			NPCPhysicsActorCollider &collider = g_actorColliders[colliderIndex];
			const Vec3 positionDelta = position - collider.position;
			const bool transformChanged = positionDelta.LengthSq() > 0.0001f;

			if( isPlayerController )
			{
				// Target update equivalent to CPlayerController::Update:
				// drive the shadow toward GoldSrc's post-PMove origin and use
				// the entity velocity as its desired movement velocity.
				collider.targetPosition = position;
				collider.targetVelocity = Vec3(
					ent->v.velocity[0], ent->v.velocity[1], ent->v.velocity[2] );
				collider.lastValidOrigin = Vec3(
					ent->v.origin[0], ent->v.origin[1], ent->v.origin[2] );
				collider.hasLastValidOrigin = true;
				collider.secondsToArrival = frameTime;
				const float targetSpeedSquared = collider.targetVelocity.LengthSq();
				collider.controllerEnabled =
					std::isfinite( targetSpeedSquared ) && targetSpeedSquared > 0.1f;
				collider.updatedSinceLast = true;

				const Vec3 playerOrigin(
					ent->v.origin[0], ent->v.origin[1], ent->v.origin[2] );
				JPhys_RefreshPlayerGroundAnchor(
					ent, bodyInterface, position, collider );
				const Vec3 groundVelocity =
					JPhys_GetPlayerDynamicGroundVelocity( ent, bodyInterface, playerOrigin );
				const Vec3 currentVelocity =
					bodyInterface.GetLinearVelocity( collider.bodyID ) - groundVelocity;
				const float targetSpeed = std::sqrt(
					(std::max)( 0.0f, targetSpeedSquared ) );
				Vec3 available = collider.targetVelocity;
				if( targetSpeed > 0.0001f )
				{
					const Vec3 direction = collider.targetVelocity / targetSpeed;
					const float alongTarget = direction.Dot( currentVelocity );
					if( alongTarget > 0.0f )
						available -= direction * alongTarget;
				}
				collider.maximumSpeed = Vec3(
					fabsf( available.GetX() ),
					fabsf( available.GetY() ),
					fabsf( available.GetZ() ) );

				if( transformChanged && positionDelta.LengthSq() > 24.0f * 24.0f )
				{
					// Source uses a 24-unit maximum error recovery distance.
					bodyInterface.SetPositionAndRotation(
						collider.bodyID,
						RVec3( position.GetX(), position.GetY(), position.GetZ() ),
						Quat::sIdentity(), EActivation::Activate );
					bodyInterface.SetLinearVelocity(
						collider.bodyID, collider.targetVelocity + groundVelocity );
					collider.lastImpulse = Vec3::sZero();
					collider.contactPlanes.clear();
					collider.secondsToArrival = 0.0f;
				}
				collider.position = position;
				collider.centerOffset = centerOffset;
				collider.wasMoving = transformChanged;
				continue;
			}

			// Other live actors and GoldSrc-owned movable objects remain
			// kinematic surfaces. The player alone is a dynamic shadow body.
			if( frameTime > 0.0001f && ( transformChanged || collider.wasMoving ) )
			{
				if( positionDelta.LengthSq() > 256.0f * 256.0f )
				{
					bodyInterface.SetPositionAndRotation(
						collider.bodyID,
						RVec3( position.GetX(), position.GetY(), position.GetZ() ),
						Quat::sIdentity(), EActivation::Activate );
				}
				else
				{
					bodyInterface.MoveKinematic(
						collider.bodyID,
						RVec3( position.GetX(), position.GetY(), position.GetZ() ),
						Quat::sIdentity(), frameTime );
				}
				collider.position = position;
				collider.wasMoving = transformChanged;
			}
			collider.centerOffset = centerOffset;
		}

		for( size_t i = g_actorColliders.size(); i > 0; --i )
		{
			const int entityIndex = g_actorColliders[i - 1].entityIndex;
			if( std::find( presentEntities.begin(), presentEntities.end(), entityIndex ) == presentEntities.end() )
			{
				JPhys_DestroyActorCollider( g_actorColliders[i - 1] );
				g_actorColliders.erase( g_actorColliders.begin() + ( i - 1 ) );
			}
		}
	}


	static void JPhys_UpdatePlayerControllers(
		BodyInterface &bodyInterface,
		float deltaTime )
	{
		if( deltaTime <= 0.000001f )
			return;

		for( size_t i = 0; i < g_actorColliders.size(); ++i )
		{
			NPCPhysicsActorCollider &collider = g_actorColliders[i];
			if( !collider.isPlayerController ||
				collider.bodyID.IsInvalid() ||
				!bodyInterface.IsAdded( collider.bodyID ) )
				continue;

			edict_t *player = INDEXENT( collider.entityIndex );
			if( !player || player->free ||
				player->serialnumber != collider.serialNumber )
				continue;

			const Vec3 currentWorldVelocity =
				bodyInterface.GetLinearVelocity( collider.bodyID );
			if( !std::isfinite( currentWorldVelocity.GetX() ) ||
				!std::isfinite( currentWorldVelocity.GetY() ) ||
				!std::isfinite( currentWorldVelocity.GetZ() ) )
				continue;

			const Vec3 playerOrigin(
				player->v.origin[0], player->v.origin[1], player->v.origin[2] );
			const Vec3 groundVelocity =
				JPhys_GetPlayerDynamicGroundVelocity(
					player, bodyInterface, playerOrigin );

			// When explicitly enabled, expose support/controller state for
			// the physbox ride-height and lateral-drift path. Throttle because
			// UpdatePlayerControllers runs per fixed step.
			if( JPhys_GetCvar( "sv_jphys_debug_players", 0.0f ) >= 0.5f &&
				gpGlobals && gpGlobals->time >= collider.nextPushDebugTime &&
				player->v.groundentity && !player->v.groundentity->free )
			{
				edict_t *ground = player->v.groundentity;
				const int supportPropIndex = JPhys_FindDynamicProp( ground );
				const NPCPhysicsDynamicProp *supportProp = supportPropIndex >= 0
					? &g_dynamicProps[supportPropIndex] : NULL;
				const float supportMass =
					supportProp ? supportProp->GetMass() : 0.0f;
				const bool rideableSupport = supportProp &&
					supportProp->physicsObject &&
					supportProp->physicsObject->IsCollisionEnabled() &&
					JoltPhysicsBackend::IsRideablePlayerSupport(
						supportMass, NPC_PHYSICS_PLAYER_CONTROLLER_MASS ) &&
					!supportProp->GetBodyID().IsInvalid() &&
					bodyInterface.IsAdded( supportProp->GetBodyID() );
				if( supportProp )
				{
					const Vec3 relativeShadowVelocity =
						currentWorldVelocity - groundVelocity;
					const char *groundClass = STRING( ground->v.classname );
					ALERT(
						at_console,
						"[Jolt player] Support: player=%d ground=%d class='%s' mass=%.1f rideable=%d onground=%d touched=%d controller=%d pmove-v=(%.1f %.1f %.1f) ground-v=(%.1f %.1f %.1f) shadow-world-v=(%.1f %.1f %.1f) shadow-relative-v=(%.1f %.1f %.1f).\n",
						collider.entityIndex, ENTINDEX( ground ),
						groundClass ? groundClass : "unknown",
						supportMass, rideableSupport ? 1 : 0,
						( player->v.flags & FL_ONGROUND ) ? 1 : 0,
						collider.touchedPhysics ? 1 : 0,
						collider.controllerEnabled ? 1 : 0,
						player->v.velocity[0], player->v.velocity[1], player->v.velocity[2],
						groundVelocity.GetX(), groundVelocity.GetY(), groundVelocity.GetZ(),
						currentWorldVelocity.GetX(), currentWorldVelocity.GetY(), currentWorldVelocity.GetZ(),
						relativeShadowVelocity.GetX(), relativeShadowVelocity.GetY(),
						relativeShadowVelocity.GetZ() );
				}
				collider.nextPushDebugTime = gpGlobals->time + 0.5f;
			}

			Vec3 nextWorldVelocity = currentWorldVelocity;
			Vec3 controllerAcceleration = Vec3::sZero();
			bool controllerUpdated = false;

			if( collider.controllerEnabled )
			{
				// GoldSrc stores movement velocity relative to its support.
				// Compute the controller response in that frame, then restore
				// support velocity before submitting a world-space Jolt velocity.
				Vec3 relativeVelocity = currentWorldVelocity - groundVelocity;

				float fraction = 1.0f;
				if( collider.secondsToArrival > 0.0f )
					fraction = (std::min)( deltaTime / collider.secondsToArrival, 1.0f );
				collider.secondsToArrival = (std::max)(
					0.0f, collider.secondsToArrival - deltaTime );

				if( fraction > 0.0f )
				{
					const float scaleDelta = fraction / deltaTime;
					const RVec3 positionR = bodyInterface.GetPosition( collider.bodyID );
					const Vec3 currentPosition(
						float( positionR.GetX() ),
						float( positionR.GetY() ),
						float( positionR.GetZ() ) );
					const Vec3 positionError = collider.targetPosition - currentPosition;

					// Source CPlayerController owns a separate per-axis velocity
					// controller. Do not reuse the carried-prop shadow controller:
					// PMove remains the source of the player's base locomotion.
					Vec3 maximumSpeed = collider.maximumSpeed;
					if( !collider.updatedSinceLast )
					{
						const float staleLimit = collider.lastImpulse.Length();
						maximumSpeed = Vec3( staleLimit, staleLimit, staleLimit );
					}

					controllerUpdated =
						JoltPhysicsBackend::ComputePlayerController(
							relativeVelocity, positionError, maximumSpeed,
							scaleDelta, 1.0f, &controllerAcceleration );
					if( controllerUpdated )
						nextWorldVelocity = relativeVelocity + groundVelocity;
				}
			}

			// Source evaluates contact push speed using the complete player
			// shadow velocity after its controller update and support velocity
			// have been applied. Project that same world-space velocity onto
			// the feasible contact half-spaces. Unlike Source's unfinished
			// normal-list clamp, JPhys solves the multi-plane projection as a
			// bounded least-change problem, preserving feasible tangential motion.
			//
			// PMove remains authoritative for the next game movement update;
			// this clamps only the Jolt shadow state for the current physics
			// substep. The correction is also added to lastImpulse, matching
			// Source's bookkeeping for stale controller updates.
			Vec3 contactVelocityChange = Vec3::sZero();
			if( controllerUpdated && !collider.contactPlanes.empty() )
			{
				const Vec3 clampedShadowVelocity =
					JPhys_ClampPlayerVelocityToContactPlanes(
						nextWorldVelocity, collider.contactPlanes );
				if( !std::isfinite( clampedShadowVelocity.GetX() ) ||
					!std::isfinite( clampedShadowVelocity.GetY() ) ||
					!std::isfinite( clampedShadowVelocity.GetZ() ) )
					continue;

				contactVelocityChange =
					clampedShadowVelocity - nextWorldVelocity;
				nextWorldVelocity = clampedShadowVelocity;
				controllerAcceleration += contactVelocityChange;
			}

			if( !std::isfinite( nextWorldVelocity.GetX() ) ||
				!std::isfinite( nextWorldVelocity.GetY() ) ||
				!std::isfinite( nextWorldVelocity.GetZ() ) )
				continue;

			// Cache the full world-space shadow velocity before Jolt's contact
			// solver. Source's friction snapshot uses this velocity plus the
			// solved normal-force contribution; JPhys receives that contribution
			// in OnContactSolved after PhysicsSystem::Update. Keeping the two
			// terms separate avoids counting the contact impulse twice.
			collider.preContactShadowVelocity =
				controllerUpdated ? nextWorldVelocity : Vec3::sZero();

			if( controllerUpdated || contactVelocityChange.LengthSq() > 1.0e-6f )
				collider.lastImpulse = controllerAcceleration;

			if( ( nextWorldVelocity - currentWorldVelocity ).LengthSq() > 1.0e-6f )
				bodyInterface.SetLinearVelocity( collider.bodyID, nextWorldVelocity );

			if( controllerUpdated )
				collider.updatedSinceLast = false;
		}
	}


	static void JPhys_UpdatePlayerBaseVelocity( edict_t *player )
	{
		if( !player || player->free || !gpGlobals ||
			!( player->v.flags & FL_ONGROUND ) )
			return;

		edict_t *ground = player->v.groundentity;
		if( !ground || ground->free )
			return;

		Vec3 groundVelocity = Vec3::sZero();
		if( g_jphysWorld.initialized && g_jphysWorld.system )
		{
			BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
			const Vec3 playerOrigin(
				player->v.origin[0], player->v.origin[1], player->v.origin[2] );
			// Use the same Source-style support-local anchor as the Jolt
			// player controller. This keeps PMove's base velocity and the
			// simulated player shadow in the same moving-platform frame.
			groundVelocity = JPhys_GetPlayerDynamicGroundVelocity(
				player, bodyInterface, playerOrigin );
		}
		else if( ground->v.flags & FL_CONVEYOR )
		{
			// The physics world may not exist yet, but GoldSrc conveyor
			// movement must remain available through the replaced callback.
			groundVelocity = Vec3(
				ground->v.movedir[0] * ground->v.speed,
				ground->v.movedir[1] * ground->v.speed,
				ground->v.movedir[2] * ground->v.speed );
		}

		if( !std::isfinite( groundVelocity.GetX() ) ||
			!std::isfinite( groundVelocity.GetY() ) ||
			!std::isfinite( groundVelocity.GetZ() ) )
			return;

		if( groundVelocity.LengthSq() <= 1.0e-6f )
			return;

		const ::Vector goldSrcGroundVelocity(
			groundVelocity.GetX(),
			groundVelocity.GetY(),
			groundVelocity.GetZ() );
		if( player->v.flags & FL_BASEVELOCITY )
			player->v.basevelocity =
				player->v.basevelocity + goldSrcGroundVelocity;
		else
			player->v.basevelocity = goldSrcGroundVelocity;
		player->v.flags |= FL_BASEVELOCITY;
	}

	static bool NPCPhysics_NameEquals( const char *a, const char *b )
	{
		if( !a || !b ) return false;
		while( *a && *b )
		{
			char ca = *a++, cb = *b++;
			if( ca >= 'A' && ca <= 'Z' ) ca = char( ca - 'A' + 'a' );
			if( cb >= 'A' && cb <= 'Z' ) cb = char( cb - 'A' + 'a' );
			if( ca != cb ) return false;
		}
		return *a == *b;
	}

	static bool NPCPhysics_NextJragLine(
		std::istringstream &input,
		std::istringstream &line,
		std::string &storage )
	{
		while( std::getline( input, storage ) )
		{
			const size_t comment = storage.find( '#' );
			if( comment != std::string::npos )
				storage.erase( comment );
			line.clear();
			line.str( storage );
			line >> std::ws;
			if( !line.eof() )
				return true;
		}
		return false;
	}

	static bool NPCPhysics_JragLineFinished( std::istringstream &line )
	{
		line >> std::ws;
		return line.eof();
	}

	static bool NPCPhysics_ParseJragDefinition(
		const char *contents,
		int length,
		NPCPhysicsRagdollDefinition &definition,
		std::string &error )
	{
		if( !contents || length <= 0 || length > RAGDOLL_DEFINITION_MAX_FILE_BYTES )
		{
			error = "file is empty or exceeds the 1 MiB limit";
			return false;
		}

		std::istringstream input( std::string( contents, static_cast<size_t>( length ) ) );
		definition.selfCollisions = true; // Source's default is all non-parent/child pairs enabled.
		definition.hasExplicitCollisionRules = false;
		definition.collisionPairs.clear();
		definition.animatedFrictionMinimum = 0.0f;
		definition.animatedFrictionMaximum = 0.0f;
		definition.animatedFrictionTimeIn = 0.0f;
		definition.animatedFrictionTimeHold = 0.0f;
		definition.animatedFrictionTimeOut = 0.0f;
		std::istringstream line;
		std::string storage;
		std::string command;
		int version = 0;

		if( !NPCPhysics_NextJragLine( input, line, storage ) ||
			!( line >> command >> version ) ||
			command != "JOLT_RAGDOLL" ||
			version != RAGDOLL_DEFINITION_VERSION ||
			!NPCPhysics_JragLineFinished( line ) )
		{
			error = "expected JOLT_RAGDOLL 1 header";
			return false;
		}

		auto readFloat = [&]( const char *expected, float &value ) -> bool
		{
			if( !NPCPhysics_NextJragLine( input, line, storage ) ||
				!( line >> command >> value ) ||
				command != expected ||
				!NPCPhysics_JragLineFinished( line ) ||
				!std::isfinite( value ) )
				return false;
			return true;
		};

		auto readVector = [&]( const char *expected, float value[3] ) -> bool
		{
			if( !NPCPhysics_NextJragLine( input, line, storage ) ||
				!( line >> command >> value[0] >> value[1] >> value[2] ) ||
				command != expected ||
				!NPCPhysics_JragLineFinished( line ) ||
				!std::isfinite( value[0] ) ||
				!std::isfinite( value[1] ) ||
				!std::isfinite( value[2] ) )
				return false;
			return true;
		};

		if( !readFloat( "mass", definition.totalMass ) ||
			!readFloat( "inertia_multiplier", definition.inertiaMultiplier ) ||
			!readFloat( "linear_damping", definition.linearDamping ) ||
			!readFloat( "angular_damping", definition.angularDamping ) ||
			!readFloat( "friction", definition.friction ) ||
			!readFloat( "restitution", definition.restitution ) )
		{
			error = "missing or invalid global physics property";
			return false;
		}

		if( definition.totalMass <= 0.0f ||
			definition.inertiaMultiplier <= 0.0f ||
			definition.linearDamping < 0.0f ||
			definition.angularDamping < 0.0f ||
			definition.friction < 0.0f ||
			definition.restitution < 0.0f ||
			definition.restitution > 1.0f )
		{
			error = "global mass, damping, friction or restitution is outside its valid range";
			return false;
		}

		int bodyCount = 0;
		bool sawSelfCollisions = false;
		bool sawCollisionRules = false;
		bool sawAnimatedFriction = false;
		if( !NPCPhysics_NextJragLine( input, line, storage ) ||
			!( line >> command ) )
		{
			error = "expected body_count after global physics properties";
			return false;
		}

		// Optional model-level Source VPhysics properties. Keep them before
		// body_count so old v1 sidecars remain byte-for-byte compatible.
		while( command != "body_count" )
		{
			if( command == "self_collisions" )
			{
				int enabled = -1;
				if( sawSelfCollisions ||
					!( line >> enabled ) ||
					!NPCPhysics_JragLineFinished( line ) ||
					( enabled != 0 && enabled != 1 ) )
				{
					error = "self_collisions must appear once and be 0 or 1";
					return false;
				}
				definition.selfCollisions = enabled != 0;
				sawSelfCollisions = true;
			}
			else if( command == "collision_rules" )
			{
				int enabled = 0;
				if( sawCollisionRules ||
					!( line >> enabled ) ||
					!NPCPhysics_JragLineFinished( line ) ||
					enabled != 1 )
				{
					error = "collision_rules must appear once and be 1";
					return false;
				}
				definition.hasExplicitCollisionRules = true;
				sawCollisionRules = true;
			}
			else if( command == "collision_pair" )
			{
				int first = -1;
				int second = -1;
				if( !definition.hasExplicitCollisionRules ||
					!( line >> first >> second ) ||
					!NPCPhysics_JragLineFinished( line ) ||
					first < 0 || second < 0 || first == second ||
					definition.collisionPairs.size() >= RAGDOLL_DEFINITION_MAX_BODY_PAIRS )
				{
					error = "collision_pair requires collision_rules 1 and two distinct non-negative body indices";
					return false;
				}
				if( first > second )
					std::swap( first, second );
				for( size_t pairIndex = 0; pairIndex < definition.collisionPairs.size(); ++pairIndex )
					if( definition.collisionPairs[pairIndex].first == first &&
						definition.collisionPairs[pairIndex].second == second )
					{
						error = "duplicate collision_pair";
						return false;
					}
				definition.collisionPairs.push_back( std::make_pair( first, second ) );
			}
			else if( command == "animated_friction" )
			{
				if( sawAnimatedFriction ||
					!( line >> definition.animatedFrictionMinimum
						>> definition.animatedFrictionMaximum
						>> definition.animatedFrictionTimeIn
						>> definition.animatedFrictionTimeHold
						>> definition.animatedFrictionTimeOut ) ||
					!NPCPhysics_JragLineFinished( line ) ||
					!std::isfinite( definition.animatedFrictionMinimum ) ||
					!std::isfinite( definition.animatedFrictionMaximum ) ||
					!std::isfinite( definition.animatedFrictionTimeIn ) ||
					!std::isfinite( definition.animatedFrictionTimeHold ) ||
					!std::isfinite( definition.animatedFrictionTimeOut ) ||
					definition.animatedFrictionMinimum < 0.0f ||
					definition.animatedFrictionMaximum < definition.animatedFrictionMinimum ||
					definition.animatedFrictionTimeIn < 0.0f ||
					definition.animatedFrictionTimeHold < 0.0f ||
					definition.animatedFrictionTimeOut < 0.0f )
				{
					error = "animated_friction requires min/max torque and non-negative in/hold/out times";
					return false;
				}
				sawAnimatedFriction = true;
			}
			else
			{
				error = "unknown model-level ragdoll property";
				return false;
			}

			if( !NPCPhysics_NextJragLine( input, line, storage ) ||
				!( line >> command ) )
			{
				error = "expected body_count after model-level ragdoll properties";
				return false;
			}
		}

		if( !( line >> bodyCount ) ||
			!NPCPhysics_JragLineFinished( line ) ||
			bodyCount < 1 ||
			bodyCount > RAGDOLL_DEFINITION_MAX_BODIES )
		{
			error = "body_count must be between 1 and 64";
			return false;
		}
		if( definition.hasExplicitCollisionRules && !definition.selfCollisions )
		{
			error = "collision_rules cannot be combined with self_collisions 0";
			return false;
		}
		for( size_t pairIndex = 0; pairIndex < definition.collisionPairs.size(); ++pairIndex )
			if( definition.collisionPairs[pairIndex].first >= bodyCount ||
				definition.collisionPairs[pairIndex].second >= bodyCount )
			{
				error = "collision_pair body index is outside body_count";
				return false;
			}

		definition.bodies.clear();
		definition.bodies.reserve( bodyCount );
		int rootCount = 0;

		for( int bodyIndex = 0; bodyIndex < bodyCount; ++bodyIndex )
		{
			NPCPhysicsRagdollBodyDefinition body;
			if( !NPCPhysics_NextJragLine( input, line, storage ) ||
				!( line >> command >> std::quoted( body.boneName ) >> body.parentBody ) ||
				command != "body" ||
				!NPCPhysics_JragLineFinished( line ) ||
				body.boneName.empty() ||
				body.boneName.size() > 64 ||
				body.parentBody < -1 ||
				body.parentBody >= bodyIndex )
			{
				error = "invalid body name or parent index";
				return false;
			}

			for( size_t previous = 0; previous < definition.bodies.size(); ++previous )
				if( NPCPhysics_NameEquals(
					definition.bodies[previous].boneName.c_str(), body.boneName.c_str() ) )
				{
					error = "duplicate physical bone name";
					return false;
				}

			if( body.parentBody < 0 )
				++rootCount;

			float center[3];
			if( !readVector( "center", center ) )
			{
				error = "invalid body center";
				return false;
			}
			body.localShapeCenter.x = center[0];
			body.localShapeCenter.y = center[1];
			body.localShapeCenter.z = center[2];

			if( !readVector( "joint_min", body.jointMinDegrees ) ||
				!readVector( "joint_max", body.jointMaxDegrees ) ||
				!readFloat( "angular_damping_override", body.angularDampingOverride ) )
			{
				error = "invalid joint limits or angular damping override";
				return false;
			}
			if( body.angularDampingOverride < 0.0f )
			{
				error = "angular damping override cannot be negative";
				return false;
			}
			for( int axis = 0; axis < 3; ++axis )
				if( body.jointMinDegrees[axis] > body.jointMaxDegrees[axis] )
				{
					error = "joint minimum exceeds joint maximum";
					return false;
				}

			int pointCount = 0;
			if( !NPCPhysics_NextJragLine( input, line, storage ) ||
				!( line >> command >> pointCount ) ||
				command != "hull" ||
				!NPCPhysics_JragLineFinished( line ) ||
				pointCount < 4 ||
				pointCount > RAGDOLL_DEFINITION_MAX_HULL_POINTS )
			{
				error = "hull point count must be between 4 and 32";
				return false;
			}

			body.points.reserve( pointCount );
			for( int pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				NPCPhysicsRagdollPoint point;
				if( !NPCPhysics_NextJragLine( input, line, storage ) ||
					!( line >> command >> point.x >> point.y >> point.z ) ||
					command != "point" ||
					!NPCPhysics_JragLineFinished( line ) ||
					!std::isfinite( point.x ) ||
					!std::isfinite( point.y ) ||
					!std::isfinite( point.z ) )
				{
					error = "invalid or non-finite hull point";
					return false;
				}
				body.points.push_back( point );
			}

			if( !NPCPhysics_NextJragLine( input, line, storage ) ||
				!( line >> command ) ||
				command != "end_body" ||
				!NPCPhysics_JragLineFinished( line ) )
			{
				error = "expected end_body";
				return false;
			}
			definition.bodies.push_back( body );
		}

		if( rootCount != 1 )
		{
			error = "the physical hierarchy must have exactly one root body";
			return false;
		}
		if( !NPCPhysics_NextJragLine( input, line, storage ) ||
			!( line >> command ) ||
			command != "end" ||
			!NPCPhysics_JragLineFinished( line ) )
		{
			error = "expected end after all body definitions";
			return false;
		}
		if( NPCPhysics_NextJragLine( input, line, storage ) )
		{
			error = "unexpected data after end";
			return false;
		}

		return true;
	}

	static bool NPCPhysics_GetRagdollDefinitionPath( edict_t *ent, std::string &path )
	{
		if( !ent || !ent->v.model )
			return false;

		const char *modelName = STRING( ent->v.model );
		if( !modelName || !modelName[0] )
			return false;

		std::string modelPath( modelName );
		if( modelPath.size() < 11 ||
			modelPath.compare( 0, 7, "models/" ) != 0 ||
			!NPCPhysics_NameEquals( modelPath.c_str() + modelPath.size() - 4, ".mdl" ) ||
			modelPath.find( '\\' ) != std::string::npos ||
			modelPath.find( ".." ) != std::string::npos ||
			modelPath.size() >= MAX_PATH )
			return false;

		modelPath.replace( modelPath.size() - 4, 4, ".jrag" );
		path.swap( modelPath );
		return true;
	}

	static bool NPCPhysics_LoadRagdollDefinition(
		const std::string &path,
		NPCPhysicsRagdollDefinition &definition,
		std::string &error )
	{
		if( !g_engfuncs.pfnLoadFileForMe || !g_engfuncs.pfnFreeFile )
		{
			error = "engine file-loading callbacks are unavailable";
			return false;
		}

		int fileLength = 0;
		byte *fileData = LOAD_FILE_FOR_ME( const_cast<char *>( path.c_str() ), &fileLength );
		if( !fileData )
		{
			error = "file was not found in the game search paths";
			return false;
		}
		if( fileLength <= 0 || fileLength > RAGDOLL_DEFINITION_MAX_FILE_BYTES )
		{
			FREE_FILE( fileData );
			error = "file is empty or exceeds the 1 MiB limit";
			return false;
		}

		const bool parsed = NPCPhysics_ParseJragDefinition(
			reinterpret_cast<const char *>( fileData ), fileLength, definition, error );
		FREE_FILE( fileData );
		return parsed;
	}

	static const NPCPhysicsRagdollDefinition *NPCPhysics_GetRagdollDefinition(
		edict_t *ent, bool reportErrors )
	{
		std::string path;
		if( !NPCPhysics_GetRagdollDefinitionPath( ent, path ) )
			return NULL;

		for( size_t i = 0; i < g_ragdollDefinitionCache.size(); ++i )
		{
			NPCPhysicsCachedRagdollDefinition &cached = g_ragdollDefinitionCache[i];
			if( cached.path != path )
				continue;

			if( cached.loaded )
				return &cached.definition;

			if( reportErrors && !cached.errorReported )
			{
				ALERT(
					at_console,
					"[Jolt physics] No ragdoll for model '%s': %s. GoldSrc death animation will be used.\n",
					path.c_str(),
					cached.error.c_str()
				);
				cached.errorReported = true;
			}
			return NULL;
		}

		NPCPhysicsCachedRagdollDefinition cached;
		cached.path = path;
		if( !NPCPhysics_LoadRagdollDefinition( path, cached.definition, cached.error ) )
		{
			g_ragdollDefinitionCache.push_back( std::move( cached ) );
			NPCPhysicsCachedRagdollDefinition &failed = g_ragdollDefinitionCache.back();
			if( reportErrors )
			{
				ALERT(
					at_console,
					"[Jolt physics] No ragdoll for model '%s': %s. GoldSrc death animation will be used.\n",
					path.c_str(),
					failed.error.c_str()
				);
				failed.errorReported = true;
			}
			return NULL;
		}

		cached.loaded = true;
		g_ragdollDefinitionCache.push_back( std::move( cached ) );
		const NPCPhysicsRagdollDefinition *loaded = &g_ragdollDefinitionCache.back().definition;
		ALERT(
			at_console,
			"[Jolt physics] Loaded '%s': %u rigid bodies, mass %.1f.\n",
			path.c_str(),
			static_cast<unsigned int>( loaded->bodies.size() ),
			loaded->totalMass
		);
		return loaded;
	}

	static Vec3 JPhys_ClampVector( const Vec3 &value, float maxLength )
	{
		if( !std::isfinite( value.GetX() ) ||
			!std::isfinite( value.GetY() ) ||
			!std::isfinite( value.GetZ() ) ||
			!std::isfinite( maxLength ) || maxLength <= 0.0f )
			return Vec3::sZero();

		const float largestComponent = (std::max)(
			std::fabs( value.GetX() ),
			(std::max)( std::fabs( value.GetY() ), std::fabs( value.GetZ() ) ) );
		if( largestComponent <= 0.0f )
			return Vec3::sZero();

		// If even the diagonal of the largest-component cube fits inside the
		// limit, no normalization is needed. This also avoids taking the
		// reciprocal of extremely small subnormal vectors.
		if( largestComponent <= maxLength * 0.57735026919f )
			return value;

		// Normalize only after scaling the components into [-1, 1]. This
		// avoids overflowing LengthSq() for very large but finite impulses.
		const Vec3 scaled = value * ( 1.0f / largestComponent );
		const float scaledLength = scaled.Length();
		if( !std::isfinite( scaledLength ) || scaledLength <= 0.0f )
			return Vec3::sZero();

		const float maximumComponent = maxLength / scaledLength;
		if( largestComponent <= maximumComponent )
			return value;
		return scaled * maximumComponent;
	}

	static bool NPCPhysics_CreateRagdoll( edict_t *ent, bool restorePersistentState = false )
	{
		if( !ent || ent->free )
			return NPCPhysics_RagdollSetupFailed( "NPC entity is invalid" );
		const NPCPhysicsRagdollDefinition *physicsDefinition = NPCPhysics_GetRagdollDefinition( ent, true );
		if( !physicsDefinition )
			return false;
		if( !JPhys_Initialize() )
			return NPCPhysics_RagdollSetupFailed( "Jolt initialization failed" );
		if( g_msgRagdollPose <= 0 )
			return NPCPhysics_RagdollSetupFailed( "RagdollPose network message was not registered" );
		if( !g_serverPhysicsAPI )
			return NPCPhysics_RagdollSetupFailed( "Xash server physics API was not received" );
		if( !g_worldCollisionMeshAPI )
			return NPCPhysics_RagdollSetupFailed( "native Xash BSP mesh API is missing (engine build may be outdated)" );
		if( !g_engfuncs.pfnGetBonePosition )
			return NPCPhysics_RagdollSetupFailed( "engine bone-position callback is missing" );
		if( !JPhys_EnsureWorldCollider() )
			return false;
		JPhys_UpdateBrushColliders();

		studiohdr_t *header = NULL;
		if( !NPCPhysics_GetStudioHeader( ent, &header, true ) )
			return false;

		mstudiobone_t *studioBones = reinterpret_cast<mstudiobone_t *>(
			reinterpret_cast<byte *>( header ) + header->boneindex
		);
		NPCPhysicsRagdoll ragdoll;
		ragdoll.entity = ent;
		ragdoll.serialNumber = ent->serialnumber;
		ragdoll.networkID = NPCPhysics_AllocateRagdollID();
		ragdoll.important = NPCPhysics_IsImportantRagdollEntity( ent );
		ragdoll.studioBoneCount = header->numbones;
		ragdoll.nextPoseTime = 0.0f;
		ragdoll.animatedFrictionMinimum = physicsDefinition->animatedFrictionMinimum;
		ragdoll.animatedFrictionMaximum = physicsDefinition->animatedFrictionMaximum;
		ragdoll.animatedFrictionTimeIn = physicsDefinition->animatedFrictionTimeIn;
		ragdoll.animatedFrictionTimeHold = physicsDefinition->animatedFrictionTimeHold;
		ragdoll.animatedFrictionTimeOut = physicsDefinition->animatedFrictionTimeOut;
		ragdoll.animatedFrictionCurrent = physicsDefinition->animatedFrictionMinimum;
		ragdoll.animatedFrictionModTime = 0.0f;
		ragdoll.animatedFrictionEndTime = 0.0f;
		ragdoll.animatedFrictionState = RAGDOLL_FRICTION_NONE;
		ragdoll.lastSleepOrigin = Vec3(
			ent->v.origin[0], ent->v.origin[1], ent->v.origin[2] );
		ragdoll.lastOriginChangeTime = gpGlobals ? gpGlobals->time : 0.0f;

		std::vector<::Vector> bonePositions( ragdoll.studioBoneCount );
		std::vector<::Vector> boneAngles( ragdoll.studioBoneCount );
		std::vector<Quat> boneRotations( ragdoll.studioBoneCount );
		for( int i = 0; i < ragdoll.studioBoneCount; ++i )
		{
			if( studioBones[i].parent < -1 || studioBones[i].parent >= ragdoll.studioBoneCount || studioBones[i].parent == i )
				return NPCPhysics_RagdollSetupFailed( "NPC studio skeleton contains an invalid parent index" );
			g_engfuncs.pfnGetBonePosition( ent, i, &bonePositions[i][0], &boneAngles[i][0] );
			boneRotations[i] = JPhys_AnglesToQuaternion( boneAngles[i] );
		}

		CBaseMonster *persistentMonster = static_cast<CBaseMonster *>( CBaseEntity::Instance( ent ) );
		bool hasPersistentPose = restorePersistentState && persistentMonster &&
			persistentMonster->m_iNpcRagdollPersistVersion == NPC_RAGDOLL_PERSIST_VERSION &&
			persistentMonster->m_iNpcRagdollPersistBoneCount == ragdoll.studioBoneCount &&
			persistentMonster->m_iNpcRagdollPersistBodyCount ==
				static_cast<int>( physicsDefinition->bodies.size() ) &&
			ragdoll.studioBoneCount <= NPC_RAGDOLL_PERSIST_MAX_STUDIO_BONES &&
			static_cast<int>( physicsDefinition->bodies.size() ) <= NPC_RAGDOLL_PERSIST_MAX_BODIES;

		// Validate the full pose and velocity snapshot before using any of it.
		// Positions are offsets from pev->origin, which the save system rebases
		// automatically across a landmark transition.
		if( hasPersistentPose )
		{
			for( int bone = 0; bone < ragdoll.studioBoneCount; ++bone )
			{
				const float *saved = &persistentMonster->m_flNpcRagdollPersistStudioPose[
					bone * NPC_RAGDOLL_PERSIST_STUDIO_STRIDE];
				float quaternionLengthSquared = 0.0f;
				for( int component = 0; component < NPC_RAGDOLL_PERSIST_STUDIO_STRIDE; ++component )
					if( !std::isfinite( saved[component] ) )
						hasPersistentPose = false;
				for( int component = 3; component < 7; ++component )
					quaternionLengthSquared += saved[component] * saved[component];
				if( !std::isfinite( quaternionLengthSquared ) || quaternionLengthSquared < 1.0e-8f )
					hasPersistentPose = false;
				if( !hasPersistentPose )
					break;
			}

			for( int body = 0; hasPersistentPose &&
				body < persistentMonster->m_iNpcRagdollPersistBodyCount; ++body )
			{
				const float *saved = &persistentMonster->m_flNpcRagdollPersistBodyVelocity[
					body * NPC_RAGDOLL_PERSIST_BODY_VELOCITY_STRIDE];
				for( int component = 0; component < NPC_RAGDOLL_PERSIST_BODY_VELOCITY_STRIDE; ++component )
					if( !std::isfinite( saved[component] ) )
						hasPersistentPose = false;
			}
		}

		if( restorePersistentState && !hasPersistentPose )
			return NPCPhysics_RagdollSetupFailed(
				"saved ragdoll snapshot is incompatible with this model or contains invalid data" );

		if( hasPersistentPose )
		{
			const ::Vector carrierOrigin = ent->v.origin;
			for( int bone = 0; bone < ragdoll.studioBoneCount; ++bone )
			{
				const float *saved = &persistentMonster->m_flNpcRagdollPersistStudioPose[
					bone * NPC_RAGDOLL_PERSIST_STUDIO_STRIDE];
				bonePositions[bone] = carrierOrigin + ::Vector( saved[0], saved[1], saved[2] );
				boneRotations[bone] = Quat( saved[3], saved[4], saved[5], saved[6] ).Normalized();
			}
			ALERT( at_console,
				"[Jolt physics] Restoring saved ragdoll pose: entity=%d bones=%d bodies=%d.\n",
				ENTINDEX( ent ), ragdoll.studioBoneCount,
				static_cast<int>( physicsDefinition->bodies.size() ) );
		}

		// Resolve the model-specific physical rig by bone name. The file's
		// physical hierarchy is independent of compiled MDL bone indices.
		ragdoll.bodyCount = static_cast<int>( physicsDefinition->bodies.size() );
		if( ragdoll.bodyCount < 1 || ragdoll.bodyCount > RAGDOLL_DEFINITION_MAX_BODIES )
			return NPCPhysics_RagdollSetupFailed( "loaded ragdoll definition has an invalid body count" );
		std::vector<int> rigStudioBones( ragdoll.bodyCount, -1 );
		std::vector<int> studioBoneToRig( ragdoll.studioBoneCount, -1 );
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const NPCPhysicsRagdollBodyDefinition &bodyDefinition = physicsDefinition->bodies[body];
			const char *requiredName = bodyDefinition.boneName.c_str();
			for( int studio = 0; studio < ragdoll.studioBoneCount; ++studio )
				if( NPCPhysics_NameEquals( studioBones[studio].name, requiredName ) )
				{
					if( rigStudioBones[body] >= 0 )
						return NPCPhysics_RagdollSetupFailed( "model contains duplicate names for a physical bone" );
					rigStudioBones[body] = studio;
				}
			if( rigStudioBones[body] < 0 )
			{
				ALERT(
					at_console,
					"[Jolt physics] Ragdoll setup failed: physics bone '%s' is missing from model '%s'.\n",
					requiredName,
					STRING( ent->v.model )
				);
				return false;
			}
			studioBoneToRig[rigStudioBones[body]] = body;
		}

		// Confirm that the compiled MDL hierarchy agrees with the external rig.
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const NPCPhysicsRagdollBodyDefinition &bodyDefinition = physicsDefinition->bodies[body];
			int ancestor = studioBones[rigStudioBones[body]].parent;
			while( ancestor >= 0 && studioBoneToRig[ancestor] < 0 )
				ancestor = studioBones[ancestor].parent;
			const int actualParent = ancestor < 0 ? -1 : studioBoneToRig[ancestor];
			if( actualParent != bodyDefinition.parentBody )
			{
				ALERT(
					at_console,
					"[Jolt physics] Ragdoll setup failed: parent mismatch for physics bone '%s'.\n",
					bodyDefinition.boneName.c_str()
				);
				return false;
			}
		}

		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const NPCPhysicsRagdollBodyDefinition &bodyDefinition = physicsDefinition->bodies[body];
			RagdollBone bone;
			bone.studioBoneIndex = rigStudioBones[body];
			bone.parentElementIndex = bodyDefinition.parentBody;
			bone.localShapeCenter = Vec3(
				bodyDefinition.localShapeCenter.x,
				bodyDefinition.localShapeCenter.y,
				bodyDefinition.localShapeCenter.z );
			bone.parentLocalJointAnchor = Vec3::sZero();
			ragdoll.bones.push_back( bone );
			if( bone.parentElementIndex < 0 )
			{
				if( ragdoll.rootElement >= 0 )
					return NPCPhysics_RagdollSetupFailed( "external rig has multiple root bodies" );
				ragdoll.rootElement = body;
			}
		}

		// Resolve parent-space joint anchors only after every physical body has
		// been built. The authoring format does not require a parent-first body
		// order, so computing these during the first pass could read a parent
		// entry that has not been appended yet.
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			RagdollBone &bone = ragdoll.bones[body];
			const int parent = bone.parentElementIndex;
			if( parent < 0 )
				continue;
			if( parent >= ragdoll.bodyCount || parent == body )
				return NPCPhysics_RagdollSetupFailed( "external rig contains an invalid physical parent index" );

			const RagdollBone &parentBone = ragdoll.bones[parent];
			const int parentStudioBone = parentBone.studioBoneIndex;
			const Vec3 parentBoneOrigin(
				bonePositions[parentStudioBone][0],
				bonePositions[parentStudioBone][1],
				bonePositions[parentStudioBone][2] );
			const Vec3 childJointOrigin(
				bonePositions[bone.studioBoneIndex][0],
				bonePositions[bone.studioBoneIndex][1],
				bonePositions[bone.studioBoneIndex][2] );
			const Quat parentRotation = boneRotations[parentStudioBone];
			const Vec3 parentBodyCenter =
				parentBoneOrigin + parentRotation * parentBone.localShapeCenter;
			bone.parentLocalJointAnchor =
				parentRotation.Conjugated() * ( childJointOrigin - parentBodyCenter );
		}

		if( ragdoll.rootElement < 0 )
			return NPCPhysics_RagdollSetupFailed( "external rig has no root body" );
		ragdoll.jointErrorSince.resize( ragdoll.bodyCount, -1.0f );

		const int rootStudioBone = ragdoll.bones[ragdoll.rootElement].studioBoneIndex;
		ragdoll.entityOriginOffset = ent->v.origin - bonePositions[rootStudioBone];

		// Build Jolt convex hulls from the vertices in the runtime definition.
		std::vector<Ref<Shape> > physicsShapes( ragdoll.bodyCount );
		std::vector<float> massWeights( ragdoll.bodyCount, 0.0f );
		float totalWeight = 0.0f;
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const NPCPhysicsRagdollBodyDefinition &bodyDefinition = physicsDefinition->bodies[body];
			if( bodyDefinition.points.size() < 4 ||
				bodyDefinition.points.size() > RAGDOLL_DEFINITION_MAX_HULL_POINTS )
				return NPCPhysics_RagdollSetupFailed( "external collision hull has an invalid point count" );
			Vec3 points[RAGDOLL_DEFINITION_MAX_HULL_POINTS];
			for( size_t point = 0; point < bodyDefinition.points.size(); ++point )
			{
				const NPCPhysicsRagdollPoint &p = bodyDefinition.points[point];
				points[point] = Vec3( p.x, p.y, p.z );
			}
			// The hull vertices are already in GoldSrc units, so keep this
			// padding in the same unit space. Do not convert the SI default:
			// Jolt subtracts the convex radius before rounding the hull.
			ConvexHullShapeSettings hullSettings(
				points, static_cast<int>( bodyDefinition.points.size() ), 0.05f );
			Shape::ShapeResult result = hullSettings.Create();
			if( !result.IsValid() )
			{
				ALERT( at_console, "[Jolt physics] Ragdoll setup failed: Jolt could not build hull '%s'.\n",
					bodyDefinition.boneName.c_str() );
				return false;
			}
			physicsShapes[body] = result.Get();
			massWeights[body] = physicsShapes[body]->GetVolume();
			if( !std::isfinite( massWeights[body] ) || massWeights[body] <= 0.0001f )
				return NPCPhysics_RagdollSetupFailed( "authored NPC collision hull has invalid volume" );
			totalWeight += massWeights[body];
		}
		if( totalWeight <= 0.0001f || !std::isfinite( totalWeight ) )
			return NPCPhysics_RagdollSetupFailed( "authored NPC hull set has zero combined volume" );

		float totalMass = JPhys_GetCvar( "sv_jphys_ragdoll_mass", 0.0f );
		if( totalMass <= 0.0f )
			totalMass = physicsDefinition->totalMass;
		totalMass = (std::max)( 10.0f, (std::min)( totalMass, 300.0f ) );

		// Build the reduced physical skeleton and complete compiled studio skeleton.
		ragdoll.physicsSkeleton = new Skeleton();
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const NPCPhysicsRagdollBodyDefinition &bodyDefinition = physicsDefinition->bodies[body];
			ragdoll.physicsSkeleton->AddJoint( bodyDefinition.boneName.c_str(), bodyDefinition.parentBody );
		}

		ragdoll.studioSkeleton = new Skeleton();
		for( int studio = 0; studio < ragdoll.studioBoneCount; ++studio )
		{
			const int parent = studioBones[studio].parent;
			if( parent < -1 || parent >= studio )
				return NPCPhysics_RagdollSetupFailed( "compiled NPC studio skeleton is not parent-first" );
			if( !studioBones[studio].name[0] )
				return NPCPhysics_RagdollSetupFailed( "compiled NPC studio skeleton contains an unnamed bone" );
			ragdoll.studioSkeleton->AddJoint( studioBones[studio].name, parent );
		}

		const Vec3 bindRootOrigin(
			bonePositions[rootStudioBone][0],
			bonePositions[rootStudioBone][1],
			bonePositions[rootStudioBone][2] );

		// Both neutral poses use world-oriented matrices translated relative to
		// the pelvis. SkeletonMapper corrects the reduced rig to the MDL rig.
		std::vector<Mat44> studioNeutralModel( ragdoll.studioBoneCount );
		for( int studio = 0; studio < ragdoll.studioBoneCount; ++studio )
		{
			const Vec3 position(
				bonePositions[studio][0],
				bonePositions[studio][1],
				bonePositions[studio][2] );
			studioNeutralModel[studio] = Mat44::sRotationTranslation(
				boneRotations[studio], position - bindRootOrigin );
		}

		// Cache the local death-pose transforms for non-physics bones.
		ragdoll.studioDeathLocalPose.resize( ragdoll.studioBoneCount );
		for( int studio = 0; studio < ragdoll.studioBoneCount; ++studio )
		{
			const int parent = studioBones[studio].parent;
			ragdoll.studioDeathLocalPose[studio] = parent >= 0
				? studioNeutralModel[parent].Inversed() * studioNeutralModel[studio]
				: studioNeutralModel[studio];
		}

		std::vector<Mat44> physicsNeutralModel( ragdoll.bodyCount );
		for( int body = 0; body < ragdoll.bodyCount; ++body )
			physicsNeutralModel[body] = studioNeutralModel[ragdoll.bones[body].studioBoneIndex];

		ragdoll.skeletonMapper = new SkeletonMapper();
		// GoldSrc model compilers can change the capitalization of bone names.
		// Use the same case-insensitive match as the authored rig resolver.
		SkeletonMapper::CanMapJoint canMapJoint =
			[]( const Skeleton *source, int sourceIndex, const Skeleton *target, int targetIndex ) -> bool
			{
				return NPCPhysics_NameEquals(
					source->GetJoint( sourceIndex ).mName.c_str(),
					target->GetJoint( targetIndex ).mName.c_str() );
			};
		ragdoll.skeletonMapper->Initialize(
			ragdoll.physicsSkeleton.GetPtr(), physicsNeutralModel.data(),
			ragdoll.studioSkeleton.GetPtr(), studioNeutralModel.data(), canMapJoint );
		if( ragdoll.skeletonMapper->GetMappings().size() != static_cast<size_t>( ragdoll.bodyCount ) )
			return NPCPhysics_RagdollSetupFailed( "Jolt could not map every authored NPC body to its studio bone" );
		ragdoll.skeletonMapper->LockAllTranslations(
			ragdoll.studioSkeleton.GetPtr(), studioNeutralModel.data() );
		ragdoll.physicsPoseModelSpace.resize( ragdoll.bodyCount );
		ragdoll.studioPoseModelSpace.resize( ragdoll.studioBoneCount );


		ragdoll.bodyMasses.resize( ragdoll.bodyCount, 0.0f );
		Ref<RagdollSettings> settings = new RagdollSettings();
		settings->mSkeleton = ragdoll.physicsSkeleton;
		settings->mParts.resize( ragdoll.bodyCount );
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const NPCPhysicsRagdollBodyDefinition &bodyDefinition = physicsDefinition->bodies[body];
			const RagdollBone &bone = ragdoll.bones[body];
			const int studioBone = bone.studioBoneIndex;
			const Quat rotation = boneRotations[studioBone];
			const Vec3 boneOrigin(
				bonePositions[studioBone][0],
				bonePositions[studioBone][1],
				bonePositions[studioBone][2] );
			const Vec3 bodyCenter = boneOrigin + rotation * bone.localShapeCenter;
			const float bodyMass = totalMass * massWeights[body] / totalWeight;

			RagdollSettings::Part &part = settings->mParts[body];
			part.SetShape( physicsShapes[body].GetPtr() );
			part.mPosition = RVec3( bodyCenter );
			part.mRotation = rotation;
			part.mMotionType = EMotionType::Dynamic;
			part.mObjectLayer = RAGDOLL_OBJECT_LAYER;
			part.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
			part.mInertiaMultiplier = physicsDefinition->inertiaMultiplier;
			const float physicalBodyMass = (std::max)( 0.25f, bodyMass );
			ragdoll.bodyMasses[body] = physicalBodyMass;
			part.mMassPropertiesOverride.mMass = physicalBodyMass;
			part.mFriction = physicsDefinition->friction;
			part.mRestitution = physicsDefinition->restitution;
			part.mLinearDamping = physicsDefinition->linearDamping;
			part.mAngularDamping = bodyDefinition.angularDampingOverride > 0.0f
				? bodyDefinition.angularDampingOverride : physicsDefinition->angularDamping;
			part.mMaxLinearVelocity = RAGDOLL_VELOCITY_LIMIT;
			part.mMaxAngularVelocity = RAGDOLL_ANGULAR_VELOCITY_LIMIT;
			part.mMotionQuality = EMotionQuality::LinearCast;
			part.mEnhancedInternalEdgeRemoval = true;
			// Source controls sleep at the articulated-ragdoll level after a
			// stationary delay. Disable Jolt's much shorter per-body auto-sleep
			// so all pieces can be put to sleep together by that policy.
			part.mAllowSleeping = false;

			if( bone.parentElementIndex >= 0 )
			{
				SixDOFConstraintSettings *constraint = new SixDOFConstraintSettings();
				constraint->mSpace = EConstraintSpace::WorldSpace;
				// Inherit the backend-wide solver budget. This keeps the
				// sv_jphys_position_steps control effective for ragdoll joints
				// as well as their environment contacts.
				constraint->mNumPositionStepsOverride = 0;
				const Vec3 joint(
					bonePositions[studioBone][0],
					bonePositions[studioBone][1],
					bonePositions[studioBone][2] );
				constraint->mPosition1 = RVec3( joint );
				constraint->mPosition2 = RVec3( joint );
				const Vec3 axisX = rotation.RotateAxisX().Normalized();
				const Vec3 axisY = rotation.RotateAxisY().Normalized();
				constraint->mAxisX1 = axisX;
				constraint->mAxisY1 = axisY;
				constraint->mAxisX2 = axisX;
				constraint->mAxisY2 = axisY;
				constraint->MakeFixedAxis( SixDOFConstraintSettings::TranslationX );
				constraint->MakeFixedAxis( SixDOFConstraintSettings::TranslationY );
				constraint->MakeFixedAxis( SixDOFConstraintSettings::TranslationZ );
				constraint->mSwingType = ESwingType::Pyramid;
				const SixDOFConstraintSettings::EAxis axes[3] = {
					SixDOFConstraintSettings::RotationX,
					SixDOFConstraintSettings::RotationY,
					SixDOFConstraintSettings::RotationZ };
				for( int axis = 0; axis < 3; ++axis )
				{
					const float minDegrees = bodyDefinition.jointMinDegrees[axis];
					const float maxDegrees = bodyDefinition.jointMaxDegrees[axis];
					const float minRadians = minDegrees <= -1.0e20f
						? -FLT_MAX : minDegrees * RAGDOLL_DEGREES_TO_RADIANS;
					const float maxRadians = maxDegrees >= 1.0e20f
						? FLT_MAX : maxDegrees * RAGDOLL_DEGREES_TO_RADIANS;
					constraint->SetLimitedAxis( axes[axis], minRadians, maxRadians );
				}
				part.mToParent = constraint;
			}
		}

		// Match Source's default ragdoll collision rules: every pair of pieces
		// may collide except a directly constrained parent/child pair. Do not
		// suppress other pairs merely because their authored hulls overlap in
		// the initial pose; Source's collision set enables those pairs.
		if( !settings->Stabilize() )
			return NPCPhysics_RagdollSetupFailed( "Jolt could not stabilize the authored ragdoll" );
		settings->CalculateConstraintPriorities();
		settings->DisableParentChildCollisions();
		if( !physicsDefinition->selfCollisions || physicsDefinition->hasExplicitCollisionRules )
		{
			// Source collisionrules blocks are allow-lists: begin with every
			// body pair disabled, then enable only the explicit pairs. The
			// selfcollisions=0 fallback uses the same table with no pairs enabled.
			Ref<GroupFilterTable> collisionFilter =
				new GroupFilterTable( static_cast<uint>( ragdoll.bodyCount ) );
			for( int first = 0; first < ragdoll.bodyCount; ++first )
				for( int second = first + 1; second < ragdoll.bodyCount; ++second )
					collisionFilter->DisableCollision(
						static_cast<uint>( first ), static_cast<uint>( second ) );
			if( physicsDefinition->hasExplicitCollisionRules )
				for( size_t pairIndex = 0; pairIndex < physicsDefinition->collisionPairs.size(); ++pairIndex )
				{
					const std::pair<int, int> &pair = physicsDefinition->collisionPairs[pairIndex];
					collisionFilter->EnableCollision(
						static_cast<uint>( pair.first ), static_cast<uint>( pair.second ) );
				}
			for( int body = 0; body < ragdoll.bodyCount; ++body )
			{
				settings->mParts[body].mCollisionGroup.SetGroupFilter( collisionFilter.GetPtr() );
				settings->mParts[body].mCollisionGroup.SetSubGroupID( static_cast<uint>( body ) );
			}
		}
		settings->CalculateBodyIndexToConstraintIndex();

		ragdoll.physicsRagdoll = settings->CreateRagdoll(
			static_cast<CollisionGroup::GroupID>( ragdoll.networkID ),
			static_cast<uint64>( ragdoll.networkID ), g_jphysWorld.system );
		if( !ragdoll.physicsRagdoll.GetPtr() )
			return NPCPhysics_RagdollSetupFailed( "Jolt could not allocate native ragdoll bodies" );
		ragdoll.physicsRagdoll->AddToPhysicsSystem( EActivation::Activate );
		ragdoll.addedToPhysicsSystem = true;

		NPCPhysicsLivePose *livePose = NULL;
		const int entityIndex = ENTINDEX( ent );
		if( !hasPersistentPose && entityIndex >= 0 && entityIndex < (int)g_livePoses.size() )
		{
			NPCPhysicsLivePose &candidate = g_livePoses[entityIndex];
			if( candidate.serialNumber == ent->serialnumber &&
				candidate.boneCount == ragdoll.studioBoneCount &&
				!candidate.positions.empty() )
				livePose = &candidate;
		}

		float animationDeltaTime = gpGlobals ? gpGlobals->time : 0.0f;
		if( livePose && gpGlobals )
		{
			animationDeltaTime -= livePose->sampleTime;
			if( animationDeltaTime < 0.001f || animationDeltaTime > 0.15f )
				animationDeltaTime = gpGlobals->frametime;
		}
		if( animationDeltaTime < 0.001f || animationDeltaTime > 0.15f )
			animationDeltaTime = 1.0f / 60.0f;

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const RagdollBone &bone = ragdoll.bones[body];
			const int boneIndex = bone.studioBoneIndex;
			const BodyID bodyID = ragdoll.physicsRagdoll->GetBodyID( body );
			const Quat rotation = boneRotations[boneIndex];
			const Vec3 boneOrigin(
				bonePositions[boneIndex][0], bonePositions[boneIndex][1], bonePositions[boneIndex][2] );
			const Vec3 bodyCenter = boneOrigin + rotation * bone.localShapeCenter;
			Vec3 linearVelocity(
				ent->v.velocity[0], ent->v.velocity[1], ent->v.velocity[2] );
			Vec3 angularVelocity(
				ent->v.avelocity[0] * RAGDOLL_DEGREES_TO_RADIANS,
				ent->v.avelocity[1] * RAGDOLL_DEGREES_TO_RADIANS,
				ent->v.avelocity[2] * RAGDOLL_DEGREES_TO_RADIANS );

			if( livePose && boneIndex < (int)livePose->positions.size() &&
				boneIndex < (int)livePose->rotations.size() )
			{
				const Vec3 previousCenter =
					livePose->positions[boneIndex] + livePose->rotations[boneIndex] * bone.localShapeCenter;
				const Vec3 entityLinearVelocity(
					( ent->v.origin[0] - livePose->entityOrigin[0] ) / animationDeltaTime,
					( ent->v.origin[1] - livePose->entityOrigin[1] ) / animationDeltaTime,
					( ent->v.origin[2] - livePose->entityOrigin[2] ) / animationDeltaTime );
				linearVelocity += ( bodyCenter - previousCenter ) / animationDeltaTime - entityLinearVelocity;
				Quat deltaRotation = ( rotation * livePose->rotations[boneIndex].Conjugated() ).Normalized();
				if( deltaRotation.GetW() < 0.0f )
					deltaRotation = Quat( -deltaRotation.GetX(), -deltaRotation.GetY(), -deltaRotation.GetZ(), -deltaRotation.GetW() );
				Quat entityDeltaRotation = (
					JPhys_AnglesToQuaternion( ent->v.angles ) *
					JPhys_AnglesToQuaternion( livePose->entityAngles ).Conjugated() ).Normalized();
				if( entityDeltaRotation.GetW() < 0.0f )
					entityDeltaRotation = Quat( -entityDeltaRotation.GetX(), -entityDeltaRotation.GetY(), -entityDeltaRotation.GetZ(), -entityDeltaRotation.GetW() );
				angularVelocity +=
					deltaRotation.GetAngularVelocity( animationDeltaTime ) -
					entityDeltaRotation.GetAngularVelocity( animationDeltaTime );
			}

			linearVelocity = JPhys_ClampVector( linearVelocity, RAGDOLL_VELOCITY_LIMIT );
			angularVelocity = JPhys_ClampVector( angularVelocity, RAGDOLL_ANGULAR_VELOCITY_LIMIT );
			bodyInterface.SetLinearVelocity( bodyID, linearVelocity );
			bodyInterface.SetAngularVelocity( bodyID, angularVelocity );
		}

		// A transferred corpse resumes with the velocity of each original body,
		// not with the default animation-derived velocity of the carrier entity.
		if( hasPersistentPose )
		{
			for( int body = 0; body < ragdoll.bodyCount; ++body )
			{
				const float *saved = &persistentMonster->m_flNpcRagdollPersistBodyVelocity[
					body * NPC_RAGDOLL_PERSIST_BODY_VELOCITY_STRIDE];
				Vec3 linearVelocity( saved[0], saved[1], saved[2] );
				Vec3 angularVelocity( saved[3], saved[4], saved[5] );
				linearVelocity = JPhys_ClampVector( linearVelocity, RAGDOLL_VELOCITY_LIMIT );
				angularVelocity = JPhys_ClampVector( angularVelocity, RAGDOLL_ANGULAR_VELOCITY_LIMIT );
				const BodyID bodyID = ragdoll.physicsRagdoll->GetBodyID( body );
				bodyInterface.SetLinearVelocity( bodyID, linearVelocity );
				bodyInterface.SetAngularVelocity( bodyID, angularVelocity );
				bodyInterface.ActivateBody( bodyID );
			}
			NPCPhysics_LogRagdollVelocitySummary( "Restored", ent, ragdoll );
		}

		// Only replace the animated corpse after all physics bodies and joints
		// were built successfully. Freeze the death frame so non-physics bones
		// remain a stable fallback and inherit from simulated parents.
		ent->v.iuser4 = 1;
		ent->v.effects &= ~EF_NODRAW;
		ent->v.solid = SOLID_NOT;
		ent->v.movetype = MOVETYPE_NONE;
		// Keep the corpse damageable so deferred Jolt impacts use the normal
		// CBaseMonster::DeadTakeDamage corpse-gib rules.
		ent->v.takedamage = DAMAGE_YES;
		ent->v.deadflag = DEAD_DEAD;
		ent->v.nextthink = -1.0f;
		ent->v.framerate = 0.0f;
		ent->v.animtime = gpGlobals ? gpGlobals->time : ent->v.animtime;
		ent->v.velocity = g_vecZero;
		ent->v.avelocity = g_vecZero;

		g_ragdolls.push_back( ragdoll );
		ALERT(
			at_console,
			hasPersistentPose
				? "[Jolt physics] Restored articulated Jolt ragdoll: entity=%d classname='%s' model='%s' id=%d bodies=%d studio-bones=%d source=persistent-restore health=%.1f deadflag=%d movetype=%d iuser4=%d.\n"
				: "[Jolt physics] Created articulated Jolt ragdoll: entity=%d classname='%s' model='%s' id=%d bodies=%d studio-bones=%d source=lethal-handoff health=%.1f deadflag=%d movetype=%d iuser4=%d.\n",
			ENTINDEX( ent ),
			STRING( ent->v.classname ),
			STRING( ent->v.model ),
			ragdoll.networkID,
			ragdoll.bodyCount,
			ragdoll.studioBoneCount,
			ent->v.health,
			ent->v.deadflag,
			ent->v.movetype,
			ent->v.iuser4
		);
		return true;
	}


	static Vec3 NPCPhysics_GetRootBoneOrigin(
		NPCPhysicsRagdoll &ragdoll, BodyInterface &bodyInterface )
	{
		const BodyID bodyID = ragdoll.physicsRagdoll->GetBodyID( ragdoll.rootElement );
		const RVec3 position = bodyInterface.GetPosition( bodyID );
		const Quat rotation = bodyInterface.GetRotation( bodyID ).Normalized();
		return Vec3(
			float( position.GetX() ), float( position.GetY() ), float( position.GetZ() )
		) - rotation * ragdoll.bones[ragdoll.rootElement].localShapeCenter;
	}

	static float JPhys_ClampUnit( float value )
	{
		return std::max( 0.0f, std::min( 1.0f, value ) );
	}

	static void NPCPhysics_UpdateRagdollAnimatedFriction(
		NPCPhysicsRagdoll &ragdoll, BodyInterface &bodyInterface )
	{
		if( !gpGlobals || !ragdoll.physicsRagdoll.GetPtr() ||
			ragdoll.bodyCount <= 1 )
			return;

		const float now = gpGlobals->time;
		const float minimum = ragdoll.animatedFrictionMinimum;
		const float maximum = ragdoll.animatedFrictionMaximum;

		switch( ragdoll.animatedFrictionState )
		{
		case RAGDOLL_FRICTION_NONE:
			if( minimum == 0.0f && maximum == 0.0f )
			{
				ragdoll.animatedFrictionCurrent = 0.0f;
				ragdoll.animatedFrictionState = RAGDOLL_FRICTION_OFF;
			}
			else
			{
				ragdoll.animatedFrictionCurrent = minimum;
				ragdoll.animatedFrictionModTime = ragdoll.animatedFrictionTimeIn;
				ragdoll.animatedFrictionEndTime = now + ragdoll.animatedFrictionModTime;
				ragdoll.animatedFrictionState = RAGDOLL_FRICTION_IN;
				if( ragdoll.animatedFrictionModTime <= 0.0f )
				{
					ragdoll.animatedFrictionCurrent = maximum;
					ragdoll.animatedFrictionModTime = ragdoll.animatedFrictionTimeHold;
					ragdoll.animatedFrictionEndTime = now + ragdoll.animatedFrictionModTime;
					ragdoll.animatedFrictionState = RAGDOLL_FRICTION_HOLD;
				}
			}
			break;

		case RAGDOLL_FRICTION_IN:
		{
			const float remaining = std::max( 0.0f, ragdoll.animatedFrictionEndTime - now );
			const float duration = ragdoll.animatedFrictionModTime;
			const float fraction = duration > 0.0f
				? JPhys_ClampUnit( 1.0f - remaining / duration ) : 1.0f;
			ragdoll.animatedFrictionCurrent =
				minimum + ( maximum - minimum ) * fraction;
			if( now >= ragdoll.animatedFrictionEndTime )
			{
				ragdoll.animatedFrictionCurrent = maximum;
				ragdoll.animatedFrictionModTime = ragdoll.animatedFrictionTimeHold;
				ragdoll.animatedFrictionEndTime = now + ragdoll.animatedFrictionModTime;
				ragdoll.animatedFrictionState = RAGDOLL_FRICTION_HOLD;
			}
			break;
		}

		case RAGDOLL_FRICTION_HOLD:
			ragdoll.animatedFrictionCurrent = maximum;
			if( now >= ragdoll.animatedFrictionEndTime )
			{
				ragdoll.animatedFrictionModTime = ragdoll.animatedFrictionTimeOut;
				ragdoll.animatedFrictionEndTime = now + ragdoll.animatedFrictionModTime;
				ragdoll.animatedFrictionState = RAGDOLL_FRICTION_OUT;
				if( ragdoll.animatedFrictionModTime <= 0.0f )
				{
					ragdoll.animatedFrictionCurrent = minimum;
					ragdoll.animatedFrictionState = RAGDOLL_FRICTION_OFF;
				}
			}
			break;

		case RAGDOLL_FRICTION_OUT:
		{
			const float remaining = std::max( 0.0f, ragdoll.animatedFrictionEndTime - now );
			const float duration = ragdoll.animatedFrictionModTime;
			const float fraction = duration > 0.0f
				? JPhys_ClampUnit( remaining / duration ) : 0.0f;
			ragdoll.animatedFrictionCurrent =
				minimum + ( maximum - minimum ) * fraction;
			if( now >= ragdoll.animatedFrictionEndTime )
			{
				ragdoll.animatedFrictionCurrent = minimum;
				ragdoll.animatedFrictionState = RAGDOLL_FRICTION_OFF;
			}
			break;
		}

		case RAGDOLL_FRICTION_OFF:
		default:
			break;
		}

		// Source applies the same animated angular friction to every connected
		// ragdoll joint. Jolt exposes three independent rotational friction axes.
		const RagdollSettings *settings = ragdoll.physicsRagdoll->GetRagdollSettings();
		if( !settings )
			return;
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const int constraintIndex = settings->GetConstraintIndexForBodyIndex( body );
			if( constraintIndex < 0 )
				continue;

			SixDOFConstraint *joint = static_cast<SixDOFConstraint *>(
				ragdoll.physicsRagdoll->GetConstraint( constraintIndex ) );
			if( !joint )
				continue;
			joint->SetMaxFriction( SixDOFConstraintSettings::RotationX, ragdoll.animatedFrictionCurrent );
			joint->SetMaxFriction( SixDOFConstraintSettings::RotationY, ragdoll.animatedFrictionCurrent );
			joint->SetMaxFriction( SixDOFConstraintSettings::RotationZ, ragdoll.animatedFrictionCurrent );
		}

		if( ragdoll.animatedFrictionState == RAGDOLL_FRICTION_IN ||
			ragdoll.animatedFrictionState == RAGDOLL_FRICTION_HOLD ||
			ragdoll.animatedFrictionState == RAGDOLL_FRICTION_OUT )
		{
			// Source wakes the ragdoll while the animated motor-friction envelope
			// is active; activate the articulated set together, not one body.
			for( int body = 0; body < ragdoll.bodyCount; ++body )
				bodyInterface.ActivateBody( ragdoll.physicsRagdoll->GetBodyID( body ) );
		}
	}

	static void NPCPhysics_UpdateRagdollSleep(
		NPCPhysicsRagdoll &ragdoll, BodyInterface &bodyInterface )
	{
		if( !ragdoll.entity || ragdoll.entity->free || !gpGlobals ||
			!ragdoll.physicsRagdoll.GetPtr() || ragdoll.bodyCount <= 0 )
			return;

		const float sleepAfterTime = JPhys_GetCvar(
			"sv_jphys_ragdoll_sleep_after_time", 5.0f );
		if( ragdoll.animatedFrictionState == RAGDOLL_FRICTION_IN ||
			ragdoll.animatedFrictionState == RAGDOLL_FRICTION_HOLD ||
			ragdoll.animatedFrictionState == RAGDOLL_FRICTION_OUT )
		{
			ragdoll.lastSleepOrigin = Vec3(
				ragdoll.entity->v.origin[0],
				ragdoll.entity->v.origin[1],
				ragdoll.entity->v.origin[2] );
			ragdoll.lastOriginChangeTime = gpGlobals->time;
			return;
		}
		// A negative delay disables forced sleep. Jolt auto-sleep is disabled
		// for ragdoll parts so the complete articulated body remains in sync.
		if( sleepAfterTime < 0.0f )
			return;

		const Vec3 currentOrigin(
			ragdoll.entity->v.origin[0],
			ragdoll.entity->v.origin[1],
			ragdoll.entity->v.origin[2] );
		const Vec3 originDelta = currentOrigin - ragdoll.lastSleepOrigin;
		const float movementTolerance = 1.0f;
		if( fabsf( originDelta.GetX() ) > movementTolerance ||
			fabsf( originDelta.GetY() ) > movementTolerance ||
			fabsf( originDelta.GetZ() ) > movementTolerance )
			ragdoll.lastOriginChangeTime = gpGlobals->time;
		ragdoll.lastSleepOrigin = currentOrigin;

		std::vector<BodyID> bodyIDs;
		bodyIDs.reserve( ragdoll.bodyCount );
		bool anyActive = false;
		bool anyBodyMoving = false;
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const BodyID bodyID = ragdoll.physicsRagdoll->GetBodyID( body );
			bodyIDs.push_back( bodyID );
			if( bodyInterface.IsActive( bodyID ) )
				anyActive = true;

			// The carrier origin follows the root body and can remain nearly
			// stationary while hands, feet or other articulated parts are still
			// moving. Every body must settle before the whole island is slept.
			const Vec3 linearVelocity = bodyInterface.GetLinearVelocity( bodyID );
			const Vec3 angularVelocity = bodyInterface.GetAngularVelocity( bodyID );
			if( linearVelocity.LengthSq() > RAGDOLL_SLEEP_LINEAR_SPEED_SQ ||
				angularVelocity.LengthSq() > RAGDOLL_SLEEP_ANGULAR_SPEED_SQ )
				anyBodyMoving = true;
		}

		if( anyBodyMoving )
		{
			ragdoll.lastOriginChangeTime = gpGlobals->time;
			return;
		}

		const float stationaryTime = gpGlobals->time - ragdoll.lastOriginChangeTime;
		if( stationaryTime < sleepAfterTime || !anyActive )
			return;

		// Sleep the articulated island only after all its bodies have stayed
		// below the linear and angular velocity thresholds for the full delay.
		bodyInterface.DeactivateBodies( bodyIDs.data(), static_cast<int>( bodyIDs.size() ) );
		ALERT(
			at_console,
			"[Jolt physics] Forced ragdoll sleep after %.2f seconds stationary: entity=%d id=%d bodies=%d.\n",
			stationaryTime, ENTINDEX( ragdoll.entity ), ragdoll.networkID, ragdoll.bodyCount
		);
		// Start a fresh settle window if an impact wakes the ragdoll again.
		ragdoll.lastOriginChangeTime = gpGlobals->time;
	}

	static bool NPCPhysics_IsRagdollPlacementBlocked(
		PhysicsSystem &system,
		BodyInterface &bodyInterface,
		const BodyID &bodyID,
		const Vec3 &position,
		const Quat &rotation,
		const RagdollEnvironmentObjectLayerFilter &environmentFilter )
	{
		const RefConst<Shape> shape = bodyInterface.GetShape( bodyID );
		if( !shape.GetPtr() )
			return true;

		const RVec3 targetPosition( position.GetX(), position.GetY(), position.GetZ() );
		const RMat44 targetTransform =
			RMat44::sRotationTranslation( rotation, targetPosition );
		CollideShapeSettings settings;
		// A recovery destination must be clear from either side of a BSP face;
		// otherwise a small snap could put a thin limb beyond a wall triangle.
		settings.mBackFaceMode = EBackFaceMode::CollideWithBackFaces;
		AnyHitCollisionCollector<CollideShapeCollector> collector;
		system.GetNarrowPhaseQuery().CollideShape(
			shape.GetPtr(),
			Vec3::sReplicate( 1.0f ),
			targetTransform,
			settings,
			targetPosition,
			collector,
			BroadPhaseLayerFilter(),
			environmentFilter
		);
		return collector.HadHit();
	}

	// Sweep the complete child collision hull along its proposed recovery
	// translation. Source's original separation code uses a point ray between
	// joint anchors; this stronger check prevents a long limb from crossing a
	// thin wall or the outside of a BSP corner while being snapped back.
	static bool NPCPhysics_IsRagdollRecoveryPathBlocked(
		PhysicsSystem &system,
		BodyInterface &bodyInterface,
		const BodyID &bodyID,
		const Vec3 &targetPosition,
		const RagdollEnvironmentObjectLayerFilter &environmentFilter )
	{
		const RefConst<Shape> shape = bodyInterface.GetShape( bodyID );
		if( !shape.GetPtr() )
			return true;

		const RVec3 currentPositionR = bodyInterface.GetPosition( bodyID );
		const Vec3 currentPosition(
			float( currentPositionR.GetX() ),
			float( currentPositionR.GetY() ),
			float( currentPositionR.GetZ() ) );
		const Vec3 displacement = targetPosition - currentPosition;
		const float displacementLengthSq = displacement.LengthSq();
		if( !std::isfinite( displacementLengthSq ) )
			return true;
		if( displacementLengthSq <= 0.0001f )
			return false;

		// Shape casts start at the center of mass, not the body's model-space
		// origin. Translate the current COM transform by the same body-origin
		// correction that SetPositionRotationAndVelocity will apply.
		const RMat44 startTransform = bodyInterface.GetCenterOfMassTransform( bodyID );
		ShapeCastSettings settings;
		settings.SetBackFaceMode( EBackFaceMode::CollideWithBackFaces );
		settings.mReturnDeepestPoint = true;
		settings.mActiveEdgeMovementDirection = displacement;

		const RShapeCast shapeCast(
			shape.GetPtr(),
			Vec3::sReplicate( 1.0f ),
			startTransform,
			displacement
		);
		AllHitCollisionCollector<CastShapeCollector> collector;
		system.GetNarrowPhaseQuery().CastShape(
			shapeCast,
			settings,
			startTransform.GetTranslation(),
			collector,
			BroadPhaseLayerFilter(),
			environmentFilter
		);

		for( size_t hitIndex = 0; hitIndex < collector.mHits.size(); ++hitIndex )
		{
			const ShapeCastResult &hit = collector.mHits[hitIndex];
			// Any obstacle encountered after the initial overlapping/touching
			// state blocks the correction. At fraction zero, only reject motion
			// that pushes farther into the existing contact; tangent or outward
			// motion is allowed so a corpse resting on the floor can still recover.
			if( hit.mFraction > 0.0001f )
				return true;

			const float motionIntoObstacle = displacement.Dot( hit.mPenetrationAxis );
			if( !std::isfinite( motionIntoObstacle ) || motionIntoObstacle > 0.01f )
				return true;
		}

		return false;
	}

	static void NPCPhysics_UpdateRagdollSeparation(
		NPCPhysicsRagdoll &ragdoll, BodyInterface &bodyInterface )
	{
		if( !gpGlobals || !g_jphysWorld.initialized ||
			!ragdoll.physicsRagdoll.GetPtr() || ragdoll.bodyCount <= 1 ||
			ragdoll.bodyCount > RAGDOLL_DEFINITION_MAX_BODIES ||
			ragdoll.jointErrorSince.size() != static_cast<size_t>( ragdoll.bodyCount ) )
			return;

		PhysicsSystem &system = *g_jphysWorld.system;
		RagdollEnvironmentObjectLayerFilter environmentFilter;
		// Ragdoll definitions are capped at 64 parts; keep this hot path free
		// of per-frame heap allocations.
		uint8_t needsFix[RAGDOLL_DEFINITION_MAX_BODIES] = {};
		uint8_t corrected[RAGDOLL_DEFINITION_MAX_BODIES] = {};
		uint8_t blocked[RAGDOLL_DEFINITION_MAX_BODIES] = {};
		int recoveryCount = 0;

		// Source calls RagdollSolveSeparation when VPhysics reports a ragdoll
		// constraint-group error. Jolt has no equivalent group error flag, so
		// use a persistent joint-anchor error plus Source's two recovery
		// signals: directional body contact with a blocked separation ray, or
		// a child body whose mass is less than half its parent's.
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const RagdollBone &bone = ragdoll.bones[body];
			const int parent = bone.parentElementIndex;
			if( parent < 0 || parent >= ragdoll.bodyCount )
				continue;

			const BodyID parentID = ragdoll.physicsRagdoll->GetBodyID( parent );
			const BodyID childID = ragdoll.physicsRagdoll->GetBodyID( body );
			const RVec3 parentPositionR = bodyInterface.GetPosition( parentID );
			const RVec3 childPositionR = bodyInterface.GetPosition( childID );
			const Vec3 parentPosition(
				float( parentPositionR.GetX() ),
				float( parentPositionR.GetY() ),
				float( parentPositionR.GetZ() ) );
			const Vec3 childPosition(
				float( childPositionR.GetX() ),
				float( childPositionR.GetY() ),
				float( childPositionR.GetZ() ) );
			const Quat parentRotation = bodyInterface.GetRotation( parentID ).Normalized();
			const Quat childRotation = bodyInterface.GetRotation( childID ).Normalized();
			const Vec3 expectedChildAnchor =
				parentPosition + parentRotation * bone.parentLocalJointAnchor;
			const Vec3 actualChildAnchor =
				childPosition - childRotation * bone.localShapeCenter;
			const Vec3 separation = actualChildAnchor - expectedChildAnchor;
			const float separationLengthSq = separation.LengthSq();

			const float maxRecoveryDistanceSq =
				RAGDOLL_MAX_JOINT_RECOVERY_DISTANCE * RAGDOLL_MAX_JOINT_RECOVERY_DISTANCE;
			if( !std::isfinite( separationLengthSq ) ||
				separationLengthSq <=
					RAGDOLL_JOINT_SEPARATION_DISTANCE * RAGDOLL_JOINT_SEPARATION_DISTANCE ||
				separationLengthSq > maxRecoveryDistanceSq )
			{
				// Large anchor errors are not safe to repair by teleportation.
				// Leave them to the solver rather than snapping across geometry.
				ragdoll.jointErrorSince[body] = -1.0f;
				continue;
			}

			const float recoveryLinearSpeedSq =
				RAGDOLL_RECOVERY_MAX_LINEAR_SPEED * RAGDOLL_RECOVERY_MAX_LINEAR_SPEED;
			const float recoveryAngularSpeedSq =
				RAGDOLL_RECOVERY_MAX_ANGULAR_SPEED * RAGDOLL_RECOVERY_MAX_ANGULAR_SPEED;
			if( bodyInterface.GetLinearVelocity( parentID ).LengthSq() > recoveryLinearSpeedSq ||
				bodyInterface.GetLinearVelocity( childID ).LengthSq() > recoveryLinearSpeedSq ||
				bodyInterface.GetAngularVelocity( parentID ).LengthSq() > recoveryAngularSpeedSq ||
				bodyInterface.GetAngularVelocity( childID ).LengthSq() > recoveryAngularSpeedSq )
			{
				// Do not run separation recovery during a real impact or while
				// the articulated pair is still being driven into a corner.
				ragdoll.jointErrorSince[body] = -1.0f;
				continue;
			}

			if( ragdoll.jointErrorSince[body] < 0.0f )
				ragdoll.jointErrorSince[body] = gpGlobals->time;

			if( gpGlobals->time - ragdoll.jointErrorSince[body] <
				RAGDOLL_SEPARATION_PERSISTENCE )
				continue;

			// Source's RagdollSolveSeparation has two signals. A child whose
			// mass is less than half its parent's is treated as constrained by
			// something the solver cannot resolve. Otherwise, require both a
			// contact normal facing the correction direction and a blocked
			// environment path between the expected and actual joint anchors.
			const bool childMuchLighter =
				ragdoll.bodyMasses.size() == static_cast<size_t>( ragdoll.bodyCount ) &&
				ragdoll.bodyMasses[body] * 2.0f < ragdoll.bodyMasses[parent];
			if( !childMuchLighter )
			{
				const Vec3 correctionDirection = -separation;
				if( !g_jphysWorld.contactListener.HasContactInDirection(
					ragdoll.networkID, childID, correctionDirection ) )
				{
					ragdoll.jointErrorSince[body] = -1.0f;
					continue;
				}

				const RRayCast ray(
					RVec3( expectedChildAnchor.GetX(), expectedChildAnchor.GetY(), expectedChildAnchor.GetZ() ),
					separation );
				RayCastResult hit;
				if( !system.GetNarrowPhaseQuery().CastRay(
					ray, hit, BroadPhaseLayerFilter(), environmentFilter ) )
				{
					// Directional contact without a blocked separation path is
					// not the Source recovery case.
					ragdoll.jointErrorSince[body] = -1.0f;
					continue;
				}
			}
			needsFix[body] = 1;
		}

		// Match Source's descendant propagation: if a parent link is being
		// repaired, its child chain is repaired as well, preserving the chain
		// instead of leaving grandchildren behind.
		for( int pass = 0; pass < ragdoll.bodyCount; ++pass )
		{
			bool changed = false;
			for( int body = 0; body < ragdoll.bodyCount; ++body )
			{
				const int parent = ragdoll.bones[body].parentElementIndex;
				if( parent >= 0 && parent < ragdoll.bodyCount &&
					needsFix[parent] && !needsFix[body] )
				{
					needsFix[body] = 1;
					changed = true;
				}
			}
			if( !changed )
				break;
		}

		// Correct parents before descendants regardless of the authored body
		// ordering. Preserve child orientation, place its joint anchor at the
		// parent's expected anchor, inherit point velocity, and clear angular
		// velocity just like Source's group-error recovery.
		for( int pass = 0; pass < ragdoll.bodyCount; ++pass )
		{
			bool changed = false;
			for( int body = 0; body < ragdoll.bodyCount; ++body )
			{
				if( !needsFix[body] || corrected[body] )
					continue;

				const RagdollBone &bone = ragdoll.bones[body];
				const int parent = bone.parentElementIndex;
				if( parent < 0 || parent >= ragdoll.bodyCount )
					continue;
				if( needsFix[parent] && !corrected[parent] )
					continue;
				if( needsFix[parent] && blocked[parent] )
				{
					// A descendant must not be snapped when its parent could not be
					// placed safely; doing so would pull the chain through the wall.
					blocked[body] = 1;
					corrected[body] = 1;
					ragdoll.jointErrorSince[body] = -1.0f;
					changed = true;
					continue;
				}

				const BodyID parentID = ragdoll.physicsRagdoll->GetBodyID( parent );
				const BodyID childID = ragdoll.physicsRagdoll->GetBodyID( body );
				const RVec3 parentPositionR = bodyInterface.GetPosition( parentID );
				const RVec3 childPositionR = bodyInterface.GetPosition( childID );
				const Vec3 parentPosition(
					float( parentPositionR.GetX() ),
					float( parentPositionR.GetY() ),
					float( parentPositionR.GetZ() ) );
				const Vec3 childPosition(
					float( childPositionR.GetX() ),
					float( childPositionR.GetY() ),
					float( childPositionR.GetZ() ) );
				const Quat parentRotation = bodyInterface.GetRotation( parentID ).Normalized();
				const Quat childRotation = bodyInterface.GetRotation( childID ).Normalized();
				const Vec3 targetAnchor =
					parentPosition + parentRotation * bone.parentLocalJointAnchor;
				const Vec3 newChildCenter =
					targetAnchor + childRotation * bone.localShapeCenter;
				if( NPCPhysics_IsRagdollPlacementBlocked(
					system, bodyInterface, childID, newChildCenter,
					childRotation, environmentFilter ) )
				{
					// Never teleport a convex body into or through BSP/brush geometry.
					// Mark it processed so descendants inherit the same safe refusal.
					blocked[body] = 1;
					corrected[body] = 1;
					ragdoll.jointErrorSince[body] = -1.0f;
					changed = true;
					continue;
				}

				if( NPCPhysics_IsRagdollRecoveryPathBlocked(
					system, bodyInterface, childID, newChildCenter,
					environmentFilter ) )
				{
					// The destination is clear, but the full convex body would cross
					// world/brush geometry on its way there. Do not snap through it.
					if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
						ALERT(
							at_console,
							"[Jolt physics] Ragdoll recovery refused by swept environment check: entity=%d id=%d body=%d parent=%d delta=(%.2f %.2f %.2f).\n",
							ENTINDEX( ragdoll.entity ), ragdoll.networkID, body, parent,
							newChildCenter.GetX() - childPosition.GetX(),
							newChildCenter.GetY() - childPosition.GetY(),
							newChildCenter.GetZ() - childPosition.GetZ()
						);
					blocked[body] = 1;
					corrected[body] = 1;
					ragdoll.jointErrorSince[body] = -1.0f;
					changed = true;
					continue;
				}
				const RVec3 targetAnchorR(
					targetAnchor.GetX(), targetAnchor.GetY(), targetAnchor.GetZ() );
				const Vec3 inheritedVelocity =
					bodyInterface.GetPointVelocity( parentID, targetAnchorR );

				bodyInterface.SetPositionRotationAndVelocity(
					childID,
					RVec3( newChildCenter.GetX(), newChildCenter.GetY(), newChildCenter.GetZ() ),
					childRotation,
					inheritedVelocity,
					Vec3::sZero() );
				bodyInterface.ActivateBody( childID );
				corrected[body] = 1;
				changed = true;
				++recoveryCount;
				ragdoll.jointErrorSince[body] = -1.0f;
			}
			if( !changed )
				break;
		}

		if( recoveryCount > 0 )
		{
			ragdoll.lastOriginChangeTime = gpGlobals->time;
			ALERT(
				at_console,
				"[Jolt physics] Ragdoll joint separation recovery: entity=%d id=%d corrected=%d/%d bodies.\n",
				ENTINDEX( ragdoll.entity ), ragdoll.networkID, recoveryCount, ragdoll.bodyCount );
		}
	}

	static void NPCPhysics_UpdateMappedStudioPose(
		NPCPhysicsRagdoll &ragdoll, BodyInterface &bodyInterface, const Vec3 &rootBoneOrigin )
	{
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const RagdollBone &bone = ragdoll.bones[body];
			const BodyID bodyID = ragdoll.physicsRagdoll->GetBodyID( body );
			const RVec3 position = bodyInterface.GetPosition( bodyID );
			const Quat rotation = bodyInterface.GetRotation( bodyID ).Normalized();
			const Vec3 bodyPosition(
				float( position.GetX() ), float( position.GetY() ), float( position.GetZ() ) );
			const Vec3 boneOrigin = bodyPosition - rotation * bone.localShapeCenter;
			ragdoll.physicsPoseModelSpace[body] = Mat44::sRotationTranslation(
				rotation, boneOrigin - rootBoneOrigin );
		}
		ragdoll.skeletonMapper->Map(
			ragdoll.physicsPoseModelSpace.data(),
			ragdoll.studioDeathLocalPose.data(),
			ragdoll.studioPoseModelSpace.data() );
	}

	static short JPhys_QuantizeQuaternion( float value )
	{
		value = (std::max)( -1.0f, (std::min)( 1.0f, value ) );
		return static_cast<short>( value * 32767.0f );
	}

	static void NPCPhysics_SendRagdollPose(
		NPCPhysicsRagdoll &ragdoll, BodyInterface &bodyInterface )
	{
		if( g_msgRagdollPose <= 0 || !ragdoll.entity || ragdoll.entity->free ||
			!ragdoll.physicsRagdoll.GetPtr() || !ragdoll.skeletonMapper.GetPtr() )
			return;

		const Vec3 rootBoneOrigin = NPCPhysics_GetRootBoneOrigin( ragdoll, bodyInterface );
		NPCPhysics_UpdateMappedStudioPose( ragdoll, bodyInterface, rootBoneOrigin );
		const int entityIndex = ENTINDEX( ragdoll.entity );
		const int snapshotBoneCount = ragdoll.studioBoneCount;

		if( !ragdoll.firstPoseSendReported )
		{
			ALERT(
				at_console,
				"[Jolt physics] Sending first ragdoll pose: entity=%d model='%s' id=%d bodies=%d studio-bones=%d pvs-origin=(%.1f %.1f %.1f).\n",
				entityIndex,
				STRING( ragdoll.entity->v.model ),
				ragdoll.networkID,
				ragdoll.bodyCount,
				ragdoll.studioBoneCount,
				ragdoll.entity->v.origin[0],
				ragdoll.entity->v.origin[1],
				ragdoll.entity->v.origin[2]
			);
			ragdoll.firstPoseSendReported = true;
		}

		for( int start = 0; start < snapshotBoneCount; start += RAGDOLL_NETWORK_BODIES_PER_CHUNK )
		{
			const int count = (std::min)(
				RAGDOLL_NETWORK_BODIES_PER_CHUNK, snapshotBoneCount - start );
			MESSAGE_BEGIN( MSG_PVS, g_msgRagdollPose, ragdoll.entity->v.origin );
				WRITE_SHORT( entityIndex );
				WRITE_SHORT( ragdoll.networkID );
				WRITE_BYTE( ragdoll.studioBoneCount );
				WRITE_BYTE( snapshotBoneCount );
				WRITE_BYTE( start );
				WRITE_BYTE( count );
				for( int i = 0; i < count; ++i )
				{
					const int studioBone = start + i;
					const Mat44 &transform = ragdoll.studioPoseModelSpace[studioBone];
					const Vec3 bonePosition = rootBoneOrigin + transform.GetTranslation();
					const Quat rotation = transform.GetQuaternion().Normalized();
					WRITE_BYTE( studioBone );
					WRITE_COORD( bonePosition.GetX() );
					WRITE_COORD( bonePosition.GetY() );
					WRITE_COORD( bonePosition.GetZ() );
					WRITE_SHORT( JPhys_QuantizeQuaternion( rotation.GetX() ) );
					WRITE_SHORT( JPhys_QuantizeQuaternion( rotation.GetY() ) );
					WRITE_SHORT( JPhys_QuantizeQuaternion( rotation.GetZ() ) );
					WRITE_SHORT( JPhys_QuantizeQuaternion( rotation.GetW() ) );
				}
			MESSAGE_END();
		}
	}

	static void NPCPhysics_LogRagdollVelocitySummary(
		const char *stage,
		edict_t *ent,
		const NPCPhysicsRagdoll &ragdoll )
	{
		if( !ent || !ragdoll.physicsRagdoll.GetPtr() || ragdoll.bodyCount <= 0 ||
			JPhys_GetCvar( "sv_jphys_debug", 0.0f ) < 0.5f )
			return;

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		const int rootBodyIndex = ragdoll.rootElement >= 0 && ragdoll.rootElement < ragdoll.bodyCount
			? ragdoll.rootElement : 0;
		const BodyID rootBodyID = ragdoll.physicsRagdoll->GetBodyID( rootBodyIndex );
		const Vec3 rootLinear = bodyInterface.GetLinearVelocity( rootBodyID );
		const Vec3 rootAngular = bodyInterface.GetAngularVelocity( rootBodyID );

		int fastestBodyIndex = rootBodyIndex;
		float fastestSpeedSquared = -1.0f;
		Vec3 fastestLinear( 0.0f, 0.0f, 0.0f );
		Vec3 fastestAngular( 0.0f, 0.0f, 0.0f );
		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			const BodyID bodyID = ragdoll.physicsRagdoll->GetBodyID( body );
			const Vec3 linear = bodyInterface.GetLinearVelocity( bodyID );
			const float speedSquared =
				linear.GetX() * linear.GetX() +
				linear.GetY() * linear.GetY() +
				linear.GetZ() * linear.GetZ();
			if( speedSquared > fastestSpeedSquared )
			{
				fastestSpeedSquared = speedSquared;
				fastestBodyIndex = body;
				fastestLinear = linear;
				fastestAngular = bodyInterface.GetAngularVelocity( bodyID );
			}
		}

		ALERT(
			at_console,
			"[Jolt physics] %s ragdoll velocities: entity=%d root-body=%d root-v=(%.1f %.1f %.1f) root-w=(%.2f %.2f %.2f) fastest-body=%d speed=%.1f v=(%.1f %.1f %.1f) w=(%.2f %.2f %.2f).\n",
			stage, ENTINDEX( ent ), rootBodyIndex,
			rootLinear.GetX(), rootLinear.GetY(), rootLinear.GetZ(),
			rootAngular.GetX(), rootAngular.GetY(), rootAngular.GetZ(),
			fastestBodyIndex, std::sqrt( (std::max)( 0.0f, fastestSpeedSquared ) ),
			fastestLinear.GetX(), fastestLinear.GetY(), fastestLinear.GetZ(),
			fastestAngular.GetX(), fastestAngular.GetY(), fastestAngular.GetZ()
		);
	}

	static void NPCPhysics_SaveRagdollStateInternal( edict_t *ent )
	{
		if( !ent || ent->free )
			return;

		CBaseMonster *monster = static_cast<CBaseMonster *>( CBaseEntity::Instance( ent ) );
		if( !monster )
			return;

		// Hidden/gibbed carriers are no longer valid transition targets. A
		// previous save may have populated these fields before play continued.
		if( ent->v.effects & EF_NODRAW )
		{
			NPCPhysics_ClearPersistentRagdollState( ent, ent->serialnumber );
			return;
		}

		const bool hasPriorRagdollSnapshot =
			monster->m_iNpcRagdollPersistVersion != 0 ||
			monster->m_iNpcRagdollPersistBoneCount != 0 ||
			monster->m_iNpcRagdollPersistBodyCount != 0;
		const bool debug = JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f;
		if( !g_jphysWorld.initialized || g_ragdolls.empty() )
		{
			if( hasPriorRagdollSnapshot && debug )
				ALERT( at_console,
					"[Jolt physics] Existing ragdoll snapshot for entity %d could not be refreshed: Jolt world has no active ragdolls.\n",
					ENTINDEX( ent ) );
			return;
		}

		NPCPhysicsRagdoll *ragdoll = NULL;
		for( size_t i = 0; i < g_ragdolls.size(); ++i )
			if( g_ragdolls[i].entity == ent &&
				g_ragdolls[i].serialNumber == ent->serialnumber &&
				g_ragdolls[i].addedToPhysicsSystem &&
				g_ragdolls[i].physicsRagdoll.GetPtr() )
			{
				ragdoll = &g_ragdolls[i];
				break;
			}

		if( !ragdoll )
		{
			if( hasPriorRagdollSnapshot && debug )
				ALERT( at_console,
					"[Jolt physics] Existing ragdoll snapshot for entity %d could not be refreshed: live Jolt state is not registered.\n",
					ENTINDEX( ent ) );
			return;
		}

		if( ragdoll->studioBoneCount <= 0 ||
			ragdoll->studioBoneCount > NPC_RAGDOLL_PERSIST_MAX_STUDIO_BONES ||
			ragdoll->bodyCount <= 0 ||
			ragdoll->bodyCount > NPC_RAGDOLL_PERSIST_MAX_BODIES )
		{
			monster->m_iNpcRagdollPersistVersion = 0;
			return;
		}

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		const Vec3 rootBoneOrigin = NPCPhysics_GetRootBoneOrigin( *ragdoll, bodyInterface );
		NPCPhysics_UpdateMappedStudioPose( *ragdoll, bodyInterface, rootBoneOrigin );
		const Vec3 carrierOrigin( ent->v.origin[0], ent->v.origin[1], ent->v.origin[2] );

		// Build the complete snapshot off to the side. A non-finite transform or
		// velocity must never leave partially updated transition data on the
		// entity, because that data can be serialized and retried on a later map.
		float studioSnapshot[
			NPC_RAGDOLL_PERSIST_MAX_STUDIO_BONES * NPC_RAGDOLL_PERSIST_STUDIO_STRIDE] = {};
		float bodyVelocitySnapshot[
			NPC_RAGDOLL_PERSIST_MAX_BODIES * NPC_RAGDOLL_PERSIST_BODY_VELOCITY_STRIDE] = {};
		const auto isFiniteVector = []( const Vec3 &value ) -> bool
		{
			return std::isfinite( value.GetX() ) &&
				std::isfinite( value.GetY() ) &&
				std::isfinite( value.GetZ() );
		};

		const char *invalidSnapshotReason = NULL;
		if( !isFiniteVector( rootBoneOrigin ) || !isFiniteVector( carrierOrigin ) )
			invalidSnapshotReason = "non-finite carrier or root-bone position";

		for( int bone = 0; !invalidSnapshotReason && bone < ragdoll->studioBoneCount; ++bone )
		{
			const Mat44 &transform = ragdoll->studioPoseModelSpace[bone];
			const Vec3 relativePosition =
				rootBoneOrigin + transform.GetTranslation() - carrierOrigin;
			const Quat rotation = transform.GetQuaternion();
			const float quaternionLengthSquared =
				rotation.GetX() * rotation.GetX() +
				rotation.GetY() * rotation.GetY() +
				rotation.GetZ() * rotation.GetZ() +
				rotation.GetW() * rotation.GetW();
			if( !isFiniteVector( relativePosition ) ||
				!std::isfinite( rotation.GetX() ) ||
				!std::isfinite( rotation.GetY() ) ||
				!std::isfinite( rotation.GetZ() ) ||
				!std::isfinite( rotation.GetW() ) ||
				!std::isfinite( quaternionLengthSquared ) ||
				quaternionLengthSquared < 1.0e-8f )
			{
				invalidSnapshotReason = "non-finite studio transform or invalid bone quaternion";
				break;
			}

			const float inverseQuaternionLength = 1.0f / std::sqrt( quaternionLengthSquared );
			float *saved = &studioSnapshot[
				bone * NPC_RAGDOLL_PERSIST_STUDIO_STRIDE];
			saved[0] = relativePosition.GetX();
			saved[1] = relativePosition.GetY();
			saved[2] = relativePosition.GetZ();
			saved[3] = rotation.GetX() * inverseQuaternionLength;
			saved[4] = rotation.GetY() * inverseQuaternionLength;
			saved[5] = rotation.GetZ() * inverseQuaternionLength;
			saved[6] = rotation.GetW() * inverseQuaternionLength;
		}

		for( int body = 0; !invalidSnapshotReason && body < ragdoll->bodyCount; ++body )
		{
			const BodyID bodyID = ragdoll->physicsRagdoll->GetBodyID( body );
			const Vec3 linear = bodyInterface.GetLinearVelocity( bodyID );
			const Vec3 angular = bodyInterface.GetAngularVelocity( bodyID );
			if( !isFiniteVector( linear ) || !isFiniteVector( angular ) )
			{
				invalidSnapshotReason = "non-finite rigid-body velocity";
				break;
			}

			const Vec3 safeLinear =
				JPhys_ClampVector( linear, RAGDOLL_VELOCITY_LIMIT );
			const Vec3 safeAngular =
				JPhys_ClampVector( angular, RAGDOLL_ANGULAR_VELOCITY_LIMIT );
			float *saved = &bodyVelocitySnapshot[
				body * NPC_RAGDOLL_PERSIST_BODY_VELOCITY_STRIDE];
			saved[0] = safeLinear.GetX();
			saved[1] = safeLinear.GetY();
			saved[2] = safeLinear.GetZ();
			saved[3] = safeAngular.GetX();
			saved[4] = safeAngular.GetY();
			saved[5] = safeAngular.GetZ();
		}

		if( invalidSnapshotReason )
		{
			NPCPhysics_ClearPersistentRagdollState( ent, ent->serialnumber );
			if( debug )
				ALERT( at_console,
					"[Jolt physics] Rejected transferable ragdoll snapshot for entity %d: %s.\n",
					ENTINDEX( ent ), invalidSnapshotReason );
			return;
		}

		// Commit arrays first and metadata last. Restores treat the nonzero
		// version/count tuple as the validity marker for the complete snapshot.
		memcpy( monster->m_flNpcRagdollPersistStudioPose,
			studioSnapshot, sizeof( studioSnapshot ) );
		memcpy( monster->m_flNpcRagdollPersistBodyVelocity,
			bodyVelocitySnapshot, sizeof( bodyVelocitySnapshot ) );
		NPCPhysics_LogRagdollVelocitySummary( "Saved", ent, *ragdoll );

		monster->m_iNpcRagdollPersistVersion = NPC_RAGDOLL_PERSIST_VERSION;
		monster->m_iNpcRagdollPersistBoneCount = ragdoll->studioBoneCount;
		monster->m_iNpcRagdollPersistBodyCount = ragdoll->bodyCount;

		if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
			ALERT( at_console,
				"[Jolt physics] Saved transferable ragdoll: entity=%d bones=%d bodies=%d.\n",
				ENTINDEX( ent ), ragdoll->studioBoneCount, ragdoll->bodyCount );
	}

	static bool JPhys_RunDynamicPropThink( edict_t *ent )
	{
		if( !ent || ent->free || ( ent->v.flags & FL_KILLME ) )
			return false;

		if( !gpGlobals )
			return true;

		const float thinkTime = ent->v.nextthink;
		if( thinkTime <= 0.0f || thinkTime > gpGlobals->time + gpGlobals->frametime )
			return true;

		const float dispatchTime = thinkTime < gpGlobals->time
			? static_cast<float>( gpGlobals->time ) : thinkTime;
		ent->v.nextthink = 0.0f;
		gpGlobals->time = dispatchTime;

		CBaseEntity *entity = CBaseEntity::Instance( ent );
		if( entity )
			entity->Think();

		return !ent->free && !( ent->v.flags & FL_KILLME );
	}

	static int JPhys_PhysicsEntity( edict_t *ent )
	{
		// Jolt owns physbox movement. Still dispatch the entity's normal Think
		// callback, since the engine returns before its built-in SV_RunThink path.
		if( JPhys_FindDynamicProp( ent ) >= 0 )
			return JPhys_RunDynamicPropThink( ent ) ? 1 : 0;

		// Capture live animation transforms only. Return 0 so GoldSrc remains the
		// sole owner of living NPC movement, AI, contacts and collision.
		NPCPhysics_CaptureLivePose( ent );
		return 0;
	}

	static void JPhys_ProcessContactDiagnostics()
	{
		std::vector<NPCPhysicsPendingContactDiagnostic> pending =
			g_jphysWorld.contactListener.DrainDiagnostics();
		if( pending.empty() || !gpGlobals ||
			JPhys_GetCvar( "sv_jphys_debug_contacts", 0.0f ) < 0.5f )
			return;

		for( size_t i = 0; i < pending.size(); ++i )
		{
			const NPCPhysicsPendingContactDiagnostic &event = pending[i];
			NPCPhysicsRagdoll *ragdoll = NULL;
			for( size_t r = 0; r < g_ragdolls.size(); ++r )
			{
				if( g_ragdolls[r].networkID == static_cast<int>( event.ragdollID ) &&
					g_ragdolls[r].addedToPhysicsSystem &&
					g_ragdolls[r].physicsRagdoll.GetPtr() )
				{
					ragdoll = &g_ragdolls[r];
					break;
				}
			}
			if( !ragdoll || !ragdoll->entity || ragdoll->entity->free ||
				ragdoll->entity->serialnumber != ragdoll->serialNumber )
				continue;

			int bodyIndex = -1;
			for( int body = 0; body < ragdoll->bodyCount; ++body )
			{
				if( ragdoll->physicsRagdoll->GetBodyID( body ) == event.ragdollBodyID )
				{
					bodyIndex = body;
					break;
				}
			}
			if( bodyIndex < 0 )
				continue;

			const char *otherKind = event.otherLayer == WORLD_STATIC_OBJECT_LAYER
				? "world" :
				event.otherLayer == RAGDOLL_OBJECT_LAYER ? "ragdoll" : "kinematic";
			if( event.otherLayer == PUSHABLE_KINEMATIC_OBJECT_LAYER )
				otherKind = "pushable";
			else if( event.otherLayer == MOVABLE_KINEMATIC_OBJECT_LAYER )
				otherKind = "toss/bounce";
			else if( event.otherLayer == BRUSH_KINEMATIC_OBJECT_LAYER &&
				event.otherEntityIndex > 0 &&
				event.otherEntityIndex < gpGlobals->maxEntities )
			{
				edict_t *other = INDEXENT( event.otherEntityIndex );
				if( !FNullEnt( other ) && !other->free )
				{
					if( other->v.flags & FL_CLIENT )
						otherKind = "player";
					else if( other->v.flags & FL_MONSTER )
						otherKind = "actor";
					else
						otherKind = "brush";
				}
			}

			const char *boneName = ragdoll->physicsSkeleton.GetPtr()
				? ragdoll->physicsSkeleton->GetJoint( bodyIndex ).mName.c_str()
				: "unknown";
			const float bodyMass = bodyIndex < static_cast<int>( ragdoll->bodyMasses.size() )
				? ragdoll->bodyMasses[bodyIndex] : 0.0f;

			ALERT(
				at_console,
				"[Jolt physics] Contact %s: ent=%d classname='%s' id=%d body=%d bone='%s' other=%s/%d other-ragdoll-id=%llu samples=%u jolt-depth=%.3f closing=%.1f point=(%.1f %.1f %.1f) ragdoll-normal=(%.2f %.2f %.2f) subshape-ragdoll=%u subshape-other=%u.\n",
				event.removed ? "ended" : "began",
				ENTINDEX( ragdoll->entity ), STRING( ragdoll->entity->v.classname ),
				ragdoll->networkID, bodyIndex, boneName,
				otherKind, event.otherEntityIndex,
				static_cast<unsigned long long>( event.otherRagdollID ), event.sampleCount,
				event.penetrationDepth, event.closingSpeed,
				event.contactPoint.GetX(), event.contactPoint.GetY(), event.contactPoint.GetZ(),
				event.normal.GetX(), event.normal.GetY(), event.normal.GetZ(),
				static_cast<unsigned int>( event.ragdollSubShapeID ),
				static_cast<unsigned int>( event.otherSubShapeID )
			);
			ALERT(
				at_console,
				"[Jolt physics] Contact shape detail: ent=%d id=%d body=%d mass=%.1f ragdoll-shape=%s com=(%.1f %.1f %.1f) rot=(%.3f %.3f %.3f %.3f) bounds-com=(%.1f %.1f %.1f)-(%.1f %.1f %.1f) other-shape=%s other-com=(%.1f %.1f %.1f) other-rot=(%.3f %.3f %.3f %.3f) other-bounds-com=(%.1f %.1f %.1f)-(%.1f %.1f %.1f).\n",
				ENTINDEX( ragdoll->entity ), ragdoll->networkID, bodyIndex, bodyMass,
				JPhys_ShapeSubTypeName( event.ragdollShapeSubType ),
				event.ragdollCenterOfMass.GetX(), event.ragdollCenterOfMass.GetY(), event.ragdollCenterOfMass.GetZ(),
				event.ragdollRotation.GetX(), event.ragdollRotation.GetY(),
				event.ragdollRotation.GetZ(), event.ragdollRotation.GetW(),
				event.ragdollBoundsMin.GetX(), event.ragdollBoundsMin.GetY(), event.ragdollBoundsMin.GetZ(),
				event.ragdollBoundsMax.GetX(), event.ragdollBoundsMax.GetY(), event.ragdollBoundsMax.GetZ(),
				JPhys_ShapeSubTypeName( event.otherShapeSubType ),
				event.otherCenterOfMass.GetX(), event.otherCenterOfMass.GetY(), event.otherCenterOfMass.GetZ(),
				event.otherRotation.GetX(), event.otherRotation.GetY(),
				event.otherRotation.GetZ(), event.otherRotation.GetW(),
				event.otherBoundsMin.GetX(), event.otherBoundsMin.GetY(), event.otherBoundsMin.GetZ(),
				event.otherBoundsMax.GetX(), event.otherBoundsMax.GetY(), event.otherBoundsMax.GetZ()
			);

		}
	}

	static Vec3 JPhys_ClampPlayerVelocityToContactPlanes(
		const Vec3 &velocity,
		const std::vector<NPCPhysicsPlayerContactPlane> &planes )
	{
		const size_t count = planes.size();
		if( count == 0 )
			return velocity;

		const auto isFinite = []( const Vec3 &value ) -> bool
		{
			return std::isfinite( value.GetX() ) &&
				std::isfinite( value.GetY() ) &&
				std::isfinite( value.GetZ() );
		};
		if( !isFinite( velocity ) )
			return velocity;

		constexpr float kFeasibilityEpsilon = 1.0e-3f;
		const auto isFeasible = [&]( const Vec3 &candidate ) -> bool
		{
			if( !isFinite( candidate ) )
				return false;

			for( size_t i = 0; i < count; ++i )
			{
				if( candidate.Dot( planes[i].normal ) > planes[i].speedLimit + kFeasibilityEpsilon )
					return false;
			}
			return true;
		};

		if( isFeasible( velocity ) )
			return velocity;

		// Project onto the intersection of unilateral contact half-spaces:
		// dot(v, normal[i]) <= pushLimit[i]. Unlike a two-plane crease rule,
		// this preserves all separating/tangential motion and only removes the
		// component that violates an actual contact limit. In three dimensions,
		// the closest feasible point has at most three independent active planes.
		Vec3 best = Vec3::sZero();
		float bestDistanceSquared = ( velocity - best ).LengthSq();

		const auto consider = [&]( const Vec3 &candidate )
		{
			if( !isFeasible( candidate ) )
				return;

			const float distanceSquared = ( candidate - velocity ).LengthSq();
			if( std::isfinite( distanceSquared ) && distanceSquared < bestDistanceSquared )
			{
				best = candidate;
				bestDistanceSquared = distanceSquared;
			}
		};

		constexpr float kLambdaEpsilon = 1.0e-5f;

		// One active plane.
		for( size_t i = 0; i < count; ++i )
		{
			const Vec3 &n0 = planes[i].normal;
			const float lambda0 = velocity.Dot( n0 ) - planes[i].speedLimit;
			if( lambda0 >= -kLambdaEpsilon )
				consider( velocity - n0 * (std::max)( 0.0f, lambda0 ) );
		}

		// Two active planes.
		for( size_t i = 0; i < count; ++i )
		{
			const Vec3 &n0 = planes[i].normal;
			for( size_t j = i + 1; j < count; ++j )
			{
				const Vec3 &n1 = planes[j].normal;
				const float dot01 = n0.Dot( n1 );
				const float determinant = 1.0f - dot01 * dot01;
				if( determinant <= 1.0e-8f )
					continue;

				const float rhs0 = velocity.Dot( n0 ) - planes[i].speedLimit;
				const float rhs1 = velocity.Dot( n1 ) - planes[j].speedLimit;
				const float lambda0 = ( rhs0 - dot01 * rhs1 ) / determinant;
				const float lambda1 = ( rhs1 - dot01 * rhs0 ) / determinant;
				if( lambda0 >= -kLambdaEpsilon && lambda1 >= -kLambdaEpsilon )
				{
					consider( velocity
						- n0 * (std::max)( 0.0f, lambda0 )
						- n1 * (std::max)( 0.0f, lambda1 ) );
				}
			}
		}

		// Three active planes. Solve the 3x3 Gram system with pivoting so
		// nearly parallel or otherwise dependent planes are safely ignored.
		for( size_t i = 0; i < count; ++i )
		{
			const Vec3 &n0 = planes[i].normal;
			for( size_t j = i + 1; j < count; ++j )
			{
				const Vec3 &n1 = planes[j].normal;
				for( size_t k = j + 1; k < count; ++k )
				{
					const Vec3 &n2 = planes[k].normal;
					float matrix[3][4] = {
						{ 1.0f, n0.Dot( n1 ), n0.Dot( n2 ),
							velocity.Dot( n0 ) - planes[i].speedLimit },
						{ n1.Dot( n0 ), 1.0f, n1.Dot( n2 ),
							velocity.Dot( n1 ) - planes[j].speedLimit },
						{ n2.Dot( n0 ), n2.Dot( n1 ), 1.0f,
							velocity.Dot( n2 ) - planes[k].speedLimit }
					};

					bool solvable = true;
					for( int column = 0; column < 3; ++column )
					{
						int pivot = column;
						for( int row = column + 1; row < 3; ++row )
						{
							if( std::fabs( matrix[row][column] ) >
								std::fabs( matrix[pivot][column] ) )
								pivot = row;
						}
						if( std::fabs( matrix[pivot][column] ) < 1.0e-8f )
						{
							solvable = false;
							break;
						}

						if( pivot != column )
						{
							for( int component = column; component < 4; ++component )
								std::swap( matrix[column][component], matrix[pivot][component] );
						}

						const float inversePivot = 1.0f / matrix[column][column];
						for( int component = column; component < 4; ++component )
							matrix[column][component] *= inversePivot;

						for( int row = 0; row < 3; ++row )
						{
							if( row == column )
								continue;
							const float factor = matrix[row][column];
							for( int component = column; component < 4; ++component )
								matrix[row][component] -= factor * matrix[column][component];
						}
					}

					if( !solvable )
						continue;

					const float lambda0 = matrix[0][3];
					const float lambda1 = matrix[1][3];
					const float lambda2 = matrix[2][3];
					if( lambda0 >= -kLambdaEpsilon &&
						lambda1 >= -kLambdaEpsilon &&
						lambda2 >= -kLambdaEpsilon )
					{
						consider( velocity
							- n0 * (std::max)( 0.0f, lambda0 )
							- n1 * (std::max)( 0.0f, lambda1 )
							- n2 * (std::max)( 0.0f, lambda2 ) );
					}
				}
			}
		}

		return best;
	}

	static void JPhys_ProcessPlayerControllerContacts(
		BodyInterface &bodyInterface )
	{
		for( size_t i = 0; i < g_actorColliders.size(); ++i )
		{
			if( g_actorColliders[i].isPlayerController )
				g_actorColliders[i].contactPlanes.clear();
		}

		std::vector<NPCPhysicsPendingPlayerControllerContact> pending =
			g_jphysWorld.contactListener.DrainPlayerControllerContacts();
		if( pending.empty() )
			return;

		float massLimit = JPhys_GetCvar( "sv_jphys_player_push_mass", 350.0f );
		float speedLimit = JPhys_GetCvar( "sv_jphys_player_push_speed", 50.0f );
		if( !std::isfinite( massLimit ) ) massLimit = 350.0f;
		if( !std::isfinite( speedLimit ) ) speedLimit = 50.0f;
		massLimit = (std::max)( 0.0f, massLimit );
		speedLimit = (std::max)( 0.0f, speedLimit );

		for( size_t i = 0; i < pending.size(); ++i )
		{
			const NPCPhysicsPendingPlayerControllerContact &event = pending[i];
			if( event.playerEntityIndex <= 0 ||
				!gpGlobals ||
				event.playerEntityIndex >= gpGlobals->maxEntities ||
				event.playerBodyID.IsInvalid() ||
				!bodyInterface.IsAdded( event.playerBodyID ) )
				continue;

			bool alreadyProcessed = false;
			for( size_t previous = 0; previous < i; ++previous )
			{
				if( pending[previous].playerBodyID == event.playerBodyID )
				{
					alreadyProcessed = true;
					break;
				}
			}
			if( alreadyProcessed )
				continue;

			const int colliderIndex =
				JPhys_FindActorCollider( event.playerEntityIndex );
			if( colliderIndex < 0 )
				continue;

			NPCPhysicsActorCollider &collider = g_actorColliders[colliderIndex];
			if( !collider.isPlayerController ||
				collider.bodyID != event.playerBodyID )
				continue;

			edict_t *player = INDEXENT( event.playerEntityIndex );
			if( !player || player->free ||
				player->serialnumber != collider.serialNumber ||
				!( player->v.flags & FL_CLIENT ) )
				continue;

			const auto getAllowedSpeed = [&]( const BodyID &otherID ) -> float
			{
				if( otherID.IsInvalid() || !bodyInterface.IsAdded( otherID ) ||
					bodyInterface.GetMotionType( otherID ) != EMotionType::Dynamic )
					return 0.0f;

				BodyLockRead otherLock(
					g_jphysWorld.system->GetBodyLockInterface(), otherID );
				if( !otherLock.Succeeded() )
					return 0.0f;

				const MotionProperties *motion =
					otherLock.GetBody().GetMotionProperties();
				if( !motion )
					return 0.0f;

				const float inverseMass = motion->GetInverseMass();
				const float mass = inverseMass > 0.0f
					? 1.0f / inverseMass : FLT_MAX;
				return std::isfinite( mass ) && mass <= massLimit
					? speedLimit : 0.0f;
			};

			for( size_t j = 0; j < pending.size(); ++j )
			{
				const NPCPhysicsPendingPlayerControllerContact &candidate = pending[j];
				if( candidate.playerBodyID != event.playerBodyID ||
					candidate.playerEntityIndex != event.playerEntityIndex ||
					candidate.otherBodyID.IsInvalid() ||
					!bodyInterface.IsAdded( candidate.otherBodyID ) )
					continue;

				// This mirrors Source CPlayerController::IsInContact(), but is
				// deliberately independent of the contact-plane path below.
				// Static/kinematic contacts still constrain controller impulses;
				// only a real dynamic physbox or ragdoll triggers reconciliation.
				if( candidate.isSimulatedPhysicsContact )
					collider.touchedPhysics = true;

				Vec3 normal = candidate.pushDirection;
				const float normalLength = normal.Length();
				if( !std::isfinite( normalLength ) || normalLength < 0.5f )
					continue;
				normal /= normalLength;

				// GoldSrc's movement hull owns ordinary flat-ground support.
				// Preserve Source's flat-ground exception but retain side walls,
				// ceilings and steep support planes.
				if( normal.GetZ() < -0.99f )
					continue;

				const float candidateLimit = getAllowedSpeed( candidate.otherBodyID );

				// Match Source CPlayerController's friction-snapshot path:
				// push speed is the pre-solver full shadow velocity projected
				// onto this contact normal. GetNormalForce() is the solved normal
				// impulse multiplied by inverse timestep; multiplying by player
				// inverse mass converts it to the contact-induced velocity change.
				const float pushSpeed =
					collider.preContactShadowVelocity.Dot( normal );
				const float normalPressure =
					candidate.normalImpulse / RAGDOLL_FIXED_STEP;
				const float contactVelocity =
					normalPressure * candidate.playerInverseMass;
				const float pushTotal = pushSpeed + contactVelocity;
				if( !std::isfinite( pushTotal ) || pushTotal <= candidateLimit )
					continue;

				bool duplicate = false;
				for( size_t n = 0; n < collider.contactPlanes.size(); ++n )
				{
					NPCPhysicsPlayerContactPlane &existing = collider.contactPlanes[n];
					if( existing.normal.Dot( normal ) > 0.99f )
					{
						existing.speedLimit = (std::min)(
							existing.speedLimit, candidateLimit );
						duplicate = true;
						break;
					}
				}

				if( !duplicate && collider.contactPlanes.size() < 8 )
				{
					NPCPhysicsPlayerContactPlane plane;
					plane.normal = normal;
					plane.speedLimit = candidateLimit;
					collider.contactPlanes.push_back( plane );
				}
			}
		}
	}

	static void JPhys_SynchronizePlayerControllers( BodyInterface &bodyInterface )
	{
		if( !gpGlobals || !g_engfuncs.pfnSetOrigin )
			return;

		// Match Source's shadow/game reconciliation tolerances. GoldSrc PMove
		// remains authoritative; Jolt contributes only a bounded lateral impulse
		// after a substantial physics contact, plus a clear-position correction.
		static const float maxPositionErrorSquared = 2.0f * 2.0f;
		static const float maxVelocityErrorSquared = 10.0f * 10.0f;

		for( size_t i = 0; i < g_actorColliders.size(); ++i )
		{
			NPCPhysicsActorCollider &collider = g_actorColliders[i];
			if( !collider.isPlayerController || !collider.touchedPhysics ||
				collider.bodyID.IsInvalid() ||
				!bodyInterface.IsAdded( collider.bodyID ) ||
				collider.entityIndex <= 0 ||
				collider.entityIndex >= gpGlobals->maxEntities )
				continue;

			edict_t *player = INDEXENT( collider.entityIndex );
			if( !player || player->free ||
				player->serialnumber != collider.serialNumber ||
				!( player->v.flags & FL_CLIENT ) )
			{
				collider.touchedPhysics = false;
				continue;
			}

			const RVec3 bodyPosition = bodyInterface.GetPosition( collider.bodyID );
			const Vec3 bodyOrigin(
				static_cast<float>( bodyPosition.GetX() ),
				static_cast<float>( bodyPosition.GetY() ),
				static_cast<float>( bodyPosition.GetZ() ) );
			const Vec3 shadowEntityOrigin = bodyOrigin - collider.centerOffset;
			const Vec3 gameOrigin(
				player->v.origin[0], player->v.origin[1], player->v.origin[2] );
			if( !std::isfinite( shadowEntityOrigin.GetX() ) ||
				!std::isfinite( shadowEntityOrigin.GetY() ) ||
				!std::isfinite( shadowEntityOrigin.GetZ() ) )
			{
				collider.touchedPhysics = false;
				continue;
			}

			const Vec3 groundVelocity =
				JPhys_GetPlayerDynamicGroundVelocity(
					player, bodyInterface, shadowEntityOrigin );
			const Vec3 worldShadowVelocity =
				bodyInterface.GetLinearVelocity( collider.bodyID );
			if( !std::isfinite( worldShadowVelocity.GetX() ) ||
				!std::isfinite( worldShadowVelocity.GetY() ) ||
				!std::isfinite( worldShadowVelocity.GetZ() ) )
			{
				collider.touchedPhysics = false;
				continue;
			}

			// GetShadowVelocity is relative to a moving VPhysics support. PMove
			// stores the player's own velocity and adds dynamic base velocity
			// separately, so compare and reconcile in that same relative frame.
			const Vec3 shadowVelocity = worldShadowVelocity - groundVelocity;
			Vec3 gameVelocity(
				player->v.velocity[0], player->v.velocity[1], player->v.velocity[2] );
			const Vec3 positionError = shadowEntityOrigin - gameOrigin;
			const Vec3 velocityError = shadowVelocity - gameVelocity;
			const float positionErrorSquared = positionError.LengthSq();
			const float velocityErrorSquared = velocityError.LengthSq();
			if( !std::isfinite( positionErrorSquared ) ||
				!std::isfinite( velocityErrorSquared ) )
			{
				collider.touchedPhysics = false;
				continue;
			}

			// This trace deliberately validates GoldSrc-owned world/entity
			// collision only. The Jolt shadow has already resolved its physbox
			// contacts; tracing those again here reintroduces solver-slop rollback.
			const auto tracePlayerAt = [&]( const Vec3 &origin, TraceResult &trace )
			{
				const ::Vector requestedOrigin(
					origin.GetX(), origin.GetY(), origin.GetZ() );
				const bool previousValidationTrace =
					g_playerControllerReconciliationTrace;
				g_playerControllerReconciliationTrace = true;
				UTIL_TraceHull(
					requestedOrigin,
					requestedOrigin,
					dont_ignore_monsters,
					( player->v.flags & FL_DUCKING ) ? head_hull : human_hull,
					player,
					&trace );
				g_playerControllerReconciliationTrace = previousValidationTrace;
			};

			TraceResult shadowTrace;
			tracePlayerAt( shadowEntityOrigin, shadowTrace );
			if( shadowTrace.fStartSolid || shadowTrace.fAllSolid )
			{
				// Do not keep a physics shadow embedded in GoldSrc-owned geometry.
				// Prefer the last known valid PMove origin; otherwise retain the
				// current PMove origin rather than inventing a recovery position.
				Vec3 fallbackOrigin = collider.hasLastValidOrigin
					? collider.lastValidOrigin : gameOrigin;
				TraceResult fallbackTrace;
				tracePlayerAt( fallbackOrigin, fallbackTrace );
				if( fallbackTrace.fStartSolid || fallbackTrace.fAllSolid )
				{
					fallbackOrigin = gameOrigin;
					tracePlayerAt( fallbackOrigin, fallbackTrace );
				}

				if( !fallbackTrace.fStartSolid && !fallbackTrace.fAllSolid )
				{
					const float fallbackCoordinates[3] = {
						fallbackOrigin.GetX(),
						fallbackOrigin.GetY(),
						fallbackOrigin.GetZ()
					};
					if( ( fallbackOrigin - gameOrigin ).LengthSq() > 1.0e-4f )
						g_engfuncs.pfnSetOrigin( player, fallbackCoordinates );
					collider.lastValidOrigin = fallbackOrigin;
					collider.hasLastValidOrigin = true;
				}
				else
				{
					fallbackOrigin = gameOrigin;
				}

				const Vec3 fallbackBodyOrigin =
					fallbackOrigin + collider.centerOffset;
				const Vec3 fallbackGroundVelocity =
					JPhys_GetPlayerDynamicGroundVelocity(
						player, bodyInterface, fallbackOrigin );
				Vec3 fallbackWorldVelocity(
					player->v.velocity[0], player->v.velocity[1], player->v.velocity[2] );
				fallbackWorldVelocity += fallbackGroundVelocity;

				bodyInterface.SetPositionAndRotation(
					collider.bodyID,
					RVec3(
						fallbackBodyOrigin.GetX(),
						fallbackBodyOrigin.GetY(),
						fallbackBodyOrigin.GetZ() ),
					Quat::sIdentity(),
					EActivation::Activate );
				bodyInterface.SetLinearVelocity(
					collider.bodyID, fallbackWorldVelocity );

				collider.position = fallbackBodyOrigin;
				collider.targetPosition = fallbackBodyOrigin;
				collider.targetVelocity = Vec3(
					player->v.velocity[0],
					player->v.velocity[1],
					player->v.velocity[2] );
				collider.contactPlanes.clear();
				collider.touchedPhysics = false;
				continue;
			}

			// Source's CBasePlayer::UpdateVPhysicsPosition only supplies a
			// moving ground to CPlayerController when it is rideable (more than
			// twice the player's mass). VPhysicsShadowUpdate then tightens its
			// error thresholds, but does not feed shadow lateral velocity back
			// into PMove while the player is carried by that support.
			bool rideableDynamicGround = false;
			edict_t *groundEntity = player->v.groundentity;
			if( groundEntity && !groundEntity->free )
			{
				const int groundPropIndex = JPhys_FindDynamicProp( groundEntity );
				if( groundPropIndex >= 0 )
				{
					const NPCPhysicsDynamicProp &groundProp =
						g_dynamicProps[groundPropIndex];
					rideableDynamicGround =
						groundProp.physicsObject &&
						groundProp.physicsObject->IsCollisionEnabled() &&
						JoltPhysicsBackend::IsRideablePlayerSupport(
							groundProp.GetMass(), NPC_PHYSICS_PLAYER_CONTROLLER_MASS ) &&
						!groundProp.GetBodyID().IsInvalid() &&
						bodyInterface.IsAdded( groundProp.GetBodyID() );
				}
			}

			float positionErrorLimitSquared = maxPositionErrorSquared;
			float velocityErrorLimitSquared = maxVelocityErrorSquared;
			if( rideableDynamicGround )
			{
				positionErrorLimitSquared *= 0.25f;
				velocityErrorLimitSquared *= 0.25f;
			}

			const bool substantialDifference =
				positionErrorSquared >= positionErrorLimitSquared ||
				velocityErrorSquared >= velocityErrorLimitSquared;
			if( substantialDifference )
			{
				if( velocityErrorSquared >= velocityErrorLimitSquared &&
					!rideableDynamicGround )
				{
					// Source applies only the shadow's lateral component. Preserve
					// PMove's acceleration/braking along the player's current
					// direction instead of replacing it with controller velocity.
					Vec3 velocityDirection = gameVelocity;
					const float gameSpeed = velocityDirection.Length();
					Vec3 lateralImpulse = shadowVelocity;
					if( std::isfinite( gameSpeed ) && gameSpeed > 0.0001f )
					{
						velocityDirection /= gameSpeed;
						float alongVelocity = lateralImpulse.Dot( velocityDirection );
						alongVelocity = (std::max)(
							-gameSpeed, (std::min)( alongVelocity, gameSpeed ) );
						lateralImpulse -= velocityDirection * alongVelocity;
					}

					if( std::isfinite( lateralImpulse.GetX() ) &&
						std::isfinite( lateralImpulse.GetY() ) &&
						std::isfinite( lateralImpulse.GetZ() ) )
					{
						player->v.velocity[0] += lateralImpulse.GetX();
						player->v.velocity[1] += lateralImpulse.GetY();
						player->v.velocity[2] += lateralImpulse.GetZ();
						gameVelocity = Vec3(
							player->v.velocity[0],
							player->v.velocity[1],
							player->v.velocity[2] );
					}
				}

				if( positionErrorSquared > 1.0e-4f )
				{
					const float newOrigin[3] = {
						shadowEntityOrigin.GetX(),
						shadowEntityOrigin.GetY(),
						shadowEntityOrigin.GetZ()
					};
					g_engfuncs.pfnSetOrigin( player, newOrigin );
				}
				collider.lastValidOrigin = shadowEntityOrigin;
				collider.hasLastValidOrigin = true;
			}
			else
			{
				// A small controller offset is not allowed to slow normal PMove.
				// Only use the shadow position when the game hull is actually stuck.
				TraceResult gameTrace;
				tracePlayerAt( gameOrigin, gameTrace );
				if( gameTrace.fStartSolid || gameTrace.fAllSolid )
				{
					const float newOrigin[3] = {
						shadowEntityOrigin.GetX(),
						shadowEntityOrigin.GetY(),
						shadowEntityOrigin.GetZ()
					};
					g_engfuncs.pfnSetOrigin( player, newOrigin );
					collider.lastValidOrigin = shadowEntityOrigin;
					collider.hasLastValidOrigin = true;
				}
				else
				{
					collider.lastValidOrigin = gameOrigin;
					collider.hasLastValidOrigin = true;
				}
			}

			// Keep the physics state for the next controller update, but never
			// overwrite player->v.velocity with the shadow's full velocity.
			collider.position = bodyOrigin;
			collider.targetPosition = bodyOrigin;
			collider.targetVelocity = gameVelocity;
			collider.touchedPhysics = false;
		}
	}

	static void JPhys_ProcessMovableImpacts()
	{
		std::vector<NPCPhysicsPendingMovableImpact> pending =
			g_jphysWorld.contactListener.DrainMovableImpacts();
		if( pending.empty() )
			return;

		// Multiple articulated limbs and solver substeps may touch one entity.
		// Apply only its strongest approach once per server frame.
		std::vector<NPCPhysicsPendingMovableImpact> strongest;
		for( size_t i = 0; i < pending.size(); ++i )
		{
			const NPCPhysicsPendingMovableImpact &event = pending[i];
			size_t existing = strongest.size();
			for( size_t j = 0; j < strongest.size(); ++j )
				if( strongest[j].entityIndex == event.entityIndex )
				{
					existing = j;
					break;
				}
			if( existing == strongest.size() )
				strongest.push_back( event );
			else if( event.approachSpeed > strongest[existing].approachSpeed )
				strongest[existing] = event;
		}

		for( size_t i = 0; i < strongest.size(); ++i )
		{
			const NPCPhysicsPendingMovableImpact &event = strongest[i];
			const int colliderIndex = JPhys_FindActorCollider( event.entityIndex );
			if( colliderIndex < 0 )
				continue;

			const NPCPhysicsActorCollider &collider = g_actorColliders[colliderIndex];
			if( collider.bodyID != event.bodyID )
				continue;

			edict_t *movable = INDEXENT( event.entityIndex );
			if( !movable || movable->free ||
				movable->serialnumber != collider.serialNumber ||
				!JPhys_IsActorColliderCandidate( movable ) )
				continue;

			if( collider.isPushable )
			{
				if( !FClassnameIs( &movable->v, "func_pushable" ) ||
					movable->v.movetype != MOVETYPE_PUSHSTEP ||
					movable->v.solid != SOLID_BBOX )
					continue;

				const float pointVelocity[3] = {
					event.ragdollPointVelocity.GetX(),
					event.ragdollPointVelocity.GetY(),
					event.ragdollPointVelocity.GetZ()
				};
				if( NPCPhysics_ApplyPushableRagdollPush( movable, pointVelocity ) &&
					JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
				{
					ALERT(
						at_console,
						"[Jolt physics] Ragdoll pushed func_pushable: entity=%d approach=%.1f point-v=(%.1f %.1f %.1f).\n",
						event.entityIndex, event.approachSpeed,
						pointVelocity[0], pointVelocity[1], pointVelocity[2]
					);
				}
				continue;
			}

			if( !collider.isMovableObject ||
				( movable->v.movetype != MOVETYPE_TOSS &&
				  movable->v.movetype != MOVETYPE_BOUNCE ) ||
				( movable->v.solid != SOLID_BBOX &&
				  movable->v.solid != SOLID_SLIDEBOX ) )
				continue;

			// GoldSrc remains the authoritative simulator. Feed a bounded
			// normal velocity increment back to its toss/bounce entity instead
			// of moving the entity from the Jolt callback or inventing angular
			// mass/inertia for edicts that do not expose it.
			const float impulseSpeed = (std::min)(
				event.approachSpeed * 0.25f,
				RAGDOLL_VELOCITY_LIMIT * 0.25f
			);
			if( !std::isfinite( impulseSpeed ) || impulseSpeed <= 0.0f )
				continue;

			const ::Vector updatedVelocity(
				movable->v.velocity.x + event.pushDirection.GetX() * impulseSpeed,
				movable->v.velocity.y + event.pushDirection.GetY() * impulseSpeed,
				movable->v.velocity.z + event.pushDirection.GetZ() * impulseSpeed
			);
			if( !std::isfinite( updatedVelocity.x ) ||
				!std::isfinite( updatedVelocity.y ) ||
				!std::isfinite( updatedVelocity.z ) )
				continue;

			movable->v.velocity = updatedVelocity;

			// Approximate the angular impulse for a uniform box using its
			// normalized cuboid inertia tensor. This preserves off-center
			// torque direction without pretending GoldSrc exposes prop mass.
			const Vec3 halfExtents = collider.halfExtents;
			const float inertiaX =
				( halfExtents.GetY() * halfExtents.GetY() +
				  halfExtents.GetZ() * halfExtents.GetZ() ) / 3.0f;
			const float inertiaY =
				( halfExtents.GetX() * halfExtents.GetX() +
				  halfExtents.GetZ() * halfExtents.GetZ() ) / 3.0f;
			const float inertiaZ =
				( halfExtents.GetX() * halfExtents.GetX() +
				  halfExtents.GetY() * halfExtents.GetY() ) / 3.0f;
			::Vector appliedAngularDelta( 0.0f, 0.0f, 0.0f );
			if( inertiaX > 0.01f && inertiaY > 0.01f && inertiaZ > 0.01f )
			{
				const Vec3 deltaVelocity = event.pushDirection * impulseSpeed;
				const Vec3 angularImpulse = event.contactArm.Cross( deltaVelocity );
				const float radiansToDegrees = 57.2957795f;
				::Vector angularDelta(
					angularImpulse.GetX() / inertiaX * radiansToDegrees,
					angularImpulse.GetY() / inertiaY * radiansToDegrees,
					angularImpulse.GetZ() / inertiaZ * radiansToDegrees
				);

				if( std::isfinite( angularDelta.x ) &&
					std::isfinite( angularDelta.y ) &&
					std::isfinite( angularDelta.z ) )
				{
					// A tiny or very thin box can have a near-zero inertia
					// axis. Clamp the impact contribution before adding it to
					// any angular velocity already owned by GoldSrc.
					const float maxAngularDelta = 360.0f;
					const float angularDeltaLength = angularDelta.Length();
					if( std::isfinite( angularDeltaLength ) )
					{
						if( angularDeltaLength > maxAngularDelta )
							angularDelta = angularDelta * ( maxAngularDelta / angularDeltaLength );

						::Vector updatedAngularVelocity =
							movable->v.avelocity + angularDelta;
						const float updatedAngularSpeed = updatedAngularVelocity.Length();
						const float maxAngularSpeed = 720.0f;
						if( std::isfinite( updatedAngularSpeed ) )
						{
							if( updatedAngularSpeed > maxAngularSpeed )
								updatedAngularVelocity =
									updatedAngularVelocity * ( maxAngularSpeed / updatedAngularSpeed );

							if( std::isfinite( updatedAngularVelocity.x ) &&
								std::isfinite( updatedAngularVelocity.y ) &&
								std::isfinite( updatedAngularVelocity.z ) )
							{
								appliedAngularDelta = updatedAngularVelocity - movable->v.avelocity;
								movable->v.avelocity = updatedAngularVelocity;
							}
						}
					}
				}
			}

			if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
				ALERT(
					at_console,
					"[Jolt physics] Ragdoll pushed toss/bounce entity: entity=%d approach=%.1f delta-v=(%.1f %.1f %.1f) delta-a=(%.1f %.1f %.1f).\n",
					event.entityIndex, event.approachSpeed,
					event.pushDirection.GetX() * impulseSpeed,
					event.pushDirection.GetY() * impulseSpeed,
					event.pushDirection.GetZ() * impulseSpeed,
					appliedAngularDelta.x,
					appliedAngularDelta.y,
					appliedAngularDelta.z
				);
		}
	}



	static void NPCPhysics_ProcessProjectileSweeps()
	{
		if( !g_jphysWorld.initialized || !gpGlobals || g_ragdolls.empty() )
		{
			g_projectileSweeps.clear();
			return;
		}

		std::vector<int> presentEntities;
		presentEntities.reserve( 16 );

		for( int entityIndex = 1; entityIndex < gpGlobals->maxEntities; ++entityIndex )
		{
			edict_t *projectile = INDEXENT( entityIndex );
			if( !projectile || projectile->free ||
				( projectile->v.flags & ( FL_KILLME | FL_DORMANT ) ) ||
				projectile->v.solid != SOLID_BBOX )
				continue;

			const bool explosive = NPCPhysics_IsExplosiveProjectile( projectile ) != FALSE;
			const bool hornet = FClassnameIs( &projectile->v, "hornet" ) &&
				projectile->v.movetype == MOVETYPE_FLY;
			if( !explosive && !hornet )
				continue;

			if( projectile->v.movetype != MOVETYPE_FLY &&
				projectile->v.movetype != MOVETYPE_BOUNCE )
				continue;

			const Vec3 currentOrigin(
				projectile->v.origin[0],
				projectile->v.origin[1],
				projectile->v.origin[2] );
			if( !std::isfinite( currentOrigin.GetX() ) ||
				!std::isfinite( currentOrigin.GetY() ) ||
				!std::isfinite( currentOrigin.GetZ() ) )
				continue;

			presentEntities.push_back( entityIndex );
			int sweepIndex = -1;
			for( size_t i = 0; i < g_projectileSweeps.size(); ++i )
			{
				if( g_projectileSweeps[i].entityIndex == entityIndex )
				{
					sweepIndex = static_cast<int>( i );
					break;
				}
			}

			if( sweepIndex < 0 ||
				g_projectileSweeps[sweepIndex].serialNumber != projectile->serialnumber )
			{
				NPCPhysicsProjectileSweep sweep;
				sweep.entityIndex = entityIndex;
				sweep.serialNumber = projectile->serialnumber;
				sweep.lastOrigin = currentOrigin;
				if( sweepIndex < 0 )
					g_projectileSweeps.push_back( sweep );
				else
					g_projectileSweeps[sweepIndex] = sweep;
				continue;
			}

			NPCPhysicsProjectileSweep &sweep = g_projectileSweeps[sweepIndex];
			const Vec3 start = sweep.lastOrigin;
			const Vec3 end = currentOrigin;
			sweep.lastOrigin = currentOrigin;

			const Vec3 displacement = end - start;
			const float segmentLength = displacement.Length();
			if( !std::isfinite( segmentLength ) ||
				segmentLength <= 0.01f || segmentLength > 512.0f )
				continue;

			// Respect the ordinary GoldSrc trace first. Jolt then tests the
			// same swept segment against articulated ragdoll bodies and its
			// BSP/inline-brush world, without letting a projectile hit through
			// a nearer living actor or solid prop.
			TraceResult blockingTrace;
			const ::Vector traceStart( start.GetX(), start.GetY(), start.GetZ() );
			const ::Vector traceEnd( end.GetX(), end.GetY(), end.GetZ() );
			UTIL_TraceLine(
				traceStart, traceEnd, dont_ignore_monsters, projectile, &blockingTrace );

			float hitFraction = blockingTrace.flFraction;
			float hitPosition[3] = { 0.0f, 0.0f, 0.0f };
			edict_t *hitEntity = NULL;
			const float startArray[3] = { start.GetX(), start.GetY(), start.GetZ() };
			const float endArray[3] = { end.GetX(), end.GetY(), end.GetZ() };

			if( explosive )
			{
				if( !NPCPhysics_TraceRagdollImpact(
					startArray, endArray, blockingTrace.flFraction,
					&hitFraction, hitPosition, &hitEntity ) )
					continue;

				if( NPCPhysics_TriggerExplosiveProjectileImpact(
					projectile, hitEntity, startArray, endArray,
					hitFraction, hitPosition ) )
				{
					if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
						ALERT(
							at_console,
							"[Jolt projectile] Explosive projectile intercepted by ragdoll: projectile=%d target=%d fraction=%.3f point=(%.1f %.1f %.1f).\n",
							entityIndex, ENTINDEX( hitEntity ), hitFraction,
							hitPosition[0], hitPosition[1], hitPosition[2] );
				}
				continue;
			}

			// Query first, then let the hornet's own touch callback decide
			// whether this is a real hit (TrackTouch may turn it away based on
			// relationship/owner rules). Only an accepted DieTouch receives
			// the localized Jolt impulse and attached mark.
			if( !NPCPhysics_TraceRagdollImpact(
				startArray, endArray, blockingTrace.flFraction,
				&hitFraction, hitPosition, &hitEntity ) )
				continue;

			if( NPCPhysics_TriggerHornetProjectileImpact(
				projectile, hitEntity, startArray, endArray,
				blockingTrace.flFraction ) &&
				JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
			{
				ALERT(
					at_console,
					"[Jolt projectile] Hornet hit ragdoll: projectile=%d target=%d fraction=%.3f point=(%.1f %.1f %.1f).\n",
					entityIndex, ENTINDEX( hitEntity ), hitFraction,
					hitPosition[0], hitPosition[1], hitPosition[2] );
			}
		}

		for( size_t i = g_projectileSweeps.size(); i > 0; --i )
		{
			if( std::find(
					presentEntities.begin(), presentEntities.end(),
					g_projectileSweeps[i - 1].entityIndex ) == presentEntities.end() )
				g_projectileSweeps.erase( g_projectileSweeps.begin() + ( i - 1 ) );
		}
	}

	static void NPCPhysics_ProcessCollisionDamage()
	{
		std::vector<NPCPhysicsPendingCollisionDamage> pending =
			g_jphysWorld.contactListener.Drain();
		if( pending.empty() || !JPhysGameplayEnabled() )
			return;

		// One strongest impact per target corpse per server frame. This
		// collapses multi-point manifolds and multiple limb-pair contacts, so
		// one ragdoll collision cannot multiply damage by its contact count.
		std::vector<NPCPhysicsPendingCollisionDamage> strongest;
		for( size_t i = 0; i < pending.size(); ++i )
		{
			NPCPhysicsPendingCollisionDamage &event = pending[i];
			size_t existing = strongest.size();
			for( size_t j = 0; j < strongest.size(); ++j )
				if( strongest[j].ragdollID == event.ragdollID )
				{
					existing = j;
					break;
				}
			if( existing == strongest.size() )
				strongest.push_back( event );
			else if( event.velocityLoss > strongest[existing].velocityLoss )
				strongest[existing] = event;
		}

		for( size_t i = 0; i < strongest.size(); ++i )
		{
			const NPCPhysicsPendingCollisionDamage &event = strongest[i];
			NPCPhysicsRagdoll *ragdoll = NULL;
			for( size_t r = 0; r < g_ragdolls.size(); ++r )
				if( g_ragdolls[r].networkID == static_cast<int>( event.ragdollID ) &&
					g_ragdolls[r].addedToPhysicsSystem &&
					g_ragdolls[r].physicsRagdoll.GetPtr() )
				{
					ragdoll = &g_ragdolls[r];
					break;
				}
			if( !ragdoll || !ragdoll->entity || ragdoll->entity->free ||
				ragdoll->entity->serialnumber != ragdoll->serialNumber ||
				gpGlobals->time < ragdoll->nextCollisionDamageTime )
				continue;

			const float damage = NPCPhysics_CalculateCollisionDamage( event.velocityLoss );
			if( damage <= 0.0f || ragdoll->entity->v.takedamage == DAMAGE_NO )
				continue;

			int attackerIndex = event.otherEntityIndex;

			// World contacts use entity index 0. CBaseEntity::TakeDamage reads
			// both inflictor and attacker entvars when deriving the attack
			// direction, so passing NULL for a world impact can dereference a
			// null pointer. Use worldspawn as the safe fallback, then prefer a
			// live brush/actor entity when the contact supplied one.
			edict_t *attacker = INDEXENT( 0 );
			// FNullEnt treats edict offset 0 as null, but index 0 is the
			// actual worldspawn edict. For this one special case, test the
			// pointer and free flag directly instead of using FNullEnt.
			if( !attacker || attacker->free )
				attacker = NULL;

			if( event.otherRagdollID != 0 )
			{
				// Resolve the opposing corpse only after simulation. An LRU
				// retirement or gib during this frame may have removed it,
				// in which case the safe worldspawn fallback remains in use.
				for( size_t r = 0; r < g_ragdolls.size(); ++r )
				{
					NPCPhysicsRagdoll &other = g_ragdolls[r];
					if( other.networkID != static_cast<int>( event.otherRagdollID ) ||
						!other.addedToPhysicsSystem || !other.physicsRagdoll.GetPtr() ||
						!other.entity || other.entity->free ||
						other.entity->serialnumber != other.serialNumber ||
						( other.entity->v.effects & EF_NODRAW ) ||
						( other.entity->v.flags & FL_KILLME ) )
						continue;
					attacker = other.entity;
					break;
				}
			}
			else if( attackerIndex > 0 && attackerIndex < gpGlobals->maxEntities )
			{
				edict_t *candidate = INDEXENT( attackerIndex );
				if( !FNullEnt( candidate ) && !candidate->free )
					attacker = candidate;
			}
			if( !attacker )
			{
				if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
					ALERT(
						at_console,
						"[Jolt physics] Skipped collision damage: no valid world or contact attacker (entity=%d id=%d other=%d).\n",
						ENTINDEX( ragdoll->entity ), ragdoll->networkID, attackerIndex
					);
				continue;
			}

			entvars_t *attackerVars = &attacker->v;
			CBaseEntity *victim = CBaseEntity::Instance( ragdoll->entity );
			if( !victim )
				continue;

			// DeadTakeDamage accumulates DMG_GIB_CORPSE damage and invokes the
			// normal monster gib path only after the corpse's remaining health
			// has been exhausted.
			ragdoll->nextCollisionDamageTime = gpGlobals->time + 0.25f;
			if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
				ALERT(
					at_console,
					"[Jolt physics] Applying collision damage: entity=%d id=%d jolt-body=%u inflictor=%d attacker=%d delta-v=%.1f damage=%.1f health=%.1f.\n",
					ENTINDEX( ragdoll->entity ), ragdoll->networkID,
					event.ragdollBodyID.GetIndex(), ENTINDEX( attacker ),
					ENTINDEX( attacker ), event.velocityLoss, damage,
					ragdoll->entity->v.health
				);
			victim->TakeDamage( attackerVars, attackerVars, damage, DMG_GIB_CORPSE );

			if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
				ALERT(
					at_console,
					"[Jolt physics] Collision impact damage applied: entity=%d id=%d jolt-body=%u attacker=%d delta-v=%.1f damage=%.1f health=%.1f.\n",
					ENTINDEX( ragdoll->entity ), ragdoll->networkID,
					event.ragdollBodyID.GetIndex(), ENTINDEX( attacker ),
					event.velocityLoss, damage, ragdoll->entity->v.health
				);
		}
	}

	static void NPCPhysics_RemoveGibbedRagdolls()
	{
		for( size_t i = g_ragdolls.size(); i > 0; --i )
		{
			NPCPhysicsRagdoll &ragdoll = g_ragdolls[i - 1];
			// The ragdoll carrier is intentionally SOLID_NOT from the moment
			// its Jolt bodies are created. Only remove it when the edict is gone,
			// its serial changes, or the normal gib path hides it with EF_NODRAW.
			if( !ragdoll.entity || ragdoll.entity->free ||
				ragdoll.entity->serialnumber != ragdoll.serialNumber ||
				( ragdoll.entity->v.effects & EF_NODRAW ) )
			{
				NPCPhysics_ClearPersistentRagdollState(
					ragdoll.entity, ragdoll.serialNumber );
				NPCPhysics_DestroyRagdoll( ragdoll );
				g_ragdolls.erase( g_ragdolls.begin() + ( i - 1 ) );
			}
		}
	}

	static void JPhys_UpdateDynamicProps()
	{
		if( !g_jphysWorld.initialized || !g_jphysWorld.system ||
			!g_engfuncs.pfnSetOrigin )
			return;

		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		const float radiansToDegrees = 57.29577951308232f;

		for( size_t i = 0; i < g_dynamicProps.size(); ++i )
		{
			NPCPhysicsDynamicProp &prop = g_dynamicProps[i];
			if( !prop.entity || prop.entity->free ||
				prop.entity->serialnumber != prop.serialNumber ||
				!prop.IsAlive() || prop.GetBodyID().IsInvalid() ||
				!bodyInterface.IsAdded( prop.GetBodyID() ) ||
				!prop.GetCollisionShape() )
				continue;

			RVec3 bodyPosition;
			Quat bodyRotation;
			if( !prop.physicsObject->GetPositionAndRotation(
				bodyInterface, bodyPosition, bodyRotation ) )
				continue;

			/*
			 * GetPositionAndRotation returns Jolt's shape-origin transform.
			 * It already matches GoldSrc's model/entity origin. Only
			 * GetCenterOfMassPosition returns the shifted COM coordinate.
			 */
			const float origin[3] = {
				static_cast<float>( bodyPosition.GetX() ),
				static_cast<float>( bodyPosition.GetY() ),
				static_cast<float>( bodyPosition.GetZ() )
			};
			const bool originChanged =
				fabsf( prop.entity->v.origin[0] - origin[0] ) > 0.001f ||
				fabsf( prop.entity->v.origin[1] - origin[1] ) > 0.001f ||
				fabsf( prop.entity->v.origin[2] - origin[2] ) > 0.001f;
			if( originChanged )
				g_engfuncs.pfnSetOrigin( prop.entity, origin );

			// GoldSrc AngleQuaternion uses (pitch, yaw, roll), while Jolt's
			// quaternion components follow the conventional (roll, pitch, yaw)
			// XYZ composition. Convert explicitly to avoid an axis swap.
			const float qx = bodyRotation.GetX();
			const float qy = bodyRotation.GetY();
			const float qz = bodyRotation.GetZ();
			const float qw = bodyRotation.GetW();
			const float sinRoll = 2.0f * ( qw * qx + qy * qz );
			const float cosRoll = 1.0f - 2.0f * ( qx * qx + qy * qy );
			const float sinPitch = 2.0f * ( qw * qy - qz * qx );
			const float clampedSinPitch = (std::max)( -1.0f, (std::min)( 1.0f, sinPitch ) );
			const float sinYaw = 2.0f * ( qw * qz + qx * qy );
			const float cosYaw = 1.0f - 2.0f * ( qy * qy + qz * qz );

			prop.entity->v.angles[0] =
				( std::asin( clampedSinPitch ) ) * radiansToDegrees;
			prop.entity->v.angles[1] =
				( std::atan2( sinYaw, cosYaw ) ) * radiansToDegrees;
			prop.entity->v.angles[2] =
				( std::atan2( sinRoll, cosRoll ) ) * radiansToDegrees;

			Vec3 linearVelocity = Vec3::sZero();
			Vec3 angularVelocity = Vec3::sZero();
			if( !prop.physicsObject->GetLinearVelocity( bodyInterface, linearVelocity ) ||
				!prop.physicsObject->GetAngularVelocity( bodyInterface, angularVelocity ) )
				continue;
			for( int axis = 0; axis < 3; ++axis )
			{
				prop.entity->v.velocity[axis] = linearVelocity[axis];
				prop.entity->v.avelocity[axis] = angularVelocity[axis] * radiansToDegrees;
			}

			// Shape local bounds are relative to its center of mass. Add the
			// shape COM offset back to recover model-origin-relative vertices.
			const AABox localBounds = prop.GetCollisionShape()->GetLocalBounds();
			const Vec3 centerOfMass = prop.GetCollisionShape()->GetCenterOfMass();
			const Vec3 localMin = localBounds.mMin + centerOfMass;
			const Vec3 localMax = localBounds.mMax + centerOfMass;
			const Vec3 worldOrigin( origin[0], origin[1], origin[2] );
			float worldMin[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
			float worldMax[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };

			for( int corner = 0; corner < 8; ++corner )
			{
				const Vec3 localCorner(
					( corner & 1 ) ? localMax.GetX() : localMin.GetX(),
					( corner & 2 ) ? localMax.GetY() : localMin.GetY(),
					( corner & 4 ) ? localMax.GetZ() : localMin.GetZ()
				);
				const Vec3 worldCorner = worldOrigin + bodyRotation * localCorner;
				for( int axis = 0; axis < 3; ++axis )
				{
					worldMin[axis] = (std::min)( worldMin[axis], worldCorner[axis] );
					worldMax[axis] = (std::max)( worldMax[axis], worldCorner[axis] );
				}
			}

			const ::Vector mins(
				worldMin[0] - origin[0],
				worldMin[1] - origin[1],
				worldMin[2] - origin[2] );
			const ::Vector maxs(
				worldMax[0] - origin[0],
				worldMax[1] - origin[1],
				worldMax[2] - origin[2] );
			bool boundsChanged = false;
			for( int axis = 0; axis < 3; ++axis )
			{
				if( fabsf( prop.entity->v.mins[axis] - mins[axis] ) > 0.001f ||
					fabsf( prop.entity->v.maxs[axis] - maxs[axis] ) > 0.001f )
				{
					boundsChanged = true;
					break;
				}
			}
			if( boundsChanged )
				UTIL_SetSize( &prop.entity->v, mins, maxs );
		}
	}

	static bool JPhys_SetPlayerGrabMass(
		NPCPhysicsPlayerGrab &grab,
		bool carrying )
	{
		if( !g_jphysWorld.initialized || !g_jphysWorld.system ||
			!g_jphysWorld.environment || grab.bodyID.IsInvalid() )
			return false;

		JoltPhysicsBackend::PhysicsObject *object =
			g_jphysWorld.environment->FindObject( grab.bodyID );
		if( !object || !object->IsAlive() )
			return false;

		JPH::BodyInterface &bodyInterface =
			g_jphysWorld.system->GetBodyInterface();
		const JPH::BodyLockInterface &lockInterface =
			g_jphysWorld.system->GetBodyLockInterface();

		if( carrying )
		{
			if( grab.massOverrideApplied )
				return true;

			float linearDamping = 0.0f;
			float angularDamping = 0.0f;
			grab.savedMass = object->GetMass();
			if( !std::isfinite( grab.savedMass ) || grab.savedMass <= 0.0f ||
				!object->GetDamping( lockInterface, linearDamping, angularDamping ) ||
				!std::isfinite( angularDamping ) )
				return false;

			grab.savedAngularDamping = angularDamping;

			// CGrabController::AttachEntity saves the original mass,
			// reduces the held VPhysics body to 1 kg, and sets rotational
			// damping to 10. The shared object adapter applies that mass
			// change together with the matching inertia scaling.
			if( !object->SetMass( lockInterface, 1.0f ) )
				return false;
			if( !object->SetDamping( lockInterface, linearDamping, 10.0f ) )
			{
				object->SetMass( lockInterface, grab.savedMass );
				return false;
			}

			// Source permits 3600 degrees/second of carry rotation. Jolt stores
			// linear velocity at the COM, so rotation around a distant COM can
			// require more than the body's ordinary 2000-unit/s velocity cap.
			// Raise only this held body's limits, then restore both on detach.
			bool velocityLimitsApplied = false;
			{
				BodyLockWrite lock( lockInterface, grab.bodyID );
				if( lock.Succeeded() &&
					lock.GetBody().GetMotionType() == EMotionType::Dynamic )
				{
					MotionProperties *motion = lock.GetBody().GetMotionProperties();
					const Shape *shape = object->GetCollisionShape();
					if( motion && shape )
					{
						const float angularLimit = 62.8318531f;
						const float comOffset = shape->GetCenterOfMass().Length();
						const float linearLimit = 1000.0f + angularLimit * comOffset;
					if( std::isfinite( linearLimit ) && linearLimit > 0.0f )
						{
							grab.savedMaxLinearVelocity = motion->GetMaxLinearVelocity();
							grab.savedMaxAngularVelocity = motion->GetMaxAngularVelocity();
							motion->SetMaxLinearVelocity(
								(std::max)( grab.savedMaxLinearVelocity, linearLimit ) );
							motion->SetMaxAngularVelocity(
								(std::max)( grab.savedMaxAngularVelocity, angularLimit ) );
							grab.velocityLimitsOverrideApplied = true;
							velocityLimitsApplied = true;
						}
					}
				}
			}
			// Do not call the PhysicsObject lock-taking helpers while holding
			// BodyLockWrite: that would recursively lock the same Jolt body.
			if( !velocityLimitsApplied )
			{
				object->SetMass( lockInterface, grab.savedMass );
				object->SetDamping( lockInterface, linearDamping, angularDamping );
				return false;
			}
			grab.massOverrideApplied = true;
		}
		else if( grab.massOverrideApplied || grab.velocityLimitsOverrideApplied )
		{
			float linearDamping = 0.0f;
			float currentAngularDamping = 0.0f;
			if( grab.massOverrideApplied )
			{
				if( !object->GetDamping(
					lockInterface, linearDamping, currentAngularDamping ) ||
					!object->SetMass( lockInterface, grab.savedMass ) ||
					!object->SetDamping(
						lockInterface, linearDamping, grab.savedAngularDamping ) )
					return false;
				grab.massOverrideApplied = false;
			}

			if( grab.velocityLimitsOverrideApplied )
			{
				BodyLockWrite lock( lockInterface, grab.bodyID );
				if( !lock.Succeeded() )
					return false;
				MotionProperties *motion = lock.GetBody().GetMotionProperties();
				if( !motion )
					return false;
				motion->SetMaxLinearVelocity( grab.savedMaxLinearVelocity );
				motion->SetMaxAngularVelocity( grab.savedMaxAngularVelocity );
				grab.velocityLimitsOverrideApplied = false;
			}
		}

		return object->Wake( bodyInterface );
	}

	static void JPhys_RestorePlayerGrabPhysics(
		NPCPhysicsPlayerGrab &grab )
	{
		// Restore the normal prop layer on every detach/cleanup path, even if
		// the temporary mass override had already been restored.
		if( g_jphysWorld.initialized && g_jphysWorld.system &&
			g_jphysWorld.environment && !grab.bodyID.IsInvalid() )
		{
			JoltPhysicsBackend::PhysicsObject *object =
				g_jphysWorld.environment->FindObject( grab.bodyID );
				BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
				if( object && object->IsAlive() && bodyInterface.IsAdded( grab.bodyID ) )
					object->SetCollisionLayer(
						bodyInterface, DYNAMIC_PROP_OBJECT_LAYER );
		}

		if( !grab.massOverrideApplied && !grab.velocityLimitsOverrideApplied )
			return;

		if( JPhys_SetPlayerGrabMass( grab, false ) )
			return;

		// If the body is no longer part of the physics world there is nothing
		// left to restore. Do not leave a stale override flag on the record.
		if( !g_jphysWorld.initialized || !g_jphysWorld.system ||
			grab.bodyID.IsInvalid() ||
			!g_jphysWorld.system->GetBodyInterface().IsAdded( grab.bodyID ) )
		{
			grab.massOverrideApplied = false;
			grab.velocityLimitsOverrideApplied = false;
		}
	}

	static bool JPhys_CollectGrabContacts(
		const NPCPhysicsDynamicProp &prop,
		float loadWeight,
		std::vector<Vec3> &heavyContactNormals )
	{
		heavyContactNormals.clear();
		if( !g_jphysWorld.initialized || !g_jphysWorld.system ||
			prop.GetBodyID().IsInvalid() ||
			!g_jphysWorld.system->GetBodyInterface().IsAdded( prop.GetBodyID() ) )
			return false;

		const std::vector<JoltPhysicsBackend::ContactSnapshot> contacts =
			g_jphysWorld.contactListener.GetGrabContacts( prop.GetBodyID() );
		bool touchingHeavyObject = false;
		heavyContactNormals.reserve( 8 );
		for( size_t i = 0; i < contacts.size(); ++i )
		{
			const JoltPhysicsBackend::ContactSnapshot &contact = contacts[i];
			if( contact.otherBodyID.IsInvalid() ||
				!g_jphysWorld.system->GetBodyInterface().IsAdded( contact.otherBodyID ) ||
				contact.otherMass <= loadWeight )
				continue;
			touchingHeavyObject = true;
			Vec3 normal = contact.normal;
			const float normalLength = normal.Length();
			if( !std::isfinite( normalLength ) || normalLength <= 0.0001f )
				continue;
			normal /= normalLength;
			bool duplicate = false;
			for( size_t n = 0; n < heavyContactNormals.size(); ++n )
				if( heavyContactNormals[n].Dot( normal ) > 0.99f )
				{
					duplicate = true;
					break;
				}
			if( !duplicate && heavyContactNormals.size() < 8 )
				heavyContactNormals.push_back( normal );
		}
		return touchingHeavyObject;
	}

	static bool JPhys_GetDynamicPropSupportOffset(
		const Shape *shape,
		const Quat &bodyRotation,
		const Vec3 &worldDirection,
		Vec3 &supportOffset )
	{
		if( !shape ||
			shape->GetSubType() != EShapeSubType::StaticCompound )
			return false;

		// Dynamic func_physbox shapes are built as StaticCompoundShape objects
		// containing the baked ConvexHullShape pieces. Each support point is
		// transformed from child-COM space into the model-origin frame.
		const StaticCompoundShape *compound =
			static_cast<const StaticCompoundShape *>( shape );
		if( compound->GetNumSubShapes() == 0 )
			return false;

		const Vec3 localDirection =
			bodyRotation.Conjugated() * worldDirection;
		const Vec3 compoundCenterOfMass = compound->GetCenterOfMass();
		float bestProjection = -FLT_MAX;
		bool foundSupport = false;

		for( uint subShapeIndex = 0;
			subShapeIndex < compound->GetNumSubShapes();
			++subShapeIndex )
		{
			const CompoundShape::SubShape &subShape =
				compound->GetSubShape( subShapeIndex );
			if( !subShape.mShape.GetPtr() ||
				subShape.mShape->GetSubType() != EShapeSubType::ConvexHull )
				continue;

			const ConvexShape *convex =
				static_cast<const ConvexShape *>( subShape.mShape.GetPtr() );
			ConvexShape::SupportBuffer supportBuffer;
			const ConvexShape::Support *supportFunction =
				convex->GetSupportFunction(
					ConvexShape::ESupportMode::IncludeConvexRadius,
					supportBuffer,
					Vec3::sReplicate( 1.0f ) );
			if( !supportFunction )
				continue;

			const Quat childRotation = subShape.GetRotation();
			const Vec3 childDirection =
				childRotation.Conjugated() * localDirection;
			const Vec3 childSupport =
				supportFunction->GetSupport( childDirection );
			const Vec3 candidate =
				compoundCenterOfMass +
				subShape.GetPositionCOM() +
				childRotation * childSupport;
			const float projection = candidate.Dot( localDirection );
			if( !std::isfinite( projection ) )
				continue;

			if( !foundSupport || projection > bestProjection )
			{
				bestProjection = projection;
				supportOffset = candidate;
				foundSupport = true;
			}
		}

		return foundSupport;
	}



	static void JPhys_UpdatePlayerGrabs(
		BodyInterface &bodyInterface,
		float deltaTime )
	{
		if( !gpGlobals )
			return;
		if( !JPhysGameplayEnabled() )
		{
			for( size_t i = 0; i < g_playerGrabs.size(); ++i )
				JPhys_RestorePlayerGrabPhysics( g_playerGrabs[i] );
			g_playerGrabs.clear();
			return;
		}
		if( deltaTime <= 0.0f )
			return;

		std::vector<BodyID> ignoredActorBodies;
		ignoredActorBodies.reserve( g_actorColliders.size() );
		for( size_t actor = 0; actor < g_actorColliders.size(); ++actor )
			ignoredActorBodies.push_back( g_actorColliders[actor].bodyID );

		for( size_t i = g_playerGrabs.size(); i > 0; --i )
		{
			NPCPhysicsPlayerGrab &grab = g_playerGrabs[i - 1];
			if( grab.playerEntityIndex <= 0 ||
				grab.playerEntityIndex >= gpGlobals->maxEntities ||
				grab.propEntityIndex <= 0 ||
				grab.propEntityIndex >= gpGlobals->maxEntities ||
				grab.bodyID.IsInvalid() ||
				!bodyInterface.IsAdded( grab.bodyID ) )
			{
				JPhys_RestorePlayerGrabPhysics( grab );
				g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
				continue;
			}

			edict_t *player = INDEXENT( grab.playerEntityIndex );
			edict_t *propEntity = INDEXENT( grab.propEntityIndex );
			if( !player || player->free ||
				player->serialnumber != grab.playerSerialNumber ||
				!( player->v.flags & FL_CLIENT ) ||
				player->v.deadflag != DEAD_NO || player->v.health <= 0.0f ||
				!propEntity || propEntity->free ||
				propEntity->serialnumber != grab.propSerialNumber )
			{
				JPhys_RestorePlayerGrabPhysics( grab );
				g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
				continue;
			}

			if( player->v.groundentity == propEntity )
			{
				JPhys_RestorePlayerGrabPhysics( grab );
				g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
				continue;
			}

			const int propIndex = JPhys_FindDynamicProp( propEntity );
			if( propIndex < 0 || g_dynamicProps[propIndex].GetBodyID() != grab.bodyID )
			{
				JPhys_RestorePlayerGrabPhysics( grab );
				g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
				continue;
			}

			// Match HL1 CGrabController::UpdateObject: clamp the carry ray
			// pitch to +/-75 degrees. The held orientation remains yaw-only
			// because CPlayerPickupController ignores relative pitch.
			::Vector eyeAngles = player->v.v_angle;
			eyeAngles[0] = (std::max)( -75.0f, (std::min)( eyeAngles[0], 75.0f ) );
			UTIL_MakeVectors( eyeAngles );
			const ::Vector eye = player->v.origin + player->v.view_ofs;
			const ::Vector forward(
				gpGlobals->v_forward[0],
				gpGlobals->v_forward[1],
				gpGlobals->v_forward[2] );

			const Quat playerYaw = JPhys_AnglesToQuaternion(
				::Vector( 0.0f, eyeAngles[1], 0.0f ) );
			const Quat targetRotation =
				( playerYaw * grab.relativeRotation ).Normalized();
			const Quat currentRotation = bodyInterface.GetRotation( grab.bodyID );

			// HL1 measures the radius from the prop's current angles, not
			// the target orientation the shadow controller is still chasing.
			// Source asks the collision model for its true support point in
			// the direction opposite the player's view. Use Jolt's convex support
			// functions across every baked hull piece; the bounds fallback is only
			// for an unexpected non-compound shape.
			Vec3 supportOffset = Vec3::sZero();
			const Vec3 supportDirection(
				-forward.x, -forward.y, -forward.z );
			Vec3 radial = Vec3::sZero();
			if( JPhys_GetDynamicPropSupportOffset(
				g_dynamicProps[propIndex].GetCollisionShape(),
				currentRotation,
				supportDirection,
				supportOffset ) )
			{
				// Support points are expressed relative to the entity origin.
				// Measure the carry radius from the same WorldSpaceCenter pivot
				// that the target solver keeps in front of the player.
				// Source CollideGetExtent measures from the entity origin,
				// not from WorldSpaceCenter. Preserve the local pivot offset.
				radial = currentRotation * supportOffset;
			}
			else
			{
				const Vec3 localDirection =
					currentRotation.Conjugated() * supportDirection;
				const Vec3 localSupport(
					grab.localCenterFromOrigin.GetX() +
						( localDirection.GetX() >= 0.0f ? grab.localHalfExtents.GetX() : -grab.localHalfExtents.GetX() ),
					grab.localCenterFromOrigin.GetY() +
						( localDirection.GetY() >= 0.0f ? grab.localHalfExtents.GetY() : -grab.localHalfExtents.GetY() ),
					grab.localCenterFromOrigin.GetZ() +
						( localDirection.GetZ() >= 0.0f ? grab.localHalfExtents.GetZ() : -grab.localHalfExtents.GetZ() )
				);
				radial = currentRotation * localSupport;
			}
			// Default to HL2's projected support extent along the view ray.
			// Set sv_jphys_player_grab_full_radius 1 to opt into Portal 2's
			// more conservative full-vector clearance for wide/oblique props.
			const float projectedPropRadius = fabsf(
				forward.x * radial.GetX() +
				forward.y * radial.GetY() +
				forward.z * radial.GetZ() );
			const float propRadius =
				JPhys_GetCvar( "sv_jphys_player_grab_full_radius", 0.0f ) >= 0.5f
					? radial.Length()
					: projectedPropRadius;
			const float playerRadius = sqrtf(
				player->v.maxs[0] * player->v.maxs[0] +
				player->v.maxs[1] * player->v.maxs[1] );
			const float radius = playerRadius + propRadius;
			if( !std::isfinite( propRadius ) ||
				!std::isfinite( playerRadius ) ||
				!std::isfinite( radius ) || radius <= 0.0f )
			{
				// A malformed shape or player hull must release only this grab,
				// not abort the update loop for every other player.
				JPhys_RestorePlayerGrabPhysics( grab );
				g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
				continue;
			}

			// Match CGrabController::UpdateObject: only a brush/world ray
			// shortens the carry distance. The held prop remains dynamic; its
			// shadow controller and solver contacts handle actual collision.
			const float distance = 24.0f + radius * 2.0f;
			const RVec3 rayStart( eye.x, eye.y, eye.z );
			const Vec3 rayDirection(
				forward.x * distance,
				forward.y * distance,
				forward.z * distance );
			const RRayCast carryRay( rayStart, rayDirection );
			RayCastResult carryHit;
			const NPCPhysicsCarryTraceObjectLayerFilter carryLayerFilter;
			const NPCPhysicsCarryTraceBodyFilter carryBodyFilter(
				grab.bodyID, ignoredActorBodies );
			const bool hasBrushObstruction =
				g_jphysWorld.system->GetNarrowPhaseQuery().CastRay(
					carryRay, carryHit, BroadPhaseLayerFilter(),
					carryLayerFilter, carryBodyFilter );
			float carryDistance = distance - radius;
			if( hasBrushObstruction && carryHit.mFraction < 0.5f )
				carryDistance = radius * 0.5f;
			::Vector targetCenter = eye + forward * carryDistance;

			// Source clamps the target away from the player's vertical collision
			// line so a wide prop cannot be pulled through the player's hull.
			const ::Vector playerCenter = player->v.origin +
				( player->v.mins + player->v.maxs ) * 0.5f;
			const float playerBottom = player->v.origin[2] + player->v.mins[2];
			const float playerTop = player->v.origin[2] + player->v.maxs[2];
			const ::Vector nearest(
				playerCenter.x,
				playerCenter.y,
				(std::max)( playerBottom, (std::min)( targetCenter.z, playerTop ) )
			);
			::Vector playerToTarget = targetCenter - nearest;
			const float playerToTargetLength = playerToTarget.Length();
			if( std::isfinite( playerToTargetLength ) &&
				playerToTargetLength > 0.0001f &&
				playerToTargetLength < radius )
			{
				playerToTarget = playerToTarget * ( radius / playerToTargetLength );
				targetCenter = nearest + playerToTarget;
			}

			// The entity origin, not its COM, is controlled by the shadow
			// controller. Convert the desired world-space bounds centre back
			// into the entity-origin pose using the captured local pivot.
			const Vec3 targetOriginVector(
				targetCenter.x, targetCenter.y, targetCenter.z );
			const Vec3 desiredTargetOrigin =
				targetOriginVector - targetRotation * grab.localCenterFromOrigin;
			Vec3 targetOrigin = desiredTargetOrigin;

			// SetTargetPosition resets Source's time-to-arrive to the current
			// server frame time. Jolt may execute several fixed substeps during
			// one server frame, so update the target once and consume that time
			// across those substeps rather than differentiating the mouse motion.
			if( !grab.hasPreviousTarget ||
				gpGlobals->time > grab.lastTargetUpdateTime + 0.000001f )
			{
				// Source CGrabController::ComputeError: allow one second for a
				// newly attached object to settle, then measure smoothed target
				// lag once per game frame. A lost controller releases the prop
				// instead of continuously accelerating it toward an impossible pose.
				if( grab.hasPreviousTarget && grab.errorTime > 0.0f )
				{
					if( !std::isfinite( grab.errorTime ) ||
						!std::isfinite( grab.error ) )
					{
						JPhys_RestorePlayerGrabPhysics( grab );
						g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
						continue;
					}

					const float errorSampleTime =
						(std::min)( grab.errorTime, 1.0f );
					const RVec3 actualPositionR =
						bodyInterface.GetPosition( grab.bodyID );
					const Vec3 actualPosition(
						float( actualPositionR.GetX() ),
						float( actualPositionR.GetY() ),
						float( actualPositionR.GetZ() ) );
					float positionError =
						( grab.targetPosition - actualPosition ).Length();
					if( !std::isfinite( positionError ) ||
						errorSampleTime <= 0.0f )
					{
						JPhys_RestorePlayerGrabPhysics( grab );
						g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
						continue;
					}

					const float errorSpeed = positionError / errorSampleTime;
					if( errorSpeed > 1000.0f )
						positionError *= 0.5f;
					grab.error =
						( 1.0f - errorSampleTime ) * grab.error +
						errorSampleTime * positionError;
					grab.errorTime = 0.0f;

					if( !std::isfinite( grab.error ) || grab.error > 12.0f )
					{
						if( JPhys_GetCvar( "sv_jphys_debug_grabs", 0.0f ) >= 0.5f )
							ALERT(
								at_console,
								"[Jolt physbox] Releasing held entity %d: Source-style target error %.2f units exceeded 12.\n",
								grab.propEntityIndex, grab.error );
						JPhys_RestorePlayerGrabPhysics( grab );
						g_playerGrabs.erase( g_playerGrabs.begin() + ( i - 1 ) );
						continue;
					}
				}

				grab.targetPosition = targetOrigin;
				grab.targetRotation = targetRotation;
				grab.timeToArrive = gpGlobals->frametime;
				if( !std::isfinite( grab.timeToArrive ) || grab.timeToArrive < 0.0f )
					grab.timeToArrive = 0.0f;
				grab.lastTargetUpdateTime = gpGlobals->time;
				grab.hasPreviousTarget = true;
			}

			// Source's InContactWithHeavyObject lowers angular correction
			// speed while leaving angular damping at the normal 3600 deg/s.
			std::vector<Vec3> heavyContactNormals;
			const bool touchingHeavyObject = JPhys_CollectGrabContacts(
				g_dynamicProps[propIndex], grab.savedMass, heavyContactNormals );
			const float targetContactAmount = touchingHeavyObject ? 0.1f : 1.0f;
			const float contactAmountStep = deltaTime * 2.0f;
			if( grab.contactAmount < targetContactAmount )
				grab.contactAmount = (std::min)(
					targetContactAmount, grab.contactAmount + contactAmountStep );
			else
				grab.contactAmount = (std::max)(
					targetContactAmount, grab.contactAmount - contactAmountStep );

			const RVec3 currentOriginR = bodyInterface.GetPosition( grab.bodyID );
			const Vec3 currentOrigin(
				float( currentOriginR.GetX() ),
				float( currentOriginR.GetY() ),
				float( currentOriginR.GetZ() ) );
			Vec3 linearVelocity = bodyInterface.GetLinearVelocity( grab.bodyID );
			Vec3 worldAngularVelocity = bodyInterface.GetAngularVelocity( grab.bodyID );

			// Jolt stores linear velocity at the COM. The carried body's
			// temporary velocity limits are raised at attach time so the
			// model-origin controller can retain Source's full angular range.
			const Vec3 worldCenterOfMassOffset =
				currentRotation * g_dynamicProps[propIndex].GetCollisionShape()->GetCenterOfMass();
			const float centerOfMassOffsetLength =
				worldCenterOfMassOffset.Length();
			const float angularVelocityBudget = 62.8318531f;

			// Compute the target controller in the model-origin frame. Keep
			// the origin speed bounded to Source's 1000-unit/s carry speed.
			Vec3 shapeOriginLinearVelocity =
				linearVelocity - worldAngularVelocity.Cross( worldCenterOfMassOffset );

			JoltPhysicsBackend::ShadowControlParams shadowParams;
			shadowParams.maxSpeed = 1000.0f;
			shadowParams.maxDampSpeed = 2000.0f;
			shadowParams.maxAngular = (std::min)(
				62.8318531f * grab.contactAmount * grab.contactAmount *
					grab.contactAmount,
				angularVelocityBudget );
			shadowParams.maxDampAngular = angularVelocityBudget;
			shadowParams.dampFactor = 1.0f;

			// One shared Source/VJolt controller owns the bounded correction and
			// damping for both translation and world-space angular velocity.
			if( !JoltPhysicsBackend::ComputeShadowControl(
					currentOrigin, currentRotation,
					grab.targetPosition, grab.targetRotation,
					grab.timeToArrive, deltaTime, shadowParams,
					shapeOriginLinearVelocity, worldAngularVelocity ) )
				continue;

			shapeOriginLinearVelocity = JPhys_ClampVector(
				shapeOriginLinearVelocity, 1000.0f );
			worldAngularVelocity = JPhys_ClampVector(
				worldAngularVelocity, angularVelocityBudget );
			linearVelocity = shapeOriginLinearVelocity +
				worldAngularVelocity.Cross( worldCenterOfMassOffset );

			// Match Source's PhysComputeSlideDirection exactly for the
			// heavy-contact set: remove linear velocity into the contact plane,
			// and retain only the angular component along its normal. The latter
			// is important for preventing a held prop from accumulating rotation
			// while its collision hull is pressed against a wall or corner.
			for( size_t n = 0; n < heavyContactNormals.size(); ++n )
			{
				const Vec3 &normal = heavyContactNormals[n];
				const float intoContact = linearVelocity.Dot( normal );
				if( intoContact > 0.0f )
					linearVelocity -= normal * intoContact;

				worldAngularVelocity =
					normal * worldAngularVelocity.Dot( normal );
			}

			bodyInterface.SetLinearAndAngularVelocity(
				grab.bodyID, linearVelocity, worldAngularVelocity );

			// Report target lag, solver contacts and commanded body velocity
			// while a prop is held. This is the telemetry needed to diagnose
			// wall tunnelling, runaway angular correction and release snaps.
			if( JPhys_GetCvar( "sv_jphys_debug_grabs", 0.0f ) >= 0.5f &&
				gpGlobals && gpGlobals->time >= grab.nextDebugTime )
			{
				const Vec3 grabPositionError =
					grab.targetPosition - currentOrigin;
				const Vec3 targetWorldCenter =
					grab.targetPosition + grab.targetRotation * grab.localCenterFromOrigin;
				const std::vector<JoltPhysicsBackend::ContactSnapshot> grabContacts =
					g_jphysWorld.contactListener.GetGrabContacts( grab.bodyID );
				ALERT(
					at_console,
					"[Jolt physbox] Grab state: player=%d prop=%d mass=%.1f error=%.2f contact-scale=%.2f contacts=%u heavy-planes=%u origin=(%.1f %.1f %.1f) target-origin=(%.1f %.1f %.1f) carry-center=(%.1f %.1f %.1f) pivot-local=(%.1f %.1f %.1f) com-offset=%.1f v-origin=(%.1f %.1f %.1f) v-com=(%.1f %.1f %.1f) w=(%.2f %.2f %.2f).\n",
					grab.playerEntityIndex, grab.propEntityIndex, grab.savedMass,
					grabPositionError.Length(), grab.contactAmount,
					static_cast<unsigned int>( grabContacts.size() ),
					static_cast<unsigned int>( heavyContactNormals.size() ),
					currentOrigin.GetX(), currentOrigin.GetY(), currentOrigin.GetZ(),
					grab.targetPosition.GetX(), grab.targetPosition.GetY(),
					grab.targetPosition.GetZ(),
					targetWorldCenter.GetX(), targetWorldCenter.GetY(),
					targetWorldCenter.GetZ(),
					grab.localCenterFromOrigin.GetX(),
					grab.localCenterFromOrigin.GetY(),
					grab.localCenterFromOrigin.GetZ(),
					centerOfMassOffsetLength,
					( linearVelocity - worldAngularVelocity.Cross(
						worldCenterOfMassOffset ) ).GetX(),
					( linearVelocity - worldAngularVelocity.Cross(
						worldCenterOfMassOffset ) ).GetY(),
					( linearVelocity - worldAngularVelocity.Cross(
						worldCenterOfMassOffset ) ).GetZ(),
					linearVelocity.GetX(), linearVelocity.GetY(), linearVelocity.GetZ(),
					worldAngularVelocity.GetX(), worldAngularVelocity.GetY(),
					worldAngularVelocity.GetZ() );
				grab.nextDebugTime = gpGlobals->time + 0.25f;
			}

			// Source CGrabController::Simulate advances this timer by the
			// actual physics delta, not by render-frame count.
			if( std::isfinite( grab.errorTime ) )
				grab.errorTime += deltaTime;

		}
	}
	static void JPhys_ReportActiveBodies( BodyInterface &bodyInterface )
	{
		if( !gpGlobals ||
			JPhys_GetCvar( "sv_jphys_show_active", 0.0f ) < 0.5f ||
			gpGlobals->time < g_jphysWorld.nextActiveReportTime )
			return;

		unsigned int trackedBodies = 0;
		unsigned int activeBodies = 0;
		const auto countBody = [&]( const BodyID &bodyID )
		{
			if( bodyID.IsInvalid() || !bodyInterface.IsAdded( bodyID ) )
				return;
			++trackedBodies;
			if( bodyInterface.IsActive( bodyID ) )
				++activeBodies;
		};

		if( !g_worldCollisionBodyID.IsInvalid() )
			countBody( g_worldCollisionBodyID );
		for( size_t i = 0; i < g_brushColliders.size(); ++i )
			countBody( g_brushColliders[i].bodyID );
		for( size_t i = 0; i < g_actorColliders.size(); ++i )
			countBody( g_actorColliders[i].bodyID );
		for( size_t i = 0; i < g_dynamicProps.size(); ++i )
			countBody( g_dynamicProps[i].GetBodyID() );
		unsigned int ragdollBodies = 0;
		for( size_t i = 0; i < g_ragdolls.size(); ++i )
		{
			const NPCPhysicsRagdoll &ragdoll = g_ragdolls[i];
			if( !ragdoll.physicsRagdoll.GetPtr() || !ragdoll.addedToPhysicsSystem )
				continue;
			for( int body = 0; body < ragdoll.bodyCount; ++body )
			{
				const BodyID bodyID = ragdoll.physicsRagdoll->GetBodyID( body );
				if( !bodyID.IsInvalid() && bodyInterface.IsAdded( bodyID ) )
				{
					++ragdollBodies;
					countBody( bodyID );
				}
			}
		}

		ALERT(
			at_console,
			"[Jolt active] active=%u tracked=%u ragdoll-bodies=%u ragdolls=%u props=%u players/actors=%u brush-colliders=%u grabs=%u constraints=%u.\n",
			activeBodies, trackedBodies, ragdollBodies,
			static_cast<unsigned int>( g_ragdolls.size() ),
			static_cast<unsigned int>( g_dynamicProps.size() ),
			static_cast<unsigned int>( g_actorColliders.size() ),
			static_cast<unsigned int>( g_brushColliders.size() ),
			static_cast<unsigned int>( g_playerGrabs.size() ),
			static_cast<unsigned int>(
				g_jphysWorld.environment
					? g_jphysWorld.environment->GetConstraintCount() : 0 )
		);
		g_jphysWorld.nextActiveReportTime = gpGlobals->time + 1.0f;
	}

	static void JPhys_ReportConstraints()
	{
		if( !gpGlobals || !g_jphysWorld.environment ||
			JPhys_GetCvar( "sv_jphys_debug_constraints", 0.0f ) < 0.5f ||
			gpGlobals->time < g_jphysWorld.nextConstraintReportTime )
			return;

		const std::size_t constraintCount =
			g_jphysWorld.environment->GetConstraintCount();
		if( constraintCount == 0 )
		{
			ALERT(
				at_console,
				"[Jolt constraints] No environment constraints are currently registered.\n"
			);
		}
		else
		{
			for( std::size_t i = 0; i < constraintCount; ++i )
			{
				JoltPhysicsBackend::PhysicsConstraint *constraint =
					g_jphysWorld.environment->GetConstraint( i );
				if( !constraint || !constraint->IsAlive() )
					continue;

				JoltPhysicsBackend::PhysicsObject *first =
					constraint->GetFirstObject();
				JoltPhysicsBackend::PhysicsObject *second =
					constraint->GetSecondObject();
				const BodyID firstBody = first ? first->GetBodyID() : BodyID();
				const BodyID secondBody = second ? second->GetBodyID() : BodyID();
				ALERT(
					at_console,
					"[Jolt constraint] index=%u enabled=%s A{entity=%d serial=%d body=%u} B{entity=%d serial=%d body=%u}.\n",
					static_cast<unsigned int>( i ),
					constraint->IsEnabled() ? "yes" : "no",
					first ? first->GetEntityIndex() : 0,
					first ? first->GetEntitySerial() : 0,
					firstBody.IsInvalid() ? 0 : firstBody.GetIndex(),
					second ? second->GetEntityIndex() : 0,
					second ? second->GetEntitySerial() : 0,
					secondBody.IsInvalid() ? 0 : secondBody.GetIndex()
				);
			}
		}
		g_jphysWorld.nextConstraintReportTime = gpGlobals->time + 1.0f;
	}

	static void JPhys_EndFrame( void )
	{
		if( !g_jphysWorld.initialized || !gpGlobals )
			return;

		g_jphysContactDebugEnabled =
			JPhys_GetCvar( "sv_jphys_debug_contacts", 0.0f ) >= 0.5f;

		NPCPhysics_UpdateRetiringCorpses();
		NPCPhysics_RemoveGibbedRagdolls();
		NPCPhysics_EnforceRagdollLimits();
		JPhys_RemoveInvalidDynamicProps();
		if( g_ragdolls.empty() && g_dynamicProps.empty() )
		{
			g_jphysWorld.contactListener.Clear();
			g_projectileSweeps.clear();
			JPhys_DestroyActorColliders();
			JPhys_ReportConstraints();
			return;
		}

		float gravity = JPhys_GetCvar( "sv_gravity", 800.0f );
		if( gravity < 0.0f )
			gravity = 800.0f;
		g_jphysWorld.system->SetGravity( Vec3( 0.0f, 0.0f, -gravity ) );

		JPhys_UpdateBrushColliders();
		JPhys_UpdateActorColliders();

		JPhys_UpdateSolverSettings();

		float frameTime = gpGlobals->frametime;
		if( frameTime < 0.0f )
			frameTime = 0.0f;
		if( frameTime > 0.1f )
			frameTime = 0.1f;

		float timeScale = JPhys_GetCvar( "sv_jphys_timescale", 1.0f );
		if( !std::isfinite( timeScale ) )
			timeScale = 1.0f;
		timeScale = (std::max)( 0.0f, (std::min)( timeScale, 4.0f ) );
		frameTime *= timeScale;

		const int maxSteps = JPhys_GetBoundedCvarInt(
			"sv_jphys_max_substeps", 8.0f, 1, RAGDOLL_MAX_STEPS_PER_FRAME );
		if( timeScale <= 0.0f )
		{
			frameTime = 0.0f;
			g_jphysWorld.fixedAccumulator = 0.0f;
		}

		g_jphysWorld.fixedAccumulator += frameTime;
		const float maxAccumulatedTime = RAGDOLL_FIXED_STEP * maxSteps;
		if( g_jphysWorld.fixedAccumulator > maxAccumulatedTime )
			g_jphysWorld.fixedAccumulator = maxAccumulatedTime;

		const bool reportSpeeds =
			JPhys_GetCvar( "sv_jphys_speeds", 0.0f ) >= 0.5f &&
			gpGlobals->time >= g_jphysWorld.nextSpeedsReportTime;
		double solverMilliseconds = 0.0;
		BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		int steps = 0;
		while( g_jphysWorld.fixedAccumulator >= RAGDOLL_FIXED_STEP &&
			steps < maxSteps )
		{
			if( steps == 0 )
				g_jphysWorld.contactListener.BeginSeparationContactFrame();

			JPhys_UpdatePlayerControllers( bodyInterface, RAGDOLL_FIXED_STEP );
			JPhys_UpdatePlayerGrabs( bodyInterface, RAGDOLL_FIXED_STEP );

			g_jphysWorld.contactListener.BeginGrabContactStep();
			if( g_jphysWorld.environment )
				g_jphysWorld.environment->BeginSimulation();
			const std::chrono::steady_clock::time_point solverStart = reportSpeeds
				? std::chrono::steady_clock::now()
				: std::chrono::steady_clock::time_point();
			g_jphysWorld.system->Update(
				RAGDOLL_FIXED_STEP,
				1,
				g_jphysWorld.tempAllocator,
				g_jphysWorld.jobs
			);
			if( reportSpeeds )
				solverMilliseconds += std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - solverStart ).count();
			if( g_jphysWorld.environment )
				g_jphysWorld.environment->EndSimulation();
			g_jphysWorld.contactListener.PublishGrabContactStep();

			JPhys_ProcessPlayerControllerContacts( bodyInterface );
			g_jphysWorld.fixedAccumulator -= RAGDOLL_FIXED_STEP;
			++steps;
		}

		if( reportSpeeds )
		{
			const double averageStepMilliseconds = steps > 0
				? solverMilliseconds / static_cast<double>( steps ) : 0.0;
			ALERT(
				at_console,
				"[Jolt speeds] steps=%d/%d fixed-dt=%.5f scale=%.2f accumulator=%.5f solver-total=%.3fms solver-average=%.3fms ragdolls=%u props=%u.\n",
				steps, maxSteps, RAGDOLL_FIXED_STEP, timeScale,
				g_jphysWorld.fixedAccumulator, solverMilliseconds,
				averageStepMilliseconds,
				static_cast<unsigned int>( g_ragdolls.size() ),
				static_cast<unsigned int>( g_dynamicProps.size() )
			);
			g_jphysWorld.nextSpeedsReportTime = gpGlobals->time + 1.0f;
		}

		JPhys_ProcessMovableImpacts();
		NPCPhysics_ProcessProjectileSweeps();
		JPhys_ProcessContactDiagnostics();
		NPCPhysics_ProcessCollisionDamage();
		NPCPhysics_RemoveGibbedRagdolls();
		JPhys_RemoveInvalidDynamicProps();
		JPhys_UpdateDynamicProps();
		if( steps > 0 )
			JPhys_SynchronizePlayerControllers( bodyInterface );
		JPhys_ReportActiveBodies( bodyInterface );
		JPhys_ReportConstraints();

		for( size_t r = 0; r < g_ragdolls.size(); ++r )
		{
			NPCPhysicsRagdoll &ragdoll = g_ragdolls[r];

			// One-shot blast telemetry: compare the selected body and the actual
			// ragdoll root after 100 ms of Jolt simulation.
			if( ragdoll.blastDebugPending &&
				gpGlobals->time - ragdoll.blastDebugTime >= 0.10f &&
				ragdoll.blastDebugBodyID.IsInvalid() == false )
			{
				const RVec3 bodyPosition = bodyInterface.GetPosition( ragdoll.blastDebugBodyID );
				const Vec3 bodyDelta(
					float( bodyPosition.GetX() ) - ragdoll.blastDebugBodyStartPosition.GetX(),
					float( bodyPosition.GetY() ) - ragdoll.blastDebugBodyStartPosition.GetY(),
					float( bodyPosition.GetZ() ) - ragdoll.blastDebugBodyStartPosition.GetZ() );
				const Vec3 bodyVelocity = bodyInterface.GetLinearVelocity( ragdoll.blastDebugBodyID );
				const Vec3 bodyAngular = bodyInterface.GetAngularVelocity( ragdoll.blastDebugBodyID );
				Vec3 rootDelta( 0.0f, 0.0f, 0.0f );
				Vec3 rootVelocity( 0.0f, 0.0f, 0.0f );
				if( ragdoll.rootElement >= 0 && ragdoll.rootElement < ragdoll.bodyCount )
				{
					const BodyID rootBody = ragdoll.physicsRagdoll->GetBodyID( ragdoll.rootElement );
					const RVec3 rootPosition = bodyInterface.GetPosition( rootBody );
					rootDelta = Vec3(
						float( rootPosition.GetX() ) - ragdoll.blastDebugRootStartPosition.GetX(),
						float( rootPosition.GetY() ) - ragdoll.blastDebugRootStartPosition.GetY(),
						float( rootPosition.GetZ() ) - ragdoll.blastDebugRootStartPosition.GetZ() );
					rootVelocity = bodyInterface.GetLinearVelocity( rootBody );
				}
				ALERT(
					at_console,
					"[Jolt blast] Post-step: ent=%d id=%d body=%d dt=%.2f body-delta=(%.1f %.1f %.1f) body-v=(%.1f %.1f %.1f) body-w=(%.1f %.1f %.1f) root-delta=(%.1f %.1f %.1f) root-v=(%.1f %.1f %.1f).\n",
					ENTINDEX( ragdoll.entity ), ragdoll.networkID, ragdoll.blastDebugBodyIndex,
					gpGlobals->time - ragdoll.blastDebugTime,
					bodyDelta.GetX(), bodyDelta.GetY(), bodyDelta.GetZ(),
					bodyVelocity.GetX(), bodyVelocity.GetY(), bodyVelocity.GetZ(),
					bodyAngular.GetX(), bodyAngular.GetY(), bodyAngular.GetZ(),
					rootDelta.GetX(), rootDelta.GetY(), rootDelta.GetZ(),
					rootVelocity.GetX(), rootVelocity.GetY(), rootVelocity.GetZ()
				);
				ragdoll.blastDebugPending = false;
			}

			// Move the carrier edict with the simulated root element. Besides
			// keeping the corpse's network origin useful, this keeps renderer
			// culling and the entity's PVS bounds near a ragdoll that has fallen.
			if( ragdoll.rootElement >= 0 &&
				ragdoll.rootElement < ragdoll.bodyCount &&
				g_engfuncs.pfnSetOrigin )
			{
				const Vec3 rootBoneOrigin = NPCPhysics_GetRootBoneOrigin( ragdoll, bodyInterface );

				const float entityOrigin[3] = {
					rootBoneOrigin.GetX() + ragdoll.entityOriginOffset[0],
					rootBoneOrigin.GetY() + ragdoll.entityOriginOffset[1],
					rootBoneOrigin.GetZ() + ragdoll.entityOriginOffset[2]
				};
				g_engfuncs.pfnSetOrigin( ragdoll.entity, entityOrigin );
			}

			NPCPhysics_UpdateRagdollSeparation( ragdoll, bodyInterface );
			NPCPhysics_UpdateRagdollAnimatedFriction( ragdoll, bodyInterface );
			if( JPhys_GetCvar( "sv_jphys_sleep", 1.0f ) >= 0.5f )
				NPCPhysics_UpdateRagdollSleep( ragdoll, bodyInterface );

			if( gpGlobals->time >= ragdoll.nextPoseTime )
			{
				// A settled corpse needs only an occasional full-pose heartbeat.
				// Keep the original 20 Hz stream while any articulated body moves.
				bool isActive = false;
				for( int body = 0; body < ragdoll.bodyCount; ++body )
				{
					if( bodyInterface.IsActive( ragdoll.physicsRagdoll->GetBodyID( body ) ) )
					{
						isActive = true;
						break;
					}
				}

				NPCPhysics_SendRagdollPose( ragdoll, bodyInterface );
				ragdoll.nextPoseTime = gpGlobals->time + ( isActive
					? RAGDOLL_ACTIVE_POSE_INTERVAL
					: RAGDOLL_SLEEPING_POSE_INTERVAL );
			}
		}
	}
}

void NPCPhysics_SaveRagdollState( edict_t *ent )
{
	NPCPhysics_SaveRagdollStateInternal( ent );
}

int NPCPhysics_IsRagdollEntity( edict_t *ent )
{
	if( !ent || ent->free )
		return FALSE;

	for( size_t i = 0; i < g_ragdolls.size(); ++i )
	{
		const NPCPhysicsRagdoll &ragdoll = g_ragdolls[i];
		if( ragdoll.entity == ent && ragdoll.serialNumber == ent->serialnumber &&
			ragdoll.physicsRagdoll.GetPtr() && ragdoll.addedToPhysicsSystem )
			return TRUE;
	}

	return FALSE;
}

int NPCPhysics_ApplyBlastImpulse(
	edict_t *targetEntity,
	const float *origin,
	const float *targetPoint,
	float radius,
	float blastDamage )
{
	const float blastScale = JPhys_GetCvar( "sv_jphys_blast_scale", 1.0f );
	if( !JPhysGameplayEnabled() || !g_jphysWorld.initialized || g_ragdolls.empty() ||
		!targetEntity || targetEntity->free || !origin || !targetPoint ||
		!std::isfinite( radius ) || radius <= 0.001f ||
		!std::isfinite( blastDamage ) || blastDamage <= 0.0f ||
		!std::isfinite( blastScale ) || blastScale <= 0.0f ||
		!std::isfinite( origin[0] ) || !std::isfinite( origin[1] ) ||
		!std::isfinite( origin[2] ) ||
		!std::isfinite( targetPoint[0] ) || !std::isfinite( targetPoint[1] ) ||
		!std::isfinite( targetPoint[2] ) )
		return 0;

	NPCPhysicsRagdoll *targetRagdoll = NULL;
	for( size_t i = 0; i < g_ragdolls.size(); ++i )
	{
		NPCPhysicsRagdoll &ragdoll = g_ragdolls[i];
		if( ragdoll.entity == targetEntity &&
			ragdoll.serialNumber == targetEntity->serialnumber &&
			ragdoll.addedToPhysicsSystem && ragdoll.physicsRagdoll.GetPtr() )
		{
			targetRagdoll = &ragdoll;
			break;
		}
	}

	if( !targetRagdoll || targetRagdoll->bodyCount <= 0 ||
		targetRagdoll->bodyMasses.size() != static_cast<size_t>( targetRagdoll->bodyCount ) ||
		targetRagdoll->rootElement < 0 ||
		targetRagdoll->rootElement >= targetRagdoll->bodyCount )
		return 0;

	BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
	const BodyID rootBody = targetRagdoll->physicsRagdoll->GetBodyID( targetRagdoll->rootElement );
	if( rootBody.IsInvalid() )
		return 0;

	float totalRagdollMass = 0.0f;
	for( size_t i = 0; i < targetRagdoll->bodyMasses.size(); ++i )
	{
		const float mass = targetRagdoll->bodyMasses[i];
		if( std::isfinite( mass ) && mass > 0.0f )
			totalRagdollMass += mass;
	}

	// A ragdoll is a constrained group of independent bodies. Sending the
	// entire character impulse into the small pelvis body saturates its linear
	// velocity limit and creates a large off-center torque that the joints
	// and floor contacts immediately fight. Apply most of the same total
	// momentum across all body masses (a shared character-level delta-v), then
	// apply a smaller share to the body nearest BodyTarget for a localized
	// rotational response.
	Vec3 blastDirection(
		targetPoint[0] - origin[0],
		targetPoint[1] - origin[1],
		targetPoint[2] - origin[2] );
	const float directionLength = blastDirection.Length();
	if( !std::isfinite( directionLength ) || directionLength <= 0.001f )
		blastDirection = Vec3( 0.0f, 0.0f, 1.0f );
	else
		blastDirection /= directionLength;

	// Source's explosive force uses a 75 kg reference character at
	// 4 units/sec per damage point, capped at a 400 units/sec reference speed.
	const float baseImpulse = (std::min)( blastDamage * 300.0f, 30000.0f );
	const float randomScale = RANDOM_FLOAT( 0.85f, 1.15f );
	const float safeBlastScale = (std::min)( blastScale, 4.0f );
	const float impactForceScale = JPhys_GetRagdollImpactScale();
	const float scaledImpulse =
		baseImpulse * randomScale * safeBlastScale * impactForceScale;
	if( !std::isfinite( scaledImpulse ) || scaledImpulse <= 0.0f )
		return 0;

	const Vec3 impulse = blastDirection * scaledImpulse;
	const Vec3 distributedImpulse = impulse * 0.85f;
	const Vec3 sharedVelocityDelta = distributedImpulse / totalRagdollMass;

	// BodyTarget is normally around the torso. Find the physical part closest
	// to that point instead of always striking the pelvis.
	int impactBodyIndex = targetRagdoll->rootElement;
	float closestDistanceSquared = FLT_MAX;
	for( int body = 0; body < targetRagdoll->bodyCount; ++body )
	{
		const BodyID bodyID = targetRagdoll->physicsRagdoll->GetBodyID( body );
		if( bodyID.IsInvalid() )
			continue;

		const RVec3 position = bodyInterface.GetPosition( bodyID );
		const Vec3 offset(
			targetPoint[0] - float( position.GetX() ),
			targetPoint[1] - float( position.GetY() ),
			targetPoint[2] - float( position.GetZ() ) );
		const float distanceSquared = offset.LengthSq();
		if( std::isfinite( distanceSquared ) && distanceSquared < closestDistanceSquared )
		{
			closestDistanceSquared = distanceSquared;
			impactBodyIndex = body;
		}
	}

	const BodyID impactBody = targetRagdoll->physicsRagdoll->GetBodyID( impactBodyIndex );
	const float impactBodyMass = targetRagdoll->bodyMasses[impactBodyIndex];
	if( impactBody.IsInvalid() || !std::isfinite( impactBodyMass ) || impactBodyMass <= 0.0f )
		return 0;

	const Vec3 velocityBefore = bodyInterface.GetLinearVelocity( impactBody );
	const Vec3 angularBefore = bodyInterface.GetAngularVelocity( impactBody );

	for( int body = 0; body < targetRagdoll->bodyCount; ++body )
	{
		const float mass = targetRagdoll->bodyMasses[body];
		const BodyID bodyID = targetRagdoll->physicsRagdoll->GetBodyID( body );
		if( bodyID.IsInvalid() || !std::isfinite( mass ) || mass <= 0.0f )
			continue;

		const RVec3 position = bodyInterface.GetPosition( bodyID );
		const Vec3 bodyImpulse = sharedVelocityDelta * mass;
		bodyInterface.ActivateBody( bodyID );
		bodyInterface.AddImpulse( bodyID, bodyImpulse, position );
	}

	// Keep 15% of the total impulse localized at BodyTarget. Clamping the
	// lever arm prevents a distant explosion origin from spinning the pelvis
	// at its angular-velocity ceiling.
	const RVec3 impactPosition = bodyInterface.GetPosition( impactBody );
	Vec3 leverArm(
		targetPoint[0] - float( impactPosition.GetX() ),
		targetPoint[1] - float( impactPosition.GetY() ),
		targetPoint[2] - float( impactPosition.GetZ() ) );
	const float leverLength = leverArm.Length();
	if( leverLength > 16.0f )
		leverArm *= 16.0f / leverLength;
	const RVec3 applicationPoint(
		float( impactPosition.GetX() ) + leverArm.GetX(),
		float( impactPosition.GetY() ) + leverArm.GetY(),
		float( impactPosition.GetZ() ) + leverArm.GetZ() );

	const Vec3 localizedImpulse = impulse * 0.15f;
	bodyInterface.ActivateBody( impactBody );
	bodyInterface.AddImpulse( impactBody, localizedImpulse, applicationPoint );

	const Vec3 velocityAfter = bodyInterface.GetLinearVelocity( impactBody );
	const Vec3 angularAfter = bodyInterface.GetAngularVelocity( impactBody );
	const RVec3 bodyPosition = bodyInterface.GetPosition( impactBody );
	const RVec3 rootPosition = bodyInterface.GetPosition( rootBody );
	targetRagdoll->blastDebugBodyID = impactBody;
	targetRagdoll->blastDebugBodyIndex = impactBodyIndex;
	targetRagdoll->blastDebugBodyStartPosition = Vec3(
		float( bodyPosition.GetX() ), float( bodyPosition.GetY() ), float( bodyPosition.GetZ() ) );
	targetRagdoll->blastDebugRootStartPosition = Vec3(
		float( rootPosition.GetX() ), float( rootPosition.GetY() ), float( rootPosition.GetZ() ) );
	targetRagdoll->blastDebugTime = gpGlobals ? gpGlobals->time : 0.0f;
	targetRagdoll->blastDebugPending = true;

	if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
		ALERT(
			at_console,
			"[Jolt blast] Immediate velocity: ent=%d body=%d impulse=(%.1f %.1f %.1f) v-before=(%.1f %.1f %.1f) v-after=(%.1f %.1f %.1f) w-before=(%.1f %.1f %.1f) w-after=(%.1f %.1f %.1f).\n",
			ENTINDEX( targetEntity ), impactBodyIndex,
			impulse.GetX(), impulse.GetY(), impulse.GetZ(),
			velocityBefore.GetX(), velocityBefore.GetY(), velocityBefore.GetZ(),
			velocityAfter.GetX(), velocityAfter.GetY(), velocityAfter.GetZ(),
			angularBefore.GetX(), angularBefore.GetY(), angularBefore.GetZ(),
			angularAfter.GetX(), angularAfter.GetY(), angularAfter.GetZ()
		);

	if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
		ALERT(
			at_console,
			"[Jolt blast] Distributed character impulse: ent=%d id=%d body=%d mass=%.1f total-mass=%.1f damage=%.1f radius=%.1f impulse=%.1f random=%.2f blast-scale=%.2f impact-scale=%.2f origin=(%.1f %.1f %.1f) target=(%.1f %.1f %.1f) dir=(%.2f %.2f %.2f).\n",
			ENTINDEX( targetEntity ), targetRagdoll->networkID,
			impactBodyIndex, impactBodyMass, totalRagdollMass,
			blastDamage, radius, scaledImpulse, randomScale, blastScale,
			impactForceScale, origin[0], origin[1], origin[2],
			targetPoint[0], targetPoint[1], targetPoint[2],
			blastDirection.GetX(), blastDirection.GetY(), blastDirection.GetZ()
		);

	if( gpGlobals && targetRagdoll->nextPoseTime > gpGlobals->time )
		targetRagdoll->nextPoseTime = gpGlobals->time;

	return 1;
}

static int NPCPhysics_TraceRagdollImpactInternal(
	const float *start,
	const float *end,
	float maxFraction,
	float impulseMagnitude,
	float *hitFraction,
	float *hitPosition,
	edict_t **hitEntity,
	bool applyImpulse,
	bool sendImpactMark,
	edict_t *requiredTarget,
	edict_t *ignoredActorEntity )
{
	if( !JPhysGameplayEnabled() || !g_jphysWorld.initialized || g_ragdolls.empty() ||
		!start || !end || !hitFraction || !hitPosition || !hitEntity ||
		!std::isfinite( maxFraction ) || !std::isfinite( impulseMagnitude ) ||
		impulseMagnitude < 0.0f )
		return FALSE;

	maxFraction = (std::max)( 0.0f, (std::min)( maxFraction, 1.0f ) );
	const JPH::Vec3 rayDirection(
		end[0] - start[0],
		end[1] - start[1],
		end[2] - start[2] );
	const float rayLength = rayDirection.Length();
	if( !std::isfinite( rayLength ) || rayLength <= 0.001f )
		return FALSE;

	const JPH::RRayCast ray(
		JPH::RVec3( start[0], start[1], start[2] ),
		rayDirection );
	JPH::RayCastResult hit;
	hit.mFraction = maxFraction;

	// GoldSrc's trace already ignores the shooter. Mirror that exclusion in
	// the auxiliary Jolt query so the ray cannot immediately hit its own hull.
	JPH::BodyID ignoredActorBodyID;
	if( ignoredActorEntity && !ignoredActorEntity->free )
	{
		const int colliderIndex =
			JPhys_FindActorCollider( ENTINDEX( ignoredActorEntity ) );
		if( colliderIndex >= 0 )
		{
			const NPCPhysicsActorCollider &collider =
				g_actorColliders[colliderIndex];
			if( collider.serialNumber == ignoredActorEntity->serialnumber &&
				!collider.bodyID.IsInvalid() )
				ignoredActorBodyID = collider.bodyID;
		}
	}
	const JPH::IgnoreSingleBodyFilter bodyFilter( ignoredActorBodyID );
	if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
		ALERT(
			at_console,
			"[Jolt projectile] Physics trace: start=(%.1f %.1f %.1f) end=(%.1f %.1f %.1f) base-fraction=%.3f jolt-length=%.1f.\n",
			start[0], start[1], start[2], end[0], end[1], end[2],
			maxFraction, rayLength
		);

	if( !g_jphysWorld.system->GetNarrowPhaseQuery().CastRay(
			ray, hit, JPH::BroadPhaseLayerFilter(),
			JPH::ObjectLayerFilter(), bodyFilter ) )
	{
		if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
			ALERT( at_console, "[Jolt projectile] Jolt ray did not hit any physics body.\n" );
		return FALSE;
	}

	// The Jolt world and brush colliders participate in the ray test too.
	// Only accept a body that belongs to one of our articulated NPC ragdolls.
	edict_t *targetEntity = NULL;
	NPCPhysicsRagdoll *targetRagdoll = NULL;
	int targetBodyIndex = -1;
	bool foundRagdollBody = false;
	for( size_t ragdollIndex = 0; ragdollIndex < g_ragdolls.size(); ++ragdollIndex )
	{
		NPCPhysicsRagdoll &ragdoll = g_ragdolls[ragdollIndex];
		if( !ragdoll.entity || ragdoll.entity->free ||
			ragdoll.entity->serialnumber != ragdoll.serialNumber ||
			!ragdoll.addedToPhysicsSystem || !ragdoll.physicsRagdoll.GetPtr() )
			continue;

		for( int body = 0; body < ragdoll.bodyCount; ++body )
		{
			if( ragdoll.physicsRagdoll->GetBodyID( body ) == hit.mBodyID )
			{
				targetEntity = ragdoll.entity;
				targetRagdoll = &ragdoll;
				targetBodyIndex = body;
				foundRagdollBody = true;
				break;
			}
		}
		if( foundRagdollBody )
			break;
	}

	if( !foundRagdollBody || !targetEntity ||
		( requiredTarget && targetEntity != requiredTarget ) )
	{
		if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
			ALERT(
				at_console,
				"[Jolt projectile] Jolt ray hit a non-ragdoll body (fraction %.4f).\n",
				hit.mFraction
			);
		return FALSE;
	}

	const JPH::RVec3 impactPoint = ray.GetPointOnRay( hit.mFraction );
	if( applyImpulse && impulseMagnitude > 0.0f )
	{
		const double scaledImpactMagnitudeDouble =
			static_cast<double>( impulseMagnitude ) *
			static_cast<double>( JPhys_GetRagdollImpactScale() );
		const float scaledImpactMagnitude = static_cast<float>(
			(std::min)(
				scaledImpactMagnitudeDouble,
				static_cast<double>( RAGDOLL_WEAPON_IMPULSE_LIMIT ) ) );
		JPH::Vec3 impulse =
			( rayDirection / rayLength ) * scaledImpactMagnitude;
		impulse = JPhys_ClampVector( impulse, RAGDOLL_WEAPON_IMPULSE_LIMIT );
		JPH::BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
		// Source's client ragdoll applies a localized force to the struck physics
		// object. Explicit activation guarantees that a sleeping Jolt limb wakes.
		bodyInterface.ActivateBody( hit.mBodyID );
		bodyInterface.AddImpulse( hit.mBodyID, impulse, impactPoint );
	}

	// A sleeping corpse normally sends only a 5 Hz heartbeat. A weapon strike
	// should be visible on the next end-frame snapshot, not after that interval.
	if( gpGlobals && targetRagdoll->nextPoseTime > gpGlobals->time )
		targetRagdoll->nextPoseTime = gpGlobals->time;

	// Send a world-space impact mark. The client projects it onto the
	// articulated studio mesh, then attaches the result to its skinned triangles.
	if( sendImpactMark && g_msgRagdollImpact > 0 && targetBodyIndex >= 0 &&
		targetBodyIndex < targetRagdoll->bodyCount )
	{
		CBaseEntity *hitObject = CBaseEntity::Instance( targetEntity );
		const int bloodColor = hitObject ? hitObject->BloodColor() : DONT_BLEED;
		if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
			ALERT(
				at_console,
				"[Jolt projectile] Hit ragdoll ent=%d id=%d body=%d fraction=%.4f blood=%d msg=%d.\n",
				ENTINDEX( targetEntity ), targetRagdoll->networkID,
				targetBodyIndex, hit.mFraction, bloodColor, g_msgRagdollImpact
			);

		if( UTIL_ShouldShowBlood( bloodColor ) )
		{
			const RagdollBone &bone = targetRagdoll->bones[targetBodyIndex];
			if( bone.studioBoneIndex >= 0 &&
				bone.studioBoneIndex < targetRagdoll->studioBoneCount )
			{
				// Mirror Source's AddStudioDecal input: preserve the shot ray and
				// Jolt contact so the client can intersect the actual skinned mesh.
				const float markRadius = (std::max)(
					3.0f, (std::min)( 6.0f, 3.0f + impulseMagnitude * 0.00045f ) );
				const int encodedRadius = static_cast<int>( markRadius * 4.0f + 0.5f );
				const int markColor = bloodColor == BLOOD_COLOR_GREEN ? 1 :
					( bloodColor == BLOOD_COLOR_YELLOW ? 2 : 0 );
				const float markOrigin[3] = {
					float( impactPoint.GetX() ),
					float( impactPoint.GetY() ),
					float( impactPoint.GetZ() )
				};

				MESSAGE_BEGIN( MSG_PVS, g_msgRagdollImpact, markOrigin );
					WRITE_SHORT( ENTINDEX( targetEntity ) );
					WRITE_SHORT( targetRagdoll->networkID );
					WRITE_BYTE( bone.studioBoneIndex );
					WRITE_COORD( start[0] );
					WRITE_COORD( start[1] );
					WRITE_COORD( start[2] );
					WRITE_COORD( impactPoint.GetX() );
					WRITE_COORD( impactPoint.GetY() );
					WRITE_COORD( impactPoint.GetZ() );
					WRITE_BYTE( (std::max)( 1, (std::min)( 255, encodedRadius ) ) );
					WRITE_BYTE( markColor );
				MESSAGE_END();

				if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
					ALERT(
						at_console,
						"[Jolt projectile] Sent RagdollImpact: ent=%d id=%d studio-bone=%d radius=%.2f color=%d.\n",
						ENTINDEX( targetEntity ), targetRagdoll->networkID,
						bone.studioBoneIndex, markRadius, markColor
					);
			}
			else if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
				ALERT( at_console, "[Jolt decals] Hit body has invalid studio bone %d.\n", bone.studioBoneIndex );
		}
		else if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
			ALERT( at_console, "[Jolt decals] Blood mark suppressed by blood color or violence cvar.\n" );
	}
	else if( sendImpactMark && JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
		ALERT( at_console, "[Jolt projectile] Impact usermessage is not registered or body index is invalid.\n" );

	*hitFraction = hit.mFraction;
	hitPosition[0] = float( impactPoint.GetX() );
	hitPosition[1] = float( impactPoint.GetY() );
	hitPosition[2] = float( impactPoint.GetZ() );
	*hitEntity = targetEntity;
	return TRUE;
}


int NPCPhysics_TraceAndApplyImpact(
	const float *start,
	const float *end,
	float maxFraction,
	float impulseMagnitude,
	float *hitFraction,
	float *hitPosition,
	edict_t **hitEntity,
	edict_t *ignoredEntity )
{
	return NPCPhysics_TraceRagdollImpactInternal(
		start, end, maxFraction, impulseMagnitude,
		hitFraction, hitPosition, hitEntity, true, true, NULL,
		ignoredEntity );
}

int NPCPhysics_TraceRagdollImpact(
	const float *start,
	const float *end,
	float maxFraction,
	float *hitFraction,
	float *hitPosition,
	edict_t **hitEntity,
	edict_t *ignoredEntity )
{
	return NPCPhysics_TraceRagdollImpactInternal(
		start, end, maxFraction, 0.0f,
		hitFraction, hitPosition, hitEntity, false, false, NULL,
		ignoredEntity );
}

int NPCPhysics_SendRagdollImpactMark(
	edict_t *targetEntity,
	const float *start,
	const float *end,
	float maxFraction )
{
	if( !targetEntity || targetEntity->free )
		return FALSE;

	float hitFraction = maxFraction;
	float hitPosition[3] = { 0.0f, 0.0f, 0.0f };
	edict_t *hitEntity = NULL;
	return NPCPhysics_TraceRagdollImpactInternal(
		start, end, maxFraction, 0.0f,
		&hitFraction, hitPosition, &hitEntity,
		false, true, targetEntity, NULL );
}

int NPCPhysics_TraceTargetAndApplyImpact(
	edict_t *targetEntity,
	const float *start,
	const float *end,
	float maxFraction,
	float impulseMagnitude )
{
	if( !targetEntity || targetEntity->free ||
		!std::isfinite( impulseMagnitude ) || impulseMagnitude <= 0.0f )
		return FALSE;

	float hitFraction = maxFraction;
	float hitPosition[3] = { 0.0f, 0.0f, 0.0f };
	edict_t *hitEntity = NULL;
	return NPCPhysics_TraceRagdollImpactInternal(
		start, end, maxFraction, impulseMagnitude,
		&hitFraction, hitPosition, &hitEntity,
		true, true, targetEntity, NULL );
}

int NPCPhysics_ApplyImpactImpulseToRagdoll(
	edict_t *targetEntity,
	const float *impactPosition,
	const float *direction,
	float impulseMagnitude,
	const char *impactName )
{
	if( !JPhysGameplayEnabled() || !g_jphysWorld.initialized || !targetEntity ||
		targetEntity->free || !impactPosition || !direction ||
		!std::isfinite( impulseMagnitude ) || impulseMagnitude <= 0.0f )
		return FALSE;

	NPCPhysicsRagdoll *targetRagdoll = NULL;
	for( size_t i = 0; i < g_ragdolls.size(); ++i )
	{
		NPCPhysicsRagdoll &ragdoll = g_ragdolls[i];
		if( ragdoll.entity == targetEntity &&
			ragdoll.serialNumber == targetEntity->serialnumber &&
			ragdoll.addedToPhysicsSystem &&
			ragdoll.physicsRagdoll.GetPtr() )
		{
			targetRagdoll = &ragdoll;
			break;
		}
	}
	if( !targetRagdoll || targetRagdoll->bodyCount <= 0 )
		return FALSE;

	Vec3 impulseDirection( direction[0], direction[1], direction[2] );
	if( !std::isfinite( impulseDirection.GetX() ) ||
		!std::isfinite( impulseDirection.GetY() ) ||
		!std::isfinite( impulseDirection.GetZ() ) )
		return FALSE;
	const float directionLength = impulseDirection.Length();
	if( !std::isfinite( directionLength ) || directionLength <= 0.001f )
		return FALSE;
	impulseDirection = impulseDirection * ( 1.0f / directionLength );

	const double scaledImpactMagnitudeDouble =
		static_cast<double>( impulseMagnitude ) *
		static_cast<double>( JPhys_GetRagdollImpactScale() );
	const float scaledImpactMagnitude = static_cast<float>(
		(std::min)(
			scaledImpactMagnitudeDouble,
			static_cast<double>( RAGDOLL_WEAPON_IMPULSE_LIMIT ) ) );
	Vec3 impulse = impulseDirection * scaledImpactMagnitude;
	impulse = JPhys_ClampVector( impulse, RAGDOLL_WEAPON_IMPULSE_LIMIT );
	if( impulse.Length() <= 1.0e-3f )
		return FALSE;

	BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
	int impactBodyIndex = -1;
	float closestDistanceSquared = FLT_MAX;
	RVec3 closestBodyPosition( 0.0, 0.0, 0.0 );
	for( int body = 0; body < targetRagdoll->bodyCount; ++body )
	{
		const BodyID bodyID = targetRagdoll->physicsRagdoll->GetBodyID( body );
		const RVec3 bodyPosition = bodyInterface.GetPosition( bodyID );
		const float dx = float( bodyPosition.GetX() ) - impactPosition[0];
		const float dy = float( bodyPosition.GetY() ) - impactPosition[1];
		const float dz = float( bodyPosition.GetZ() ) - impactPosition[2];
		const float distanceSquared = dx * dx + dy * dy + dz * dz;
		if( distanceSquared < closestDistanceSquared )
		{
			closestDistanceSquared = distanceSquared;
			impactBodyIndex = body;
			closestBodyPosition = bodyPosition;
		}
	}
	if( impactBodyIndex < 0 )
		return FALSE;

	const BodyID impactBody = targetRagdoll->physicsRagdoll->GetBodyID( impactBodyIndex );
	Vec3 leverArm(
		impactPosition[0] - float( closestBodyPosition.GetX() ),
		impactPosition[1] - float( closestBodyPosition.GetY() ),
		impactPosition[2] - float( closestBodyPosition.GetZ() ) );
	const float leverLength = leverArm.Length();
	if( leverLength > 16.0f )
		leverArm *= 16.0f / leverLength;

	const RVec3 applicationPoint(
		float( closestBodyPosition.GetX() ) + leverArm.GetX(),
		float( closestBodyPosition.GetY() ) + leverArm.GetY(),
		float( closestBodyPosition.GetZ() ) + leverArm.GetZ() );

	bodyInterface.ActivateBody( impactBody );
	bodyInterface.AddImpulse( impactBody, impulse, applicationPoint );

	if( gpGlobals && targetRagdoll->nextPoseTime > gpGlobals->time )
		targetRagdoll->nextPoseTime = gpGlobals->time;

	if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
	{
		const float bodyMass = impactBodyIndex < static_cast<int>( targetRagdoll->bodyMasses.size() )
			? targetRagdoll->bodyMasses[impactBodyIndex] : 0.0f;
		ALERT(
			at_console,
			"[Jolt ragdoll %s] Applied deferred lethal-hit impulse: entity=%d id=%d body=%d mass=%.2f impulse=(%.1f %.1f %.1f) point=(%.1f %.1f %.1f) dir=(%.2f %.2f %.2f).\n",
			( impactName && impactName[0] ) ? impactName : "weapon",
			ENTINDEX( targetEntity ), targetRagdoll->networkID,
			impactBodyIndex, bodyMass,
			impulse.GetX(), impulse.GetY(), impulse.GetZ(),
			impactPosition[0], impactPosition[1], impactPosition[2],
			impulseDirection.GetX(), impulseDirection.GetY(), impulseDirection.GetZ()
		);
	}

	return TRUE;
}

int NPCPhysics_ApplyBulletImpulseToRagdoll(
	edict_t *targetEntity,
	const float *impactPosition,
	const float *direction,
	float impulseMagnitude )
{
	return NPCPhysics_ApplyImpactImpulseToRagdoll(
		targetEntity, impactPosition, direction, impulseMagnitude, "bullet" );
}

int NPCPhysics_HasRagdollDefinition( edict_t *ent )
{
	if( !JPhysGameplayEnabled() || !NPCPhysics_IsEligibleMonster( ent ) )
		return FALSE;

	return NPCPhysics_GetRagdollDefinition( ent, false ) ? TRUE : FALSE;
}

int NPCPhysics_RestorePersistentRagdoll( edict_t *ent )
{
	if( !ent || ent->free )
		return FALSE;

	// Never reconstruct a corpse whose GoldSrc carrier has already been
	// hidden by a gib or removal path.
	if( ent->v.effects & EF_NODRAW )
	{
		NPCPhysics_ClearPersistentRagdollState( ent, ent->serialnumber );
		return FALSE;
	}

	if( !JPhysGameplayEnabled() || !NPCPhysics_IsEligibleMonster( ent ) ||
		NPCPhysics_IsRagdollEntity( ent ) )
		return FALSE;

	CBaseMonster *monster = static_cast<CBaseMonster *>( CBaseEntity::Instance( ent ) );
	if( !monster )
		return FALSE;

	const bool hasAnyPersistentRagdollData =
		monster->m_iNpcRagdollPersistVersion != 0 ||
		monster->m_iNpcRagdollPersistBoneCount != 0 ||
		monster->m_iNpcRagdollPersistBodyCount != 0;
	if( monster->m_iNpcRagdollPersistVersion != NPC_RAGDOLL_PERSIST_VERSION ||
		monster->m_iNpcRagdollPersistBoneCount <= 0 ||
		monster->m_iNpcRagdollPersistBoneCount > NPC_RAGDOLL_PERSIST_MAX_STUDIO_BONES ||
		monster->m_iNpcRagdollPersistBodyCount <= 0 ||
		monster->m_iNpcRagdollPersistBodyCount > NPC_RAGDOLL_PERSIST_MAX_BODIES )
	{
		if( hasAnyPersistentRagdollData &&
			JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
			ALERT( at_console,
				"[Jolt physics] Entity %d has incomplete ragdoll snapshot data (version=%d bones=%d bodies=%d).\n",
				ENTINDEX( ent ), monster->m_iNpcRagdollPersistVersion,
				monster->m_iNpcRagdollPersistBoneCount, monster->m_iNpcRagdollPersistBodyCount );
		return FALSE;
	}

	if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
		ALERT( at_console,
			"[Jolt physics] Found transferred ragdoll state: entity=%d bones=%d bodies=%d.\n",
			ENTINDEX( ent ), monster->m_iNpcRagdollPersistBoneCount,
			monster->m_iNpcRagdollPersistBodyCount );

	if( !NPCPhysics_CreateRagdoll( ent, true ) )
	{
		ALERT( at_console,
			"[Jolt physics] Could not restore transferred ragdoll for entity %d; keeping saved pose data for retry.\n",
			ENTINDEX( ent ) );
		return FALSE;
	}

	NPCPhysics_ClearPersistentRagdollState( ent, ent->serialnumber );
	return TRUE;
}

int NPCPhysics_TryCreateRagdoll( edict_t *ent )
{
	if( !JPhysGameplayEnabled() || !NPCPhysics_IsEligibleMonster( ent ) )
		return FALSE;

	if( !NPCPhysics_CreateRagdoll( ent, false ) )
	{
		ALERT( at_console, "[Jolt physics] Jolt ragdoll creation failed; using GoldSrc death animation.\n" );
		return FALSE;
	}

	return TRUE;
}

int JPhys_ApplyImpulseToDynamicProp(
	edict_t *targetEntity,
	const float *impactPosition,
	const float *impulse )
{
	if( !g_jphysWorld.initialized || !g_jphysWorld.system ||
		!targetEntity || targetEntity->free ||
		!impactPosition || !impulse )
		return FALSE;

	const int propIndex = JPhys_FindDynamicProp( targetEntity );
	if( propIndex < 0 )
		return FALSE;

	NPCPhysicsDynamicProp &prop = g_dynamicProps[propIndex];
	if( !prop.IsMotionEnabled() || prop.GetBodyID().IsInvalid() )
		return FALSE;

	Vec3 impulseVector( impulse[0], impulse[1], impulse[2] );
	if( !std::isfinite( impulseVector.GetX() ) ||
		!std::isfinite( impulseVector.GetY() ) ||
		!std::isfinite( impulseVector.GetZ() ) )
		return FALSE;

	const float pushScale = JPhys_GetCvar( "sv_jphys_push_scale", 1.0f );
	const float safePushScale = std::isfinite( pushScale )
		? (std::max)( 0.0f, (std::min)( pushScale, 4.0f ) ) : 1.0f;
	if( safePushScale > 0.0f )
	{
		// Clamp to the equivalent pre-scale length so scale-down values
		// preserve their full effect without overflowing large inputs.
		const double preScaleLimit =
			static_cast<double>( RAGDOLL_WEAPON_IMPULSE_LIMIT ) /
			static_cast<double>( safePushScale );
		if( preScaleLimit <= static_cast<double>( FLT_MAX ) )
			impulseVector = JPhys_ClampVector(
				impulseVector, static_cast<float>( preScaleLimit ) );
		impulseVector *= safePushScale;
	}
	else
		impulseVector = Vec3::sZero();

	impulseVector = JPhys_ClampVector(
		impulseVector, RAGDOLL_WEAPON_IMPULSE_LIMIT );
	if( impulseVector.LengthSq() <= 1.0e-6f )
		return FALSE;

	const Vec3 requestedPoint(
		impactPosition[0], impactPosition[1], impactPosition[2] );
	if( !std::isfinite( requestedPoint.GetX() ) ||
		!std::isfinite( requestedPoint.GetY() ) ||
		!std::isfinite( requestedPoint.GetZ() ) )
		return FALSE;

	BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
	if( !bodyInterface.IsAdded( prop.GetBodyID() ) )
		return FALSE;

	/* Impulse torque is measured around the true world-space COM. */
	RVec3 bodyPosition;
	if( !prop.physicsObject ||
		!prop.physicsObject->GetCenterOfMassPosition( bodyInterface, bodyPosition ) )
		return FALSE;
	Vec3 leverArm(
		requestedPoint.GetX() - float( bodyPosition.GetX() ),
		requestedPoint.GetY() - float( bodyPosition.GetY() ),
		requestedPoint.GetZ() - float( bodyPosition.GetZ() ) );

	// Keep a malformed or distant trace endpoint from producing an enormous
	// torque. Ordinary hit positions remain unchanged.
	const float leverLength = leverArm.Length();
	if( !std::isfinite( leverLength ) )
		return FALSE;
	if( leverLength > 32.0f )
		leverArm *= 32.0f / leverLength;

	const RVec3 applicationPoint(
		float( bodyPosition.GetX() ) + leverArm.GetX(),
		float( bodyPosition.GetY() ) + leverArm.GetY(),
		float( bodyPosition.GetZ() ) + leverArm.GetZ() );

	if( !prop.physicsObject->AddImpulse(
		bodyInterface, impulseVector, applicationPoint, true ) )
		return FALSE;
	return TRUE;
}

int JPhys_ToggleGrabDynamicProp( edict_t *targetEntity, edict_t *player )
{
	if( !JPhysGameplayEnabled() || !g_jphysWorld.initialized ||
		!g_jphysWorld.system || !targetEntity || targetEntity->free ||
		!player || player->free || !( player->v.flags & FL_CLIENT ) ||
		player->v.deadflag != DEAD_NO || player->v.health <= 0.0f )
		return FALSE;

	const int propIndex = JPhys_FindDynamicProp( targetEntity );
	if( propIndex < 0 )
		return FALSE;

	NPCPhysicsDynamicProp &prop = g_dynamicProps[propIndex];
	if( !prop.IsMotionEnabled() || prop.GetBodyID().IsInvalid() ||
		!std::isfinite( prop.GetMass() ) || prop.GetMass() <= 0.0f )
	{
		ALERT(
			at_console,
			"[Jolt physbox] Player cannot grab entity %d (body is not movable or has invalid mass %.1f kg).\n",
			ENTINDEX( targetEntity ), prop.GetMass()
		);
		return FALSE;
	}

	const int playerIndex = ENTINDEX( player );
	for( size_t i = 0; i < g_playerGrabs.size(); ++i )
	{
		if( g_playerGrabs[i].playerEntityIndex == playerIndex &&
			g_playerGrabs[i].playerSerialNumber == player->serialnumber )
		{
			return FALSE;
		}
		if( g_playerGrabs[i].propEntityIndex == ENTINDEX( targetEntity ) &&
			g_playerGrabs[i].propSerialNumber == targetEntity->serialnumber )
		{
			// A single dynamic body cannot be controlled by two players.
			return FALSE;
		}
	}

	BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
	if( !bodyInterface.IsAdded( prop.GetBodyID() ) )
		return FALSE;

	const Quat playerYaw = JPhys_AnglesToQuaternion(
		::Vector( 0.0f, player->v.v_angle[1], 0.0f ) );
	Quat currentBodyRotation;
	if( !prop.physicsObject->GetRotation( bodyInterface, currentBodyRotation ) )
		return FALSE;
	const Quat rotationInPlayerSpace =
		( playerYaw.Conjugated() * currentBodyRotation ).Normalized();
	const Quat alignedRotation =
		JPhys_AlignCarryRotation( rotationInPlayerSpace );
	// Source's WorldSpaceCenter is the transformed OBB center, not the
	// midpoint of absmin/absmax (which is a world-axis-aligned bounding box).
	// Jolt's compound bounds are COM-relative; add the compound COM back to
	// recover that stable model-local collision-box center.
	if( !prop.GetCollisionShape() )
		return FALSE;
	const AABox shapeBounds = prop.GetCollisionShape()->GetLocalBounds();
	if( !shapeBounds.IsValid() )
		return FALSE;
	const RVec3 initialOriginR = bodyInterface.GetPosition( prop.GetBodyID() );
	const Vec3 initialOrigin(
		float( initialOriginR.GetX() ),
		float( initialOriginR.GetY() ),
		float( initialOriginR.GetZ() ) );

	NPCPhysicsPlayerGrab grab;
	grab.playerEntityIndex = playerIndex;
	grab.playerSerialNumber = player->serialnumber;
	grab.propEntityIndex = ENTINDEX( targetEntity );
	grab.propSerialNumber = targetEntity->serialnumber;
	grab.bodyID = prop.GetBodyID();
	grab.relativeRotation = alignedRotation;
	grab.localCenterFromOrigin =
		prop.GetCollisionShape()->GetCenterOfMass() + shapeBounds.GetCenter();
	if( !std::isfinite( grab.localCenterFromOrigin.GetX() ) ||
		!std::isfinite( grab.localCenterFromOrigin.GetY() ) ||
		!std::isfinite( grab.localCenterFromOrigin.GetZ() ) )
		return FALSE;
	grab.localHalfExtents = shapeBounds.GetExtent();
	grab.targetPosition = initialOrigin;
	grab.targetRotation = currentBodyRotation;
	grab.timeToArrive = 0.0f;
	grab.lastTargetUpdateTime = -1.0f;
	grab.hasPreviousTarget = false;

	if( !JPhys_SetPlayerGrabMass( grab, true ) )
		return FALSE;

	// Match Source's shadow-controller pair filtering: the carried body must
	// not collide with the player's own controller hull.
	if( !prop.physicsObject->SetCollisionLayer(
			bodyInterface, HELD_DYNAMIC_PROP_OBJECT_LAYER ) )
	{
		JPhys_SetPlayerGrabMass( grab, false );
		return FALSE;
	}

	g_playerGrabs.push_back( grab );
	bodyInterface.ActivateBody( prop.GetBodyID() );

	ALERT(
		at_console,
		"[Jolt physbox] Player grabbed entity %d (%.1f kg). Grab telemetry is active; M1 throws, M2 or E drops.\n",
		prop.entityIndex, prop.GetMass()
	);
	return TRUE;
}
static int JPhys_ReleasePlayerGrab( edict_t *player, bool throwObject )
{
	if( !player || player->free )
		return FALSE;

	const int playerIndex = ENTINDEX( player );
	for( size_t i = 0; i < g_playerGrabs.size(); ++i )
	{
		if( g_playerGrabs[i].playerEntityIndex != playerIndex ||
			g_playerGrabs[i].playerSerialNumber != player->serialnumber )
			continue;

		const int entityIndex = g_playerGrabs[i].propEntityIndex;
		const BodyID bodyID = g_playerGrabs[i].bodyID;
		NPCPhysicsPlayerGrab &grab = g_playerGrabs[i];
		// Source checks for a live contact after restoring the held object's
		// normal mass/damping. Jolt's immutable contact cache contains the
		// contacts from the last completed solver step.
		const size_t releaseContactCount = !bodyID.IsInvalid()
			? g_jphysWorld.contactListener.GetGrabContacts( bodyID ).size() : 0;
		const bool releaseWhileInContact = releaseContactCount > 0;
		JPhys_RestorePlayerGrabPhysics( grab );
		const int propIndex = JPhys_FindDynamicPropByIndex( entityIndex );
		if( g_jphysWorld.initialized && g_jphysWorld.system &&
			!bodyID.IsInvalid() && propIndex >= 0 &&
			g_dynamicProps[propIndex].GetBodyID() == bodyID )
		{
			NPCPhysicsDynamicProp &prop = g_dynamicProps[propIndex];
			BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
			if( bodyInterface.IsAdded( bodyID ) )
			{
				Vec3 linear = bodyInterface.GetLinearVelocity( bodyID );
				Vec3 angular = bodyInterface.GetAngularVelocity( bodyID );
				if( !std::isfinite( linear.LengthSq() ) )
					linear = Vec3::sZero();
				if( !std::isfinite( angular.LengthSq() ) )
					angular = Vec3::sZero();
				const Vec3 preReleaseLinear = linear;
				const Vec3 preReleaseAngular = angular;

				// Portal 2 clears velocity for an ordinary drop in contact,
				// but not for a throw. A thrown prop keeps its current motion,
				// subject to the same detach speed limits, before the throw impulse.
				if( releaseWhileInContact && !throwObject )
				{
					linear = Vec3::sZero();
					angular = Vec3::sZero();
				}
				else
				{
					const float linearSpeed = linear.Length();
					const float angularSpeed = angular.Length();
					if( std::isfinite( linearSpeed ) && linearSpeed > 285.0f )
						linear *= 285.0f / linearSpeed;
					if( std::isfinite( angularSpeed ) && angularSpeed > 12.5663706f )
						angular *= 12.5663706f / angularSpeed;
				}

				bodyInterface.SetLinearAndAngularVelocity( bodyID, linear, angular );

				if( JPhys_GetCvar( "sv_jphys_debug", 0.0f ) >= 0.5f )
				{
					const RVec3 releasePosition = bodyInterface.GetPosition( bodyID );
					ALERT(
						at_console,
						"[Jolt physbox] Release state: player=%d prop=%d throw=%d contact=%d contact-count=%u position=(%.1f %.1f %.1f) pre-v=(%.1f %.1f %.1f) pre-w=(%.2f %.2f %.2f) final-v=(%.1f %.1f %.1f) final-w=(%.2f %.2f %.2f).\n",
						playerIndex, entityIndex, throwObject ? 1 : 0,
						releaseWhileInContact ? 1 : 0,
						static_cast<unsigned int>( releaseContactCount ),
						float( releasePosition.GetX() ),
						float( releasePosition.GetY() ),
						float( releasePosition.GetZ() ),
						preReleaseLinear.GetX(), preReleaseLinear.GetY(),
						preReleaseLinear.GetZ(),
						preReleaseAngular.GetX(), preReleaseAngular.GetY(),
						preReleaseAngular.GetZ(),
						linear.GetX(), linear.GetY(), linear.GetZ(),
						angular.GetX(), angular.GetY(), angular.GetZ() );
				}

				if( throwObject && gpGlobals )
				{
					// HL1's player pickup uses player_throwforce=1000 and scales
					// the impulse by a mass factor remapped from [0.5,15] to
					// [0.5,4]. This is deliberately an impulse, not a fixed
					// +800 units/second velocity change.
					UTIL_MakeVectors( player->v.v_angle );
					Vec3 throwDirection(
						gpGlobals->v_forward[0],
						gpGlobals->v_forward[1],
						gpGlobals->v_forward[2] );
					const float directionLength = throwDirection.Length();
					float throwForce = JPhys_GetCvar(
						"sv_jphys_player_throw_force", 1000.0f );
					if( !std::isfinite( throwForce ) || throwForce < 0.0f )
						throwForce = 1000.0f;

					if( std::isfinite( directionLength ) && directionLength > 0.001f &&
						throwForce > 0.0f && std::isfinite( prop.GetMass() ) )
					{
						throwDirection *= 1.0f / directionLength;
						const float clampedMass = (std::max)(
							0.5f, (std::min)( prop.GetMass(), 15.0f ) );
						const float massFactor =
							0.5f + ( clampedMass - 0.5f ) * ( 3.5f / 14.5f );
						bodyInterface.AddImpulse(
							bodyID, throwDirection * ( throwForce * massFactor ) );

						// HL1 passes RandomAngularImpulse(-10,10) * massFactor
						// to ApplyTorqueCenter. Convert degrees to radians and
						// account for Jolt storing inertia in kg*inch^2 while
						// Source VPhysics stores it in kg*m^2.
						Vec3 angularImpulse(
							RANDOM_FLOAT( -10.0f, 10.0f ),
							RANDOM_FLOAT( -10.0f, 10.0f ),
							RANDOM_FLOAT( -10.0f, 10.0f ) );
						angularImpulse *= massFactor * 0.0174532925f *
							RAGDOLL_SOURCE_UNITS_PER_METER *
							RAGDOLL_SOURCE_UNITS_PER_METER;
						bodyInterface.AddAngularImpulse( bodyID, angularImpulse );
					}
				}

				bodyInterface.ActivateBody( bodyID );
			}
		}
		g_playerGrabs.erase( g_playerGrabs.begin() + i );
		ALERT(
			at_console,
			throwObject
				? "[Jolt physbox] Player threw entity %d.\n"
				: "[Jolt physbox] Player released entity %d.\n",
			entityIndex
		);
		return TRUE;
	}
	return FALSE;
}

int JPhys_HandlePlayerUse( edict_t *player )
{
	return JPhys_ReleasePlayerGrab( player, false );
}

int JPhys_HandlePlayerGrabInput(
	edict_t *player,
	int pressedButtons,
	int currentButtons )
{
	if( !player || player->free )
		return FALSE;

	const int playerIndex = ENTINDEX( player );

	// Keep consuming a mouse/use button until it is physically released.
	// Otherwise a held M1 could immediately resume firing the active weapon
	// on the frame after the prop leaves the player's hands.
	for( size_t i = g_playerGrabInputBlocks.size(); i > 0; --i )
	{
		NPCPhysicsPlayerGrabInputBlock &block = g_playerGrabInputBlocks[i - 1];
		if( block.playerEntityIndex <= 0 ||
			!gpGlobals ||
			block.playerEntityIndex >= gpGlobals->maxEntities )
		{
			g_playerGrabInputBlocks.erase( g_playerGrabInputBlocks.begin() + ( i - 1 ) );
			continue;
		}

		edict_t *blockPlayer = INDEXENT( block.playerEntityIndex );
		if( !blockPlayer || blockPlayer->free ||
			blockPlayer->serialnumber != block.playerSerialNumber )
		{
			g_playerGrabInputBlocks.erase( g_playerGrabInputBlocks.begin() + ( i - 1 ) );
			continue;
		}

		if( block.playerEntityIndex != playerIndex ||
			block.playerSerialNumber != player->serialnumber )
			continue;

		block.blockedButtons &= currentButtons;
		if( block.blockedButtons )
			return TRUE;

		g_playerGrabInputBlocks.erase( g_playerGrabInputBlocks.begin() + ( i - 1 ) );
	}

	for( size_t i = 0; i < g_playerGrabs.size(); ++i )
	{
		if( g_playerGrabs[i].playerEntityIndex != playerIndex ||
			g_playerGrabs[i].playerSerialNumber != player->serialnumber )
			continue;

		const bool dropPressed = ( pressedButtons & IN_USE ) ||
			( pressedButtons & IN_ATTACK2 );
		const bool throwPressed = !dropPressed &&
			( pressedButtons & IN_ATTACK );

		if( dropPressed || throwPressed )
		{
			const int buttonsToBlock =
				currentButtons & ( IN_USE | IN_ATTACK | IN_ATTACK2 );
			if( buttonsToBlock )
			{
				NPCPhysicsPlayerGrabInputBlock block;
				block.playerEntityIndex = playerIndex;
				block.playerSerialNumber = player->serialnumber;
				block.blockedButtons = buttonsToBlock;
				g_playerGrabInputBlocks.push_back( block );
			}

			JPhys_ReleasePlayerGrab( player, throwPressed );
		}

		// While a prop is held, all normal weapon input is suppressed.
		return TRUE;
	}

	return FALSE;
}
int JPhys_CreateDynamicProp(
	edict_t *ent,
	float mass,
	float density,
	float friction,
	float restitution,
	float linearDamping,
	float angularDamping )
{
	if( !ent || ent->free || ent->v.modelindex <= 1 ||
		!JPhys_Initialize() )
		return FALSE;

	/* The BSP submodel ordinal in "*N" is not the engine model-precache index. */
	const char *inlineModelName = STRING( ent->v.model );
	if( !inlineModelName || inlineModelName[0] != '*' || !inlineModelName[1] )
		return FALSE;
	char *modelNameEnd = NULL;
	const long bspModelIndex = strtol( inlineModelName + 1, &modelNameEnd, 10 );
	if( !modelNameEnd || *modelNameEnd != '\0' ||
		bspModelIndex <= 0 || bspModelIndex >= XASH_JPHYS_MAX_MODELS )
		return FALSE;

	if( JPhys_FindDynamicProp( ent ) >= 0 )
		return TRUE;

	if( !JPhys_EnsureWorldCollider() )
	{
		ALERT(
			at_console,
			"[Jolt physbox] Refusing dynamic prop entity %d: world collision is unavailable.\n",
			ENTINDEX( ent )
		);
		return FALSE;
	}

	JPhys_UpdateBrushColliders();

	Ref<Shape> shape = JPhys_GetDynamicPropShape(
		static_cast<int>( bspModelIndex ) );
	if( !shape.GetPtr() )
	{
		ALERT(
			at_console,
			"[Jolt physbox] Refusing entity %d: no valid BSP compound collision shape for model %d.\n",
			ENTINDEX( ent ), static_cast<int>( bspModelIndex )
		);
		return FALSE;
	}

	if( !std::isfinite( density ) || density <= 0.0f )
		density = 100.0f;
	if( !std::isfinite( friction ) )
		friction = 0.65f;
	if( !std::isfinite( restitution ) )
		restitution = 0.0f;
	if( !std::isfinite( linearDamping ) )
		linearDamping = 0.05f;
	if( !std::isfinite( angularDamping ) )
		angularDamping = 0.10f;

	friction = (std::max)( 0.0f, (std::min)( friction, 2.0f ) );
	restitution = (std::max)( 0.0f, (std::min)( restitution, 1.0f ) );
	linearDamping = (std::max)( 0.0f, (std::min)( linearDamping, 5.0f ) );
	angularDamping = (std::max)( 0.0f, (std::min)( angularDamping, 5.0f ) );

	const float volume = shape->GetVolume();
	if( !std::isfinite( volume ) || volume <= 0.0001f )
		return FALSE;

	if( !std::isfinite( mass ) || mass <= 0.0f )
	{
		// Shape volume is in GoldSrc cubic inches. Convert to cubic metres
		// before applying density in kg/m^3.
		const float cubicInchesPerCubicMeter =
			RAGDOLL_SOURCE_UNITS_PER_METER *
			RAGDOLL_SOURCE_UNITS_PER_METER *
			RAGDOLL_SOURCE_UNITS_PER_METER;
		mass = volume * density / cubicInchesPerCubicMeter;
	}
	mass = (std::max)( 1.0f, (std::min)( mass, 10000.0f ) );

	const ::Vector origin(
		ent->v.origin[0], ent->v.origin[1], ent->v.origin[2] );
	const Quat rotation = JPhys_AnglesToQuaternion( ::Vector(
		ent->v.angles[0], ent->v.angles[1], ent->v.angles[2] ) );
	/*
	 * BodyCreationSettings::mPosition is the shape/model origin, not
	 * its center of mass. Jolt applies the shape COM internally. Adding
	 * the COM offset here would translate the collision geometry twice.
	 */
	BodyCreationSettings bodySettings(
		shape.GetPtr(),
		RVec3( origin[0], origin[1], origin[2] ),
		rotation,
		EMotionType::Dynamic,
		DYNAMIC_PROP_OBJECT_LAYER
	);
	bodySettings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
	bodySettings.mMassPropertiesOverride.mMass = mass;
	bodySettings.mFriction = friction;
	bodySettings.mRestitution = restitution;
	bodySettings.mLinearDamping = linearDamping;
	bodySettings.mAngularDamping = angularDamping;
	bodySettings.mMaxLinearVelocity = RAGDOLL_VELOCITY_LIMIT;
	bodySettings.mMaxAngularVelocity = RAGDOLL_ANGULAR_VELOCITY_LIMIT;
	bodySettings.mMotionQuality = EMotionQuality::LinearCast;
	bodySettings.mEnhancedInternalEdgeRemoval = true;
	bodySettings.mUserData = static_cast<uint64_t>( ENTINDEX( ent ) );

	BodyInterface &bodyInterface = g_jphysWorld.system->GetBodyInterface();
	const BodyID bodyID = bodyInterface.CreateAndAddBody(
		bodySettings, EActivation::Activate );
	if( bodyID.IsInvalid() )
	{
		ALERT(
			at_console,
			"[Jolt physbox] Jolt failed to create rigid body for entity %d (model %d).\n",
			ENTINDEX( ent ), ent->v.modelindex
		);
		return FALSE;
	}

	JoltPhysicsBackend::PhysicsObject *physicsObject =
		g_jphysWorld.environment
			? g_jphysWorld.environment->RegisterObject(
				bodyID, shape, ENTINDEX( ent ), ent->serialnumber, mass, true )
			: NULL;
	if( !physicsObject )
	{
		bodyInterface.RemoveBody( bodyID );
		bodyInterface.DestroyBody( bodyID );
		ALERT(
			at_console,
			"[Jolt physbox] Could not register physics object for entity %d.\n",
			ENTINDEX( ent )
		);
		return FALSE;
	}

	NPCPhysicsDynamicProp prop;
	prop.entity = ent;
	prop.entityIndex = ENTINDEX( ent );
	prop.serialNumber = ent->serialnumber;
	prop.modelIndex = static_cast<int>( bspModelIndex );
	prop.physicsObject = physicsObject;
	g_dynamicProps.push_back( prop );

	ALERT(
		at_console,
		"[Jolt physbox] Created dynamic brush prop: entity=%d model=%d mass=%.2f kg friction=%.2f restitution=%.2f.\n",
		prop.entityIndex, prop.modelIndex, mass, friction, restitution
	);
	return TRUE;
}

int JPhys_GetInterface( int version, void *serverAPI, void *callbacks )
{
	if( version != XASH_SERVER_PHYSICS_INTERFACE_VERSION ||
		!serverAPI || !callbacks )
		return FALSE;

	CVAR_REGISTER( &g_svJPhysGameplayEnabled );
	CVAR_REGISTER( &g_svJPhysRagdollMass );
	CVAR_REGISTER( &g_svJPhysBulletScale );
	CVAR_REGISTER( &g_svJPhysCrowbarScale );
	CVAR_REGISTER( &g_svJPhysCrossbowScale );
	CVAR_REGISTER( &g_svJPhysBlastScale );
	CVAR_REGISTER( &g_svJPhysImpactDamageScale );
	CVAR_REGISTER( &g_svJPhysPlayerPushMass );
	CVAR_REGISTER( &g_svJPhysPlayerPushSpeed );
	CVAR_REGISTER( &g_svJPhysPushScale );
	CVAR_REGISTER( &g_svJPhysRagdollImpactScale );
	CVAR_REGISTER( &g_svJPhysPlayerThrowForce );
	CVAR_REGISTER( &g_svJPhysRagdollSleepAfterTime );
	CVAR_REGISTER( &g_svJPhysMaxRagdolls );
	CVAR_REGISTER( &g_svJPhysMaxImportantRagdolls );
	CVAR_REGISTER( &g_svJPhysFadeOnRetire );
	CVAR_REGISTER( &g_svJPhysLowViolence );
	CVAR_REGISTER( &g_svJPhysFadeTime );
	CVAR_REGISTER( &g_svJPhysDebug );
	CVAR_REGISTER( &g_svJPhysTimeScale );
	CVAR_REGISTER( &g_svJPhysMaxSubsteps );
	CVAR_REGISTER( &g_svJPhysPositionSteps );
	CVAR_REGISTER( &g_svJPhysVelocitySteps );
	CVAR_REGISTER( &g_svJPhysSleep );
	CVAR_REGISTER( &g_svJPhysDebugContacts );
	CVAR_REGISTER( &g_svJPhysDebugGrabs );
	CVAR_REGISTER( &g_svJPhysPlayerGrabFullRadius );
	CVAR_REGISTER( &g_svJPhysDebugPlayers );
	CVAR_REGISTER( &g_svJPhysDebugConstraints );
	CVAR_REGISTER( &g_svJPhysShowActive );
	CVAR_REGISTER( &g_svJPhysSpeeds );

	g_serverPhysicsAPI = reinterpret_cast<xash_server_physics_api_s *>( serverAPI );

	g_jphysModule = NULL;
	g_worldCollisionMeshMaterialAPI = NULL;
	g_brushCollisionMeshMaterialAPI = NULL;
	if( g_serverPhysicsAPI->pfnGetNativeObject )
	{
		void *moduleObject = g_serverPhysicsAPI->pfnGetNativeObject(
			XASH_JPHYS_MODULE_NATIVE_OBJECT );
		xash_jphys_module_api_t *moduleAPI =
			static_cast<xash_jphys_module_api_t *>( moduleObject );
		if( moduleAPI &&
			moduleAPI->version == XASH_JPHYS_MODULE_API_VERSION &&
			moduleAPI->struct_size >= sizeof( xash_jphys_module_api_t ) &&
			moduleAPI->CreateRuntime && moduleAPI->SetContactListener &&
			moduleAPI->DestroyRuntime )
		{
			g_jphysModule = moduleAPI;
			ALERT( at_console,
				"[Jolt physics] Engine-loaded libjphys API v%u is available.\n",
				moduleAPI->version );
		}
		else
		{
			ALERT( at_console,
				"[Jolt physics] Engine-loaded libjphys API is missing or incompatible.\n" );
		}
	}
	g_worldCollisionMeshAPI = NULL;
	g_brushCollisionMeshAPI = NULL;
	g_jphysSidecarData.clear();
	g_jphysSidecarLoadAttempted = false;
	g_brushCollisionUnavailableLogged = false;
	g_brushCollisionStatusLogged = false;

	ALERT(
		at_console,
		"[Jolt physics] Native-object bridge: serverAPI=%p getter=%s.\n",
		serverAPI,
		g_serverPhysicsAPI->pfnGetNativeObject ? "present" : "NULL"
	);

	if( g_serverPhysicsAPI->pfnGetNativeObject )
	{
		void *worldObject = g_serverPhysicsAPI->pfnGetNativeObject( "xash_world_collision_mesh_v1" );
		g_worldCollisionMeshAPI = reinterpret_cast<xash_world_collision_mesh_api_s *>( worldObject );
		ALERT(
			at_console,
			"[Jolt physics] World mesh API lookup: ptr=%p%s.\n",
			worldObject,
			g_worldCollisionMeshAPI
				? ( g_worldCollisionMeshAPI->version == XASH_WORLD_COLLISION_MESH_API_VERSION &&
					g_worldCollisionMeshAPI->GetMeshInfo && g_worldCollisionMeshAPI->GetMeshData
					? " valid" : " INVALID" )
				: " NULL"
		);
		if( g_worldCollisionMeshAPI &&
			( g_worldCollisionMeshAPI->version != XASH_WORLD_COLLISION_MESH_API_VERSION ||
			  !g_worldCollisionMeshAPI->GetMeshInfo || !g_worldCollisionMeshAPI->GetMeshData ) )
			g_worldCollisionMeshAPI = NULL;

		void *worldMaterialObject =
			g_serverPhysicsAPI->pfnGetNativeObject( "xash_world_collision_mesh_v2" );
		g_worldCollisionMeshMaterialAPI =
			reinterpret_cast<xash_world_collision_mesh_material_api_s *>( worldMaterialObject );
		if( g_worldCollisionMeshMaterialAPI &&
			( g_worldCollisionMeshMaterialAPI->version != XASH_WORLD_COLLISION_MATERIAL_API_VERSION ||
			  !g_worldCollisionMeshMaterialAPI->GetMeshInfo ||
			  !g_worldCollisionMeshMaterialAPI->GetMeshData ) )
			g_worldCollisionMeshMaterialAPI = NULL;
		if( g_worldCollisionMeshMaterialAPI )
			ALERT( at_console,
				"[Jolt physics] World material mesh API v2 is available.\n" );

		void *brushObject = g_serverPhysicsAPI->pfnGetNativeObject( "xash_brush_collision_mesh_v1" );
		g_brushCollisionMeshAPI = reinterpret_cast<xash_brush_collision_mesh_api_s *>( brushObject );
		if( g_brushCollisionMeshAPI )
		{
			const bool versionOK = g_brushCollisionMeshAPI->version == XASH_BRUSH_COLLISION_MESH_API_VERSION;
			const bool callbacksOK = g_brushCollisionMeshAPI->GetEntityCount &&
				g_brushCollisionMeshAPI->GetEntityInfo &&
				g_brushCollisionMeshAPI->GetMeshInfo &&
				g_brushCollisionMeshAPI->GetMeshData;
			ALERT(
				at_console,
				"[Jolt physics] Brush mesh API lookup: ptr=%p version=%d expected=%d callbacks=%d/%d/%d/%d.\n",
				brushObject,
				g_brushCollisionMeshAPI->version,
				XASH_BRUSH_COLLISION_MESH_API_VERSION,
				g_brushCollisionMeshAPI->GetEntityCount ? 1 : 0,
				g_brushCollisionMeshAPI->GetEntityInfo ? 1 : 0,
				g_brushCollisionMeshAPI->GetMeshInfo ? 1 : 0,
				g_brushCollisionMeshAPI->GetMeshData ? 1 : 0
			);
			if( !versionOK || !callbacksOK )
				g_brushCollisionMeshAPI = NULL;
		}
		else
		{
			ALERT( at_console, "[Jolt physics] Brush mesh API lookup returned NULL.\n" );
		}

		void *brushMaterialObject =
			g_serverPhysicsAPI->pfnGetNativeObject( "xash_brush_collision_mesh_v2" );
		g_brushCollisionMeshMaterialAPI =
			reinterpret_cast<xash_brush_collision_mesh_material_api_s *>( brushMaterialObject );
		if( g_brushCollisionMeshMaterialAPI )
		{
			const bool versionOK =
				g_brushCollisionMeshMaterialAPI->version == XASH_BRUSH_COLLISION_MATERIAL_API_VERSION;
			const bool callbacksOK =
				g_brushCollisionMeshMaterialAPI->GetEntityCount &&
				g_brushCollisionMeshMaterialAPI->GetEntityInfo &&
				g_brushCollisionMeshMaterialAPI->GetMeshInfo &&
				g_brushCollisionMeshMaterialAPI->GetMeshData;
			if( !versionOK || !callbacksOK )
				g_brushCollisionMeshMaterialAPI = NULL;
		}
		if( g_brushCollisionMeshMaterialAPI )
			ALERT( at_console,
				"[Jolt physics] Brush material mesh API v2 is available.\n" );

		if( !g_worldCollisionMeshMaterialAPI || !g_brushCollisionMeshMaterialAPI )
			ALERT( at_console,
				"[Jolt physics] Some BSP collision meshes lack per-surface material metadata; those meshes use fallback friction.\n" );

	}
	else
	{
		ALERT( at_console, "[Jolt physics] Native-object bridge has no getter callback.\n" );
	}
	if( gpGlobals )
	{
		const int maxEntities = (std::max)( 2048, gpGlobals->maxEntities + 1 );
		g_livePoses.resize( maxEntities );
	}

	if( !g_msgRagdollPose && g_engfuncs.pfnRegUserMsg )
		g_msgRagdollPose = g_engfuncs.pfnRegUserMsg( "RagdollPose", -1 );
	if( !g_msgRagdollImpact && g_engfuncs.pfnRegUserMsg )
		g_msgRagdollImpact = g_engfuncs.pfnRegUserMsg( "RagdollImpact", -1 );

	xash_physics_interface_s *physics =
		reinterpret_cast<xash_physics_interface_s *>( callbacks );
	memset( physics, 0, sizeof( *physics ) );
	physics->version = version;
	physics->SV_PhysicsEntity = JPhys_PhysicsEntity;
	physics->SV_UpdatePlayerBaseVelocity = JPhys_UpdatePlayerBaseVelocity;
	physics->ClipMoveToEntity = JPhys_ClipMoveToEntity;
	physics->ClipPMoveToEntity = JPhys_ClipPMoveToEntity;
	physics->SV_EndFrame = JPhys_EndFrame;
	return TRUE;
}

void JPhys_ResetMap( void )
{
	g_retiringCorpses.clear();
	g_projectileSweeps.clear();
	NPCPhysics_DestroyAllRagdolls();
	JPhys_DestroyDynamicProps();
	JPhys_DestroyActorColliders();
	JPhys_DestroyBrushColliders();
	JPhys_DestroyWorldCollider();
	// All shapes that reference these materials have been destroyed. Rebuild
	// the table on the next map so the active game's VFS rules are reloaded.
	g_jphysSurfaceMaterialList.clear();
	g_jphysSurfaceMaterialObjects.clear();
	g_jphysSurfaceMaterialRules.clear();
	g_jphysSurfaceMaterialsLoaded = false;
	g_jphysWorld.contactListener.Clear();
	g_jphysSidecarData.clear();
	g_jphysSidecarLoadAttempted = false;
	for( size_t i = 0; i < g_livePoses.size(); ++i )
	{
		g_livePoses[i].serialNumber = -1;
		g_livePoses[i].boneCount = 0;
		g_livePoses[i].sampleTime = 0.0f;
		g_livePoses[i].positions.clear();
		g_livePoses[i].rotations.clear();
	}
	g_ragdollDefinitionCache.clear();
	g_jphysWorld.fixedAccumulator = 0.0f;
}

void JPhys_Shutdown( void )
{
	g_retiringCorpses.clear();
	g_projectileSweeps.clear();
	if( g_jphysWorld.runtime && g_jphysModule && g_jphysModule->SetContactListener )
		g_jphysModule->SetContactListener( g_jphysWorld.runtime, NULL );
	g_jphysWorld.contactListener.Clear();
	NPCPhysics_DestroyAllRagdolls();
	JPhys_DestroyDynamicProps();
	JPhys_DestroyActorColliders();
	JPhys_DestroyBrushColliders();
	JPhys_DestroyWorldCollider();
	g_jphysSurfaceMaterialList.clear();
	g_jphysSurfaceMaterialObjects.clear();
	g_jphysSurfaceMaterialRules.clear();
	g_jphysSurfaceMaterialsLoaded = false;
	g_traceHullShapes.clear();
	g_jphysWorld.contactListener.SetFrictionSnapshotCache( NULL );
	g_jphysWorld.environment.reset();

	// The module owns the PhysicsSystem, temporary allocator, job system,
	// Jolt factory and registered types. Destroy it only after all game-owned
	// ragdolls, props, colliders and the PhysicsEnvironment have been removed.
	if( g_jphysWorld.runtime && g_jphysModule && g_jphysModule->DestroyRuntime )
		g_jphysModule->DestroyRuntime( g_jphysWorld.runtime );
	g_jphysWorld.runtime = NULL;
	g_jphysWorld.system = NULL;
	g_jphysWorld.tempAllocator = NULL;
	g_jphysWorld.jobs = NULL;

	if( g_jphysWorld.initialized )
	{
		g_jphysWorld.initialized = false;
		g_jphysWorld.fixedAccumulator = 0.0f;
	}

	g_serverPhysicsAPI = NULL;
	g_jphysModule = NULL;
	g_worldCollisionMeshAPI = NULL;
	g_brushCollisionMeshAPI = NULL;
	g_jphysSidecarData.clear();
	g_jphysSidecarLoadAttempted = false;
	g_brushCollisionUnavailableLogged = false;
	g_brushCollisionStatusLogged = false;
	g_livePoses.clear();
	g_ragdollDefinitionCache.clear();
	g_msgRagdollPose = 0;
	g_msgRagdollImpact = 0;
}
