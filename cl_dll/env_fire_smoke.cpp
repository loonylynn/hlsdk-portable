// Client-side env_fire smoke: 3-D Stable Fluids (Jos Stam, SIGGRAPH 1999).
// Source SDK code is used only as a reference for emitter lifecycle and scale.
// No Source particle-system implementation is copied.
//
// Per step: external forces -> semi-Lagrangian advection -> implicit
// diffusion -> pressure projection. Smoke density is a separate scalar field.

#include "hud.h"
#include "cl_util.h"
#include "parsemsg.h"
#include "triangleapi.h"
#include "env_fire_smoke.h"
#include "const.h"

#include <math.h>
#include <string.h>

extern vec3_t v_origin;

#define EFS_NX 12
#define EFS_NY 12
#define EFS_NZ 20
#define EFS_CELLS (EFS_NX * EFS_NY * EFS_NZ)
#define EFS_MAX_EMITTERS 6
#define EFS_RENDER_PER_EMITTER 26
#define EFS_MAX_PUFFS (EFS_MAX_EMITTERS * EFS_RENDER_PER_EMITTER)
#define EFS_STEP 0.05f
#define EFS_FRAME_CAP 0.15f
#define EFS_MAX_STEPS 3
#define EFS_VISCOSITY 0.00075f
#define EFS_DENSITY_DIFFUSION 0.00035f
#define EFS_DISSIPATION 0.16f
#define EFS_TAIL_SECONDS 14.0f
#define EFS_PLASMA 0x01

struct efs_emitter_t
{
	int used, entityIndex, emitting, flags;
	float origin[3], fireSize, emission, targetEmission, cellSize;
	float lastStopTime, simulationTime;
	float density[2][EFS_CELLS];
	float velocity[3][2][EFS_CELLS];
	float pressure[EFS_CELLS], divergence[EFS_CELLS];
};

struct efs_puff_t
{
	float position[3], density, distanceSquared, halfSize;
	int plasma;
};

static efs_emitter_t g_Emitters[EFS_MAX_EMITTERS];
static int g_hSmokeSprite = 0;
static int g_iSmokeFrames = 1;
static float g_flLastUpdate = -1.0f;
static float g_flAccumulator = 0.0f;
static int g_bMissingSpriteWarned = 0;

static float EFS_Clamp( float x, float lo, float hi )
{
	if( x < lo ) return lo;
	if( x > hi ) return hi;
	return x;
}

static int EFS_I( int x, int y, int z )
{
	return ( z * EFS_NY + y ) * EFS_NX + x;
}

static void EFS_Boundary( int axis, float *f )
{
	// Solid side walls and floor, with an outflow condition at the top.
	for( int z=1; z<EFS_NZ-1; ++z )
		for( int y=1; y<EFS_NY-1; ++y )
		{
			f[EFS_I(0,y,z)] = axis==1 ? -f[EFS_I(1,y,z)] : f[EFS_I(1,y,z)];
			f[EFS_I(EFS_NX-1,y,z)] = axis==1 ? -f[EFS_I(EFS_NX-2,y,z)] : f[EFS_I(EFS_NX-2,y,z)];
		}
	for( int z=1; z<EFS_NZ-1; ++z )
		for( int x=1; x<EFS_NX-1; ++x )
		{
			f[EFS_I(x,0,z)] = axis==2 ? -f[EFS_I(x,1,z)] : f[EFS_I(x,1,z)];
			f[EFS_I(x,EFS_NY-1,z)] = axis==2 ? -f[EFS_I(x,EFS_NY-2,z)] : f[EFS_I(x,EFS_NY-2,z)];
		}
	for( int y=1; y<EFS_NY-1; ++y )
		for( int x=1; x<EFS_NX-1; ++x )
		{
			f[EFS_I(x,y,0)] = axis==3 ? -f[EFS_I(x,y,1)] : f[EFS_I(x,y,1)];
			f[EFS_I(x,y,EFS_NZ-1)] = f[EFS_I(x,y,EFS_NZ-2)];
		}
	for( int z=0; z<EFS_NZ; ++z )
		for( int y=0; y<EFS_NY; ++y )
			for( int x=0; x<EFS_NX; ++x )
			{
				if( x>0 && x<EFS_NX-1 && y>0 && y<EFS_NY-1 && z>0 && z<EFS_NZ-1 )
					continue;
				const int nx=x==0?1:(x==EFS_NX-1?EFS_NX-2:x);
				const int ny=y==0?1:(y==EFS_NY-1?EFS_NY-2:y);
				const int nz=z==0?1:(z==EFS_NZ-1?EFS_NZ-2:z);
				f[EFS_I(x,y,z)] = f[EFS_I(nx,ny,nz)];
			}
}

