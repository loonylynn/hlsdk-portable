/*
 * Client prediction for Xash SOLID_CUSTOM dynamic brush entities.
 *
 * The client does not create a second rigid-body simulation. It loads the
 * exact same versioned .jphys convex pieces as the server and performs a
 * continuous SAT sweep against their pre-baked polygon topology.
 */

#include "cl_dll.h"
#include "pm_defs.h"
#include "../common/xash_jphys.h"
#include "../common/xash_jphys_builder.h"
#include "../common/xash_jphys_trace.h"

#include <algorithm>
#include <cmath>
#include <float.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <utility>
#include <vector>

namespace
{
	using HUDVec3 = XASHJPhysTrace::Vec3;
	using HUDJPhysFace = XASHJPhysTrace::Face;
	using HUDJPhysPiece = XASHJPhysTrace::Piece;
	using HUDJPhysModel = XASHJPhysTrace::Model;

	struct HUDPhysboxTraceResult
	{
		bool hit;
		bool startSolid;
		bool allSolid;
		float fraction;
		float endPosition[3];
		float normal[3];
		float planeDistance;

		HUDPhysboxTraceResult()
			: hit( false ),
			  startSolid( false ),
			  allSolid( false ),
			  fraction( 1.0f ),
			  planeDistance( 0.0f )
		{
			for( int axis = 0; axis < 3; ++axis )
			{
				endPosition[axis] = 0.0f;
				normal[axis] = 0.0f;
			}
		}
	};

	static std::string g_jphysLevelName;
	static std::vector<unsigned char> g_jphysSidecarData;
	static std::vector<HUDJPhysModel> g_jphysModels;
	static bool g_jphysLoadAttempted = false;
	static bool g_jphysAvailable = false;

	static void HUD_ClearJphysCache()
	{
		g_jphysSidecarData.clear();
		g_jphysModels.clear();
		g_jphysLoadAttempted = false;
		g_jphysAvailable = false;
	}

