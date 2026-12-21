// Client-side env_fire smoke: 3-D Stable Fluids (Jos Stam, SIGGRAPH 1999).
//
// The use of a volumetric Stable Fluids solver for GoldSrc fire smoke is an
// independent design of this port. Source SDK code is used only as a reference
// for gameplay/effect lifecycle; no Source particle implementation is copied.
//
// Per solver step: external forces -> semi-Lagrangian advection -> implicit
// diffusion -> pressure projection. Smoke density is a separate scalar field.
//
// Emitters are dynamically allocated and identified by (entity index, generation)
// so an edict reused by a new fire cannot stop or overwrite an older smoke tail.
// Grid resolution adapts to emitter count and available memory. A shared solver
// work budget spreads updates over frames instead of rejecting emitters after 6.
//
// World collision is sampled from the client BSP via PM_PointContents and cached
// as a per-emitter solid-cell mask. The mask participates in advection, diffusion,
// pressure projection, injection, and rendering; it is not just a quad visibility
// test. Moving brush entities are not part of this static-world occupancy mask.

#include "hud.h"
#include "cl_util.h"
#include "parsemsg.h"
#include "triangleapi.h"
#include "env_fire_smoke.h"
#include "const.h"
#include "entity_types.h"
#include "r_efx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

extern vec3_t v_origin;

#define EFS_HIGH_NX 12
#define EFS_HIGH_NY 12
#define EFS_HIGH_NZ 20
#define EFS_HIGH_CELLS (EFS_HIGH_NX * EFS_HIGH_NY * EFS_HIGH_NZ)
#define EFS_FLOAT_FIELDS 13
#define EFS_MEMORY_BUDGET (20u * 1024u * 1024u)
#define EFS_RENDER_PER_EMITTER 48
#define EFS_MAX_RENDER_PUFFS 384
#define EFS_MAX_DLIGHTS_PER_FRAME 32
#define EFS_STEP 0.025f
#define EFS_FRAME_CAP 0.15f
#define EFS_MAX_ACCUMULATED_TIME 0.50f
#define EFS_MAX_STEP_DT 0.15f
#define EFS_SOLVER_WORK_PASSES 48
#define EFS_SOLVER_WORK_BUDGET (EFS_HIGH_CELLS * EFS_SOLVER_WORK_PASSES * 2u)
#define EFS_VISCOSITY 0.00075f
#define EFS_DENSITY_DIFFUSION 0.00035f
#define EFS_DISSIPATION 0.16f
#define EFS_TEMPERATURE_DIFFUSION 0.00020f
#define EFS_TEMPERATURE_DISSIPATION 0.85f
#define EFS_BUOYANCY 0.45f
#define EFS_VORTICITY_CONFINEMENT 0.12f
#define EFS_TAIL_SECONDS 14.0f
#define EFS_PLASMA             0x01
#define EFS_SMOKELESS          0x02
#define EFS_NO_GLOW            0x04
#define EFS_VISIBLE_FROM_ABOVE 0x08
#define EFS_DLIGHT_KEY_BASE     0x40000000

// HL2-inspired natural-fire visual proportions.
#define EFS_SMOKE_VOLUME_WIDTH       144.0f
#define EFS_SMOKE_SOURCE_HEIGHT      100.0f
#define EFS_SMOKE_RISE_DISTANCE      184.0f
#define EFS_SMOKE_PUFF_START_SIZE    40.0f
#define EFS_SMOKE_PUFF_END_SIZE      120.0f

#define EFS_FLAME_CHILD_SPREAD       0.375f
#define EFS_MAX_RENDER_FLAMES        256

struct efs_emitter_t
{
	efs_emitter_t *next;
	int entityIndex;
	int generation;
	int emitting;
	int expired;
	int flags;
	int nx, ny, nz, cells;
	float origin[3];
	float fireSize;
	float fireStrength;
	float emission, targetEmission;
	float cellSize[3];
	float lastStopTime;
	float simulationTime;
	float timeAccumulator;
	size_t allocationBytes;
	void *storage;
	float *density[2];
	float *densityPrevious;
	float *temperature[2];
	float *velocity[3][2];
	float *pressure;
	float *divergence;
	unsigned char *solid;
};

struct efs_puff_t
{
	float position[3];
	float density;
	float distanceSquared;
	float halfSize;
	float phase;
	float rotationSpeed;
	int plasma;
};

static efs_emitter_t *g_Emitters = NULL;
static int g_iEmitterCount = 0;
static size_t g_iAllocatedBytes = 0;
static int g_iSimulationStart = 0;
static int g_iRenderStart = 0;
static int g_hSmokeSprite = 0;
static int g_iSmokeFrames = 1;
static int g_hFireSprite = 0;
static int g_iFireFrames = 1;
static float g_flLastUpdate = -1.0f;
static int g_bMissingSpriteWarned = 0;

static float EFS_Clamp( float x, float lo, float hi )
{
	if( x < lo ) return lo;
	if( x > hi ) return hi;
	return x;
}

// Match the simulated smoke source to the existing layered flame.
static float EFS_FlameHeight( const efs_emitter_t *e, float strength )
{
    const float scale =
        EFS_Clamp(e->fireSize / 64.0f,0.0f,16.0f) *
        EFS_Clamp(strength,0.0f,1.0f) * 1.25f;

    return scale * 256.0f;
}

static float EFS_SourceHeight( const efs_emitter_t *e )
{
    return EFS_FlameHeight(e,e->fireStrength) * 0.72f;
}


static int EFS_I( const efs_emitter_t *e, int x, int y, int z )
{
	return ( z * e->ny + y ) * e->nx + x;
}

static void EFS_SetGridScale( efs_emitter_t *e )
{
    const float minimumHeight =
        EFS_SMOKE_SOURCE_HEIGHT +
        e->fireSize * 0.125f +
        EFS_SMOKE_RISE_DISTANCE;

    const float maximumSource =
        EFS_FlameHeight(e,1.0f) * 0.72f;

    const float flameBasedHeight =
        maximumSource + EFS_SMOKE_RISE_DISTANCE;

    const float smokeHeight =
        flameBasedHeight > minimumHeight ?
        flameBasedHeight : minimumHeight;

    e->cellSize[0] =
        EFS_SMOKE_VOLUME_WIDTH / (float)(e->nx - 2);

    e->cellSize[1] =
        EFS_SMOKE_VOLUME_WIDTH / (float)(e->ny - 2);

    e->cellSize[2] =
        smokeHeight / (float)(e->nz - 2);
}

static size_t EFS_StateBytes( int nx, int ny, int nz )
{
	const size_t cells = (size_t)nx * (size_t)ny * (size_t)nz;
	return cells * ( EFS_FLOAT_FIELDS * sizeof(float) + sizeof(unsigned char) );
}

static int EFS_AllocateState( efs_emitter_t *e, int nx, int ny, int nz )
{
	const size_t cells = (size_t)nx * (size_t)ny * (size_t)nz;
	const size_t floatCount = cells * EFS_FLOAT_FIELDS;
	const size_t bytes = floatCount * sizeof(float) + cells * sizeof(unsigned char);
	float *cursor;
	unsigned char *byteBase;

	if( g_iAllocatedBytes + sizeof(*e) + bytes > EFS_MEMORY_BUDGET )
		return 0;

	e->storage = calloc( 1, bytes );
	if( !e->storage )
		return 0;

	cursor = (float *)e->storage;
	e->density[0] = cursor; cursor += cells;
	e->density[1] = cursor; cursor += cells;
	e->densityPrevious = cursor; cursor += cells;
	e->temperature[0] = cursor; cursor += cells;
	e->temperature[1] = cursor; cursor += cells;
	for( int axis = 0; axis < 3; ++axis )
	{
		e->velocity[axis][0] = cursor; cursor += cells;
		e->velocity[axis][1] = cursor; cursor += cells;
	}
	e->pressure = cursor; cursor += cells;
	e->divergence = cursor;
	byteBase = (unsigned char *)( (float *)e->storage + floatCount );
	e->solid = byteBase;

	e->nx = nx;
	e->ny = ny;
	e->nz = nz;
	e->cells = (int)cells;
	e->allocationBytes = bytes + sizeof(*e);
	g_iAllocatedBytes += e->allocationBytes;
	return 1;
}