static void EFS_LinearSolve( int axis, float *dst, const float *src, float a, int iterations )
{
	const float inverseC=1.0f/(1.0f+6.0f*a);
	for( int it=0; it<iterations; ++it )
	{
		for( int z=1; z<EFS_NZ-1; ++z )
			for( int y=1; y<EFS_NY-1; ++y )
				for( int x=1; x<EFS_NX-1; ++x )
				{
					const int i=EFS_I(x,y,z);
					const float sum=dst[i-1]+dst[i+1]+dst[i-EFS_NX]+dst[i+EFS_NX]+
						dst[i-EFS_NX*EFS_NY]+dst[i+EFS_NX*EFS_NY];
					dst[i]=(src[i]+a*sum)*inverseC;
				}
		EFS_Boundary(axis,dst);
	}
}

static float EFS_Sample( const float *f, float x, float y, float z )
{
	const int x0=(int)floorf(x), y0=(int)floorf(y), z0=(int)floorf(z);
	const int x1=x0+1, y1=y0+1, z1=z0+1;
	const float sx=x-x0, sy=y-y0, sz=z-z0;
	const float c00=f[EFS_I(x0,y0,z0)]*(1.0f-sx)+f[EFS_I(x1,y0,z0)]*sx;
	const float c10=f[EFS_I(x0,y1,z0)]*(1.0f-sx)+f[EFS_I(x1,y1,z0)]*sx;
	const float c01=f[EFS_I(x0,y0,z1)]*(1.0f-sx)+f[EFS_I(x1,y0,z1)]*sx;
	const float c11=f[EFS_I(x0,y1,z1)]*(1.0f-sx)+f[EFS_I(x1,y1,z1)]*sx;
	const float c0=c00*(1.0f-sy)+c10*sy;
	const float c1=c01*(1.0f-sy)+c11*sy;
	return c0*(1.0f-sz)+c1*sz;
}

static void EFS_Advect( int axis, float *dst, const float *src, const efs_emitter_t *e, float dt )
{
	const float dtX=dt*(float)(EFS_NX-2);
	const float dtY=dt*(float)(EFS_NY-2);
	const float dtZ=dt*(float)(EFS_NZ-2);
	for( int z=1; z<EFS_NZ-1; ++z )
		for( int y=1; y<EFS_NY-1; ++y )
			for( int x=1; x<EFS_NX-1; ++x )
			{
				const int i=EFS_I(x,y,z);
				const float bx=EFS_Clamp(x-dtX*e->velocity[0][0][i],0.5f,EFS_NX-1.5f);
				const float by=EFS_Clamp(y-dtY*e->velocity[1][0][i],0.5f,EFS_NY-1.5f);
				const float bz=EFS_Clamp(z-dtZ*e->velocity[2][0][i],0.5f,EFS_NZ-1.5f);
				dst[i]=EFS_Sample(src,bx,by,bz);
			}
	EFS_Boundary(axis,dst);
}

