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
	struct HUDVec3
	{
		float x, y, z;

		HUDVec3() : x( 0.0f ), y( 0.0f ), z( 0.0f ) {}
		HUDVec3( float inX, float inY, float inZ ) : x( inX ), y( inY ), z( inZ ) {}
		HUDVec3 operator+( const HUDVec3 &other ) const { return HUDVec3( x + other.x, y + other.y, z + other.z ); }
		HUDVec3 operator-( const HUDVec3 &other ) const { return HUDVec3( x - other.x, y - other.y, z - other.z ); }
		HUDVec3 operator*( float scale ) const { return HUDVec3( x * scale, y * scale, z * scale ); }
	};

	static float HUD_Dot( const HUDVec3 &a, const HUDVec3 &b )
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	static HUDVec3 HUD_Cross( const HUDVec3 &a, const HUDVec3 &b )
	{
		return HUDVec3(
			a.y * b.z - a.z * b.y,
			a.z * b.x - a.x * b.z,
			a.x * b.y - a.y * b.x );
	}

	static float HUD_LengthSq( const HUDVec3 &value )
	{
		return HUD_Dot( value, value );
	}

	static HUDVec3 HUD_Normalized( const HUDVec3 &value )
	{
		const float lengthSq = HUD_LengthSq( value );
		if( !std::isfinite( lengthSq ) || lengthSq < 1.0e-10f )
			return HUDVec3();
		const float inverseLength = 1.0f / std::sqrt( lengthSq );
		return value * inverseLength;
	}

	struct HUDJPhysFace
	{
		HUDVec3 normal;
		float dist;
		std::vector<uint32_t> indices;
	};

	struct HUDJPhysPiece
	{
		std::vector<HUDVec3> points;
		std::vector<HUDJPhysFace> faces;
	};

	struct HUDJPhysModel
	{
		int modelIndex;
		std::vector<HUDJPhysPiece> pieces;

		HUDJPhysModel() : modelIndex( 0 ) {}
	};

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

	struct HUDPieceInterval
	{
		float enter;
		float leave;
		bool startInside;
		bool endInside;
		float normal[3];
		float planeDistance;
		float startDepth;

		HUDPieceInterval()
			: enter( 0.0f ),
			  leave( 1.0f ),
			  startInside( false ),
			  endInside( false ),
			  planeDistance( 0.0f ),
			  startDepth( FLT_MAX )
		{
			normal[0] = normal[1] = normal[2] = 0.0f;
		}
	};

	struct HUDSATState
	{
		float enter;
		float leave;
		bool startInside;
		bool endInside;
		bool valid;
		float enterNormal[3];
		float enterPlaneDistance;
		float startNormal[3];
		float startPlaneDistance;
		float startDepth;

		HUDSATState()
			: enter( -FLT_MAX ),
			  leave( FLT_MAX ),
			  startInside( true ),
			  endInside( true ),
			  valid( true ),
			  enterPlaneDistance( 0.0f ),
			  startPlaneDistance( 0.0f ),
			  startDepth( FLT_MAX )
		{
			for( int axis = 0; axis < 3; ++axis )
			{
				enterNormal[axis] = 0.0f;
				startNormal[axis] = 0.0f;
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

	static void HUD_BuildQuaternion( const float *angles, float q[4] )
	{
		const float degreesToRadians = 0.01745329251994329577f;
		const float halfPitch = angles[0] * degreesToRadians * 0.5f;
		const float halfYaw = angles[1] * degreesToRadians * 0.5f;
		const float halfRoll = angles[2] * degreesToRadians * 0.5f;
		const float sp = std::sin( halfPitch );
		const float cp = std::cos( halfPitch );
		const float sy = std::sin( halfYaw );
		const float cy = std::cos( halfYaw );
		const float sr = std::sin( halfRoll );
		const float cr = std::cos( halfRoll );

		/* Keep exactly the same GoldSrc pitch/yaw/roll conversion as the server. */
		q[0] = sr * cp * cy - cr * sp * sy;
		q[1] = cr * sp * cy + sr * cp * sy;
		q[2] = cr * cp * sy - sr * sp * cy;
		q[3] = cr * cp * cy + sr * sp * sy;
		const float lengthSq =
			q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
		if( std::isfinite( lengthSq ) && lengthSq > 1.0e-12f )
		{
			const float inverseLength = 1.0f / std::sqrt( lengthSq );
			for( int axis = 0; axis < 4; ++axis )
				q[axis] *= inverseLength;
		}
	}

	static HUDVec3 HUD_RotateByQuaternion( const float q[4], const HUDVec3 &value )
	{
		const HUDVec3 qv( q[0], q[1], q[2] );
		const HUDVec3 t = HUD_Cross( qv, value ) * 2.0f;
		return value + t * q[3] + HUD_Cross( qv, t );
	}

	static bool HUD_TestSATAxis(
		const HUDVec3 &axisInput,
		const std::vector<HUDVec3> &worldPoints,
		const HUDVec3 &boxCenterStart,
		const HUDVec3 &boxHalfExtents,
		const HUDVec3 &movement,
		HUDSATState &state )
	{
		const HUDVec3 axis = HUD_Normalized( axisInput );
		if( HUD_LengthSq( axis ) < 0.5f )
			return true;

		float polyMin = FLT_MAX;
		float polyMax = -FLT_MAX;
		for( size_t i = 0; i < worldPoints.size(); ++i )
		{
			const float projection = HUD_Dot( worldPoints[i], axis );
			polyMin = (std::min)( polyMin, projection );
			polyMax = (std::max)( polyMax, projection );
		}

		const float radius =
			std::fabs( axis.x ) * boxHalfExtents.x +
			std::fabs( axis.y ) * boxHalfExtents.y +
			std::fabs( axis.z ) * boxHalfExtents.z;
		const float lower = polyMin - radius;
		const float upper = polyMax + radius;
		const float startProjection = HUD_Dot( boxCenterStart, axis );
		const float movementProjection = HUD_Dot( movement, axis );
		const float endProjection = startProjection + movementProjection;
		const float epsilon = 0.0005f;

		const bool startOverlap =
			startProjection >= lower - epsilon && startProjection <= upper + epsilon;
		const bool endOverlap =
			endProjection >= lower - epsilon && endProjection <= upper + epsilon;
		state.startInside = state.startInside && startOverlap;
		state.endInside = state.endInside && endOverlap;
		if( !startOverlap )
			state.startInside = false;

		if( startOverlap )
		{
			const float overlapLow = startProjection - lower;
			const float overlapHigh = upper - startProjection;
			const float depth = (std::min)( overlapLow, overlapHigh );
			if( depth < state.startDepth )
			{
				state.startDepth = depth;
				if( startProjection < ( lower + upper ) * 0.5f )
				{
					state.startNormal[0] = -axis.x;
					state.startNormal[1] = -axis.y;
					state.startNormal[2] = -axis.z;
					state.startPlaneDistance = -polyMin;
				}
				else
				{
					state.startNormal[0] = axis.x;
					state.startNormal[1] = axis.y;
					state.startNormal[2] = axis.z;
					state.startPlaneDistance = polyMax;
				}
			}
		}

		if( std::fabs( movementProjection ) < 0.000001f )
		{
			if( !startOverlap )
				state.valid = false;
			return state.valid;
		}

		float nearFraction;
		float farFraction;
		float nearSign;
		float planeDistance;
		if( movementProjection > 0.0f )
		{
			nearFraction = ( lower - startProjection ) / movementProjection;
			farFraction = ( upper - startProjection ) / movementProjection;
			nearSign = -1.0f;
			planeDistance = -polyMin;
		}
		else
		{
			nearFraction = ( upper - startProjection ) / movementProjection;
			farFraction = ( lower - startProjection ) / movementProjection;
			nearSign = 1.0f;
			planeDistance = polyMax;
		}

		if( nearFraction > state.enter )
		{
			state.enter = nearFraction;
			state.enterNormal[0] = axis.x * nearSign;
			state.enterNormal[1] = axis.y * nearSign;
			state.enterNormal[2] = axis.z * nearSign;
			state.enterPlaneDistance = planeDistance;
		}
		state.leave = (std::min)( state.leave, farFraction );
		if( state.enter > state.leave + epsilon )
			state.valid = false;
		return state.valid;
	}

	static bool HUD_TraceJphysPiece(
		const HUDJPhysPiece &piece,
		const float quaternion[4],
		const HUDVec3 &entityOrigin,
		const HUDVec3 &boxCenterStart,
		const HUDVec3 &boxHalfExtents,
		const HUDVec3 &movement,
		HUDPieceInterval &interval )
	{
		std::vector<HUDVec3> worldPoints;
		worldPoints.reserve( piece.points.size() );
		for( size_t i = 0; i < piece.points.size(); ++i )
			worldPoints.push_back(
				entityOrigin + HUD_RotateByQuaternion( quaternion, piece.points[i] ) );

		HUDSATState state;
		const HUDVec3 worldAxes[3] = {
			HUDVec3( 1.0f, 0.0f, 0.0f ),
			HUDVec3( 0.0f, 1.0f, 0.0f ),
			HUDVec3( 0.0f, 0.0f, 1.0f )
		};

		for( int axis = 0; axis < 3; ++axis )
			if( !HUD_TestSATAxis(
				worldAxes[axis], worldPoints, boxCenterStart,
				boxHalfExtents, movement, state ) )
				return false;

		for( size_t faceIndex = 0; faceIndex < piece.faces.size(); ++faceIndex )
		{
			const HUDVec3 normal = HUD_RotateByQuaternion(
				quaternion, piece.faces[faceIndex].normal );
			if( !HUD_TestSATAxis(
				normal, worldPoints, boxCenterStart,
				boxHalfExtents, movement, state ) )
				return false;

			const HUDJPhysFace &face = piece.faces[faceIndex];
			for( size_t edgeIndex = 0; edgeIndex < face.indices.size(); ++edgeIndex )
			{
				const uint32_t indexA = face.indices[edgeIndex];
				const uint32_t indexB = face.indices[( edgeIndex + 1 ) % face.indices.size()];
				const HUDVec3 edge = worldPoints[indexB] - worldPoints[indexA];
				for( int boxAxis = 0; boxAxis < 3; ++boxAxis )
				{
					const HUDVec3 separatingAxis = HUD_Cross( edge, worldAxes[boxAxis] );
					if( !HUD_TestSATAxis(
						separatingAxis, worldPoints, boxCenterStart,
						boxHalfExtents, movement, state ) )
						return false;
				}
			}
		}

		if( !state.valid || state.leave < 0.0f || state.enter > 1.0f )
			return false;

		interval.startInside = state.startInside;
		interval.endInside = state.endInside;
		interval.enter = (std::max)( 0.0f, state.enter );
		interval.leave = (std::min)( 1.0f, state.leave );
		interval.startDepth = state.startDepth;
		if( state.startInside )
		{
			for( int axis = 0; axis < 3; ++axis )
				interval.normal[axis] = state.startNormal[axis];
			interval.planeDistance = state.startPlaneDistance;
		}
		else
		{
			for( int axis = 0; axis < 3; ++axis )
				interval.normal[axis] = state.enterNormal[axis];
			interval.planeDistance = state.enterPlaneDistance;
		}
		return interval.enter <= interval.leave + 0.0005f;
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

		HUDVec3 entityOrigin( pe->origin[0], pe->origin[1], pe->origin[2] );
		HUDVec3 boxMins( mins[0], mins[1], mins[2] );
		HUDVec3 boxMaxs( maxs[0], maxs[1], maxs[2] );
		HUDVec3 movement( end[0] - start[0], end[1] - start[1], end[2] - start[2] );
		HUDVec3 boxCenterOffset = ( boxMins + boxMaxs ) * 0.5f;
		HUDVec3 boxHalfExtents = ( boxMaxs - boxMins ) * 0.5f;
		HUDVec3 boxCenterStart(
			start[0] + boxCenterOffset.x,
			start[1] + boxCenterOffset.y,
			start[2] + boxCenterOffset.z );
		float quaternion[4];
		HUD_BuildQuaternion( pe->angles, quaternion );

		std::vector<HUDPieceInterval> intervals;
		intervals.reserve( model.pieces.size() );
		for( size_t pieceIndex = 0; pieceIndex < model.pieces.size(); ++pieceIndex )
		{
			HUDPieceInterval interval;
			if( HUD_TraceJphysPiece(
				model.pieces[pieceIndex], quaternion, entityOrigin,
				boxCenterStart, boxHalfExtents, movement, interval ) )
				intervals.push_back( interval );
		}
		if( intervals.empty() )
			return;

		bool startSolid = false;
		bool hasNearestStart = false;
		HUDPieceInterval nearestStart;
		for( size_t i = 0; i < intervals.size(); ++i )
		{
			if( intervals[i].startInside )
			{
				startSolid = true;
				if( !hasNearestStart || intervals[i].startDepth < nearestStart.startDepth )
				{
					nearestStart = intervals[i];
					hasNearestStart = true;
				}
			}
		}

		if( startSolid )
		{
			std::sort(
				intervals.begin(), intervals.end(),
				[]( const HUDPieceInterval &a, const HUDPieceInterval &b )
				{
					return a.enter < b.enter;
				}
			);
			float coveredUntil = 0.0f;
			for( size_t i = 0; i < intervals.size(); ++i )
			{
				if( intervals[i].enter > coveredUntil + 0.001f )
					break;
				coveredUntil = (std::max)( coveredUntil, intervals[i].leave );
				if( coveredUntil >= 1.0f - 0.001f )
					break;
			}

			result.startSolid = true;
			result.allSolid = coveredUntil >= 1.0f - 0.001f;
			result.hit = result.allSolid;
			result.fraction = result.allSolid ? 0.0f : 1.0f;
			for( int axis = 0; axis < 3; ++axis )
			{
				result.endPosition[axis] = result.allSolid ? start[axis] : end[axis];
				if( hasNearestStart )
					result.normal[axis] = nearestStart.normal[axis];
			}
			if( hasNearestStart )
				result.planeDistance = nearestStart.planeDistance;
			return;
		}

		const HUDPieceInterval *firstHit = NULL;
		for( size_t i = 0; i < intervals.size(); ++i )
			if( !firstHit || intervals[i].enter < firstHit->enter )
				firstHit = &intervals[i];
		if( !firstHit || firstHit->enter < 0.0f || firstHit->enter > 1.0f )
			return;

		result.hit = true;
		result.fraction = firstHit->enter;
		const float movementComponents[3] = {
			movement.x, movement.y, movement.z
		};
		for( int axis = 0; axis < 3; ++axis )
		{
			result.endPosition[axis] =
				start[axis] + movementComponents[axis] * firstHit->enter;
			result.normal[axis] = firstHit->normal[axis];
		}
		result.planeDistance = firstHit->planeDistance;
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
