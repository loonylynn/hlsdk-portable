/*
 * Offline Jolt collision sidecar format for GoldSrc inline brush models.
 *
 * The .jphys file is generated from a compiled BSP before the map is shipped.
 * Runtime code consumes only convex point sets; it never walks the BSP tree.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

#define XASH_JPHYS_VERSION 1u
#define XASH_JPHYS_HEADER_SIZE 24u
#define XASH_JPHYS_MODEL_HEADER_SIZE 56u
#define XASH_JPHYS_PIECE_HEADER_SIZE 4u
#define XASH_JPHYS_MAX_FILE_BYTES (128u * 1024u * 1024u)
#define XASH_JPHYS_MAX_MODELS 2048u
#define XASH_JPHYS_MAX_PIECES_PER_MODEL 512u
#define XASH_JPHYS_MAX_POINTS_PER_PIECE 256u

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
	uint32_t crc = 0xFFFFFFFFu;
	size_t i;
	for( i = 0; i < length; ++i )
	{
		unsigned int bit;
		crc ^= bytes[i];
		for( bit = 0; bit < 8; ++bit )
			crc = ( crc >> 1 ) ^ ( ( crc & 1u ) ? 0xEDB88320u : 0u );
	}
	return crc ^ 0xFFFFFFFFu;
}

/*
 * Validate the complete file before a caller follows any variable-length
 * offsets. expectedBspSize/CRC bind the cache to the exact compiled map.
 */
static inline int XASH_Jphys_Validate(
	const unsigned char *data,
	size_t length,
	uint32_t expectedBspSize,
	uint32_t expectedBspCRC )
{
	static const unsigned char magic[8] = { 'X', 'J', 'P', 'H', 'Y', 'S', '1', 0 };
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

		/* mins, maxs, origin offset and precomputed centre of mass */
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
			uint32_t pointCount;
			size_t pointBytes;
			size_t point;
			if( cursor > length || length - cursor < XASH_JPHYS_PIECE_HEADER_SIZE )
				return 0;
			pointCount = XASH_Jphys_ReadU32LE( data + cursor );
			if( pointCount < 4 || pointCount > XASH_JPHYS_MAX_POINTS_PER_PIECE )
				return 0;
			pointBytes = (size_t)pointCount * 3u * 4u;
			cursor += XASH_JPHYS_PIECE_HEADER_SIZE;
			if( cursor > length || pointBytes > length - cursor )
				return 0;
			for( point = 0; point < (size_t)pointCount * 3u; ++point )
			{
				const float value = XASH_Jphys_ReadF32LE(
					data + cursor + point * 4u );
				if( !isfinite( value ) || fabs( value ) > 131072.0 )
					return 0;
			}
			cursor += pointBytes;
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
			uint32_t pointCount;
			if( cursor > length || length - cursor < XASH_JPHYS_PIECE_HEADER_SIZE )
				return NULL;
			pointCount = XASH_Jphys_ReadU32LE( data + cursor );
			if( pointCount > XASH_JPHYS_MAX_POINTS_PER_PIECE )
				return NULL;
			cursor += XASH_JPHYS_PIECE_HEADER_SIZE + (size_t)pointCount * 12u;
			if( cursor > length )
				return NULL;
		}
	}
	return NULL;
}