static void EFS_SelectGrid( int emitterCount, int *nx, int *ny, int *nz )
{
	// Quality drops in steps as fire count grows; all fires still receive a
	// solver state. The compact 4x4x8 tier lets the full edict range fit the
	// aggregate 20 MiB state budget.
	if( emitterCount < 12 )
	{
		*nx = 12; *ny = 12; *nz = 20;
	}
	else if( emitterCount < 48 )
	{
		*nx = 8; *ny = 8; *nz = 14;
	}
	else if( emitterCount < 192 )
	{
		*nx = 6; *ny = 6; *nz = 10;
	}
	else
	{
		*nx = 4; *ny = 4; *nz = 8;
	}
}

static efs_emitter_t *EFS_GetAt( int index )
{
	efs_emitter_t *e = g_Emitters;
	while( e && index-- > 0 ) e = e->next;
	return e;
}

static void EFS_FreeEmitter( efs_emitter_t *victim )
{
	efs_emitter_t **link = &g_Emitters;
	while( *link && *link != victim ) link = &( (*link)->next );
	if( *link != victim ) return;

	*link = victim->next;
	if( g_iAllocatedBytes >= victim->allocationBytes )
		g_iAllocatedBytes -= victim->allocationBytes;
	else
		g_iAllocatedBytes = 0;
	free( victim->storage );
	free( victim );
	if( g_iEmitterCount > 0 ) --g_iEmitterCount;
	if( g_iEmitterCount <= 0 )
	{
		g_iEmitterCount = 0;
		g_iSimulationStart = 0;
		g_iRenderStart = 0;
	}
	else
	{
		g_iSimulationStart %= g_iEmitterCount;
		g_iRenderStart %= g_iEmitterCount;
	}
}

static float EFS_MaxDensity( const efs_emitter_t *e )
{
	float maximum = 0.0f;
	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const int i = EFS_I( e, x, y, z );
				if( !e->solid[i] && e->density[0][i] > maximum )
					maximum = e->density[0][i];
			}
	return maximum;
}

static int EFS_ReclaimOldestTail( void )
{
	efs_emitter_t *candidate = NULL;
	for( efs_emitter_t *e = g_Emitters; e; e = e->next )
	{
		if( e->emitting )
			continue;
		if( !candidate || e->lastStopTime < candidate->lastStopTime )
			candidate = e;
	}
	if( !candidate ) return 0;
	EFS_FreeEmitter( candidate );
	return 1;
}

static efs_emitter_t *EFS_Find( int id, int generation )
{
	for( efs_emitter_t *e = g_Emitters; e; e = e->next )
		if( e->entityIndex == id && e->generation == generation )
			return e;
	return NULL;
}

static efs_emitter_t *EFS_Allocate( int id, int generation )
{
	int nx, ny, nz;
	efs_emitter_t *e = (efs_emitter_t *)calloc( 1, sizeof(*e) );
	if( !e ) return NULL;

	EFS_SelectGrid( g_iEmitterCount, &nx, &ny, &nz );
	if( !EFS_AllocateState( e, nx, ny, nz ) )
	{
		// Try successively smaller tiers before giving up. If necessary, old
		// smoke tails are reclaimed before an active fire is denied a slot.
		if( !EFS_AllocateState( e, 8, 8, 14 ) &&
			!EFS_AllocateState( e, 6, 6, 10 ) &&
			!EFS_AllocateState( e, 4, 4, 8 ) )
		{
			free( e );
			e = NULL;
			while( EFS_ReclaimOldestTail() )
			{
				e = (efs_emitter_t *)calloc( 1, sizeof(*e) );
				if( !e ) return NULL;
				if( EFS_AllocateState( e, 4, 4, 8 ) )
					break;
				free( e );
				e = NULL;
			}
			if( !e ) return NULL;
		}
	}

	e->entityIndex = id;
	e->generation = generation;
	e->next = g_Emitters;
	g_Emitters = e;
	++g_iEmitterCount;
	return e;
}

static void EFS_Boundary( efs_emitter_t *e, int axis, float *f )
{
	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
		{
			f[EFS_I(e,0,y,z)] = axis == 1 ? -f[EFS_I(e,1,y,z)] : f[EFS_I(e,1,y,z)];
			f[EFS_I(e,e->nx-1,y,z)] = axis == 1 ? -f[EFS_I(e,e->nx-2,y,z)] : f[EFS_I(e,e->nx-2,y,z)];
		}
	for( int z = 1; z < e->nz - 1; ++z )
		for( int x = 1; x < e->nx - 1; ++x )
		{
			f[EFS_I(e,x,0,z)] = axis == 2 ? -f[EFS_I(e,x,1,z)] : f[EFS_I(e,x,1,z)];
			f[EFS_I(e,x,e->ny-1,z)] = axis == 2 ? -f[EFS_I(e,x,e->ny-2,z)] : f[EFS_I(e,x,e->ny-2,z)];
		}
	for( int y = 1; y < e->ny - 1; ++y )
		for( int x = 1; x < e->nx - 1; ++x )
		{
			f[EFS_I(e,x,y,0)] = axis == 3 ? -f[EFS_I(e,x,y,1)] : f[EFS_I(e,x,y,1)];
			f[EFS_I(e,x,y,e->nz-1)] = f[EFS_I(e,x,y,e->nz-2)];
		}
	for( int z = 0; z < e->nz; ++z )
		for( int y = 0; y < e->ny; ++y )
			for( int x = 0; x < e->nx; ++x )
			{
				const int boundaryAxes =
					( x == 0 || x == e->nx - 1 ) +
					( y == 0 || y == e->ny - 1 ) +
					( z == 0 || z == e->nz - 1 );
				// Face values above already carry the correct axis-specific
				// reflection. Only fill edges/corners here; overwriting every
				// face would silently cancel the normal-velocity boundary.
				if( boundaryAxes < 2 )
					continue;
				const int nx = x == 0 ? 1 : ( x == e->nx - 1 ? e->nx - 2 : x );
				const int ny = y == 0 ? 1 : ( y == e->ny - 1 ? e->ny - 2 : y );
				const int nz = z == 0 ? 1 : ( z == e->nz - 1 ? e->nz - 2 : z );
				f[EFS_I(e,x,y,z)] = f[EFS_I(e,nx,ny,nz)];
			}

	// No-slip normal velocity at solid BSP boundaries. Scalar fields use
	// zero normal gradient and are cleared inside solid cells.
	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const int i = EFS_I(e,x,y,z);
				if( e->solid[i] )
				{
					f[i] = 0.0f;
					continue;
				}
				if( axis == 1 && ( e->solid[i-1] || e->solid[i+1] ) ) f[i] = 0.0f;
				if( axis == 2 && ( e->solid[i-e->nx] || e->solid[i+e->nx] ) ) f[i] = 0.0f;
				if( axis == 3 && ( e->solid[i-e->nx*e->ny] || e->solid[i+e->nx*e->ny] ) ) f[i] = 0.0f;
			}
}

static float EFS_NeighborValue( const efs_emitter_t *e, const float *field, int center, int neighbor )
{
	return e->solid[neighbor] ? field[center] : field[neighbor];
}

static void EFS_LinearSolve( efs_emitter_t *e, int axis, float *dst, const float *src, float a, int iterations )
{
	const float inverseC = 1.0f / ( 1.0f + 6.0f * a );
	for( int it = 0; it < iterations; ++it )
	{
		for( int z = 1; z < e->nz - 1; ++z )
			for( int y = 1; y < e->ny - 1; ++y )
				for( int x = 1; x < e->nx - 1; ++x )
				{
					const int i = EFS_I(e,x,y,z);
					if( e->solid[i] )
					{
						dst[i] = 0.0f;
						continue;
					}
					const float sum =
						EFS_NeighborValue(e,dst,i,i-1) + EFS_NeighborValue(e,dst,i,i+1) +
						EFS_NeighborValue(e,dst,i,i-e->nx) + EFS_NeighborValue(e,dst,i,i+e->nx) +
						EFS_NeighborValue(e,dst,i,i-e->nx*e->ny) + EFS_NeighborValue(e,dst,i,i+e->nx*e->ny);
					dst[i] = ( src[i] + a * sum ) * inverseC;
				}
		EFS_Boundary(e,axis,dst);
	}
}

static float EFS_Sample( const efs_emitter_t *e, const float *field, float x, float y, float z )
{
	const int x0 = (int)floorf(x), y0 = (int)floorf(y), z0 = (int)floorf(z);
	const int x1 = x0 + 1, y1 = y0 + 1, z1 = z0 + 1;
	const float sx = x - (float)x0, sy = y - (float)y0, sz = z - (float)z0;
	float sum = 0.0f, totalWeight = 0.0f;

	for( int dz = 0; dz <= 1; ++dz )
		for( int dy = 0; dy <= 1; ++dy )
			for( int dx = 0; dx <= 1; ++dx )
			{
				const int ix = dx ? x1 : x0;
				const int iy = dy ? y1 : y0;
				const int iz = dz ? z1 : z0;
				const int i = EFS_I(e,ix,iy,iz);
				if( e->solid[i] ) continue;
				const float wx = dx ? sx : 1.0f - sx;
				const float wy = dy ? sy : 1.0f - sy;
				const float wz = dz ? sz : 1.0f - sz;
				const float weight = wx * wy * wz;
				sum += field[i] * weight;
				totalWeight += weight;
			}
	return totalWeight > 0.00001f ? sum / totalWeight : 0.0f;
}

