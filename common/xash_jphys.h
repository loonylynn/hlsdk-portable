/*
 * Versioned Jolt collision cache format for GoldSrc inline brush models.
 *
 * The .jphys file is derived from a compiled BSP. It can be prebuilt for
 * distribution or generated transparently by server/client DLLs from the
 * active BSP using common/xash_jphys_builder.cpp.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

/* Bump when the on-disk layout or convex decomposition semantics change. */
#define XASH_JPHYS_VERSION 3u
#define XASH_JPHYS_HEADER_SIZE 24u
#define XASH_JPHYS_MODEL_HEADER_SIZE 56u
#define XASH_JPHYS_PIECE_HEADER_SIZE 8u
#define XASH_JPHYS_FACE_HEADER_SIZE 20u
#define XASH_JPHYS_MAX_FILE_BYTES (128u * 1024u * 1024u)
#define XASH_JPHYS_MAX_MODELS 2048u
#define XASH_JPHYS_MAX_PIECES_PER_MODEL 512u
#define XASH_JPHYS_MAX_POINTS_PER_PIECE 256u
#define XASH_JPHYS_MAX_FACES_PER_PIECE 512u

static inline uint32_t XASH_Jphys_ReadU32LE( const unsigned char *p )
{
	return (uint32_t)p[0] |
		((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) |
		((uint32_t)p[3] << 24);
}

static inline float XASH_Jphys_ReadF32LE( const unsigned char *p )
{
	const uint32_t bits = XASH_Jphys_ReadU32LE( p );
	float value;
	memcpy( &value, &bits, sizeof( value ) );
	return value;
}

static inline uint32_t XASH_Jphys_CRC32( const void *data, size_t length )
{
	const unsigned char *bytes = (const unsigned char *)data;
	static uint32_t table[256];
	static int tableReady = 0;
	uint32_t crc = 0xFFFFFFFFu;
	size_t i;
	if( !tableReady )
	{
		unsigned int entry;
		for( entry = 0; entry < 256; ++entry )
		{
			uint32_t value = entry;
			unsigned int bit;
			for( bit = 0; bit < 8; ++bit )
				value = ( value >> 1 ) ^ ( ( value & 1u ) ? 0xEDB88320u : 0u );
			table[entry] = value;
		}
		tableReady = 1;
	}
	for( i = 0; i < length; ++i )
		crc = ( crc >> 8 ) ^ table[( crc ^ bytes[i] ) & 0xFFu];
	return crc ^ 0xFFFFFFFFu;
}

/*
 * File layout (all integers/floats little-endian):
 *
 * Header: magic[8], version, BSP byte size, BSP CRC32, model count.
 * Model:  model index, piece count, mins[3], maxs[3], origin[3], COM[3].
 * Piece:  point count, face count, point xyz records, then face records.
 * Face:   vertex count, normal xyz, plane distance, point-index array.
 *
 * The BSP size + CRC bind the sidecar to the exact map used to build it.
 */
static inline int XASH_Jphys_Validate(
	const unsigned char *data,
	size_t length,
	uint32_t expectedBspSize,
	uint32_t expectedBspCRC )
{
	static const unsigned char magic[8] = { 'X', 'J', 'P', 'H', 'Y', 'S', '3', 0 };
	unsigned char seen[XASH_JPHYS_MAX_MODELS];
	uint32_t modelCount;
	size_t cursor;
	uint32_t modelOrdinal;

	if( !data || length < XASH_JPHYS_HEADER_SIZE ||
		length > XASH_JPHYS_MAX_FILE_BYTES ||
		memcmp( data, magic, sizeof( magic ) ) != 0 ||
		XASH_Jphys_ReadU32LE( data + 8 ) != XASH_JPHYS_VERSION ||
		XASH_Jphys_ReadU32LE( data + 12 ) != expectedBspSize ||
		XASH_Jphys_ReadU32LE( data + 16 ) != expectedBspCRC )
		return 0;

	modelCount = XASH_Jphys_ReadU32LE( data + 20 );
	if( modelCount == 0 || modelCount > XASH_JPHYS_MAX_MODELS )
		return 0;

	memset( seen, 0, sizeof( seen ) );
	cursor = XASH_JPHYS_HEADER_SIZE;
	for( modelOrdinal = 0; modelOrdinal < modelCount; ++modelOrdinal )
	{
		uint32_t modelIndex, pieceCount, piece;
		int axis;
		if( cursor > length || length - cursor < XASH_JPHYS_MODEL_HEADER_SIZE )
			return 0;

		modelIndex = XASH_Jphys_ReadU32LE( data + cursor );
		pieceCount = XASH_Jphys_ReadU32LE( data + cursor + 4 );
		if( modelIndex == 0 || modelIndex >= XASH_JPHYS_MAX_MODELS ||
			seen[modelIndex] || pieceCount > XASH_JPHYS_MAX_PIECES_PER_MODEL )
			return 0;
		seen[modelIndex] = 1;

		for( axis = 0; axis < 12; ++axis )
		{
			const float value = XASH_Jphys_ReadF32LE(
				data + cursor + 8 + (size_t)axis * 4 );
			if( !isfinite( value ) || fabs( value ) > 131072.0 )
				return 0;
		}
		for( axis = 0; axis < 3; ++axis )
		{
			const float minimum = XASH_Jphys_ReadF32LE(
				data + cursor + 8 + (size_t)axis * 4 );
			const float maximum = XASH_Jphys_ReadF32LE(
				data + cursor + 20 + (size_t)axis * 4 );
			if( maximum <= minimum || maximum - minimum > 65536.0f )
				return 0;
		}

		cursor += XASH_JPHYS_MODEL_HEADER_SIZE;
		for( piece = 0; piece < pieceCount; ++piece )
		{
			uint32_t pointCount, faceCount;
			size_t pointBytes;
			uint32_t point, face;
			if( cursor > length || length - cursor < XASH_JPHYS_PIECE_HEADER_SIZE )
				return 0;
			pointCount = XASH_Jphys_ReadU32LE( data + cursor );
			faceCount = XASH_Jphys_ReadU32LE( data + cursor + 4 );
			if( pointCount < 4 || pointCount > XASH_JPHYS_MAX_POINTS_PER_PIECE ||
				faceCount < 4 || faceCount > XASH_JPHYS_MAX_FACES_PER_PIECE )
				return 0;

			cursor += XASH_JPHYS_PIECE_HEADER_SIZE;
			pointBytes = (size_t)pointCount * 3u * 4u;
			if( cursor > length || pointBytes > length - cursor )
				return 0;
			for( point = 0; point < pointCount * 3u; ++point )
			{
				const float value = XASH_Jphys_ReadF32LE(
					data + cursor + (size_t)point * 4u );
				if( !isfinite( value ) || fabs( value ) > 131072.0 )
					return 0;
			}
			cursor += pointBytes;

			for( face = 0; face < faceCount; ++face )
			{
				uint32_t vertexCount, index;
				float nx, ny, nz, dist;
				float normalLengthSq;
				size_t indexBytes;
				if( cursor > length || length - cursor < XASH_JPHYS_FACE_HEADER_SIZE )
					return 0;
				vertexCount = XASH_Jphys_ReadU32LE( data + cursor );
				nx = XASH_Jphys_ReadF32LE( data + cursor + 4 );
				ny = XASH_Jphys_ReadF32LE( data + cursor + 8 );
				nz = XASH_Jphys_ReadF32LE( data + cursor + 12 );
				dist = XASH_Jphys_ReadF32LE( data + cursor + 16 );
				normalLengthSq = nx * nx + ny * ny + nz * nz;
				if( vertexCount < 3 || vertexCount > pointCount ||
					!isfinite( nx ) || !isfinite( ny ) || !isfinite( nz ) ||
					!isfinite( dist ) || normalLengthSq < 0.5f || normalLengthSq > 1.5f )
					return 0;
				cursor += XASH_JPHYS_FACE_HEADER_SIZE;
				indexBytes = (size_t)vertexCount * 4u;
				if( cursor > length || indexBytes > length - cursor )
					return 0;
				for( index = 0; index < vertexCount; ++index )
					if( XASH_Jphys_ReadU32LE( data + cursor + (size_t)index * 4u ) >= pointCount )
						return 0;
				cursor += indexBytes;
			}
		}
	}

	return cursor == length;
}

/* Return the start of a model's variable-length piece records. */
static inline const unsigned char *XASH_Jphys_FindModel(
	const unsigned char *data,
	size_t length,
	uint32_t requestedModelIndex,
	uint32_t *pieceCountOut,
	const unsigned char **modelHeaderOut )
{
	uint32_t modelCount, ordinal;
	size_t cursor;
	if( pieceCountOut ) *pieceCountOut = 0;
	if( modelHeaderOut ) *modelHeaderOut = NULL;
	if( !data || length < XASH_JPHYS_HEADER_SIZE )
		return NULL;

	modelCount = XASH_Jphys_ReadU32LE( data + 20 );
	cursor = XASH_JPHYS_HEADER_SIZE;
	for( ordinal = 0; ordinal < modelCount; ++ordinal )
	{
		uint32_t modelIndex, pieceCount, piece;
		if( cursor > length || length - cursor < XASH_JPHYS_MODEL_HEADER_SIZE )
			return NULL;
		modelIndex = XASH_Jphys_ReadU32LE( data + cursor );
		pieceCount = XASH_Jphys_ReadU32LE( data + cursor + 4 );
		if( modelIndex == requestedModelIndex )
		{
			if( pieceCountOut ) *pieceCountOut = pieceCount;
			if( modelHeaderOut ) *modelHeaderOut = data + cursor;
			return data + cursor + XASH_JPHYS_MODEL_HEADER_SIZE;
		}
		cursor += XASH_JPHYS_MODEL_HEADER_SIZE;
		for( piece = 0; piece < pieceCount; ++piece )
		{
			uint32_t pointCount, faceCount, face;
			if( cursor > length || length - cursor < XASH_JPHYS_PIECE_HEADER_SIZE )
				return NULL;
			pointCount = XASH_Jphys_ReadU32LE( data + cursor );
			faceCount = XASH_Jphys_ReadU32LE( data + cursor + 4 );
			if( pointCount > XASH_JPHYS_MAX_POINTS_PER_PIECE ||
				faceCount > XASH_JPHYS_MAX_FACES_PER_PIECE )
				return NULL;
			cursor += XASH_JPHYS_PIECE_HEADER_SIZE + (size_t)pointCount * 12u;
			if( cursor > length )
				return NULL;
			for( face = 0; face < faceCount; ++face )
			{
				uint32_t vertexCount;
				if( cursor > length || length - cursor < XASH_JPHYS_FACE_HEADER_SIZE )
					return NULL;
				vertexCount = XASH_Jphys_ReadU32LE( data + cursor );
				if( vertexCount > XASH_JPHYS_MAX_POINTS_PER_PIECE )
					return NULL;
				cursor += XASH_JPHYS_FACE_HEADER_SIZE + (size_t)vertexCount * 4u;
				if( cursor > length )
					return NULL;
			}
		}
	}
	return NULL;
}