	static bool HUD_GetMapBaseName( std::string &mapName )
	{
		if( !gEngfuncs.pfnGetLevelName )
			return false;
		const char *levelName = gEngfuncs.pfnGetLevelName();
		if( !levelName || !levelName[0] )
			return false;

		mapName.assign( levelName );
		const size_t slash = mapName.find_last_of( "/\\" );
		if( slash != std::string::npos )
			mapName = mapName.substr( slash + 1 );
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
				return false;
		}
		return true;
	}

	static bool HUD_TryLoadJphysFile(
		const char *path,
		uint32_t bspLength,
		uint32_t bspCRC )
	{
		int sidecarLength = 0;
		byte *sidecarBytes = gEngfuncs.COM_LoadFile( path, 5, &sidecarLength );
		if( !sidecarBytes )
			return false;
		if( sidecarLength < static_cast<int>( XASH_JPHYS_HEADER_SIZE ) ||
			static_cast<uint32_t>( sidecarLength ) > XASH_JPHYS_MAX_FILE_BYTES )
		{
			gEngfuncs.COM_FreeFile( sidecarBytes );
			return false;
		}

		std::vector<unsigned char> candidate(
			sidecarBytes, sidecarBytes + static_cast<size_t>( sidecarLength ) );
		gEngfuncs.COM_FreeFile( sidecarBytes );
		if( !XASH_Jphys_Validate(
			candidate.data(), candidate.size(), bspLength, bspCRC ) )
			return false;

		g_jphysSidecarData.swap( candidate );
		g_jphysAvailable = true;
		return true;
	}

	static bool HUD_LoadJphysSidecar()
	{
		std::string levelName;
		if( !HUD_GetMapBaseName( levelName ) )
			return false;

		if( levelName != g_jphysLevelName )
		{
			HUD_ClearJphysCache();
			g_jphysLevelName = levelName;
		}
		if( g_jphysLoadAttempted )
			return g_jphysAvailable;
		g_jphysLoadAttempted = true;

		if( !gEngfuncs.COM_LoadFile || !gEngfuncs.COM_FreeFile )
			return false;

		char bspPath[96];
		char sidecarPath[96];
		char cachePath[112];
		snprintf( bspPath, sizeof( bspPath ), "maps/%s.bsp", levelName.c_str() );
		snprintf( sidecarPath, sizeof( sidecarPath ), "maps/%s.jphys", levelName.c_str() );
		snprintf( cachePath, sizeof( cachePath ), "cache/maps/%s.jphys", levelName.c_str() );

		int bspLength = 0;
		byte *bspBytes = gEngfuncs.COM_LoadFile( bspPath, 5, &bspLength );
		if( !bspBytes || bspLength <= 0 ||
			static_cast<uint64_t>( bspLength ) > 0xFFFFFFFFu )
		{
			if( bspBytes )
				gEngfuncs.COM_FreeFile( bspBytes );
			return false;
		}

		const uint32_t bspByteSize = static_cast<uint32_t>( bspLength );
		const uint32_t bspCRC = XASH_Jphys_CRC32(
			bspBytes, static_cast<size_t>( bspLength ) );

		if( HUD_TryLoadJphysFile( sidecarPath, bspByteSize, bspCRC ) ||
			HUD_TryLoadJphysFile( cachePath, bspByteSize, bspCRC ) )
		{
			gEngfuncs.COM_FreeFile( bspBytes );
			return true;
		}

		std::vector<unsigned char> generatedData;
		std::string diagnostic;
		const bool generated = XASH_Jphys_BuildFromBSP(
			bspBytes, static_cast<size_t>( bspLength ), generatedData, diagnostic );
		gEngfuncs.COM_FreeFile( bspBytes );
		if( !generated ||
			!XASH_Jphys_Validate(
				generatedData.data(), generatedData.size(), bspByteSize, bspCRC ) )
		{
			if( gEngfuncs.Con_Printf )
				gEngfuncs.Con_Printf(
					"[Jolt physbox] Client BSP collision generation failed; using conservative prediction fallback.\n%s",
					diagnostic.empty() ? "No builder diagnostic was returned.\n" : diagnostic.c_str()
				);
			return false;
		}

		g_jphysSidecarData.swap( generatedData );
		g_jphysAvailable = true;
		return true;
	}

	static const HUDJPhysModel *HUD_GetJphysModel( int modelIndex )
	{
		if( modelIndex <= 0 || !HUD_LoadJphysSidecar() )
			return NULL;
		for( size_t i = 0; i < g_jphysModels.size(); ++i )
			if( g_jphysModels[i].modelIndex == modelIndex )
				return &g_jphysModels[i];

		uint32_t pieceCount = 0;
		const unsigned char *modelHeader = NULL;
		const unsigned char *pieceData = XASH_Jphys_FindModel(
			g_jphysSidecarData.data(),
			g_jphysSidecarData.size(),
			static_cast<uint32_t>( modelIndex ),
			&pieceCount,
			&modelHeader
		);
		if( !pieceData || !modelHeader || pieceCount == 0 )
			return NULL;

		HUDJPhysModel model;
		model.modelIndex = modelIndex;
		const unsigned char *cursor = pieceData;
		for( uint32_t pieceIndex = 0; pieceIndex < pieceCount; ++pieceIndex )
		{
			const uint32_t pointCount = XASH_Jphys_ReadU32LE( cursor );
			const uint32_t faceCount = XASH_Jphys_ReadU32LE( cursor + 4 );
			cursor += XASH_JPHYS_PIECE_HEADER_SIZE;

			HUDJPhysPiece piece;
			piece.points.reserve( pointCount );
			for( uint32_t pointIndex = 0; pointIndex < pointCount; ++pointIndex )
			{
				piece.points.push_back( HUDVec3(
					XASH_Jphys_ReadF32LE( cursor + static_cast<size_t>( pointIndex ) * 12 + 0 ),
					XASH_Jphys_ReadF32LE( cursor + static_cast<size_t>( pointIndex ) * 12 + 4 ),
					XASH_Jphys_ReadF32LE( cursor + static_cast<size_t>( pointIndex ) * 12 + 8 )
				) );
			}
			cursor += static_cast<size_t>( pointCount ) * 12u;

			piece.faces.reserve( faceCount );
			for( uint32_t faceIndex = 0; faceIndex < faceCount; ++faceIndex )
			{
				HUDJPhysFace face;
				const uint32_t vertexCount = XASH_Jphys_ReadU32LE( cursor );
				face.normal = HUDVec3(
					XASH_Jphys_ReadF32LE( cursor + 4 ),
					XASH_Jphys_ReadF32LE( cursor + 8 ),
					XASH_Jphys_ReadF32LE( cursor + 12 ) );
				face.dist = XASH_Jphys_ReadF32LE( cursor + 16 );
				cursor += XASH_JPHYS_FACE_HEADER_SIZE;
				face.indices.reserve( vertexCount );
				for( uint32_t vertex = 0; vertex < vertexCount; ++vertex )
					face.indices.push_back( XASH_Jphys_ReadU32LE(
						cursor + static_cast<size_t>( vertex ) * 4u ) );
				cursor += static_cast<size_t>( vertexCount ) * 4u;
				piece.faces.push_back( std::move( face ) );
			}
			model.pieces.push_back( std::move( piece ) );
		}

		g_jphysModels.push_back( std::move( model ) );
		return &g_jphysModels.back();
	}

	static bool HUD_ParseInlineModelIndex( const model_t *model, int &modelIndex )
	{
		if( !model || model->name[0] != '*' || !model->name[1] )
			return false;
		char *end = NULL;
		const long value = strtol( model->name + 1, &end, 10 );
		if( !end || *end != '\0' || value <= 0 || value >= XASH_JPHYS_MAX_MODELS )
			return false;
		modelIndex = static_cast<int>( value );
		return true;
	}

	static void HUD_TraceJphysModel(
		const physent_t *pe,
		const HUDJPhysModel &model,
		const float *start,
		const float *mins,
		const float *maxs,
		const float *end,
		HUDPhysboxTraceResult &result )
	{
		for( int axis = 0; axis < 3; ++axis )
			result.endPosition[axis] = end[axis];

		float quaternion[4];
		XASHJPhysTrace::QuaternionFromAngles( pe->angles, quaternion );
		const float entityOrigin[3] = {
			pe->origin[0], pe->origin[1], pe->origin[2]
		};
		XASHJPhysTrace::Result sharedResult;
		if( !XASHJPhysTrace::Trace(
			model, quaternion, entityOrigin,
			start, mins, maxs, end, sharedResult ) )
			return;

		result.hit = sharedResult.hit;
		result.startSolid = sharedResult.startSolid;
		result.allSolid = sharedResult.allSolid;
		result.fraction = sharedResult.fraction;
		result.endPosition[0] = sharedResult.endPosition.x;
		result.endPosition[1] = sharedResult.endPosition.y;
		result.endPosition[2] = sharedResult.endPosition.z;
		result.normal[0] = sharedResult.normal.x;
		result.normal[1] = sharedResult.normal.y;
		result.normal[2] = sharedResult.normal.z;
		result.planeDistance = sharedResult.planeDistance;
	}

	/* Safe compatibility fallback for maps without a baked sidecar. */
	static void HUD_TraceCustomAABB(
		const physent_t *pe,
		const float *start,
		const float *mins,
		const float *maxs,
		const float *end,
		HUDPhysboxTraceResult &result )
	{
		for( int axis = 0; axis < 3; ++axis )
			result.endPosition[axis] = end[axis];

		float targetMins[3];
		float targetMaxs[3];
		float expandedMins[3];
		float expandedMaxs[3];
		float delta[3];
		bool startInside = true;
		bool endInside = true;

		for( int axis = 0; axis < 3; ++axis )
		{
			targetMins[axis] = pe->origin[axis] + pe->mins[axis];
			targetMaxs[axis] = pe->origin[axis] + pe->maxs[axis];
			if( !std::isfinite( targetMins[axis] ) ||
				!std::isfinite( targetMaxs[axis] ) ||
				!std::isfinite( start[axis] ) ||
				!std::isfinite( end[axis] ) ||
				!std::isfinite( mins[axis] ) ||
				!std::isfinite( maxs[axis] ) ||
				targetMaxs[axis] < targetMins[axis] ||
				maxs[axis] < mins[axis] )
				return;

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
			result.startSolid = true;
			result.allSolid = endInside;
			result.hit = endInside;
			result.fraction = endInside ? 0.0f : 1.0f;
			for( int axis = 0; axis < 3; ++axis )
				result.endPosition[axis] = endInside ? start[axis] : end[axis];
			return;
		}

		float enterFraction = -FLT_MAX;
		float leaveFraction = FLT_MAX;
		int enterAxis = -1;
		float enterNormal = 0.0f;
		for( int axis = 0; axis < 3; ++axis )
		{
			if( std::fabs( delta[axis] ) < 0.000001f )
			{
				if( start[axis] < expandedMins[axis] ||
					start[axis] > expandedMaxs[axis] )
					return;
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
			if( farFraction < leaveFraction )
				leaveFraction = farFraction;
			if( enterFraction > leaveFraction )
				return;
		}

		if( enterAxis < 0 || enterFraction < 0.0f ||
			enterFraction > 1.0f || leaveFraction < enterFraction )
			return;

		result.hit = true;
		result.fraction = enterFraction;
		for( int axis = 0; axis < 3; ++axis )
			result.endPosition[axis] = start[axis] + delta[axis] * enterFraction;
		result.normal[enterAxis] = enterNormal;
		result.planeDistance = enterNormal < 0.0f
			? -targetMins[enterAxis] : targetMaxs[enterAxis];
	}
}

