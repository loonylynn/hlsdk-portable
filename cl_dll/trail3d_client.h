#pragma once
#ifndef TRAIL3D_CLIENT_H
#define TRAIL3D_CLIENT_H

void Trail3D_ClientInit( void );
void Trail3D_ClientReset( void );
void Trail3D_ClientUpdate( float fallbackTime );
void Trail3D_AddBulletSegment( int shooterIndex, const float *gunPosition,
	const float *end, const float *forward, const float *right, const float *up );
void Trail3D_StartCrowbarSwing( const float *origin, const float *angles, int expectedSequence );
bool Trail3D_CrowbarCapturePending( void );
int Trail3D_CrowbarCaptureModelIndex( void );
void Trail3D_CaptureCrowbarPose( const float *base, const float *tip,
	int sequence, float sequenceDuration, int renderFrame, int modelIndex,
	int boneCount, const float *boneTransforms );

#endif // TRAIL3D_CLIENT_H
