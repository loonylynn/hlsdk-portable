#
# Copyright (c) 2015 Pavlo Lavrenenko
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#

cmake_minimum_required(VERSION 3.9)
project (SVDLL)

set (SVDLL_LIBRARY server)

if(NOT MSVC)
	add_compile_options(-fno-exceptions) # GCC/Clang flag
	add_compile_options(-fno-rtti) # GCC/Clang flag
	add_compile_options(-Wno-invalid-offsetof) # GCC/Clang flag
	add_compile_options(-fvisibility=hidden) # GCC/Clang flag
	add_definitions(-D_LINUX) # It seems enough for all non-Win32 systems
	add_definitions(-Dstricmp=strcasecmp -Dstrnicmp=strncasecmp -D_snprintf=snprintf -D_vsnprintf=vsnprintf )
	if(CMAKE_BUILD_TYPE MATCHES "Release"
		OR (CMAKE_BUILD_TYPE MATCHES "RelWithDebInfo"
		AND CMAKE_SYSTEM_NAME STREQUAL "Android"))
		add_compile_options(-fno-unwind-tables -fno-asynchronous-unwind-tables) # GCC/Clang flag
		add_compile_options(-fomit-frame-pointer) # GCC/Clang flag
		add_compile_options(-ftree-vectorize) # GCC/Clang flag
		add_compile_options(-funsafe-math-optimizations) # GCC/Clang flag
	endif()
else()
	add_definitions(-D_CRT_SECURE_NO_WARNINGS -D_CRT_NONSTDC_NO_DEPRECATE)
endif()

set (SVDLL_SOURCES
	agrunt.cpp
	airtank.cpp
	aflock.cpp
	animating.cpp
	animation.cpp
	apache.cpp
	barnacle.cpp
	barney.cpp
	bigmomma.cpp
	bloater.cpp
	bmodels.cpp
	bullsquid.cpp
	buttons.cpp
	cbase.cpp
	client.cpp
	combat.cpp
	controller.cpp
	crossbow.cpp
	crowbar.cpp
	defaultai.cpp
	doors.cpp
	effects.cpp
	env_fog.cpp
	egon.cpp
	explode.cpp
	flyingmonster.cpp
	func_break.cpp
	func_tank.cpp
	game.cpp
	gamerules.cpp
	gargantua.cpp
	gauss.cpp
	genericmonster.cpp
	ggrenade.cpp
	globals.cpp
	glock.cpp
	gman.cpp
	h_ai.cpp
	h_battery.cpp
	h_cine.cpp
	h_cycler.cpp
	h_export.cpp
	handgrenade.cpp
	teleportgrenade.cpp
	hassassin.cpp
	headcrab.cpp
	healthkit.cpp
	hgrunt.cpp
	hornet.cpp
	hornetgun.cpp
	houndeye.cpp
	ichthyosaur.cpp
	islave.cpp
	items.cpp
	leech.cpp
	lights.cpp
	locus.cpp
	map_logic.cpp
	maprules.cpp
	monstermaker.cpp
	monsters.cpp
	monsterstate.cpp
	mortar.cpp
	mp5.cpp
	multiplay_gamerules.cpp
	nihilanth.cpp
	nodes.cpp
	observer.cpp
	osprey.cpp
	panthereye.cpp
	pathcorner.cpp
	plane.cpp
	plats.cpp
	player.cpp
	playermonster.cpp
	python.cpp
	rat.cpp
	roach.cpp
	rpg.cpp
	satchel.cpp
	schedule.cpp
	scientist.cpp
	scripted.cpp
	shotgun.cpp
	singleplay_gamerules.cpp
	skill.cpp
	sound.cpp
	soundent.cpp
	spectator.cpp
	squadmonster.cpp
	squeakgrenade.cpp
	subs.cpp
	talkmonster.cpp
	teamplay_gamerules.cpp
	tempmonster.cpp
	tentacle.cpp
	triggers.cpp
	tripmine.cpp
	turret.cpp
	util.cpp
	vehicle.cpp
	weapons.cpp
	world.cpp
	xen.cpp
	zombie.cpp
	jphys_server.cpp
	../common/xash_jphys_builder.cpp
	func_physbox.cpp
	phys_constraint.cpp
	../game_shared/voice_gamemgr.cpp
	../pm_shared/pm_debug.c
	../pm_shared/pm_math.c
	../pm_shared/pm_shared.c
	../public/safe_snprintf.c
)