static void EFS_Project( efs_emitter_t *e )
{
	float *u=e->velocity[0][0], *v=e->velocity[1][0], *w=e->velocity[2][0];
	float *p=e->pressure, *div=e->divergence;
	memset(p,0,sizeof(e->pressure));
	memset(div,0,sizeof(e->divergence));
	for( int z=1; z<EFS_NZ-1; ++z )
		for( int y=1; y<EFS_NY-1; ++y )
			for( int x=1; x<EFS_NX-1; ++x )
			{
				const int i=EFS_I(x,y,z);
				div[i]=-0.5f*(u[i+1]-u[i-1]+v[i+EFS_NX]-v[i-EFS_NX]+
					w[i+EFS_NX*EFS_NY]-w[i-EFS_NX*EFS_NY]);
			}
	EFS_Boundary(0,div);
	// Jacobi relaxation for the pressure Poisson equation.
	for( int it=0; it<12; ++it )
	{
		for( int z=1; z<EFS_NZ-1; ++z )
			for( int y=1; y<EFS_NY-1; ++y )
				for( int x=1; x<EFS_NX-1; ++x )
				{
					const int i=EFS_I(x,y,z);
					p[i]=(div[i]+p[i-1]+p[i+1]+p[i-EFS_NX]+p[i+EFS_NX]+
						p[i-EFS_NX*EFS_NY]+p[i+EFS_NX*EFS_NY])/6.0f;
				}
		EFS_Boundary(0,p);
	}
	for( int z=1; z<EFS_NZ-1; ++z )
		for( int y=1; y<EFS_NY-1; ++y )
			for( int x=1; x<EFS_NX-1; ++x )
			{
				const int i=EFS_I(x,y,z);
				u[i]-=0.5f*(p[i+1]-p[i-1]);
				v[i]-=0.5f*(p[i+EFS_NX]-p[i-EFS_NX]);
				w[i]-=0.5f*(p[i+EFS_NX*EFS_NY]-p[i-EFS_NX*EFS_NY]);
			}
	EFS_Boundary(1,u);
	EFS_Boundary(2,v);
	EFS_Boundary(3,w);
}

static void EFS_Inject( efs_emitter_t *e, float dt )
{
	if( !e->emitting || e->emission<=0.0f ) return;
	const float cx=(float)(EFS_NX-1)*0.5f, cy=(float)(EFS_NY-1)*0.5f;
	for( int z=1; z<=3; ++z )
		for( int y=1; y<EFS_NY-1; ++y )
			for( int x=1; x<EFS_NX-1; ++x )
			{
				const float dx=(x-cx)/1.35f, dy=(y-cy)/1.35f, dz=(z-1.0f)*0.75f;
				const float weight=expf(-0.5f*(dx*dx+dy*dy+dz*dz));
				const int i=EFS_I(x,y,z);
				e->density[0][i]=EFS_Clamp(e->density[0][i]+dt*e->emission*1.15f*weight,0.0f,1.0f);
				e->velocity[2][0][i]+=dt*e->emission*0.32f*weight;
			}
}

static void EFS_Force( efs_emitter_t *e, float dt )
{
	for( int z=1; z<EFS_NZ-1; ++z )
		for( int y=1; y<EFS_NY-1; ++y )
			for( int x=1; x<EFS_NX-1; ++x )
			{
				const int i=EFS_I(x,y,z);
				const float d=e->density[0][i];
				if( d<0.001f ) continue;
				e->velocity[2][0][i]+=dt*d*0.20f;
				// Weak ambient forcing is part of the external-force stage.
				// This deliberately omits the later vorticity-confinement method.
				e->velocity[0][0][i]+=dt*d*0.035f*sinf(e->simulationTime*0.83f+z*0.31f+y*0.17f);
				e->velocity[1][0][i]+=dt*d*0.028f*cosf(e->simulationTime*0.71f+x*0.27f+z*0.19f);
			}
}

static float EFS_MaxDensity( const efs_emitter_t *e )
{
	float maximum=0.0f;
	for( int i=0; i<EFS_CELLS; ++i )
		if( e->density[0][i]>maximum ) maximum=e->density[0][i];
	return maximum;
}