extern "C" void DLLEXPORT HUD_ClipMoveToEntity(
	physent_t *pe,
	const float *start,
	float *mins,
	float *maxs,
	const float *end,
	pmtrace_t *trace )
{
	if( !trace )
		return;

	trace->allsolid = false;
	trace->startsolid = false;
	trace->inopen = true;
	trace->inwater = false;
	trace->fraction = 1.0f;
	for( int axis = 0; axis < 3; ++axis )
	{
		trace->endpos[axis] = end ? end[axis] : 0.0f;
		trace->plane.normal[axis] = 0.0f;
		trace->deltavelocity[axis] = 0.0f;
	}
	trace->plane.dist = 0.0f;
	trace->hitgroup = 0;
	/* pmtrace_t::ent is assigned by the engine as the physent-array index. */

	if( !pe || !start || !mins || !maxs || !end )
		return;

	HUDPhysboxTraceResult result;
	int modelIndex = 0;
	const HUDJPhysModel *model = NULL;
	if( HUD_ParseInlineModelIndex( pe->model, modelIndex ) )
		model = HUD_GetJphysModel( modelIndex );

	if( model )
		HUD_TraceJphysModel( pe, *model, start, mins, maxs, end, result );
	else
		HUD_TraceCustomAABB( pe, start, mins, maxs, end, result );

	trace->allsolid = result.allSolid;
	trace->startsolid = result.startSolid;
	trace->fraction = result.fraction;
	for( int axis = 0; axis < 3; ++axis )
	{
		trace->endpos[axis] = result.endPosition[axis];
		trace->plane.normal[axis] = result.normal[axis];
	}
	trace->plane.dist = result.planeDistance;
	trace->inopen = !result.allSolid;
}
