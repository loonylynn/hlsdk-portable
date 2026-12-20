#pragma once
#ifndef TRAIL3D_CLIENT_H
#define TRAIL3D_CLIENT_H

void Trail3D_ClientInit( void );
void Trail3D_ClientReset( void );
void Trail3D_ClientUpdate( float fallbackTime );
void Trail3D_AddBulletSegment( int shooterIndex, const float *gunPosition,
	const float *end, const float *forward, const float *right, const float *up );
void Trail3D_StartCrowbarSwing( const float *origin, const float *angles );

#endif // TRAIL3D_CLIENT_H