static void EFS_ClipBacktrace(
	const efs_emitter_t *e,
	float startX, float startY, float startZ,
	float *endX, float *endY, float *endZ )
{
	const float dx = *endX - startX;
	const float dy = *endY - startY;
	const float dz = *endZ - startZ;
	float maxDelta = fabsf(dx);
	if( fabsf(dy) > maxDelta ) maxDelta = fabsf(dy);
	if( fabsf(dz) > maxDelta ) maxDelta = fabsf(dz);
	int steps = (int)ceilf(maxDelta * 2.0f);
	if( steps < 1 ) steps = 1;
	if( steps > 48 ) steps = 48;

	float lastX = startX, lastY = startY, lastZ = startZ;
	for( int step = 1; step <= steps; ++step )
	{
		const float t = (float)step / (float)steps;
		const float px = startX + dx * t;
		const float py = startY + dy * t;
		const float pz = startZ + dz * t;
		int ix = (int)floorf(px + 0.5f);
		int iy = (int)floorf(py + 0.5f);
		int iz = (int)floorf(pz + 0.5f);
		ix = (int)EFS_Clamp((float)ix,1.0f,(float)e->nx-2.0f);
		iy = (int)EFS_Clamp((float)iy,1.0f,(float)e->ny-2.0f);
		iz = (int)EFS_Clamp((float)iz,1.0f,(float)e->nz-2.0f);
		if( e->solid[EFS_I(e,ix,iy,iz)] )
			break;
		lastX = px; lastY = py; lastZ = pz;
	}
	*endX = lastX;
	*endY = lastY;
	*endZ = lastZ;
}

static void EFS_Advect( efs_emitter_t *e, int axis, float *dst, const float *src, float dt )
{
	const float dtX = dt * (float)(e->nx - 2);
	const float dtY = dt * (float)(e->ny - 2);
	const float dtZ = dt * (float)(e->nz - 2);
	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const int i = EFS_I(e,x,y,z);
				if( e->solid[i] )
				{
					dst[i] = 0.0f;
					continue;
				}
				float bx = EFS_Clamp(x - dtX * e->velocity[0][0][i],0.5f,(float)e->nx-1.5f);
				float by = EFS_Clamp(y - dtY * e->velocity[1][0][i],0.5f,(float)e->ny-1.5f);
				float bz = EFS_Clamp(z - dtZ * e->velocity[2][0][i],0.5f,(float)e->nz-1.5f);
				EFS_ClipBacktrace(e,(float)x,(float)y,(float)z,&bx,&by,&bz);
				dst[i] = EFS_Sample(e,src,bx,by,bz);
			}
	EFS_Boundary(e,axis,dst);
}

static float EFS_PressureNeighbor( const efs_emitter_t *e, const float *p, int center, int neighbor )
{
	return e->solid[neighbor] ? p[center] : p[neighbor];
}

static float EFS_VelocityNeighbor( const efs_emitter_t *e, const float *v, int center, int neighbor )
{
	return e->solid[neighbor] ? 0.0f : v[neighbor];
}

static void EFS_Project( efs_emitter_t *e )
{
	float *u = e->velocity[0][0], *v = e->velocity[1][0], *w = e->velocity[2][0];
	float *p = e->pressure, *div = e->divergence;
	memset(p,0,(size_t)e->cells*sizeof(float));
	memset(div,0,(size_t)e->cells*sizeof(float));

	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const int i = EFS_I(e,x,y,z);
				if( e->solid[i] ) continue;
				div[i] = -0.5f * (
					EFS_VelocityNeighbor(e,u,i,i+1) - EFS_VelocityNeighbor(e,u,i,i-1) +
					EFS_VelocityNeighbor(e,v,i,i+e->nx) - EFS_VelocityNeighbor(e,v,i,i-e->nx) +
					EFS_VelocityNeighbor(e,w,i,i+e->nx*e->ny) - EFS_VelocityNeighbor(e,w,i,i-e->nx*e->ny) );
			}
	EFS_Boundary(e,0,div);

	// Gauss-Seidel relaxation with a zero-normal-gradient pressure boundary at BSP solids.
	for( int it = 0; it < 12; ++it )
	{
		for( int z = 1; z < e->nz - 1; ++z )
			for( int y = 1; y < e->ny - 1; ++y )
				for( int x = 1; x < e->nx - 1; ++x )
				{
					const int i = EFS_I(e,x,y,z);
					if( e->solid[i] )
					{
						p[i] = 0.0f;
						continue;
					}
					p[i] = ( div[i] +
						EFS_PressureNeighbor(e,p,i,i-1) + EFS_PressureNeighbor(e,p,i,i+1) +
						EFS_PressureNeighbor(e,p,i,i-e->nx) + EFS_PressureNeighbor(e,p,i,i+e->nx) +
						EFS_PressureNeighbor(e,p,i,i-e->nx*e->ny) + EFS_PressureNeighbor(e,p,i,i+e->nx*e->ny) ) / 6.0f;
				}
		EFS_Boundary(e,0,p);
	}

	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const int i = EFS_I(e,x,y,z);
				if( e->solid[i] )
				{
					u[i] = v[i] = w[i] = 0.0f;
					continue;
				}
				if( e->solid[i-1] || e->solid[i+1] ) u[i] = 0.0f;
				else u[i] -= 0.5f * ( p[i+1] - p[i-1] );
				if( e->solid[i-e->nx] || e->solid[i+e->nx] ) v[i] = 0.0f;
				else v[i] -= 0.5f * ( p[i+e->nx] - p[i-e->nx] );
				if( e->solid[i-e->nx*e->ny] || e->solid[i+e->nx*e->ny] ) w[i] = 0.0f;
				else w[i] -= 0.5f * ( p[i+e->nx*e->ny] - p[i-e->nx*e->ny] );
			}
	EFS_Boundary(e,1,u);
	EFS_Boundary(e,2,v);
	EFS_Boundary(e,3,w);
}

static void EFS_Inject( efs_emitter_t *e, float dt )
{
    if( !e->emitting || e->emission <= 0.0f )
        return;

    const float cx = (float)(e->nx - 1) * 0.5f;
    const float cy = (float)(e->ny - 1) * 0.5f;

    const float sourceCellZ =
        EFS_SourceHeight(e) / e->cellSize[2] + 0.5f;

    for( int z = 1; z < e->nz - 1; ++z )
    {
        const float dzCells = (float)z - sourceCellZ;
        if( fabsf(dzCells) > 1.5f )
            continue;

        for( int y = 1; y < e->ny - 1; ++y )
            for( int x = 1; x < e->nx - 1; ++x )
            {
                const float dx = ((float)x-cx)/1.35f;
                const float dy = ((float)y-cy)/1.35f;
                const float dz = dzCells*0.75f;

                const float weight =
                    expf(-0.5f*(dx*dx+dy*dy+dz*dz));

                const int i = EFS_I(e,x,y,z);
                if( e->solid[i] )
                    continue;

                e->density[0][i] = EFS_Clamp(
                    e->density[0][i] +
                    dt*e->emission*1.15f*weight,
                    0.0f,1.0f
                );

                e->temperature[0][i] = EFS_Clamp(
                    e->temperature[0][i] +
                    dt*e->emission*1.8f*weight,
                    0.0f,1.0f
                );

                e->velocity[2][0][i] +=
                    dt*e->emission*0.65f*weight;
            }
    }
}