static void EFS_Step( efs_emitter_t *e, float dt )
{
	e->simulationTime+=dt;
	e->emission+=(e->targetEmission-e->emission)*EFS_Clamp(dt*5.0f,0.0f,1.0f);
	EFS_Inject(e,dt);
	EFS_Force(e,dt);

	// Velocity: advect all components through the same old velocity field.
	for( int axis=0; axis<3; ++axis )
		EFS_Advect(axis+1,e->velocity[axis][1],e->velocity[axis][0],e,dt);

	const float n=(float)(EFS_NX-2);
	const float viscA=EFS_VISCOSITY*dt*n*n;
	for( int axis=0; axis<3; ++axis )
	{
		for( int i=0; i<EFS_CELLS; ++i )
			e->velocity[axis][0][i]=e->velocity[axis][1][i];
		EFS_LinearSolve(axis+1,e->velocity[axis][0],e->velocity[axis][1],viscA,4);
	}
	EFS_Project(e);

	// Smoke scalar: advect, diffuse, then dissipate.
	EFS_Advect(0,e->density[1],e->density[0],e,dt);
	for( int i=0; i<EFS_CELLS; ++i ) e->density[0][i]=e->density[1][i];
	EFS_LinearSolve(0,e->density[0],e->density[1],EFS_DENSITY_DIFFUSION*dt*n*n,4);
	const float decay=expf(-EFS_DISSIPATION*dt);
	for( int z=1; z<EFS_NZ-1; ++z )
		for( int y=1; y<EFS_NY-1; ++y )
			for( int x=1; x<EFS_NX-1; ++x )
			{
				const int i=EFS_I(x,y,z);
				e->density[0][i]=EFS_Clamp(e->density[0][i]*decay,0.0f,1.0f);
			}
	EFS_Boundary(0,e->density[0]);
	// Absorbing density outflow at the top keeps the plume from hitting a lid.
	for( int y=0; y<EFS_NY; ++y )
		for( int x=0; x<EFS_NX; ++x )
			e->density[0][EFS_I(x,y,EFS_NZ-1)]=0.0f;
}

static efs_emitter_t *EFS_Find( int id )
{
	for( int i=0; i<EFS_MAX_EMITTERS; ++i )
		if( g_Emitters[i].used && g_Emitters[i].entityIndex==id ) return &g_Emitters[i];
	return NULL;
}

static efs_emitter_t *EFS_Allocate( int id )
{
	efs_emitter_t *freeSlot=NULL, *oldestTail=NULL;
	for( int i=0; i<EFS_MAX_EMITTERS; ++i )
	{
		efs_emitter_t *e=&g_Emitters[i];
		if( e->used && e->entityIndex==id ) return e;
		if( !e->used && !freeSlot ) freeSlot=e;
		if( e->used && !e->emitting && (!oldestTail || e->lastStopTime<oldestTail->lastStopTime) )
			oldestTail=e;
	}
	efs_emitter_t *slot=freeSlot?freeSlot:oldestTail;
	if( !slot ) return NULL;
	memset(slot,0,sizeof(*slot));
	slot->used=1;
	slot->entityIndex=id;
	return slot;
}

int EnvFireSmoke_MsgFunc( const char *pszName, int iSize, void *pbuf )
{
	(void)pszName;
	if( !pbuf || iSize<3 ) return 0;
	BEGIN_READ(pbuf,iSize);
	const int action=READ_BYTE();
	const int id=READ_SHORT();
	if( id<=0 || id>=2048 ) return 0;
	efs_emitter_t *e=EFS_Find(id);
	if( action==1 )
	{
		if( e )
		{
			e->emitting=0;
			e->targetEmission=0.0f;
			e->lastStopTime=gEngfuncs.GetClientTime();
		}
		return 1;
	}
	if( (action!=0 && action!=2) || iSize<13 ) return 0;
	const float x=READ_COORD(), y=READ_COORD(), z=READ_COORD(), size=READ_COORD();
	const float emission=(float)READ_BYTE()/255.0f;
	const int flags=READ_BYTE();
	e=EFS_Allocate(id);
	if( !e ) return 1;
	if( action==2 )
	{
		memset(e,0,sizeof(*e));
		e->used=1;
		e->entityIndex=id;
	}
	e->origin[0]=x; e->origin[1]=y; e->origin[2]=z;
	e->fireSize=EFS_Clamp(size,8.0f,4096.0f);
	e->cellSize=EFS_Clamp(e->fireSize*0.12f,4.0f,48.0f);
	e->flags=flags;
	e->targetEmission=EFS_Clamp(emission,0.0f,1.0f);
	e->emitting=1;
	e->lastStopTime=0.0f;
	return 1;
}

