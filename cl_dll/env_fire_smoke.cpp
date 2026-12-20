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
#define EFS_FLOAT_FIELDS 10
#define EFS_MEMORY_BUDGET (20u * 1024u * 1024u)
#define EFS_RENDER_PER_EMITTER 26
#define EFS_MAX_RENDER_PUFFS 384
#define EFS_MAX_DLIGHTS_PER_FRAME 32
#define EFS_STEP 0.05f
#define EFS_FRAME_CAP 0.15f
#define EFS_MAX_ACCUMULATED_TIME 0.50f
#define EFS_MAX_STEP_DT 0.15f
#define EFS_SOLVER_WORK_PASSES 48
#define EFS_SOLVER_WORK_BUDGET (EFS_HIGH_CELLS * EFS_SOLVER_WORK_PASSES * 2u)
#define EFS_VISCOSITY 0.00075f
#define EFS_DENSITY_DIFFUSION 0.00035f
#define EFS_DISSIPATION 0.16f
#define EFS_TAIL_SECONDS 14.0f
#define EFS_PLASMA             0x01
#define EFS_SMOKELESS          0x02
#define EFS_NO_GLOW            0x04
#define EFS_VISIBLE_FROM_ABOVE 0x08
#define EFS_DLIGHT_KEY_BASE     0x40000000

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

static int EFS_I( const efs_emitter_t *e, int x, int y, int z )
{
	return ( z * e->ny + y ) * e->nx + x;
}

static void EFS_SetGridScale( efs_emitter_t *e )
{
	const float base = EFS_Clamp( e->fireSize * 0.12f, 4.0f, 48.0f );
	// Preserve the same approximate world-space volume as the grid is reduced.
	e->cellSize[0] = base * (float)( EFS_HIGH_NX - 2 ) / (float)( e->nx - 2 );
	e->cellSize[1] = base * (float)( EFS_HIGH_NY - 2 ) / (float)( e->ny - 2 );
	e->cellSize[2] = base * (float)( EFS_HIGH_NZ - 2 ) / (float)( e->nz - 2 );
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
	if( !e->emitting || e->emission <= 0.0f ) return;
	const float cx = (float)(e->nx - 1) * 0.5f;
	const float cy = (float)(e->ny - 1) * 0.5f;
	for( int z = 1; z <= 3 && z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const float dx = (x-cx)/1.35f, dy = (y-cy)/1.35f, dz = (z-1.0f)*0.75f;
				const float weight = expf(-0.5f*(dx*dx+dy*dy+dz*dz));
				const int i = EFS_I(e,x,y,z);
				if( e->solid[i] ) continue;
				e->density[0][i] = EFS_Clamp(e->density[0][i] + dt*e->emission*1.15f*weight,0.0f,1.0f);
				e->velocity[2][0][i] += dt*e->emission*0.32f*weight;
			}
}

static void EFS_Force( efs_emitter_t *e, float dt )
{
	for( int z = 1; z < e->nz - 1; ++z )
		for( int y = 1; y < e->ny - 1; ++y )
			for( int x = 1; x < e->nx - 1; ++x )
			{
				const int i = EFS_I(e,x,y,z);
				if( e->solid[i] ) continue;
				const float d = e->density[0][i];
				if( d < 0.001f ) continue;
				e->velocity[2][0][i] += dt*d*0.20f;
				// Weak ambient forcing is deliberately independent of vorticity
				// confinement, retaining the original 1999 Stable Fluids baseline.
				e->velocity[0][0][i] += dt*d*0.035f*sinf(e->simulationTime*0.83f+z*0.31f+y*0.17f);
				e->velocity[1][0][i] += dt*d*0.028f*cosf(e->simulationTime*0.71f+x*0.27f+z*0.19f);
			}
}