static void EFS_Curl(
    const efs_emitter_t *e,
    int x, int y, int z,
    float *curlX, float *curlY, float *curlZ )
{
    const int i = EFS_I(e,x,y,z);
    const int plane = e->nx * e->ny;

    const float *u = e->velocity[0][0];
    const float *v = e->velocity[1][0];
    const float *w = e->velocity[2][0];

    *curlX = 0.5f * (
        EFS_VelocityNeighbor(e,w,i,i+e->nx) -
        EFS_VelocityNeighbor(e,w,i,i-e->nx) -
        EFS_VelocityNeighbor(e,v,i,i+plane) +
        EFS_VelocityNeighbor(e,v,i,i-plane)
    );

    *curlY = 0.5f * (
        EFS_VelocityNeighbor(e,u,i,i+plane) -
        EFS_VelocityNeighbor(e,u,i,i-plane) -
        EFS_VelocityNeighbor(e,w,i,i+1) +
        EFS_VelocityNeighbor(e,w,i,i-1)
    );

    *curlZ = 0.5f * (
        EFS_VelocityNeighbor(e,v,i,i+1) -
        EFS_VelocityNeighbor(e,v,i,i-1) -
        EFS_VelocityNeighbor(e,u,i,i+e->nx) +
        EFS_VelocityNeighbor(e,u,i,i-e->nx)
    );
}

static float EFS_CurlMagnitude(
    const efs_emitter_t *e, int x, int y, int z )
{
    if( e->solid[EFS_I(e,x,y,z)] )
        return 0.0f;

    float cx, cy, cz;
    EFS_Curl(e,x,y,z,&cx,&cy,&cz);

    return sqrtf(cx*cx+cy*cy+cz*cz);
}

static void EFS_ApplyVorticityConfinement(
    efs_emitter_t *e, float dt )
{
    const size_t arrayBytes =
        (size_t)e->cells * sizeof(float);

    for( int axis = 0; axis < 3; ++axis )
        memcpy(
            e->velocity[axis][1],
            e->velocity[axis][0],
            arrayBytes
        );

    for( int z = 2; z < e->nz - 2; ++z )
        for( int y = 2; y < e->ny - 2; ++y )
            for( int x = 2; x < e->nx - 2; ++x )
            {
                const int i = EFS_I(e,x,y,z);
                if( e->solid[i] )
                    continue;

                float cx, cy, cz;
                EFS_Curl(e,x,y,z,&cx,&cy,&cz);

                const float gx = 0.5f * (
                    EFS_CurlMagnitude(e,x+1,y,z) -
                    EFS_CurlMagnitude(e,x-1,y,z)
                );

                const float gy = 0.5f * (
                    EFS_CurlMagnitude(e,x,y+1,z) -
                    EFS_CurlMagnitude(e,x,y-1,z)
                );

                const float gz = 0.5f * (
                    EFS_CurlMagnitude(e,x,y,z+1) -
                    EFS_CurlMagnitude(e,x,y,z-1)
                );

                const float length =
                    sqrtf(gx*gx+gy*gy+gz*gz);

                if( length < 0.00001f )
                    continue;

                const float inverse = 1.0f/length;
                const float nx = gx*inverse;
                const float ny = gy*inverse;
                const float nz = gz*inverse;

                const float fx = ny*cz - nz*cy;
                const float fy = nz*cx - nx*cz;
                const float fz = nx*cy - ny*cx;

                e->velocity[0][1][i] +=
                    dt*EFS_VORTICITY_CONFINEMENT*fx;

                e->velocity[1][1][i] +=
                    dt*EFS_VORTICITY_CONFINEMENT*fy;

                e->velocity[2][1][i] +=
                    dt*EFS_VORTICITY_CONFINEMENT*fz;
            }

    for( int axis = 0; axis < 3; ++axis )
        memcpy(
            e->velocity[axis][0],
            e->velocity[axis][1],
            arrayBytes
        );
}

static void EFS_Force( efs_emitter_t *e, float dt )
{
    const float sourceCellZ =
        EFS_SourceHeight(e) / e->cellSize[2] + 0.5f;

    const float riseSpan = EFS_Clamp(
        (float)(e->nz-1)-sourceCellZ,
        1.0f,10000.0f
    );

    int active = 0;

    for( int z = 1; z < e->nz - 1; ++z )
        for( int y = 1; y < e->ny - 1; ++y )
            for( int x = 1; x < e->nx - 1; ++x )
            {
                const int i = EFS_I(e,x,y,z);
                if( e->solid[i] )
                    continue;

                const float density = e->density[0][i];
                const float heat = e->temperature[0][i];

                if( density < 0.001f && heat < 0.001f )
                    continue;

                active = 1;

                const float riseFraction = EFS_Clamp(
                    ((float)z-sourceCellZ)/riseSpan,
                    0.0f,1.0f
                );

                const float coolingFactor =
                    1.0f-0.35f*riseFraction;

                e->velocity[2][0][i] +=
                    dt*heat*EFS_BUOYANCY*coolingFactor;

                // Spatially varied lateral forcing seeds small eddies.
                const float a =
                    e->simulationTime*1.31f +
                    (float)z*0.73f + (float)y*0.41f;

                const float b =
                    e->simulationTime*0.67f -
                    (float)x*0.33f + (float)z*0.91f;

                const float c =
                    e->simulationTime*1.17f +
                    (float)x*0.59f - (float)z*0.47f;

                const float d =
                    e->simulationTime*0.89f +
                    (float)y*0.37f + (float)x*0.22f;

                e->velocity[0][0][i] +=
                    dt*heat*0.035f*(
                        sinf(a)+0.35f*sinf(b)
                    );

                e->velocity[1][0][i] +=
                    dt*heat*0.030f*(
                        cosf(c)+0.30f*cosf(d)
                    );
            }

    if( active )
        EFS_ApplyVorticityConfinement(e,dt);
}

static void EFS_Step( efs_emitter_t *e, float dt )
{
	const size_t arrayBytes = (size_t)e->cells * sizeof(float);
	memcpy(e->densityPrevious,e->density[0],arrayBytes);
	e->simulationTime += dt;
	e->emission += (e->targetEmission-e->emission) * EFS_Clamp(dt*5.0f,0.0f,1.0f);
	EFS_Inject(e,dt);
	EFS_Force(e,dt);

	// Advect all velocity components through the same old velocity field.
	for( int axis = 0; axis < 3; ++axis )
		EFS_Advect(e,axis+1,e->velocity[axis][1],e->velocity[axis][0],dt);

	const float n = (float)(e->nx - 2);
	const float viscA = EFS_VISCOSITY*dt*n*n;
	for( int axis = 0; axis < 3; ++axis )
	{
		memcpy(e->velocity[axis][0],e->velocity[axis][1],arrayBytes);
		EFS_LinearSolve(e,axis+1,e->velocity[axis][0],e->velocity[axis][1],viscA,4);
	}
	EFS_Project(e);

	// Smoke scalar: advect, diffuse, and dissipate separately from velocity.
	EFS_Advect(e,0,e->density[1],e->density[0],dt);
	memcpy(e->density[0],e->density[1],arrayBytes);
	EFS_LinearSolve(e,0,e->density[0],e->density[1],EFS_DENSITY_DIFFUSION*dt*n*n,4);
	const float decay = expf(-EFS_DISSIPATION*dt);
	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const int i = EFS_I(e,x,y,z);
				if( e->solid[i] )
					e->density[0][i] = 0.0f;
				else
					e->density[0][i] = EFS_Clamp(e->density[0][i]*decay,0.0f,1.0f);
			}
	EFS_Boundary(e,0,e->density[0]);
	// Absorbing density outflow at the top keeps the plume from hitting a lid.
	for( int y = 0; y < e->ny; ++y )
		for( int x = 0; x < e->nx; ++x )
			e->density[0][EFS_I(e,x,y,e->nz-1)] = 0.0f;
			// Heat follows the smoke and gradually cools during transport.
			EFS_Advect(e,0,e->temperature[1],e->temperature[0],dt);

			memcpy(
			    e->temperature[0],
			    e->temperature[1],
			    arrayBytes
			);

			EFS_LinearSolve(
			    e,0,e->temperature[0],e->temperature[1],
			    EFS_TEMPERATURE_DIFFUSION*dt*n*n,4
			);

			const float temperatureDecay =
			    expf(-EFS_TEMPERATURE_DISSIPATION*dt);

			for( int z = 1; z < e->nz - 1; ++z )
			    for( int y = 1; y < e->ny - 1; ++y )
			        for( int x = 1; x < e->nx - 1; ++x )
			        {
			            const int i = EFS_I(e,x,y,z);

			            if( e->solid[i] )
			                e->temperature[0][i] = 0.0f;
			            else
			                e->temperature[0][i] = EFS_Clamp(
			                    e->temperature[0][i]*temperatureDecay,
			                    0.0f,1.0f
			                );
			        }

			EFS_Boundary(e,0,e->temperature[0]);

			for( int y = 0; y < e->ny; ++y )
			    for( int x = 0; x < e->nx; ++x )
			        e->temperature[0][EFS_I(e,x,y,e->nz-1)] = 0.0f;
}