if (HAVE_STRLCPY)
	add_definitions(-DHAVE_STRLCPY)
else()
	list(APPEND SVDLL_SOURCES
		../external/openbsd/strlcpy.c)
endif()

if (HAVE_STRLCAT)
	add_definitions(-DHAVE_STRLCAT)
else()
	list(APPEND SVDLL_SOURCES
		../external/openbsd/strlcat.c)
endif()

include_directories (. wpn_shared ../common ../engine ../pm_shared ../game_shared ../public)

# Jolt and the reusable physics_jolt backend helpers are built into the shared,
# engine-loaded libjphys module. Half-Life entity/gameplay integration stays in hl.so.
include(FetchContent)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(JPH_BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED OFF CACHE BOOL "" FORCE)
set(USE_SSE4_1 OFF CACHE BOOL "" FORCE)
set(USE_SSE4_2 OFF CACHE BOOL "" FORCE)
set(USE_AVX OFF CACHE BOOL "" FORCE)
set(USE_AVX2 OFF CACHE BOOL "" FORCE)
set(USE_AVX512 OFF CACHE BOOL "" FORCE)
set(USE_LZCNT OFF CACHE BOOL "" FORCE)
set(USE_TZCNT OFF CACHE BOOL "" FORCE)
set(USE_F16C OFF CACHE BOOL "" FORCE)
set(USE_FMADD OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
	JoltPhysics
	GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
	GIT_TAG v5.6.0
	GIT_SHALLOW TRUE
	SOURCE_SUBDIR Build
)
FetchContent_MakeAvailable(JoltPhysics)
# Build Jolt as the engine-loaded physics backend. The target keeps its
# internal name for SDK linking, but the runtime module is libjphys.so/jphys.dll.
# Jolt's target is created by FetchContent in its own Build directory.
# Use absolute paths here so the helper sources resolve relative to this SDK
# directory regardless of CMP0076 policy behavior.
target_sources(Jolt PRIVATE
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/module_api.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/shadow_controller.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/player_controller.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/player_support.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/physics_object.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/physics_constraint.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/physics_environment.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/contact_snapshot.cpp"
	"${CMAKE_CURRENT_LIST_DIR}/physics_jolt/friction_snapshot.cpp"
)
target_compile_definitions(Jolt PRIVATE XASH_JPHYS_BUILD_MODULE=1)
target_compile_features(Jolt PRIVATE cxx_std_17)
set_target_properties(Jolt PROPERTIES OUTPUT_NAME "jphys")

# libjphys is installed beside the Xash executable (the install prefix),
# while the game DLL remains in valve/dlls. This lets the engine own the
# module handle and lets hl.so resolve the same module through RUNPATH.
install(TARGETS Jolt
    LIBRARY DESTINATION "."
    RUNTIME DESTINATION "."
)

# The player shadow controller needs actual post-solver contact impulses.
# Jolt 5.6.0 does not expose them through ContactListener, so keep the extension
# as a version-pinned patch in this repository. Apply it before the Jolt target is built.
find_package(Git REQUIRED)
set(_jolt_contact_solved_patch "${CMAKE_CURRENT_LIST_DIR}/patches/jolt-5.6-contact-solved.patch")
execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${_jolt_contact_solved_patch}"
    WORKING_DIRECTORY "${joltphysics_SOURCE_DIR}"
    RESULT_VARIABLE _jolt_contact_patch_already_applied
    OUTPUT_QUIET
    ERROR_QUIET
)
if(NOT _jolt_contact_patch_already_applied EQUAL 0)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --check "${_jolt_contact_solved_patch}"
        WORKING_DIRECTORY "${joltphysics_SOURCE_DIR}"
        RESULT_VARIABLE _jolt_contact_patch_check
        OUTPUT_VARIABLE _jolt_contact_patch_stdout
        ERROR_VARIABLE _jolt_contact_patch_stderr
    )
    if(NOT _jolt_contact_patch_check EQUAL 0)
        message(FATAL_ERROR
            "The Jolt 5.6.0 contact-solved patch does not match the fetched source. "
            "Check the pinned Jolt tag and dlls/patches/jolt-5.6-contact-solved.patch. "
            "${_jolt_contact_patch_stdout} ${_jolt_contact_patch_stderr}")
    endif()
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --whitespace=nowarn "${_jolt_contact_solved_patch}"
        WORKING_DIRECTORY "${joltphysics_SOURCE_DIR}"
        RESULT_VARIABLE _jolt_contact_patch_result
        OUTPUT_VARIABLE _jolt_contact_patch_stdout
        ERROR_VARIABLE _jolt_contact_patch_stderr
    )
    if(NOT _jolt_contact_patch_result EQUAL 0)
        message(FATAL_ERROR
            "Failed to apply the Jolt 5.6.0 contact-solved patch. "
            "${_jolt_contact_patch_stdout} ${_jolt_contact_patch_stderr}")
    endif()