static void EFS_Step( efs_emitter_t *e, float dt )
{
	const size_t arrayBytes = (size_t)e->cells * sizeof(float);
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
		efs_emitter_t *e = EFS_GetAt(start);
		unsigned int workRemaining = EFS_SOLVER_WORK_BUDGET;
		int lastProcessed = -1;

		for( int visited = 0; visited < g_iEmitterCount && e; ++visited )
		{
			efs_emitter_t *next = e->next ? e->next : g_Emitters;
			const unsigned int cost = (unsigned int)e->cells * EFS_SOLVER_WORK_PASSES;
			if( e->timeAccumulator >= EFS_STEP && cost <= workRemaining )
			{
				const float dt = EFS_Clamp(e->timeAccumulator,EFS_STEP,EFS_MAX_STEP_DT);
				EFS_Step(e,dt);
				e->timeAccumulator -= dt;
				workRemaining -= cost;
				lastProcessed = visited;
				if( !e->emitting &&
					( now-e->lastStopTime > EFS_TAIL_SECONDS || EFS_MaxDensity(e) < 0.004f ) )
					e->expired = 1;
			}
			if( !e->emitting && now-e->lastStopTime > EFS_TAIL_SECONDS )
				e->expired = 1;
			e = next;
			if( e == NULL ) e = g_Emitters;
		}

		// Resume immediately after the last emitter that actually consumed
		// solver budget. Advancing by one unconditionally would repeatedly
		// overlap two-emitter batches and waste half the available work.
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

	if( !modelname && ent->model )
		modelname = ent->model->name;
	if( !modelname || strcmp( modelname, "sprites/fire.spr" ) != 0 )
		return;

	// CSprite::pev->owner is the env_fire entity index. Only modify flames
	// registered by this effect system; leave unrelated fire.spr entities alone.
	efs_emitter_t *e = EFS_FindOwnerEmitter( ent->curstate.owner );
	if( !e || ( e->flags & EFS_PLASMA ) ||
		!( e->flags & EFS_VISIBLE_FROM_ABOVE ) )
		return;

	const float dx = ent->origin[0] - v_origin[0];
	const float dy = ent->origin[1] - v_origin[1];
	const float dz = ent->origin[2] - v_origin[2];
	const float distanceSquared = dx*dx + dy*dy + dz*dz;
	if( distanceSquared < 1.0f )
		return;

	const float upAmount = dz / sqrtf(distanceSquared);
	int shade = 255;
	if( upAmount < -0.75f )
		shade = 0;
	else if( upAmount < -0.65f )
		shade = 255 - (int)((upAmount + 0.65f) * -10.0f * 255.0f);
	else if( upAmount > 0.85f )
		shade = 0;
	else if( upAmount > 0.75f )
		shade = 255 - (int)((upAmount - 0.75f) * 10.0f * 255.0f);

	shade = (int)EFS_Clamp((float)shade,0.0f,255.0f);
	ent->curstate.rendercolor.r = (byte)shade;
	ent->curstate.rendercolor.g = (byte)shade;
	ent->curstate.rendercolor.b = (byte)shade;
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
		const int sampleLimit = emitterCount > 0 ?
			( EFS_MAX_RENDER_PUFFS / emitterCount < 1 ? 1 :
				( EFS_MAX_RENDER_PUFFS / emitterCount > EFS_RENDER_PER_EMITTER ?
					EFS_RENDER_PER_EMITTER : EFS_MAX_RENDER_PUFFS / emitterCount ) ) :
			EFS_RENDER_PER_EMITTER;
		for( int z = 1; z < e->nz - 1; ++z )
			for( int y = 1; y < e->ny - 1; ++y )
				for( int x = 1; x < e->nx - 1; ++x )
				{
					const int cell = EFS_I(e,x,y,z);
					const float density = e->solid[cell] ? 0.0f : e->density[0][cell];
					if( density < 0.035f ) continue;
					efs_puff_t puff;
					puff.position[0] = e->origin[0] + (x-(e->nx-1)*0.5f)*e->cellSize[0];
					puff.position[1] = e->origin[1] + (y-(e->ny-1)*0.5f)*e->cellSize[1];
					puff.position[2] = e->origin[2] + (z-0.5f)*e->cellSize[2];
					puff.density = density;
					const float dx = puff.position[0]-camX, dy = puff.position[1]-camY, dz = puff.position[2]-camZ;
					puff.distanceSquared = dx*dx+dy*dy+dz*dz;
					puff.halfSize = 0.5f*(e->cellSize[0]+e->cellSize[1]) *
						(0.85f+1.25f*(float)z/(float)e->nz);
					puff.plasma = ( e->flags & EFS_PLASMA ) != 0;

					int at = chosenCount;
					if( at >= sampleLimit ) at = sampleLimit-1;
					if( chosenCount == sampleLimit && density <= chosen[at].density ) continue;
					if( chosenCount < sampleLimit ) ++chosenCount;
					while( at > 0 && chosen[at-1].density < density )
					{
						if( at < sampleLimit ) chosen[at] = chosen[at-1];
						--at;
					}
					chosen[at] = puff;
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
		const float red = p->plasma ? 0.58f : 0.68f;
		const float green = p->plasma ? 0.64f : 0.68f;
		const float blue = p->plasma ? 0.76f : 0.66f;
		const float alpha = EFS_Clamp(p->density*0.62f,0.025f,0.42f);
		const float h = p->halfSize;
		const float ax = p->position[0]-right[0]*h-up[0]*h;
		const float ay = p->position[1]-right[1]*h-up[1]*h;
		const float az = p->position[2]-right[2]*h-up[2]*h;
		const float bx = p->position[0]-right[0]*h+up[0]*h;
		const float by = p->position[1]-right[1]*h+up[1]*h;
		const float bz = p->position[2]-right[2]*h+up[2]*h;
		const float cx = p->position[0]+right[0]*h+up[0]*h;
		const float cy = p->position[1]+right[1]*h+up[1]*h;
		const float cz = p->position[2]+right[2]*h+up[2]*h;
		const float dx = p->position[0]+right[0]*h-up[0]*h;
		const float dy = p->position[1]+right[1]*h-up[1]*h;
		const float dz = p->position[2]+right[2]*h-up[2]*h;

		gEngfuncs.pTriAPI->Color4f(red,green,blue,alpha);
		gEngfuncs.pTriAPI->Brightness(1.0f);
		gEngfuncs.pTriAPI->TexCoord2f(0.0f,1.0f); gEngfuncs.pTriAPI->Vertex3f(ax,ay,az);
		gEngfuncs.pTriAPI->TexCoord2f(0.0f,0.0f); gEngfuncs.pTriAPI->Vertex3f(bx,by,bz);
		gEngfuncs.pTriAPI->TexCoord2f(1.0f,0.0f); gEngfuncs.pTriAPI->Vertex3f(cx,cy,cz);
		gEngfuncs.pTriAPI->TexCoord2f(1.0f,1.0f); gEngfuncs.pTriAPI->Vertex3f(dx,dy,dz);
	}
	gEngfuncs.pTriAPI->End();
	gEngfuncs.pTriAPI->RenderMode(kRenderNormal);
	gEngfuncs.pTriAPI->CullFace(TRI_FRONT);
}