static int EFS_PointIsSolid( const float *point )
{
	int trueContents = 0;
	const int contents = gEngfuncs.PM_PointContents(point,&trueContents);
	return contents == CONTENTS_SOLID || trueContents == CONTENTS_SOLID;
}

static void EFS_RebuildCollision( efs_emitter_t *e )
{
	memset(e->solid,0,(size_t)e->cells*sizeof(unsigned char));
	if( !gEngfuncs.PM_PointContents )
		return;

	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				float point[3];
				point[0] = e->origin[0] + ( (float)x - (float)(e->nx-1)*0.5f ) * e->cellSize[0];
				point[1] = e->origin[1] + ( (float)y - (float)(e->ny-1)*0.5f ) * e->cellSize[1];
				point[2] = e->origin[2] + ( (float)z - 0.5f ) * e->cellSize[2];

				// The center sample alone can miss thin walls when a low-LOD cell
				// spans many world units. Probe both sides along each cell axis too.
				int blocked = EFS_PointIsSolid(point);
				for( int axis = 0; axis < 3 && !blocked; ++axis )
				{
					for( int side = -1; side <= 1; side += 2 )
					{
						float probe[3] = { point[0], point[1], point[2] };
						probe[axis] += (float)side * e->cellSize[axis] * 0.25f;
						if( EFS_PointIsSolid(probe) )
						{
							blocked = 1;
							break;
						}
					}
				}
				if( blocked )
				{
					const int i = EFS_I(e,x,y,z);
					e->solid[i] = 1;
					e->density[0][i] = e->density[1][i] = 0.0f;
					e->temperature[0][i] = e->temperature[1][i] = 0.0f;
					for( int axis = 0; axis < 3; ++axis )
						e->velocity[axis][0][i] = e->velocity[axis][1][i] = 0.0f;
				}
			}
}

static void EFS_ResetEmitter( efs_emitter_t *e )
{
	memset(e->storage,0,EFS_StateBytes(e->nx,e->ny,e->nz));
	e->emission = 0.0f;
	e->targetEmission = 0.0f;
	e->fireStrength = 0.0f;
	e->simulationTime = 0.0f;
	e->timeAccumulator = 0.0f;
	e->lastStopTime = 0.0f;
	e->expired = 0;
}

int EnvFireSmoke_MsgFunc( const char *pszName, int iSize, void *pbuf )
{
	(void)pszName;
	if( !pbuf || iSize < 7 ) return 0;
	BEGIN_READ(pbuf,iSize);
	const int action = READ_BYTE();
	const int id = READ_SHORT();
	const int generation = READ_LONG();
	if( id <= 0 || id >= 2048 || generation <= 0 )
		return 0;

	efs_emitter_t *e = EFS_Find(id,generation);
	if( action == 1 )
	{
		if( e )
		{
			e->emitting = 0;
			e->targetEmission = 0.0f;
			e->lastStopTime = gEngfuncs.GetClientTime();
		}
		return 1;
	}
	if( ( action != 0 && action != 2 ) || iSize < 17 )
		return 0;

	const float x = READ_COORD(), y = READ_COORD(), z = READ_COORD(), size = READ_COORD();
	const float emission = (float)READ_BYTE()/255.0f;
	const int flags = READ_BYTE();
	int isNew = 0;
	if( !e )
	{
		e = EFS_Allocate(id,generation);
		if( !e ) return 1;
		isNew = 1;
	}
	else if( action == 2 )
	{
		// A fresh action for the same generation resets its state. Different
		// generations coexist so the previous fire's smoke tail can dissipate.
		EFS_ResetEmitter(e);
	}

	const float oldX = e->origin[0], oldY = e->origin[1], oldZ = e->origin[2];
	const float oldSize = e->fireSize;
	e->origin[0] = x; e->origin[1] = y; e->origin[2] = z;
	e->fireSize = EFS_Clamp(size,8.0f,4096.0f);
	e->flags = flags;
	e->fireStrength = EFS_Clamp(emission,0.0f,1.0f);
	e->targetEmission = ( flags & EFS_SMOKELESS ) ? 0.0f : e->fireStrength;
	e->emitting = 1;
	e->lastStopTime = 0.0f;
	EFS_SetGridScale(e);

	const float moveLimit = e->cellSize[0] * 0.25f;
	const float dx = x-oldX, dy = y-oldY, dz = z-oldZ;
	if( isNew || action == 2 ||
		dx*dx+dy*dy+dz*dz > moveLimit*moveLimit ||
		fabsf(e->fireSize-oldSize) > 1.0f )
	{
		EFS_RebuildCollision(e);
	}
	return 1;
}

void EnvFireSmoke_Clear( void )
{
	while( g_Emitters )
		EFS_FreeEmitter(g_Emitters);
	g_iEmitterCount = 0;
	g_iAllocatedBytes = 0;
	g_iSimulationStart = 0;
	g_iRenderStart = 0;
	g_flLastUpdate = -1.0f;
}

void EnvFireSmoke_VidInit( void )
{
	// HUD_VidInit also runs after a video-mode change. Reload the sprite
	// through the engine instead of retaining a possibly stale video handle.
	g_hFireSprite = SPR_Load("sprites/fire.spr");
	g_iFireFrames = g_hFireSprite ? SPR_Frames(g_hFireSprite) : 1;
	if( g_iFireFrames < 1 ) g_iFireFrames = 1;
	g_hSmokeSprite = SPR_Load("sprites/steam1.spr");
	if( !g_hSmokeSprite ) g_hSmokeSprite = SPR_Load("sprites/steam.spr");
	g_iSmokeFrames = 1;
	if( g_hSmokeSprite )
	{
		g_iSmokeFrames = SPR_Frames(g_hSmokeSprite);
		if( g_iSmokeFrames < 1 ) g_iSmokeFrames = 1;
	}
	else if( !g_bMissingSpriteWarned )
	{
		g_bMissingSpriteWarned = 1;
		if( gEngfuncs.Con_Printf )
			gEngfuncs.Con_Printf("env_fire smoke: sprites/steam1.spr and sprites/steam.spr missing; no visible smoke sprite is available.\n");
	}
}

static void EFS_UpdateLights( float now )
{
	if( !gEngfuncs.pEfxAPI || !gEngfuncs.pEfxAPI->CL_AllocDlight )
		return;

	// Source's fire glow is only useful nearby. Keep the nearest fires in
	// the same 512-unit neighborhood as its CFireOverlay, respecting the
	// small fixed GoldSrc dynamic-light pool without frame-to-frame churn.
	efs_emitter_t *nearest[EFS_MAX_DLIGHTS_PER_FRAME];
	float nearestDistance[EFS_MAX_DLIGHTS_PER_FRAME];
	int nearestCount = 0;
	const float maxDistanceSquared = 512.0f * 512.0f;

	for( efs_emitter_t *e = g_Emitters; e; e = e->next )
	{
		if( !e->emitting || ( e->flags & EFS_NO_GLOW ) ||
			e->fireStrength <= 0.0f )
			continue;

		const float dx = e->origin[0] - v_origin[0];
		const float dy = e->origin[1] - v_origin[1];
		const float dz = e->origin[2] - v_origin[2];
		const float distanceSquared = dx*dx + dy*dy + dz*dz;
		if( distanceSquared > maxDistanceSquared )
			continue;

		int insertAt = nearestCount;
		if( insertAt == EFS_MAX_DLIGHTS_PER_FRAME )
		{
			if( distanceSquared >= nearestDistance[insertAt-1] )
				continue;
			--insertAt;
		}
		else
			++nearestCount;

		while( insertAt > 0 &&
			nearestDistance[insertAt-1] > distanceSquared )
		{
			if( insertAt < EFS_MAX_DLIGHTS_PER_FRAME )
			{
				nearest[insertAt] = nearest[insertAt-1];
				nearestDistance[insertAt] = nearestDistance[insertAt-1];
			}
			--insertAt;
		}
		nearest[insertAt] = e;
		nearestDistance[insertAt] = distanceSquared;
	}

	for( int i = 0; i < nearestCount; ++i )
	{
		efs_emitter_t *e = nearest[i];
		dlight_t *light = gEngfuncs.pEfxAPI->CL_AllocDlight(
			EFS_DLIGHT_KEY_BASE | e->entityIndex );
		if( !light )
			continue;

		const float flicker = 0.88f + 0.12f *
			sinf( now * 17.0f + (float)e->entityIndex * 2.13f );
		const float sizeScale = EFS_Clamp( e->fireSize / 64.0f, 0.5f, 2.5f );
		const float strength = EFS_Clamp( e->fireStrength, 0.0f, 1.0f );
		light->origin[0] = e->origin[0];
		light->origin[1] = e->origin[1];
		light->origin[2] = e->origin[2] +
			EFS_Clamp( e->fireSize * 0.22f, 12.0f, 56.0f );
		light->radius = ( 105.0f + 55.0f * sizeScale ) * strength * flicker;
		light->color.r = 255;
		light->color.g = 142;
		light->color.b = 62;
		light->die = now + 0.12f;
		light->decay = 0.0f;
		light->minlight = 12.0f;
		light->dark = 0;
	}
}