endif()
set_property(TARGET Jolt PROPERTY POSITION_INDEPENDENT_CODE ON)

if(MSVC)
	set(SVDLL_SOURCES
		${SVDLL_SOURCES}
		hl.def)
endif()

add_library (${SVDLL_LIBRARY} SHARED ${SVDLL_SOURCES})
target_link_libraries(${SVDLL_LIBRARY} vcs_info Jolt)
if(UNIX AND NOT APPLE)
    set_target_properties(${SVDLL_LIBRARY} PROPERTIES
        BUILD_RPATH "$ORIGIN/../..;$<TARGET_FILE_DIR:Jolt>"
        INSTALL_RPATH "$ORIGIN/../.."
    )
endif()

set_target_properties (${SVDLL_LIBRARY} PROPERTIES
	POSITION_INDEPENDENT_CODE 1
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
)

if(APPLE AND NOT "${SERVER_LIBRARY_NAME_OSX}" STREQUAL "")
	# on Apple platforms we always use gamedll_osx liblist/gameinfo key, if it's set
	set(SVDLL_NAME "${SERVER_LIBRARY_NAME_OSX}")
elseif(NOT WIN32 AND NOT "${SERVER_LIBRARY_NAME_LINUX}" STREQUAL "")
	# on non-Windows platforms we use gamedll_linux liblist/gameinfo key, if it's set
	set(SVDLL_NAME "${SERVER_LIBRARY_NAME_LINUX}")
else()
	# on Windows or if no gamedll_osx or gamedll_linux is set, use default gamedll key
	set(SVDLL_NAME "${SERVER_LIBRARY_NAME}")
endif()

set_target_postfix_with_name(${SVDLL_LIBRARY} ${SVDLL_NAME})

if(HAVE_LTO)
	set_property(TARGET ${SVDLL_LIBRARY} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

if(XASH_PS4)
	# signed module and names of its functions, see cmake/PS4.cmake
	ps4_add_module(${SVDLL_LIBRARY} "${GAMEDIR}/${SERVER_INSTALL_DIR}/")
else()
	install(TARGETS ${SVDLL_LIBRARY}
		RUNTIME DESTINATION "${GAMEDIR}/${SERVER_INSTALL_DIR}/"
		LIBRARY DESTINATION "${GAMEDIR}/${SERVER_INSTALL_DIR}/"
		PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
			GROUP_READ GROUP_EXECUTE
			WORLD_READ WORLD_EXECUTE)
endif()

if(CMAKE_BUILD_TYPE MATCHES "Release" AND NOT WIN32 AND NOT XASH_PS4)
	if(APPLE)
		# Apple strip treats -s as a symbol list file, -x keeps exported symbols
		set(STRIP_FLAGS -x)
	else()
		set(STRIP_FLAGS -s)
	endif()
	add_custom_command(TARGET ${SVDLL_LIBRARY}
			POST_BUILD DEPENDS ${SVDLL_LIBRARY}
			COMMAND ${CMAKE_STRIP} ${STRIP_FLAGS} $<TARGET_FILE:${SVDLL_LIBRARY}>)
endif()