void EnvFireSmoke_Clear( void )
{
	memset(g_Emitters,0,sizeof(g_Emitters));
	g_flLastUpdate=-1.0f;
	g_flAccumulator=0.0f;
}

void EnvFireSmoke_VidInit( void )
{
	if( g_hSmokeSprite ) return;
	g_hSmokeSprite=SPR_Load("sprites/steam1.spr");
	if( !g_hSmokeSprite ) g_hSmokeSprite=SPR_Load("sprites/steam.spr");
	if( g_hSmokeSprite )
	{
		g_iSmokeFrames=SPR_Frames(g_hSmokeSprite);
		if( g_iSmokeFrames<1 ) g_iSmokeFrames=1;
	}
	else if( !g_bMissingSpriteWarned )
	{
		g_bMissingSpriteWarned=1;
		if( gEngfuncs.Con_Printf )
			gEngfuncs.Con_Printf("env_fire smoke: sprites/steam1.spr and sprites/steam.spr missing; no visible smoke sprite is available.\n");
	}
}

void EnvFireSmoke_Update( void )
{
	const float now=gEngfuncs.GetClientTime();
	if( g_flLastUpdate<0.0f || now<g_flLastUpdate )
	{
		g_flLastUpdate=now;
		g_flAccumulator=0.0f;
		return;
	}
	float elapsed=now-g_flLastUpdate;
	g_flLastUpdate=now;
	if( elapsed>EFS_FRAME_CAP ) elapsed=EFS_FRAME_CAP;
	g_flAccumulator+=elapsed;
	int steps=0;
	while( g_flAccumulator>=EFS_STEP && steps<EFS_MAX_STEPS )
	{
		for( int i=0; i<EFS_MAX_EMITTERS; ++i )
		{
			efs_emitter_t *e=&g_Emitters[i];
			if( !e->used ) continue;
			EFS_Step(e,EFS_STEP);
			if( !e->emitting && (now-e->lastStopTime>EFS_TAIL_SECONDS || EFS_MaxDensity(e)<0.004f) )
				memset(e,0,sizeof(*e));
		}
		g_flAccumulator-=EFS_STEP;
		++steps;
	}
}

