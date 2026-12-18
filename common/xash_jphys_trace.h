/*
 * Shared continuous SAT traces for JPhys convex-piece brush models.
 *
 * The server and client both use this routine for GoldSrc PMove clipping.
 * Jolt remains responsible for rigid-body simulation and solver contacts;
 * this code only answers the player-hull-vs-dynamic-brush trace query.
 */
#pragma once

#include "xash_jphys.h"

#include <algorithm>
#include <cmath>
#include <cfloat>
#include <stdint.h>
#include <vector>

namespace XASHJPhysTrace
{
	struct Vec3
	{
		float x, y, z;
		Vec3() : x( 0.0f ), y( 0.0f ), z( 0.0f ) {}
		Vec3( float X, float Y, float Z ) : x( X ), y( Y ), z( Z ) {}
		Vec3 operator+( const Vec3 &v ) const { return Vec3( x + v.x, y + v.y, z + v.z ); }
		Vec3 operator-( const Vec3 &v ) const { return Vec3( x - v.x, y - v.y, z - v.z ); }
		Vec3 operator*( float s ) const { return Vec3( x * s, y * s, z * s ); }
	};

	struct Face
	{
		Vec3 normal;
		float dist;
		std::vector<uint32_t> indices;
		Face() : dist( 0.0f ) {}
	};

	struct Piece
	{
		std::vector<Vec3> points;
		std::vector<Face> faces;
	};

	struct Model
	{
		uint32_t modelIndex;
		Vec3 bakedCenterOfMass;
		std::vector<Piece> pieces;
		Model() : modelIndex( 0 ), bakedCenterOfMass() {}
	};

	struct Result
	{
		bool hit;
		bool startSolid;
		bool allSolid;
		float fraction;
		Vec3 endPosition;
		Vec3 normal;
		float planeDistance;

		Result()
			: hit( false ), startSolid( false ), allSolid( false ),
			  fraction( 1.0f ), endPosition(), normal(), planeDistance( 0.0f )
		{
		}
	};

	struct PieceInterval
	{
		float enter;
		float leave;
		bool startInside;
		bool endInside;
		float normal[3];
		float planeDistance;
		float startDepth;

		PieceInterval()
			: enter( 0.0f ), leave( 1.0f ), startInside( false ),
			  endInside( false ), planeDistance( 0.0f ), startDepth( FLT_MAX )
		{
			normal[0] = normal[1] = normal[2] = 0.0f;
		}
	};

	struct SATState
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
		float startAlignment;