void EnvFireSmoke_Update( void )
{
	const float now = gEngfuncs.GetClientTime();
	EFS_UpdateLights( now );
	if( g_flLastUpdate < 0.0f || now < g_flLastUpdate )
	{
		g_flLastUpdate = now;
		for( efs_emitter_t *e = g_Emitters; e; e = e->next )
			e->timeAccumulator = 0.0f;
		return;
	}

	float elapsed = now - g_flLastUpdate;
	g_flLastUpdate = now;
	if( elapsed > EFS_FRAME_CAP ) elapsed = EFS_FRAME_CAP;
	if( elapsed < 0.0f ) elapsed = 0.0f;

	for( efs_emitter_t *e = g_Emitters; e; e = e->next )
	{
		e->timeAccumulator += elapsed;
		if( e->timeAccumulator > EFS_MAX_ACCUMULATED_TIME )
			e->timeAccumulator = EFS_MAX_ACCUMULATED_TIME;
	}


	if( g_iEmitterCount > 0 )
	{
		const int start = g_iSimulationStart % g_iEmitterCount;
		unsigned int workRemaining = EFS_SOLVER_WORK_BUDGET;
		int lastProcessed = -1;

		// Process in rounds: every emitter gets a chance before any emitter
		// receives a second catch-up step. The shared budget still bounds cost.
		for( int round = 0; round < 8 && workRemaining > 0; ++round )
		{
			for( int visited = 0; visited < g_iEmitterCount; ++visited )
			{
				const int index = (start + visited) % g_iEmitterCount;
				efs_emitter_t *emitter = EFS_GetAt(index);
				if( !emitter )
					continue;

				const unsigned int cost =
					(unsigned int)emitter->cells * EFS_SOLVER_WORK_PASSES;

				if( emitter->timeAccumulator >= EFS_STEP &&
					cost <= workRemaining )
				{
					EFS_Step(emitter,EFS_STEP);
					emitter->timeAccumulator -= EFS_STEP;
					if( emitter->timeAccumulator < 0.0f )
						emitter->timeAccumulator = 0.0f;

					workRemaining -= cost;
					lastProcessed = visited;
				}

				if( !emitter->emitting &&
					( now-emitter->lastStopTime > EFS_TAIL_SECONDS ||
                                          EFS_MaxDensity(emitter) < 0.004f ) )
				{
					emitter->expired = 1;
				}
			}
		}

		const int advance = lastProcessed >= 0 ? lastProcessed + 1 : 1;
		g_iSimulationStart = (start + advance) % g_iEmitterCount;
	}
	// Remove fully dissipated tails after the scheduler has finished traversing.
	efs_emitter_t *e = g_Emitters;
	while( e )
	{
		efs_emitter_t *next = e->next;
		if( e->expired )
			EFS_FreeEmitter(e);
		e = next;
	}
}

static efs_emitter_t *EFS_FindOwnerEmitter( int entityIndex )
{
	for( efs_emitter_t *e = g_Emitters; e; e = e->next )
		if( e->entityIndex == entityIndex && e->emitting )
			return e;
	return NULL;
}

void EnvFireSmoke_AdjustFlameEntity( int type, struct cl_entity_s *ent, const char *modelname )
{
    if( type != ET_NORMAL || !ent )
        return;

    if( !modelname || strcmp( modelname, "sprites/fire.spr" ) != 0 )
        return;

    efs_emitter_t *e = EFS_FindOwnerEmitter( ent->curstate.owner );
    if( !e || ( e->flags & EFS_PLASMA ) )
        return;

    // The networked entity remains the owner/anchor. Natural fire is drawn
    // by the layered client renderer below.
    ent->curstate.renderamt = 0;
    ent->curstate.rendercolor.r = 0;
    ent->curstate.rendercolor.g = 0;
    ent->curstate.rendercolor.b = 0;
}

static float EFS_AboveViewAlpha( const float *origin )
{
	const float dx = origin[0] - v_origin[0];
	const float dy = origin[1] - v_origin[1];
	const float dz = origin[2] - v_origin[2];
	const float distanceSquared = dx*dx + dy*dy + dz*dz;
	if( distanceSquared < 1.0f )
		return 0.0f;

	// Match Source's C_FireFromAboveSprite angular bands. The sprite is
	// hidden at ordinary viewing angles and appears when looking steeply
	// down at the fire (or steeply up at it from below).
	const float upAmount = dz / sqrtf(distanceSquared);
	if( upAmount < -0.85f )
		return 1.0f;
	if( upAmount < -0.65f )
		return EFS_Clamp((upAmount + 0.65f) * -5.0f,0.0f,1.0f);
	if( upAmount > 0.75f )
		return 1.0f;
	if( upAmount > 0.55f )
		return EFS_Clamp((upAmount - 0.55f) * 5.0f,0.0f,1.0f);
	return 0.0f;
}


static float EFS_NormalFlameViewAlpha( const float *origin )
{
    const float dx = origin[0] - v_origin[0];
    const float dy = origin[1] - v_origin[1];
    const float dz = origin[2] - v_origin[2];
    const float distanceSquared = dx*dx + dy*dy + dz*dz;

    if( distanceSquared < 1.0f )
        return 1.0f;

    const float upAmount = dz / sqrtf(distanceSquared);

    if( upAmount < -0.75f )
        return 0.0f;
    if( upAmount < -0.65f )
        return EFS_Clamp((upAmount + 0.75f)*10.0f,0.0f,1.0f);
    if( upAmount > 0.85f )
        return 0.0f;
    if( upAmount > 0.75f )
        return EFS_Clamp((0.85f - upAmount)*10.0f,0.0f,1.0f);

    return 1.0f;
}

static void EFS_DrawChildFlames( float now, const float *right, const float *up )
{
    if( !g_hFireSprite || !gEngfuncs.pTriAPI ||
        !gEngfuncs.pTriAPI->SpriteTexture || !gEngfuncs.pTriAPI->Begin ||
        !gEngfuncs.pTriAPI->End || !gEngfuncs.pTriAPI->Color4f ||
        !gEngfuncs.pTriAPI->TexCoord2f || !gEngfuncs.pTriAPI->Vertex3f )
        return;

    struct model_s *model =
        (struct model_s *)gEngfuncs.GetSpritePointer(g_hFireSprite);
    if( !model )
        return;

    static const float childScale[4] = {
        1.00f, 0.88f, 0.72f, 0.58f
    };

    gEngfuncs.pTriAPI->RenderMode(kRenderTransAdd);
    gEngfuncs.pTriAPI->CullFace(TRI_NONE);

    int rendered = 0;

    for( efs_emitter_t *e = g_Emitters;
         e && rendered < EFS_MAX_RENDER_FLAMES;
         e = e->next )
    {
        if( !e->emitting || (e->flags & EFS_PLASMA) ||
            e->fireStrength <= 0.001f )
            continue;

        const float viewAlpha = EFS_NormalFlameViewAlpha(e->origin);
        if( viewAlpha <= 0.001f )
            continue;

        const float strength =
            EFS_Clamp(e->fireStrength,0.0f,1.0f);

        const float baseScale =
            EFS_Clamp(e->fireSize / 64.0f,0.0f,16.0f) * strength * 1.25f;

        for( int i = 0; i < 4 && rendered < EFS_MAX_RENDER_FLAMES; ++i )
        {
            const float scale = baseScale * childScale[i];
            if( scale <= 0.001f )
                continue;

            float x = e->origin[0];
            float y = e->origin[1];

            if( i > 0 )
            {
                const float childSpread = EFS_Clamp(
                        e->fireSize * EFS_FLAME_CHILD_SPREAD,12.0f,64.0f
                );
                const float angle =
                    (float)e->entityIndex * 0.731f +
                    (float)(i-1) * 2.0943951f +
                    sinf(now*0.9f + (float)i*2.1f)*0.12f;

                x += cosf(angle) * childSpread;
                y += sinf(angle) * childSpread;
            }

            const float z =
                e->origin[2] + scale * 128.0f +
                sinf(now*(5.0f+(float)i) +
                    (float)e->entityIndex)*scale*2.0f;

            const float halfWidth = scale * 64.0f;
            const float halfHeight = scale * 128.0f;

            const float rx = right[0]*halfWidth;
            const float ry = right[1]*halfWidth;
            const float rz = right[2]*halfWidth;
            const float ux = up[0]*halfHeight;
            const float uy = up[1]*halfHeight;
            const float uz = up[2]*halfHeight;

            int frame = (int)(
                now*(15.0f+(float)i*4.0f) +
                (float)e->entityIndex*7.0f +
                (float)i*(float)g_iFireFrames*0.25f
            );

            frame %= g_iFireFrames;
            if( frame < 0 )
                frame += g_iFireFrames;

            if( !gEngfuncs.pTriAPI->SpriteTexture(model,frame) )
                continue;

            const float layerAlpha =
                viewAlpha * (i == 0 ? 0.98f : 0.82f);

            gEngfuncs.pTriAPI->Color4f(
                1.0f,1.0f,1.0f,layerAlpha
            );
            gEngfuncs.pTriAPI->Brightness(1.0f);
            gEngfuncs.pTriAPI->Begin(TRI_QUADS);

            gEngfuncs.pTriAPI->TexCoord2f(0.0f,1.0f);
            gEngfuncs.pTriAPI->Vertex3f(
                x-rx-ux,y-ry-uy,z-rz-uz
            );

            gEngfuncs.pTriAPI->TexCoord2f(0.0f,0.0f);
            gEngfuncs.pTriAPI->Vertex3f(
                x-rx+ux,y-ry+uy,z-rz+uz
            );

            gEngfuncs.pTriAPI->TexCoord2f(1.0f,0.0f);
            gEngfuncs.pTriAPI->Vertex3f(
                x+rx+ux,y+ry+uy,z+rz+uz
            );

            gEngfuncs.pTriAPI->TexCoord2f(1.0f,1.0f);
            gEngfuncs.pTriAPI->Vertex3f(
                x+rx-ux,y+ry-uy,z+rz-uz
            );

            gEngfuncs.pTriAPI->End();
            ++rendered;
        }
    }

    gEngfuncs.pTriAPI->RenderMode(kRenderNormal);
    gEngfuncs.pTriAPI->CullFace(TRI_FRONT);
}