void EnvFireSmoke_Draw( void )
{
	if( !g_hSmokeSprite || !gEngfuncs.pTriAPI ||
		!gEngfuncs.pTriAPI->SpriteTexture || !gEngfuncs.pTriAPI->Begin ||
		!gEngfuncs.pTriAPI->End || !gEngfuncs.pTriAPI->Color4f ||
		!gEngfuncs.pTriAPI->TexCoord2f || !gEngfuncs.pTriAPI->Vertex3f )
		return;

	float angles[3]={0.0f,0.0f,0.0f}, forward[3], right[3], up[3];
	gEngfuncs.GetViewAngles(angles);
	gEngfuncs.pfnAngleVectors(angles,forward,right,up);
	const float now=gEngfuncs.GetClientTime();
	const float camX=v_origin[0], camY=v_origin[1], camZ=v_origin[2];
	efs_puff_t puffs[EFS_MAX_PUFFS];
	int count=0;

	for( int ei=0; ei<EFS_MAX_EMITTERS; ++ei )
	{
		const efs_emitter_t *e=&g_Emitters[ei];
		if( !e->used ) continue;
		efs_puff_t chosen[EFS_RENDER_PER_EMITTER];
		int chosenCount=0;
		for( int z=1; z<EFS_NZ-1; ++z )
			for( int y=1; y<EFS_NY-1; ++y )
				for( int x=1; x<EFS_NX-1; ++x )
				{
					const float density=e->density[0][EFS_I(x,y,z)];
					if( density<0.035f ) continue;
					efs_puff_t puff;
					puff.position[0]=e->origin[0]+(x-(EFS_NX-1)*0.5f)*e->cellSize;
					puff.position[1]=e->origin[1]+(y-(EFS_NY-1)*0.5f)*e->cellSize;
					puff.position[2]=e->origin[2]+(z-0.5f)*e->cellSize;
					puff.density=density;
					const float dx=puff.position[0]-camX, dy=puff.position[1]-camY, dz=puff.position[2]-camZ;
					puff.distanceSquared=dx*dx+dy*dy+dz*dz;
					puff.halfSize=e->cellSize*(0.85f+1.25f*(float)z/(float)EFS_NZ);
					puff.plasma=(e->flags&EFS_PLASMA)!=0;
					int at=chosenCount;
					if( at>=EFS_RENDER_PER_EMITTER ) at=EFS_RENDER_PER_EMITTER-1;
					if( chosenCount==EFS_RENDER_PER_EMITTER && density<=chosen[at].density ) continue;
					if( chosenCount<EFS_RENDER_PER_EMITTER ) ++chosenCount;
					while( at>0 && chosen[at-1].density<density )
					{
						if( at<EFS_RENDER_PER_EMITTER ) chosen[at]=chosen[at-1];
						--at;
					}
					chosen[at]=puff;
				}
		for( int i=0; i<chosenCount && count<EFS_MAX_PUFFS; ++i ) puffs[count++]=chosen[i];
	}

	// Alpha blending is order-dependent; render far samples first.
	for( int i=1; i<count; ++i )
	{
		efs_puff_t puff=puffs[i];
		int j=i;
		while( j>0 && puffs[j-1].distanceSquared<puff.distanceSquared )
		{
			puffs[j]=puffs[j-1];
			--j;
		}
		puffs[j]=puff;
	}
	if( count<=0 ) return;
	struct model_s *model=(struct model_s *)gEngfuncs.GetSpritePointer(g_hSmokeSprite);
	if( !model ) return;
	const int frame=(int)(now*4.0f)%g_iSmokeFrames;
	if( !gEngfuncs.pTriAPI->SpriteTexture(model,frame) ) return;

	gEngfuncs.pTriAPI->RenderMode(kRenderTransAlpha);
	gEngfuncs.pTriAPI->CullFace(TRI_NONE);
	gEngfuncs.pTriAPI->Begin(TRI_QUADS);
	for( int i=0; i<count; ++i )
	{
		const efs_puff_t *p=&puffs[i];
		const float red=p->plasma?0.58f:0.68f;
		const float green=p->plasma?0.64f:0.68f;
		const float blue=p->plasma?0.76f:0.66f;
		const float alpha=EFS_Clamp(p->density*0.62f,0.025f,0.42f);
		const float h=p->halfSize;
		const float ax=p->position[0]-right[0]*h-up[0]*h;
		const float ay=p->position[1]-right[1]*h-up[1]*h;
		const float az=p->position[2]-right[2]*h-up[2]*h;
		const float bx=p->position[0]-right[0]*h+up[0]*h;
		const float by=p->position[1]-right[1]*h+up[1]*h;
		const float bz=p->position[2]-right[2]*h+up[2]*h;
		const float cx=p->position[0]+right[0]*h+up[0]*h;
		const float cy=p->position[1]+right[1]*h+up[1]*h;
		const float cz=p->position[2]+right[2]*h+up[2]*h;
		const float dx=p->position[0]+right[0]*h-up[0]*h;
		const float dy=p->position[1]+right[1]*h-up[1]*h;
		const float dz=p->position[2]+right[2]*h-up[2]*h;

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
