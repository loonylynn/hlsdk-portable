#pragma once
#ifndef TRAIL3D_CLIENT_H
#define TRAIL3D_CLIENT_H

void Trail3D_ClientInit( void );
void Trail3D_ClientReset( void );
void Trail3D_AddBulletSegment( const float *start, const float *end );
void Trail3D_StartCrowbarSwing( const float *origin, const float *angles );

#endif // TRAIL3D_CLIENT_H