static void EFS_DrawAboveFlames( float now, const float *right, const float *up )
{
	if( !g_hFireSprite || !gEngfuncs.pTriAPI ||
		!gEngfuncs.pTriAPI->SpriteTexture || !gEngfuncs.pTriAPI->Begin ||
		!gEngfuncs.pTriAPI->End || !gEngfuncs.pTriAPI->Color4f ||
		!gEngfuncs.pTriAPI->TexCoord2f || !gEngfuncs.pTriAPI->Vertex3f )
		return;

	struct model_s *model = (struct model_s *)gEngfuncs.GetSpritePointer(g_hFireSprite);
	if( !model )
		return;
	const int frame = (int)(now*10.0f) % g_iFireFrames;
	if( !gEngfuncs.pTriAPI->SpriteTexture(model,frame) )
		return;

	gEngfuncs.pTriAPI->RenderMode(kRenderTransAdd);
	gEngfuncs.pTriAPI->CullFace(TRI_NONE);
	gEngfuncs.pTriAPI->Begin(TRI_QUADS);
	for( efs_emitter_t *e = g_Emitters; e; e = e->next )
	{
		if( !e->emitting || !( e->flags & EFS_VISIBLE_FROM_ABOVE ) )
			continue;
		const float dx = e->origin[0] - v_origin[0];
		const float dy = e->origin[1] - v_origin[1];
		const float dz = e->origin[2] - v_origin[2];
		if( dx*dx + dy*dy + dz*dz > 512.0f * 512.0f )
			continue;
		const float viewAlpha = EFS_AboveViewAlpha(e->origin);
		if( viewAlpha <= 0.001f )
			continue;

		// A camera-facing sprite mirrors Source's separate C_Sprite layer;
		// unlike the previous floor quad, it retains the flame's upright art.
		const float visualScale = EFS_Clamp(e->fireStrength,0.0f,1.0f);
		const float halfWidth = EFS_Clamp(e->fireSize*0.24f*visualScale,1.0f,52.0f);
		const float halfHeight = EFS_Clamp(e->fireSize*0.46f*visualScale,1.0f,96.0f);
		const float x = e->origin[0], y = e->origin[1], z = e->origin[2] + halfHeight;
		const float rx = right[0]*halfWidth, ry = right[1]*halfWidth, rz = right[2]*halfWidth;
		const float ux = up[0]*halfHeight, uy = up[1]*halfHeight, uz = up[2]*halfHeight;
		// Source's angular fade is independent of heat; fire scale carries
		// the heat fraction instead.
		const float alpha = 0.34f * viewAlpha;
		gEngfuncs.pTriAPI->Color4f(1.0f,1.0f,1.0f,alpha);
		gEngfuncs.pTriAPI->Brightness(1.0f);
		gEngfuncs.pTriAPI->TexCoord2f(0.0f,1.0f); gEngfuncs.pTriAPI->Vertex3f(x-rx-ux,y-ry-uy,z-rz-uz);
		gEngfuncs.pTriAPI->TexCoord2f(0.0f,0.0f); gEngfuncs.pTriAPI->Vertex3f(x-rx+ux,y-ry+uy,z-rz+uz);
		gEngfuncs.pTriAPI->TexCoord2f(1.0f,0.0f); gEngfuncs.pTriAPI->Vertex3f(x+rx+ux,y+ry+uy,z+rz+uz);
		gEngfuncs.pTriAPI->TexCoord2f(1.0f,1.0f); gEngfuncs.pTriAPI->Vertex3f(x+rx-ux,y+ry-uy,z+rz-uz);
	}
	gEngfuncs.pTriAPI->End();
	gEngfuncs.pTriAPI->RenderMode(kRenderNormal);
	gEngfuncs.pTriAPI->CullFace(TRI_FRONT);
}