		SATState()
			: enter( -FLT_MAX ), leave( FLT_MAX ), startInside( true ),
			  endInside( true ), valid( true ), enterPlaneDistance( 0.0f ),
			  startPlaneDistance( 0.0f ), startDepth( FLT_MAX ),
			  startAlignment( -FLT_MAX )
		{
			for( int axis = 0; axis < 3; ++axis )
			{
				enterNormal[axis] = 0.0f;
				startNormal[axis] = 0.0f;
			}
		}
	};

	inline float Dot( const Vec3 &a, const Vec3 &b )
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	inline Vec3 Cross( const Vec3 &a, const Vec3 &b )
	{
		return Vec3(
			a.y * b.z - a.z * b.y,
			a.z * b.x - a.x * b.z,
			a.x * b.y - a.y * b.x );
	}

	inline float LengthSq( const Vec3 &v )
	{
		return Dot( v, v );
	}

	inline Vec3 Normalize( const Vec3 &v )
	{
		const float lengthSq = LengthSq( v );
		if( !std::isfinite( lengthSq ) || lengthSq < 1.0e-10f )
			return Vec3();
		return v * ( 1.0f / std::sqrt( lengthSq ) );
	}

	/* The quaternion order is Jolt's x, y, z, w and matches JPhys angles. */
	inline void QuaternionFromAngles( const float angles[3], float q[4] )
	{
		const float toRadians = 0.01745329251994329577f;
		const float hp = angles[0] * toRadians * 0.5f;
		const float hy = angles[1] * toRadians * 0.5f;
		const float hr = angles[2] * toRadians * 0.5f;
		const float sp = std::sin( hp ), cp = std::cos( hp );
		const float sy = std::sin( hy ), cy = std::cos( hy );
		const float sr = std::sin( hr ), cr = std::cos( hr );

		q[0] = sr * cp * cy - cr * sp * sy;
		q[1] = cr * sp * cy + sr * cp * sy;
		q[2] = cr * cp * sy - sr * sp * cy;
		q[3] = cr * cp * cy + sr * sp * sy;

		const float lengthSq =
			q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
		if( !std::isfinite( lengthSq ) || lengthSq < 1.0e-12f )
		{
			q[0] = q[1] = q[2] = 0.0f;
			q[3] = 1.0f;
			return;
		}
		const float invLength = 1.0f / std::sqrt( lengthSq );
		for( int i = 0; i < 4; ++i )
			q[i] *= invLength;
	}

	inline Vec3 Rotate( const float q[4], const Vec3 &v )
	{
		const Vec3 qv( q[0], q[1], q[2] );
		const Vec3 t = Cross( qv, v ) * 2.0f;
		return v + t * q[3] + Cross( qv, t );
	}

	inline bool LoadModel(
		const unsigned char *data,
		size_t length,
		uint32_t modelIndex,
		Model &outModel )
	{
		if( !data || length == 0 )
			return false;

		uint32_t pieceCount = 0;
		const unsigned char *modelHeader = NULL;
		const unsigned char *pieceData = XASH_Jphys_FindModel(
			data, length, modelIndex, &pieceCount, &modelHeader );
		if( !pieceData || !modelHeader || pieceCount == 0 ||
			pieceCount > XASH_JPHYS_MAX_PIECES_PER_MODEL )
			return false;

		const size_t dataOffset = static_cast<size_t>( pieceData - data );
		if( dataOffset > length )
			return false;

		Model candidate;
		candidate.modelIndex = modelIndex;
		candidate.bakedCenterOfMass = Vec3(
			XASH_Jphys_ReadF32LE( modelHeader + 44 ),
			XASH_Jphys_ReadF32LE( modelHeader + 48 ),
			XASH_Jphys_ReadF32LE( modelHeader + 52 ) );
		if( !std::isfinite( candidate.bakedCenterOfMass.x ) ||
			!std::isfinite( candidate.bakedCenterOfMass.y ) ||
			!std::isfinite( candidate.bakedCenterOfMass.z ) )
			return false;
		candidate.pieces.reserve( pieceCount );
		size_t cursor = dataOffset;
		for( uint32_t pieceIndex = 0; pieceIndex < pieceCount; ++pieceIndex )
		{
			if( cursor > length || length - cursor < XASH_JPHYS_PIECE_HEADER_SIZE )
				return false;
			const uint32_t pointCount = XASH_Jphys_ReadU32LE( data + cursor );
			const uint32_t faceCount = XASH_Jphys_ReadU32LE( data + cursor + 4 );
			cursor += XASH_JPHYS_PIECE_HEADER_SIZE;
			if( pointCount < 4 || pointCount > XASH_JPHYS_MAX_POINTS_PER_PIECE ||
				faceCount < 4 || faceCount > XASH_JPHYS_MAX_FACES_PER_PIECE )
				return false;

			const size_t pointBytes = static_cast<size_t>( pointCount ) * 12u;
			if( cursor > length || pointBytes > length - cursor )
				return false;

			Piece piece;
			piece.points.reserve( pointCount );
			for( uint32_t point = 0; point < pointCount; ++point )
			{
				const unsigned char *p = data + cursor + static_cast<size_t>( point ) * 12u;
				const Vec3 v(
					XASH_Jphys_ReadF32LE( p ),
					XASH_Jphys_ReadF32LE( p + 4 ),
					XASH_Jphys_ReadF32LE( p + 8 ) );
				if( !std::isfinite( v.x ) || !std::isfinite( v.y ) || !std::isfinite( v.z ) )
					return false;
				piece.points.push_back( v );
			}
			cursor += pointBytes;
			piece.faces.reserve( faceCount );

			for( uint32_t faceIndex = 0; faceIndex < faceCount; ++faceIndex )
			{
				if( cursor > length || length - cursor < XASH_JPHYS_FACE_HEADER_SIZE )
					return false;
				const unsigned char *faceData = data + cursor;
				const uint32_t vertexCount = XASH_Jphys_ReadU32LE( faceData );
				if( vertexCount < 3 || vertexCount > pointCount )
					return false;
				const size_t indexBytes = static_cast<size_t>( vertexCount ) * 4u;
				if( XASH_JPHYS_FACE_HEADER_SIZE + indexBytes > length - cursor )
					return false;

				Face face;
				face.normal = Vec3(
					XASH_Jphys_ReadF32LE( faceData + 4 ),
					XASH_Jphys_ReadF32LE( faceData + 8 ),
					XASH_Jphys_ReadF32LE( faceData + 12 ) );
				face.dist = XASH_Jphys_ReadF32LE( faceData + 16 );
				if( !std::isfinite( face.normal.x ) ||
					!std::isfinite( face.normal.y ) ||
					!std::isfinite( face.normal.z ) ||
					!std::isfinite( face.dist ) ||
					LengthSq( face.normal ) < 0.5f ||
					LengthSq( face.normal ) > 1.5f )
					return false;

				face.indices.reserve( vertexCount );
				for( uint32_t vertex = 0; vertex < vertexCount; ++vertex )
				{
					const uint32_t index = XASH_Jphys_ReadU32LE(
						faceData + XASH_JPHYS_FACE_HEADER_SIZE + static_cast<size_t>( vertex ) * 4u );
					if( index >= pointCount )
						return false;
					face.indices.push_back( index );
				}
				cursor += XASH_JPHYS_FACE_HEADER_SIZE + indexBytes;
				piece.faces.push_back( face );
			}
			candidate.pieces.push_back( piece );
		}
		outModel = candidate;
		return true;
	}

	inline bool TestSATAxis(
		const Vec3 &axisInput,
		const Vec3 *worldPoints,
		size_t worldPointCount,
		const Vec3 &boxCenterStart,
		const Vec3 &boxHalfExtents,
		const Vec3 &movement,
		SATState &state )
	{
		const Vec3 axis = Normalize( axisInput );
		if( LengthSq( axis ) < 0.5f )
			return true;

		float polyMin = FLT_MAX;
		float polyMax = -FLT_MAX;
		for( size_t i = 0; i < worldPointCount; ++i )
		{
			const float projection = Dot( worldPoints[i], axis );
			polyMin = (std::min)( polyMin, projection );
			polyMax = (std::max)( polyMax, projection );
		}

		const float radius =
			std::fabs( axis.x ) * boxHalfExtents.x +
			std::fabs( axis.y ) * boxHalfExtents.y +
			std::fabs( axis.z ) * boxHalfExtents.z;
		const float lower = polyMin - radius;
		const float upper = polyMax + radius;
		const float startProjection = Dot( boxCenterStart, axis );
		const float movementProjection = Dot( movement, axis );
		const float endProjection = startProjection + movementProjection;
		const float epsilon = 0.0005f;

		const bool startOverlap =
			startProjection >= lower - epsilon && startProjection <= upper + epsilon;
		const bool endOverlap =
			endProjection >= lower - epsilon && endProjection <= upper + epsilon;
		state.startInside = state.startInside && startOverlap;
		state.endInside = state.endInside && endOverlap;

		if( startOverlap )
		{
			const float overlapLow = startProjection - lower;
			const float overlapHigh = upper - startProjection;
			const float depth = (std::min)( overlapLow, overlapHigh );
			const bool chooseNegative =
				overlapLow < overlapHigh ||
				( std::fabs( overlapLow - overlapHigh ) <= epsilon &&
					movementProjection < 0.0f );
			const Vec3 candidateNormal = chooseNegative
				? axis * -1.0f : axis;
			const float candidatePlaneDistance = chooseNegative
				? -polyMin : polyMax;
			const float alignment = Dot( candidateNormal, movement );
			const bool shallower = depth < state.startDepth - epsilon;
			const bool tiedAndBetterAligned =
				std::fabs( depth - state.startDepth ) <= epsilon &&
				alignment > state.startAlignment + 0.000001f;
			if( shallower || tiedAndBetterAligned )
			{
				state.startDepth = depth;
				state.startAlignment = alignment;
				state.startNormal[0] = candidateNormal.x;
				state.startNormal[1] = candidateNormal.y;
				state.startNormal[2] = candidateNormal.z;
				state.startPlaneDistance = candidatePlaneDistance;
			}
		}

		if( std::fabs( movementProjection ) < 0.000001f )
		{
			if( !startOverlap )
				state.valid = false;
			return state.valid;
		}

		float nearFraction, farFraction, nearSign, planeDistance;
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

	inline bool TracePiece(
		const Piece &piece,
		const float quaternion[4],
		const Vec3 &entityOrigin,
		const Vec3 &boxCenterStart,
		const Vec3 &boxHalfExtents,
		const Vec3 &movement,
		PieceInterval &interval )
	{
		if( piece.points.size() < 4 ||
			piece.points.size() > XASH_JPHYS_MAX_POINTS_PER_PIECE ||
			piece.faces.size() < 4 ||
			piece.faces.size() > XASH_JPHYS_MAX_FACES_PER_PIECE )
			return false;
		Vec3 worldPoints[XASH_JPHYS_MAX_POINTS_PER_PIECE];
		const size_t worldPointCount = piece.points.size();
		for( size_t i = 0; i < worldPointCount; ++i )
			worldPoints[i] = entityOrigin + Rotate( quaternion, piece.points[i] );

		SATState state;
		const Vec3 worldAxes[3] = {
			Vec3( 1.0f, 0.0f, 0.0f ),
			Vec3( 0.0f, 1.0f, 0.0f ),
			Vec3( 0.0f, 0.0f, 1.0f )
		};

		for( int axis = 0; axis < 3; ++axis )
			if( !TestSATAxis( worldAxes[axis], worldPoints, worldPointCount, boxCenterStart,
				boxHalfExtents, movement, state ) )
				return false;

		for( size_t faceIndex = 0; faceIndex < piece.faces.size(); ++faceIndex )
		{
			const Vec3 normal = Rotate( quaternion, piece.faces[faceIndex].normal );
			if( !TestSATAxis( normal, worldPoints, worldPointCount, boxCenterStart,
				boxHalfExtents, movement, state ) )
				return false;

			const Face &face = piece.faces[faceIndex];
			for( size_t edgeIndex = 0; edgeIndex < face.indices.size(); ++edgeIndex )
			{
				const uint32_t indexA = face.indices[edgeIndex];
				const uint32_t indexB = face.indices[( edgeIndex + 1 ) % face.indices.size()];
				const Vec3 edge = worldPoints[indexB] - worldPoints[indexA];
				for( int boxAxis = 0; boxAxis < 3; ++boxAxis )
				{
					const Vec3 separatingAxis = Cross( edge, worldAxes[boxAxis] );
					if( !TestSATAxis( separatingAxis, worldPoints, worldPointCount, boxCenterStart,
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

	inline bool Trace(
		const Model &model,
		const float quaternion[4],
		const float entityOrigin[3],
		const float *start,
		const float *mins,
		const float *maxs,
		const float *end,
		Result &result )
	{
		result = Result();
		if( model.pieces.empty() ||
			model.pieces.size() > XASH_JPHYS_MAX_PIECES_PER_MODEL ||
			!quaternion || !entityOrigin || !start || !mins || !maxs || !end )
			return false;

		for( int axis = 0; axis < 3; ++axis )
		{
			if( !std::isfinite( quaternion[axis] ) ||
				!std::isfinite( entityOrigin[axis] ) ||
				!std::isfinite( start[axis] ) ||
				!std::isfinite( mins[axis] ) ||
				!std::isfinite( maxs[axis] ) ||
				!std::isfinite( end[axis] ) ||
				maxs[axis] < mins[axis] )
				return false;
		}
		if( !std::isfinite( quaternion[3] ) )
			return false;

		const Vec3 origin( entityOrigin[0], entityOrigin[1], entityOrigin[2] );
		const Vec3 hullMins( mins[0], mins[1], mins[2] );
		const Vec3 hullMaxs( maxs[0], maxs[1], maxs[2] );
		const Vec3 movement( end[0] - start[0], end[1] - start[1], end[2] - start[2] );
		const Vec3 centerOffset = ( hullMins + hullMaxs ) * 0.5f;
		const Vec3 halfExtents = ( hullMaxs - hullMins ) * 0.5f;
		const Vec3 originalCenter(
			start[0] + centerOffset.x,
			start[1] + centerOffset.y,
			start[2] + centerOffset.z );

		bool haveDeepest = false;
		bool haveSupport = false;
		PieceInterval deepest;
		PieceInterval support;
		float deepestDepth = 0.0f;
		float supportDepth = 0.0f;
		Vec3 tangentTouchNormal;
		for( size_t i = 0; i < model.pieces.size(); ++i )
		{
			PieceInterval interval;
			if( !TracePiece( model.pieces[i], quaternion, origin,
				originalCenter, halfExtents, movement, interval ) ||
				!interval.startInside )
				continue;

			if( interval.startDepth <= 0.001f )
			{
				const Vec3 contactNormal(
					interval.normal[0], interval.normal[1], interval.normal[2] );
				// A zero-depth contact blocks movement into the surface, but
				// should not snag a parallel or separating sweep at fraction 0.
				if( Dot( contactNormal, movement ) >= -0.001f )
					tangentTouchNormal = tangentTouchNormal + contactNormal;
				continue;
			}

			if( !haveDeepest || interval.startDepth > deepestDepth )
			{
				deepest = interval;
				deepestDepth = interval.startDepth;
				haveDeepest = true;
			}
			if( interval.normal[2] > 0.70f &&
				( !haveSupport || interval.startDepth > supportDepth ) )
			{
				support = interval;
				supportDepth = interval.startDepth;
				haveSupport = true;
			}
		}

		Vec3 castCenter = originalCenter;
		const bool shallowSupport = haveSupport && supportDepth <= 4.0f &&
			( !haveDeepest || deepestDepth <= supportDepth + 0.001f );
		if( shallowSupport && movement.z < -0.001f )
		{
			result.hit = true;
			result.startSolid = true;
			result.allSolid = false;
			result.fraction = 0.0f;
			result.endPosition = Vec3( start[0], start[1], start[2] );
			result.normal = Vec3( support.normal[0], support.normal[1], support.normal[2] );
			result.planeDistance = support.planeDistance;
			return true;
		}
		if( shallowSupport )
		{
			castCenter = castCenter +
				Vec3( support.normal[0], support.normal[1], support.normal[2] ) *
				( supportDepth + 0.02f );
		}
		else if( haveDeepest && deepestDepth > 1.0f )
		{
			result.startSolid = true;
			result.fraction = 1.0f;
			result.endPosition = Vec3( end[0], end[1], end[2] );
			result.normal = Vec3( deepest.normal[0], deepest.normal[1], deepest.normal[2] );
			result.planeDistance = deepest.planeDistance;

			const Vec3 endCenter(
				end[0] + centerOffset.x,
				end[1] + centerOffset.y,
				end[2] + centerOffset.z );
			for( size_t i = 0; i < model.pieces.size(); ++i )
			{
				PieceInterval endInterval;
				if( TracePiece( model.pieces[i], quaternion, origin,
					endCenter, halfExtents, Vec3(), endInterval ) &&
					endInterval.startInside && endInterval.startDepth > 0.001f )
				{
					result.hit = true;
					result.allSolid = true;
					result.fraction = 0.0f;
					result.endPosition = Vec3( start[0], start[1], start[2] );
					break;
				}
			}
			return true;
		}
		else if( haveDeepest )
		{
			castCenter = castCenter +
				Vec3( deepest.normal[0], deepest.normal[1], deepest.normal[2] ) *
				( deepestDepth + 0.02f );
		}

		const Vec3 touchNormal = Normalize( tangentTouchNormal );
		if( LengthSq( touchNormal ) > 0.5f )
			castCenter = castCenter + touchNormal * 0.02f;

		PieceInterval intervals[XASH_JPHYS_MAX_PIECES_PER_MODEL];
		size_t intervalCount = 0;
		for( size_t i = 0; i < model.pieces.size(); ++i )
		{
			PieceInterval interval;
			if( TracePiece( model.pieces[i], quaternion, origin,
				castCenter, halfExtents, movement, interval ) )
				intervals[intervalCount++] = interval;
		}
		if( intervalCount == 0 )
		{
			result.endPosition = Vec3( end[0], end[1], end[2] );
			return true;
		}

		bool startSolid = false;
		bool hasNearestStart = false;
		PieceInterval nearestStart;
		for( size_t i = 0; i < intervalCount; ++i )
		{
			if( intervals[i].startInside && intervals[i].startDepth > 0.001f )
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
				intervals, intervals + intervalCount,
				[]( const PieceInterval &a, const PieceInterval &b )
				{
					return a.enter < b.enter;
				} );
			float coveredUntil = 0.0f;
			for( size_t i = 0; i < intervalCount; ++i )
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
			result.endPosition = result.allSolid
				? Vec3( start[0], start[1], start[2] )
				: Vec3( end[0], end[1], end[2] );
			if( hasNearestStart )
			{
				result.normal = Vec3(
					nearestStart.normal[0], nearestStart.normal[1], nearestStart.normal[2] );
				result.planeDistance = nearestStart.planeDistance;
			}
			return true;
		}

		const PieceInterval *firstHit = NULL;
		for( size_t i = 0; i < intervalCount; ++i )
			if( !firstHit || intervals[i].enter < firstHit->enter )
				firstHit = &intervals[i];
		if( firstHit && firstHit->enter >= 0.0f && firstHit->enter <= 1.0f )
		{
			result.hit = true;
			result.fraction = firstHit->enter;
			result.endPosition = Vec3(
				start[0] + movement.x * firstHit->enter,
				start[1] + movement.y * firstHit->enter,
				start[2] + movement.z * firstHit->enter );
			result.normal = Vec3(
				firstHit->normal[0], firstHit->normal[1], firstHit->normal[2] );
			result.planeDistance = firstHit->planeDistance;
		}
		else
		{
			result.endPosition = Vec3( end[0], end[1], end[2] );
		}
		return true;
	}
}
