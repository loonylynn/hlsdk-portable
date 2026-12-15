/*
 * Conservative client-side prediction for Xash SOLID_CUSTOM entities.
 *
 * The authoritative server sweep uses the Jolt convex body. Client prediction
 * does not instantiate a second physics world; it uses the synchronized
 * physent bounds, which are updated from the Jolt body's rotated world AABB.
 */

#include "cl_dll.h"
#include "pm_defs.h"

#include <cmath>
#include <float.h>

namespace
{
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
			result.normal[nearestAxis] = nearestIsMin ? -1.0f : 1.0f;
			result.planeDistance = nearestIsMin
				? -targetMins[nearestAxis] : targetMaxs[nearestAxis];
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
	// pmtrace_t::ent is assigned by the engine as the physent-array index.

	if( !pe || !start || !mins || !maxs || !end )
		return;

	HUDPhysboxTraceResult result;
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