void EnvFireSmoke_Draw( void )
{
	if( !gEngfuncs.pTriAPI ||
		!gEngfuncs.pTriAPI->SpriteTexture || !gEngfuncs.pTriAPI->Begin ||
		!gEngfuncs.pTriAPI->End || !gEngfuncs.pTriAPI->Color4f ||
		!gEngfuncs.pTriAPI->TexCoord2f || !gEngfuncs.pTriAPI->Vertex3f )
		return;

	float angles[3] = {0.0f,0.0f,0.0f}, forward[3], right[3], up[3];
	gEngfuncs.GetViewAngles(angles);
	gEngfuncs.pfnAngleVectors(angles,forward,right,up);
	const float now = gEngfuncs.GetClientTime();
	EFS_DrawChildFlames( now, right, up );
	EFS_DrawAboveFlames( now, right, up );
	if( !g_hSmokeSprite ) return;
	const float camX = v_origin[0], camY = v_origin[1], camZ = v_origin[2];
	efs_puff_t puffs[EFS_MAX_RENDER_PUFFS];
	int count = 0;
	int emitterCount = g_iEmitterCount;
	int start = emitterCount > 0 ? g_iRenderStart % emitterCount : 0;
	efs_emitter_t *e = EFS_GetAt(start);

	for( int visited = 0; visited < emitterCount && e; ++visited )
	{
		efs_emitter_t *next = e->next ? e->next : g_Emitters;
		efs_puff_t chosen[EFS_RENDER_PER_EMITTER];
		int chosenCount = 0;
		const float densityBlend = EFS_Clamp(
			e->timeAccumulator / EFS_STEP,0.0f,1.0f
		);
		const int sampleLimit = emitterCount > 0 ?
			( EFS_MAX_RENDER_PUFFS / emitterCount < 1 ? 1 :
				( EFS_MAX_RENDER_PUFFS / emitterCount > EFS_RENDER_PER_EMITTER ?
					EFS_RENDER_PER_EMITTER : EFS_MAX_RENDER_PUFFS / emitterCount ) ) :
			EFS_RENDER_PER_EMITTER;
		const int innerX = e->nx - 2;
		const int innerY = e->ny - 2;
		const int innerZ = e->nz - 2;

		int binsX = innerX < 4 ? innerX : 4;
		int binsY = innerY < 4 ? innerY : 4;

		if( binsX > sampleLimit )
		    binsX = sampleLimit;
		if( binsY > sampleLimit / binsX )
		    binsY = sampleLimit / binsX;
		if( binsY < 1 )
		    binsY = 1;

		int binsZ = (sampleLimit + binsX*binsY - 1) / (binsX*binsY);
		if( binsZ > innerZ )
		    binsZ = innerZ;

		const int totalBins = binsX * binsY * binsZ;
		const int binsToVisit = sampleLimit < totalBins ?
		    sampleLimit : totalBins;


		for( int slot = 0; slot < binsToVisit; ++slot )
		{
		    const int bin = (slot * totalBins) / binsToVisit;
		    const int bx = bin % binsX;
		    const int by = (bin / binsX) % binsY;
		    const int bz = bin / (binsX*binsY);

		    const int xStart = 1 + (bx * innerX) / binsX;
		    const int xEnd = 1 + ((bx+1) * innerX) / binsX;
		    const int yStart = 1 + (by * innerY) / binsY;
		    const int yEnd = 1 + ((by+1) * innerY) / binsY;
		    const int zStart = 1 + (bz * innerZ) / binsZ;
		    const int zEnd = 1 + ((bz+1) * innerZ) / binsZ;

		    float bestDensity = 0.008f;
		    int bestX = -1, bestY = -1, bestZ = -1;
		    int bestCell = -1;

		    for( int z = zStart; z < zEnd; ++z )
		        for( int y = yStart; y < yEnd; ++y )
		            for( int x = xStart; x < xEnd; ++x )
		            {
		                const int cell = EFS_I(e,x,y,z);
		                if( e->solid[cell] )
		                    continue;

		                const float density = EFS_Clamp(
		                    e->densityPrevious[cell] +
		                    (e->density[0][cell] -
		                     e->densityPrevious[cell]) * densityBlend,
		                    0.0f,1.0f);

		                if( density > bestDensity )
		                {
		                    bestDensity = density;
		                    bestX = x;
		                    bestY = y;
		                    bestZ = z;
		                    bestCell = cell;
		                }
		            }

		    if( bestCell < 0 )
		        continue;

		    efs_puff_t puff;

		    puff.position[0] = e->origin[0] +
		        (bestX-(e->nx-1)*0.5f)*e->cellSize[0];
		    puff.position[1] = e->origin[1] +
		        (bestY-(e->ny-1)*0.5f)*e->cellSize[1];
		    puff.position[2] = e->origin[2] +
		        (bestZ-0.5f)*e->cellSize[2];

		    puff.density = bestDensity;

		    const float dx = puff.position[0]-camX;
		    const float dy = puff.position[1]-camY;
		    const float dz = puff.position[2]-camZ;
		    puff.distanceSquared = dx*dx+dy*dy+dz*dz;

		    // Stable per-cell variation: independent roll and phase,
		    // without random-number calls or frame-to-frame instability.
		    const unsigned int hash =
		        ((unsigned int)bestCell * 2654435761u) ^
		        ((unsigned int)e->entityIndex * 2246822519u);

		    puff.phase = (float)(hash & 65535u) *
		        (6.28318530718f / 65536.0f);

		    puff.rotationSpeed = 0.10f +
		        (float)((hash >> 16) & 255u) * (0.18f / 255.0f);

		    if( hash & 0x80000000u )
		        puff.rotationSpeed = -puff.rotationSpeed;

		    const float heightFraction =
		        (float)bestZ / (float)(e->nz-1);

		    const float sizeVariation =
		        0.92f + 0.16f * (float)(hash & 255u) / 255.0f;

		    puff.halfSize =
		        0.5f * (e->cellSize[0]+e->cellSize[1]) *
		        (1.05f + 1.25f*heightFraction) * sizeVariation;

		    puff.plasma = (e->flags & EFS_PLASMA) != 0;

		    chosen[chosenCount++] = puff;
		}
		for( int i = 0; i < chosenCount && count < EFS_MAX_RENDER_PUFFS; ++i )
			puffs[count++] = chosen[i];
		e = next;
	}
	if( emitterCount > 0 )
	{
		// Above the global puff cap, render successive batches rather than
		// advancing a single slot and starving emitters far down the list.
		const int advance = emitterCount > EFS_MAX_RENDER_PUFFS ?
			EFS_MAX_RENDER_PUFFS : 1;
		g_iRenderStart = (start + advance) % emitterCount;
	}

	// Alpha blending is order-dependent; render far samples first.
	for( int i = 1; i < count; ++i )
	{
		efs_puff_t puff = puffs[i];
		int j = i;
		while( j > 0 && puffs[j-1].distanceSquared < puff.distanceSquared )
		{
			puffs[j] = puffs[j-1];
			--j;
		}
		puffs[j] = puff;
	}
	if( count <= 0 ) return;

	struct model_s *model = (struct model_s *)gEngfuncs.GetSpritePointer(g_hSmokeSprite);
	if( !model ) return;
	const int frame = (int)(now*4.0f) % g_iSmokeFrames;
	if( !gEngfuncs.pTriAPI->SpriteTexture(model,frame) ) return;

	gEngfuncs.pTriAPI->RenderMode(kRenderTransAlpha);
	gEngfuncs.pTriAPI->CullFace(TRI_NONE);
	gEngfuncs.pTriAPI->Begin(TRI_QUADS);
    for( int i = 0; i < count; ++i )
    {
	const efs_puff_t *p = &puffs[i];

	// Smooth density-to-opacity response instead of a hard minimum
	// opacity that makes weak samples look like dark square blocks.
	float density01 = EFS_Clamp(
	    (p->density-0.008f) / 0.34f,0.0f,1.0f);
	density01 = density01*density01*(3.0f-2.0f*density01);

	const float alpha =
	    0.22f * density01 *
	    (0.95f + 0.05f*sinf(now*0.43f+p->phase));

	const float grey = EFS_Clamp(
	    0.80f + 0.055f*sinf(now*0.21f+p->phase*0.7f),
	    0.72f,0.88f);

	const float red = p->plasma ? 0.58f : grey;
	const float green = p->plasma ? 0.64f : grey;
	const float blue = p->plasma ? 0.76f : grey;

	// Each sample has a different roll speed and phase, borrowing
	// the independent particle rotation used by Source smokestacks.
	const float roll = p->phase + now*p->rotationSpeed;
	const float cr = cosf(roll);
	const float sr = sinf(roll);

	const float rx = right[0]*cr + up[0]*sr;
	const float ry = right[1]*cr + up[1]*sr;
	const float rz = right[2]*cr + up[2]*sr;

	const float ux = up[0]*cr - right[0]*sr;
	const float uy = up[1]*cr - right[1]*sr;
	const float uz = up[2]*cr - right[2]*sr;

	// Small continuous drift prevents a rigid, repeating lattice.
	const float drift = p->halfSize*0.08f;
	const float centerX = p->position[0] +
	    sinf(now*0.43f+p->phase)*drift;
	const float centerY = p->position[1] +
	    cosf(now*0.37f+p->phase*1.37f)*drift;
	const float centerZ = p->position[2] +
	    sinf(now*0.29f+p->phase*0.73f)*drift*0.15f;

	const float h = p->halfSize *
	    (1.0f + 0.025f*sinf(now*0.32f+p->phase));

	const float ax = centerX-rx*h-ux*h;
	const float ay = centerY-ry*h-uy*h;
	const float az = centerZ-rz*h-uz*h;

	const float bx = centerX-rx*h+ux*h;
	const float by = centerY-ry*h+uy*h;
	const float bz = centerZ-rz*h+uz*h;

	const float cx = centerX+rx*h+ux*h;
	const float cy = centerY+ry*h+uy*h;
	const float cz = centerZ+rz*h+uz*h;

	const float dx = centerX+rx*h-ux*h;
	const float dy = centerY+ry*h-uy*h;
	const float dz = centerZ+rz*h-uz*h;

	gEngfuncs.pTriAPI->Color4f(red,green,blue,alpha);
	gEngfuncs.pTriAPI->Brightness(1.0f);
	gEngfuncs.pTriAPI->TexCoord2f(0.0f,1.0f);
	gEngfuncs.pTriAPI->Vertex3f(ax,ay,az);
	gEngfuncs.pTriAPI->TexCoord2f(0.0f,0.0f);
	gEngfuncs.pTriAPI->Vertex3f(bx,by,bz);
	gEngfuncs.pTriAPI->TexCoord2f(1.0f,0.0f);
	gEngfuncs.pTriAPI->Vertex3f(cx,cy,cz);
	gEngfuncs.pTriAPI->TexCoord2f(1.0f,1.0f);
	gEngfuncs.pTriAPI->Vertex3f(dx,dy,dz);
    }

	gEngfuncs.pTriAPI->End();
	gEngfuncs.pTriAPI->RenderMode(kRenderNormal);
	gEngfuncs.pTriAPI->CullFace(TRI_FRONT);
}
