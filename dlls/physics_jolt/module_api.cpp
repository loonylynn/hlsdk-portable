/*
 * Xash Jolt runtime module entry point.
 *
 * The module owns Jolt's process-wide factory/type registration, job system,
 * temporary allocator and PhysicsSystem. The Half-Life DLL supplies its
 * collision-layer policies and contact listener, then keeps the gameplay
 * integration around the opaque runtime handles.
 */

#include "module_api.h"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/ContactListener.h>

#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

namespace
{
	using namespace JPH;

	struct Runtime
	{
		JobSystemSingleThreaded jobs;
		std::unique_ptr<TempAllocatorImpl> tempAllocator;
		std::unique_ptr<PhysicsSystem> system;

		Runtime() = default;
		Runtime( const Runtime & ) = delete;
		Runtime &operator=( const Runtime & ) = delete;
	};

	Runtime *g_activeRuntime = nullptr;

	// Jolt classes override operator new and intentionally do not provide
	// a std::nothrow overload. Allocate through Jolt's allocator, then use
	// the class-provided placement-new overload so delete still pairs with
	// JPH::Free. This preserves explicit allocation-failure checks without
	// bypassing Jolt's allocator.
	template<typename T, typename... Args>
	static T *JPhys_NewJoltObject( Args &&...args )
	{
		void *memory = JPH::Allocate( sizeof( T ) );
		if( !memory )
			return nullptr;

		return new ( memory ) T( std::forward<Args>( args )... );
	}

	static void JPhys_UnregisterRuntimeTypes()
	{
		UnregisterTypes();
		delete Factory::sInstance;
		Factory::sInstance = nullptr;
	}

	static int JPhys_CreateRuntime(
		const xash_jphys_runtime_desc_t *desc,
		xash_jphys_runtime_handles_t *handles )
	{
		if( !desc || !handles ||
			desc->struct_size < sizeof( xash_jphys_runtime_desc_t ) ||
			handles->struct_size < sizeof( xash_jphys_runtime_handles_t ) ||
			desc->max_bodies == 0 ||
			desc->max_body_pairs == 0 ||
			desc->max_contact_constraints == 0 ||
			!desc->broad_phase_layer_interface ||
			!desc->object_vs_broad_phase_filter ||
			!desc->object_layer_pair_filter ||
			g_activeRuntime || Factory::sInstance )
			return 0;

		RegisterDefaultAllocator();
		Factory::sInstance = JPhys_NewJoltObject<Factory>();
		if( !Factory::sInstance )
			return 0;

		RegisterTypes();

		Runtime *runtime = new ( std::nothrow ) Runtime();
		if( !runtime )
		{
			JPhys_UnregisterRuntimeTypes();
			return 0;
		}

		runtime->jobs.Init( 2048 );
		runtime->tempAllocator.reset(
			JPhys_NewJoltObject<TempAllocatorImpl>( 16 * 1024 * 1024 ) );
		runtime->system.reset( JPhys_NewJoltObject<PhysicsSystem>() );

		if( !runtime->tempAllocator || !runtime->system )
		{
			delete runtime;
			JPhys_UnregisterRuntimeTypes();
			return 0;
		}

		runtime->system->Init(
			desc->max_bodies,
			0,
			desc->max_body_pairs,
			desc->max_contact_constraints,
			*static_cast<const BroadPhaseLayerInterface *>( desc->broad_phase_layer_interface ),
			*static_cast<const ObjectVsBroadPhaseLayerFilter *>( desc->object_vs_broad_phase_filter ),
			*static_cast<const ObjectLayerPairFilter *>( desc->object_layer_pair_filter )
		);

		runtime->system->SetContactListener(
			static_cast<ContactListener *>( desc->contact_listener ) );

		g_activeRuntime = runtime;

		handles->runtime = runtime;
		handles->physics_system = runtime->system.get();
		handles->temp_allocator = runtime->tempAllocator.get();
		handles->job_system = &runtime->jobs;
		return 1;
	}

	static void JPhys_SetContactListener( void *runtimeHandle, void *contactListener )
	{
		Runtime *runtime = static_cast<Runtime *>( runtimeHandle );
		if( !runtime || runtime != g_activeRuntime || !runtime->system )
			return;

		runtime->system->SetContactListener(
			static_cast<ContactListener *>( contactListener ) );
	}

	static void JPhys_DestroyRuntime( void *runtimeHandle )
	{
		Runtime *runtime = static_cast<Runtime *>( runtimeHandle );
		if( !runtime || runtime != g_activeRuntime )
			return;

		if( runtime->system )
			runtime->system->SetContactListener( nullptr );

		// Destroy every Jolt object before unregistering its RTTI types or
		// destroying the allocator/factory that those objects depend on.
		runtime->system.reset();
		runtime->tempAllocator.reset();
		delete runtime;
		g_activeRuntime = nullptr;

		JPhys_UnregisterRuntimeTypes();
	}
}

extern "C" XASH_JPHYS_MODULE_EXPORT int XashJPhys_GetInterface(
	uint32_t requestedVersion,
	xash_jphys_module_api_t *api )
{
	if( requestedVersion != XASH_JPHYS_MODULE_API_VERSION || !api )
		return 0;

	std::memset( api, 0, sizeof( *api ) );
	api->version = XASH_JPHYS_MODULE_API_VERSION;
	api->struct_size = sizeof( *api );
	api->CreateRuntime = JPhys_CreateRuntime;
	api->SetContactListener = JPhys_SetContactListener;
	api->DestroyRuntime = JPhys_DestroyRuntime;
	return 1;
}
