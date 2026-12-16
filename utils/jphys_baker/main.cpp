/*
 * xash_jphys_baker
 *
 * Preprocess GoldSrc BSP30 inline brush models into a compact sidecar of
 * convex point sets. Runtime code consumes this file and does not traverse
 * BSP nodes or perform convex decomposition during map/entity startup.
 *
 * This is an independent Xash/Jolt asset format, not a Source VCollide reader.
 */
#include "../../common/xash_jphys.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace
{
	static const uint32_t BSP_VERSION = 30;
	static const size_t BSP_HEADER_SIZE = 124;
	static const size_t BSP_LUMP_COUNT = 15;
	static const size_t BSP_PLANE_SIZE = 20;
	static const size_t BSP_NODE_SIZE = 24;
	static const size_t BSP_LEAF_SIZE = 28;
	static const size_t BSP_MODEL_SIZE = 64;
	static const int BSP_LUMP_ENTITIES = 0;
	static const int BSP_LUMP_PLANES = 1;
	static const int BSP_LUMP_NODES = 5;
	static const int BSP_LUMP_LEAFS = 10;
	static const int BSP_LUMP_MODELS = 14;
	static const int CONTENTS_SOLID = -2;

	struct Lump
	{
		uint32_t offset;
		uint32_t length;
	};

	struct Vec3d
	{
		double x, y, z;

		Vec3d() : x( 0.0 ), y( 0.0 ), z( 0.0 ) {}
		Vec3d( double inX, double inY, double inZ ) : x( inX ), y( inY ), z( inZ ) {}
		Vec3d operator+( const Vec3d &other ) const { return Vec3d( x + other.x, y + other.y, z + other.z ); }
		Vec3d operator-( const Vec3d &other ) const { return Vec3d( x - other.x, y - other.y, z - other.z ); }
		Vec3d operator*( double scale ) const { return Vec3d( x * scale, y * scale, z * scale ); }
	};

	static bool ReadEntityToken(
		const std::string &text,
		size_t &cursor,
		std::string &token )
	{
		while( cursor < text.size() &&
			std::isspace( static_cast<unsigned char>( text[cursor] ) ) )
			++cursor;
		if( cursor >= text.size() || text[cursor] == '\0' )
			return false;

		token.clear();
		if( text[cursor] == '{' || text[cursor] == '}' )
		{
			token.push_back( text[cursor++] );
			return true;
		}
		if( text[cursor] != '"' )
			return false;

		++cursor;
		while( cursor < text.size() )
		{
			const char c = text[cursor++];
			if( c == '"' )
				return true;
			if( c == '\\' )
			{
				if( cursor >= text.size() )
					return false;
				token.push_back( text[cursor++] );
			}
			else
				token.push_back( c );
		}
		return false;
	}

	static bool ParseOriginString( const std::string &text, Vec3d &origin )
	{
		const char *cursor = text.c_str();
		double values[3];
		for( int axis = 0; axis < 3; ++axis )
		{
			while( std::isspace( static_cast<unsigned char>( *cursor ) ) )
				++cursor;
			char *end = NULL;
			values[axis] = std::strtod( cursor, &end );
			if( end == cursor || !std::isfinite( values[axis] ) ||
				std::fabs( values[axis] ) > 131072.0 )
				return false;
			cursor = end;
		}
		while( std::isspace( static_cast<unsigned char>( *cursor ) ) )
			++cursor;
		if( *cursor != '\0' )
			return false;
		origin = Vec3d( values[0], values[1], values[2] );
		return true;
	}

	/*
	 * Xash's Mod_FindModelOrigin uses the BSP entity lump only when the
	 * dmodel.origin vector is zero. Mirror that compatibility fallback here.
	 */
	static bool FindEntityModelOrigin(
		const std::string &entities,
		uint32_t modelIndex,
		Vec3d &originOut,
		bool &foundOut )
	{
		foundOut = false;
		const std::string expectedModel = "*" + std::to_string( modelIndex );
		size_t cursor = 0;
		std::string token;

		while( ReadEntityToken( entities, cursor, token ) )
		{
			if( token != "{" )
				return false;

			std::string modelName;
			std::string originText;
			bool hasOrigin = false;
			bool closed = false;
			while( ReadEntityToken( entities, cursor, token ) )
			{
				if( token == "}" )
				{
					closed = true;
					break;
				}

				const std::string key = token;
				std::string value;
				if( !ReadEntityToken( entities, cursor, value ) || value == "{" || value == "}" )
					return false;
				if( key == "model" )
					modelName = value;
				else if( key == "origin" )
				{
					originText = value;
					hasOrigin = true;
				}
			}
			if( !closed )
				return false;

			if( modelName == expectedModel )
			{
				if( hasOrigin )
				{
					if( !ParseOriginString( originText, originOut ) )
						return false;
					foundOut = true;
				}
				return true;
			}
		}
		return true;
	}


	static double Dot( const Vec3d &a, const Vec3d &b )
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	static Vec3d Cross( const Vec3d &a, const Vec3d &b )
	{
		return Vec3d(
			a.y * b.z - a.z * b.y,
			a.z * b.x - a.x * b.z,
			a.x * b.y - a.y * b.x );
	}

	static double Length( const Vec3d &value )
	{
		return std::sqrt( Dot( value, value ) );
	}

	static bool IsFinite( double value )
	{
		return std::isfinite( value );
	}

	static uint32_t ReadU32( const unsigned char *data )
	{
		return XASH_Jphys_ReadU32LE( data );
	}

	static int32_t ReadI32( const unsigned char *data )
	{
		return static_cast<int32_t>( ReadU32( data ) );
	}

	static uint16_t ReadU16( const unsigned char *data )
	{
		return static_cast<uint16_t>(
			static_cast<uint16_t>( data[0] ) |
			( static_cast<uint16_t>( data[1] ) << 8 ) );
	}

	static int16_t ReadI16( const unsigned char *data )
	{
		return static_cast<int16_t>( ReadU16( data ) );
	}

	static float ReadF32( const unsigned char *data )
	{
		return XASH_Jphys_ReadF32LE( data );
	}

	static void WriteU32( std::vector<unsigned char> &output, uint32_t value )
	{
		output.push_back( static_cast<unsigned char>( value & 0xFFu ) );
		output.push_back( static_cast<unsigned char>(( value >> 8 ) & 0xFFu ));
		output.push_back( static_cast<unsigned char>(( value >> 16 ) & 0xFFu ));
		output.push_back( static_cast<unsigned char>(( value >> 24 ) & 0xFFu ));
	}

	static void WriteF32( std::vector<unsigned char> &output, float value )
	{
		uint32_t bits = 0;
		std::memcpy( &bits, &value, sizeof( bits ) );
		WriteU32( output, bits );
	}

	static bool CheckLump(
		const std::vector<unsigned char> &bsp,
		const Lump &lump,
		size_t recordSize,
		const char *name )
	{
		if( lump.offset > bsp.size() ||
			lump.length > bsp.size() - lump.offset ||
			( recordSize && lump.length % recordSize != 0 ) )
		{
			std::cerr << "Invalid BSP " << name << " lump range or record size.\n";
			return false;
		}
		return true;
	}

	struct Plane
	{
		Vec3d normal;
		double dist;
	};

	struct Node
	{
		int32_t planenum;
		int32_t children[2];
	};

	struct HalfSpace
	{
		Vec3d normal;
		double dist;
	};

	struct ConvexFace
	{
		Vec3d normal;
		double dist;
		std::vector<uint32_t> indices;
	};

	struct ConvexPiece
	{
		std::vector<Vec3d> points;
		std::vector<ConvexFace> faces;
	};

	struct ModelData
	{
		uint32_t modelIndex;
		Vec3d mins;
		Vec3d maxs;
		Vec3d origin;
		Vec3d centerOfMass;
		double volume;
		std::vector<ConvexPiece> pieces;

		ModelData()
			: modelIndex( 0 ), volume( 0.0 )
		{
		}
	};

	struct BSPData
	{
		std::vector<Plane> planes;
		std::vector<Node> nodes;
		std::vector<int32_t> leafContents;
		std::vector<ModelData> models;
	};

	struct BuildContext
	{
		const std::vector<Plane> &planes;
		const std::vector<Node> &nodes;
		const std::vector<int32_t> &leafContents;
		ModelData &model;
		std::vector<HalfSpace> constraints;
		uint32_t visitedNodes;
		uint64_t intersectionTests;
		uint64_t validationTests;
		double firstMoment[3];

		static const uint32_t MAX_DEPTH = 128;
		static const uint32_t MAX_VISITED_NODES = 100000;
		static const uint64_t MAX_INTERSECTION_TESTS = 4000000;
		static const uint64_t MAX_VALIDATION_TESTS = 100000000;
		static const uint32_t MAX_CONVEX_PIECES = XASH_JPHYS_MAX_PIECES_PER_MODEL;

		BuildContext(
			const std::vector<Plane> &inPlanes,
			const std::vector<Node> &inNodes,
			const std::vector<int32_t> &inLeafContents,
			ModelData &inModel )
			: planes( inPlanes ),
			  nodes( inNodes ),
			  leafContents( inLeafContents ),
			  model( inModel ),
			  visitedNodes( 0 ),
			  intersectionTests( 0 ),
			  validationTests( 0 )
		{
			firstMoment[0] = firstMoment[1] = firstMoment[2] = 0.0;
			const double minimum[3] = { model.mins.x, model.mins.y, model.mins.z };
			const double maximum[3] = { model.maxs.x, model.maxs.y, model.maxs.z };
			for( int axis = 0; axis < 3; ++axis )
			{
				HalfSpace upper;
				HalfSpace lower;
				upper.normal = Vec3d( 0, 0, 0 );
				lower.normal = Vec3d( 0, 0, 0 );
				if( axis == 0 ) { upper.normal.x = 1.0; lower.normal.x = -1.0; }
				if( axis == 1 ) { upper.normal.y = 1.0; lower.normal.y = -1.0; }
				if( axis == 2 ) { upper.normal.z = 1.0; lower.normal.z = -1.0; }
				upper.dist = maximum[axis];
				lower.dist = -minimum[axis];
				constraints.push_back( upper );
				constraints.push_back( lower );
			}
		}

		bool MeasureConvexCell(
			const std::vector<Vec3d> &points,
			double &volumeOut,
			Vec3d &centerOut,
			std::vector<ConvexFace> &facesOut )
		{
			std::vector<HalfSpace> uniquePlanes;
			double signedVolume = 0.0;
			double signedMoment[3] = { 0.0, 0.0, 0.0 };
			facesOut.clear();

			for( size_t i = 0; i < constraints.size(); ++i )
			{
				HalfSpace plane = constraints[i];
				const double normalLength = Length( plane.normal );
				if( normalLength < 1.0e-8 )
					continue;
				plane.normal = plane.normal * ( 1.0 / normalLength );
				plane.dist /= normalLength;

				bool duplicate = false;
				for( size_t p = 0; p < uniquePlanes.size(); ++p )
				{
					const Vec3d delta = uniquePlanes[p].normal - plane.normal;
					if( Dot( delta, delta ) < 1.0e-8 &&
						std::fabs( uniquePlanes[p].dist - plane.dist ) < 0.002 )
					{
						duplicate = true;
						break;
					}
				}
				if( !duplicate )
					uniquePlanes.push_back( plane );
			}

			for( size_t planeIndex = 0; planeIndex < uniquePlanes.size(); ++planeIndex )
			{
				const HalfSpace &plane = uniquePlanes[planeIndex];
				std::vector<uint32_t> facePoints;
				for( size_t pointIndex = 0; pointIndex < points.size(); ++pointIndex )
				{
					if( std::fabs( Dot( plane.normal, points[pointIndex] ) - plane.dist ) < 0.002 )
						facePoints.push_back( static_cast<uint32_t>( pointIndex ) );
				}
				if( facePoints.size() < 3 )
					continue;

				Vec3d reference = std::fabs( plane.normal.x ) < 0.8
					? Vec3d( 1.0, 0.0, 0.0 ) : Vec3d( 0.0, 1.0, 0.0 );
				Vec3d u = Cross( reference, plane.normal );
				const double uLength = Length( u );
				if( uLength < 1.0e-8 )
					continue;
				u = u * ( 1.0 / uLength );
				const Vec3d v = Cross( plane.normal, u );

				Vec3d faceCenter;
				for( size_t i = 0; i < facePoints.size(); ++i )
					faceCenter = faceCenter + points[facePoints[i]];
				faceCenter = faceCenter * ( 1.0 / static_cast<double>( facePoints.size() ) );

				std::sort(
					facePoints.begin(), facePoints.end(),
					[&]( uint32_t a, uint32_t b )
					{
						const Vec3d da = points[a] - faceCenter;
						const Vec3d db = points[b] - faceCenter;
						const double angleA = std::atan2( Dot( da, v ), Dot( da, u ) );
						const double angleB = std::atan2( Dot( db, v ), Dot( db, u ) );
						return angleA < angleB;
					}
				);

				Vec3d areaVector;
				for( size_t i = 0; i < facePoints.size(); ++i )
				{
					const Vec3d a = points[facePoints[i]] - faceCenter;
					const Vec3d b = points[facePoints[( i + 1 ) % facePoints.size()]] - faceCenter;
					areaVector = areaVector + Cross( a, b );
				}
				const double signedArea = Dot( areaVector, plane.normal );
				if( std::fabs( signedArea ) <= 1.0e-5 )
					continue;
				if( signedArea < 0.0 )
					std::reverse( facePoints.begin(), facePoints.end() );

				const Vec3d &v0 = points[facePoints[0]];
				for( size_t i = 1; i + 1 < facePoints.size(); ++i )
				{
					const Vec3d &v1 = points[facePoints[i]];
					const Vec3d &v2 = points[facePoints[i + 1]];
					const double tetraVolume = Dot( v0, Cross( v1, v2 ) ) / 6.0;
					signedVolume += tetraVolume;
					const Vec3d tetraCentroid = ( v0 + v1 + v2 ) * 0.25;
					signedMoment[0] += tetraVolume * tetraCentroid.x;
					signedMoment[1] += tetraVolume * tetraCentroid.y;
					signedMoment[2] += tetraVolume * tetraCentroid.z;
				}

				ConvexFace face;
				face.normal = plane.normal;
				face.dist = plane.dist;
				face.indices.swap( facePoints );
				facesOut.push_back( std::move( face ) );
			}

			if( facesOut.size() < 4 ||
				!IsFinite( signedVolume ) || signedVolume <= 0.0001 )
				return false;
			volumeOut = signedVolume;
			centerOut = Vec3d(
				signedMoment[0] / signedVolume,
				signedMoment[1] / signedVolume,
				signedMoment[2] / signedVolume );
			return IsFinite( centerOut.x ) && IsFinite( centerOut.y ) && IsFinite( centerOut.z );
		}

		bool BuildSolidLeaf()
		{
			const size_t planeCount = constraints.size();
			if( planeCount < 6 || planeCount > MAX_DEPTH + 6 )
				return false;

			std::vector<Vec3d> points;
			points.reserve( planeCount * 2 );

			for( size_t i = 0; i + 2 < planeCount; ++i )
			{
				for( size_t j = i + 1; j + 1 < planeCount; ++j )
				{
					for( size_t k = j + 1; k < planeCount; ++k )
					{
						if( ++intersectionTests > MAX_INTERSECTION_TESTS )
							return false;

						const HalfSpace &a = constraints[i];
						const HalfSpace &b = constraints[j];
						const HalfSpace &c = constraints[k];
						const Vec3d crossBC = Cross( b.normal, c.normal );
						const Vec3d crossCA = Cross( c.normal, a.normal );
						const Vec3d crossAB = Cross( a.normal, b.normal );
						const double determinant = Dot( a.normal, crossBC );
						if( std::fabs( determinant ) < 1.0e-8 )
							continue;

						const Vec3d point = (
							crossBC * a.dist +
							crossCA * b.dist +
							crossAB * c.dist ) * ( 1.0 / determinant );
						if( !IsFinite( point.x ) || !IsFinite( point.y ) || !IsFinite( point.z ) )
							continue;

						bool inside = true;
						for( size_t p = 0; p < planeCount; ++p )
						{
							if( ++validationTests > MAX_VALIDATION_TESTS )
								return false;
							if( Dot( constraints[p].normal, point ) > constraints[p].dist + 0.025 )
							{
								inside = false;
								break;
							}
						}
						if( !inside )
							continue;

						bool duplicate = false;
						for( size_t p = 0; p < points.size(); ++p )
						{
							const Vec3d delta = points[p] - point;
							if( Dot( delta, delta ) < 0.0004 )
							{
								duplicate = true;
								break;
							}
						}
						if( !duplicate )
							points.push_back( point );
					}
				}
			}

			/* A bounded BSP leaf may be empty or lower-dimensional. */
			if( points.size() < 4 )
				return true;
			if( points.size() > XASH_JPHYS_MAX_POINTS_PER_PIECE )
				return false;

			const Vec3d base = points[0];
			Vec3d longestDirection;
			double longestLengthSq = 0.0;
			for( size_t i = 1; i < points.size(); ++i )
			{
				const Vec3d direction = points[i] - base;
				const double lengthSq = Dot( direction, direction );
				if( lengthSq > longestLengthSq )
				{
					longestLengthSq = lengthSq;
					longestDirection = direction;
				}
			}
			if( longestLengthSq <= 1.0e-8 )
				return true;

			Vec3d widestCross;
			double widestAreaSq = 0.0;
			for( size_t i = 1; i < points.size(); ++i )
			{
				const Vec3d area = Cross( longestDirection, points[i] - base );
				const double areaSq = Dot( area, area );
				if( areaSq > widestAreaSq )
				{
					widestAreaSq = areaSq;
					widestCross = area;
				}
			}
			if( widestAreaSq <= 1.0e-8 )
				return true;

			double maximumVolumeSix = 0.0;
			for( size_t i = 1; i < points.size(); ++i )
				maximumVolumeSix = (std::max)(
					maximumVolumeSix,
					std::fabs( Dot( widestCross, points[i] - base ) ) );
			if( maximumVolumeSix <= 1.0e-4 )
				return true;

			double pieceVolume = 0.0;
			Vec3d pieceCenter;
			ConvexPiece piece;
			if( !MeasureConvexCell( points, pieceVolume, pieceCenter, piece.faces ) )
				return true;

			if( model.pieces.size() >= MAX_CONVEX_PIECES )
				return false;

			piece.points.swap( points );
			model.pieces.push_back( std::move( piece ) );
			model.volume += pieceVolume;
			firstMoment[0] += pieceVolume * pieceCenter.x;
			firstMoment[1] += pieceVolume * pieceCenter.y;
			firstMoment[2] += pieceVolume * pieceCenter.z;
			return true;
		}

		bool VisitLeaf( int32_t leafIndex )
		{
			if( leafIndex < 0 ||
				static_cast<size_t>( leafIndex ) >= leafContents.size() )
				return false;
			return leafContents[static_cast<size_t>( leafIndex )] != CONTENTS_SOLID ||
				BuildSolidLeaf();
		}

		bool Traverse( int32_t nodeIndex, uint32_t depth )
		{
			if( ++visitedNodes > MAX_VISITED_NODES || depth > MAX_DEPTH )
				return false;
			if( nodeIndex < 0 )
				return VisitLeaf( -1 - nodeIndex );
			if( static_cast<size_t>( nodeIndex ) >= nodes.size() )
				return false;

			const Node &node = nodes[static_cast<size_t>( nodeIndex )];
			if( node.planenum < 0 ||
				static_cast<size_t>( node.planenum ) >= planes.size() )
				return false;

			const Plane &plane = planes[static_cast<size_t>( node.planenum )];
			/* Convert the BSP's map-space plane to this inline model's space. */
			const double localDist = plane.dist - Dot( plane.normal, model.origin );
			HalfSpace front;
			front.normal = plane.normal * -1.0;
			front.dist = -localDist;
			const size_t previousSize = constraints.size();
			constraints.push_back( front );
			const bool frontOK = Traverse( node.children[0], depth + 1 );
			constraints.resize( previousSize );
			if( !frontOK )
				return false;

			HalfSpace back;
			back.normal = plane.normal;
			back.dist = localDist;
			constraints.push_back( back );
			const bool backOK = Traverse( node.children[1], depth + 1 );
			constraints.resize( previousSize );
			return backOK;
		}

		bool Finish()
		{
			if( model.volume > 0.0001 )
				model.centerOfMass = Vec3d(
					firstMoment[0] / model.volume,
					firstMoment[1] / model.volume,
					firstMoment[2] / model.volume );
			return IsFinite( model.centerOfMass.x ) &&
				IsFinite( model.centerOfMass.y ) &&
				IsFinite( model.centerOfMass.z );
		}
	};

	static bool ParseBSP(
		const std::vector<unsigned char> &bytes,
		BSPData &out )
	{
		if( bytes.size() < BSP_HEADER_SIZE ||
			ReadI32( bytes.data() ) != static_cast<int32_t>( BSP_VERSION ) )
		{
			std::cerr << "Input is not a GoldSrc BSP30 file.\n";
			return false;
		}

		Lump lumps[BSP_LUMP_COUNT];
		for( size_t i = 0; i < BSP_LUMP_COUNT; ++i )
		{
			const size_t offset = 4 + i * 8;
			lumps[i].offset = ReadU32( bytes.data() + offset );
			lumps[i].length = ReadU32( bytes.data() + offset + 4 );
		}

		if( !CheckLump( bytes, lumps[BSP_LUMP_ENTITIES], 1, "entities" ) ||
			!CheckLump( bytes, lumps[BSP_LUMP_PLANES], BSP_PLANE_SIZE, "planes" ) ||
			!CheckLump( bytes, lumps[BSP_LUMP_NODES], BSP_NODE_SIZE, "nodes" ) ||
			!CheckLump( bytes, lumps[BSP_LUMP_LEAFS], BSP_LEAF_SIZE, "leafs" ) ||
			!CheckLump( bytes, lumps[BSP_LUMP_MODELS], BSP_MODEL_SIZE, "models" ) )
			return false;

		const size_t planeCount = lumps[BSP_LUMP_PLANES].length / BSP_PLANE_SIZE;
		const size_t nodeCount = lumps[BSP_LUMP_NODES].length / BSP_NODE_SIZE;
		const size_t leafCount = lumps[BSP_LUMP_LEAFS].length / BSP_LEAF_SIZE;
		const size_t modelCount = lumps[BSP_LUMP_MODELS].length / BSP_MODEL_SIZE;
		if( planeCount < 4 || planeCount > 100000 ||
			nodeCount == 0 || nodeCount > 1000000 ||
			leafCount == 0 || leafCount > 1000000 ||
			modelCount < 2 || modelCount > XASH_JPHYS_MAX_MODELS )
		{
			std::cerr << "BSP has unreasonable or missing collision lumps.\n";
			return false;
		}

		const std::string entities(
			reinterpret_cast<const char *>( bytes.data() + lumps[BSP_LUMP_ENTITIES].offset ),
			lumps[BSP_LUMP_ENTITIES].length );

		out.planes.reserve( planeCount );
		for( size_t i = 0; i < planeCount; ++i )
		{
			const unsigned char *record = bytes.data() +
				lumps[BSP_LUMP_PLANES].offset + i * BSP_PLANE_SIZE;
			Plane plane;
			plane.normal = Vec3d(
				ReadF32( record + 0 ),
				ReadF32( record + 4 ),
				ReadF32( record + 8 ) );
			plane.dist = ReadF32( record + 12 );
			const double normalLengthSq = Dot( plane.normal, plane.normal );
			if( !IsFinite( plane.normal.x ) || !IsFinite( plane.normal.y ) ||
				!IsFinite( plane.normal.z ) || !IsFinite( plane.dist ) ||
				normalLengthSq < 0.5 || normalLengthSq > 1.5 )
			{
				std::cerr << "BSP plane " << i << " is invalid.\n";
				return false;
			}
			out.planes.push_back( plane );
		}

		out.nodes.reserve( nodeCount );
		for( size_t i = 0; i < nodeCount; ++i )
		{
			const unsigned char *record = bytes.data() +
				lumps[BSP_LUMP_NODES].offset + i * BSP_NODE_SIZE;
			Node node;
			node.planenum = ReadI32( record + 0 );
			node.children[0] = ReadI16( record + 4 );
			node.children[1] = ReadI16( record + 6 );
			if( node.planenum < 0 || static_cast<size_t>( node.planenum ) >= planeCount )
			{
				std::cerr << "BSP node " << i << " references an invalid plane.\n";
				return false;
			}
			out.nodes.push_back( node );
		}

		out.leafContents.reserve( leafCount );
		for( size_t i = 0; i < leafCount; ++i )
		{
			const unsigned char *record = bytes.data() +
				lumps[BSP_LUMP_LEAFS].offset + i * BSP_LEAF_SIZE;
			out.leafContents.push_back( ReadI32( record + 0 ) );
		}

		out.models.reserve( modelCount - 1 );
		for( size_t modelIndex = 1; modelIndex < modelCount; ++modelIndex )
		{
			const unsigned char *record = bytes.data() +
				lumps[BSP_LUMP_MODELS].offset + modelIndex * BSP_MODEL_SIZE;
			ModelData model;
			model.modelIndex = static_cast<uint32_t>( modelIndex );
			model.mins = Vec3d(
				ReadF32( record + 0 ), ReadF32( record + 4 ), ReadF32( record + 8 ) );
			model.maxs = Vec3d(
				ReadF32( record + 12 ), ReadF32( record + 16 ), ReadF32( record + 20 ) );
			model.origin = Vec3d(
				ReadF32( record + 24 ), ReadF32( record + 28 ), ReadF32( record + 32 ) );
			const int32_t rootNode = ReadI32( record + 36 );

			if( model.origin.x == 0.0 && model.origin.y == 0.0 && model.origin.z == 0.0 )
			{
				Vec3d entityOrigin;
				bool foundEntityOrigin = false;
				if( !FindEntityModelOrigin(
					entities, static_cast<uint32_t>( modelIndex ),
					entityOrigin, foundEntityOrigin ) )
				{
					std::cerr << "Could not parse BSP entity origin for inline model *"
						<< modelIndex << ".\n";
					return false;
				}
				if( foundEntityOrigin )
					model.origin = entityOrigin;
			}

			if( !IsFinite( model.mins.x ) || !IsFinite( model.mins.y ) ||
				!IsFinite( model.mins.z ) || !IsFinite( model.maxs.x ) ||
				!IsFinite( model.maxs.y ) || !IsFinite( model.maxs.z ) ||
				!IsFinite( model.origin.x ) || !IsFinite( model.origin.y ) ||
				!IsFinite( model.origin.z ) )
			{
				std::cerr << "BSP inline model " << modelIndex << " has non-finite bounds/origin.\n";
				return false;
			}
			/*
			 * Match Mod_LoadSubmodels: normalize empty sentinel bounds and
			 * expand the stored model bounds by one unit before applying the
			 * inline-model origin offset.
			 */
			if( model.mins.x == 999999.0 ) model.mins.x = 0.0;
			if( model.mins.y == 999999.0 ) model.mins.y = 0.0;
			if( model.mins.z == 999999.0 ) model.mins.z = 0.0;
			if( model.maxs.x == -999999.0 ) model.maxs.x = 0.0;
			if( model.maxs.y == -999999.0 ) model.maxs.y = 0.0;
			if( model.maxs.z == -999999.0 ) model.maxs.z = 0.0;
			model.mins = Vec3d(
				model.mins.x - 1.0, model.mins.y - 1.0, model.mins.z - 1.0 );
			model.maxs = Vec3d(
				model.maxs.x + 1.0, model.maxs.y + 1.0, model.maxs.z + 1.0 );
			model.mins = model.mins - model.origin;
			model.maxs = model.maxs - model.origin;
			if( model.maxs.x <= model.mins.x || model.maxs.y <= model.mins.y ||
				model.maxs.z <= model.mins.z ||
				model.maxs.x - model.mins.x > 65536.0 ||
				model.maxs.y - model.mins.y > 65536.0 ||
				model.maxs.z - model.mins.z > 65536.0 )
			{
				std::cerr << "BSP inline model " << modelIndex << " has invalid local bounds.\n";
				return false;
			}

			/* The builder references the shared BSP arrays; no per-model tree copy. */
			BuildContext build( out.planes, out.nodes, out.leafContents, model );
			bool built = true;
			if( rootNode < 0 )
			{
				/* A negative model headnode is a direct contents value. */
				if( rootNode == CONTENTS_SOLID )
					built = build.BuildSolidLeaf();
			}
			else if( static_cast<size_t>( rootNode ) >= nodeCount )
				built = false;
			else
				built = build.Traverse( rootNode, 0 );
			if( !built || !build.Finish() )
			{
				std::cerr << "Convex preprocessing failed for inline model " << modelIndex
					<< " (visited nodes " << build.visitedNodes
					<< ", pieces " << model.pieces.size() << ").\n";
				return false;
			}

			std::cout << "model *" << modelIndex << ": "
				<< model.pieces.size() << " convex pieces, volume "
				<< model.volume << " units^3\n";
			out.models.push_back( std::move( model ) );
		}

		return true;
	}

	static bool ReadFile( const std::string &path, std::vector<unsigned char> &bytes )
	{
		std::ifstream input( path.c_str(), std::ios::binary );
		if( !input )
		{
			std::cerr << "Unable to open input BSP: " << path << "\n";
			return false;
		}
		input.seekg( 0, std::ios::end );
		const std::streamoff length = input.tellg();
		if( length < static_cast<std::streamoff>( BSP_HEADER_SIZE ) ||
			static_cast<uint64_t>( length ) > 0xFFFFFFFFu )
		{
			std::cerr << "Input BSP size is invalid.\n";
			return false;
		}
		input.seekg( 0, std::ios::beg );
		bytes.resize( static_cast<size_t>( length ) );
		input.read( reinterpret_cast<char *>( bytes.data() ), length );
		if( !input )
		{
			std::cerr << "Failed to read the complete BSP file.\n";
			return false;
		}
		return true;
	}

	static bool WriteSidecar(
		const std::string &path,
		const std::vector<unsigned char> &bspBytes,
		const std::vector<ModelData> &models )
	{
		std::vector<unsigned char> output;
		const unsigned char magic[8] = { 'X', 'J', 'P', 'H', 'Y', 'S', '2', 0 };
		const uint32_t bspCRC = XASH_Jphys_CRC32( bspBytes.data(), bspBytes.size() );

		output.insert( output.end(), magic, magic + sizeof( magic ) );
		WriteU32( output, XASH_JPHYS_VERSION );
		WriteU32( output, static_cast<uint32_t>( bspBytes.size() ) );
		WriteU32( output, bspCRC );
		WriteU32( output, static_cast<uint32_t>( models.size() ) );

		for( size_t i = 0; i < models.size(); ++i )
		{
			const ModelData &model = models[i];
			WriteU32( output, model.modelIndex );
			WriteU32( output, static_cast<uint32_t>( model.pieces.size() ) );

			const double metadata[12] = {
				model.mins.x, model.mins.y, model.mins.z,
				model.maxs.x, model.maxs.y, model.maxs.z,
				model.origin.x, model.origin.y, model.origin.z,
				model.centerOfMass.x, model.centerOfMass.y, model.centerOfMass.z
			};
			for( int field = 0; field < 12; ++field )
				WriteF32( output, static_cast<float>( metadata[field] ) );

			for( size_t pieceIndex = 0; pieceIndex < model.pieces.size(); ++pieceIndex )
			{
				const ConvexPiece &piece = model.pieces[pieceIndex];
				WriteU32( output, static_cast<uint32_t>( piece.points.size() ) );
				WriteU32( output, static_cast<uint32_t>( piece.faces.size() ) );
				for( size_t pointIndex = 0; pointIndex < piece.points.size(); ++pointIndex )
				{
					WriteF32( output, static_cast<float>( piece.points[pointIndex].x ) );
					WriteF32( output, static_cast<float>( piece.points[pointIndex].y ) );
					WriteF32( output, static_cast<float>( piece.points[pointIndex].z ) );
				}
				for( size_t faceIndex = 0; faceIndex < piece.faces.size(); ++faceIndex )
				{
					const ConvexFace &face = piece.faces[faceIndex];
					WriteU32( output, static_cast<uint32_t>( face.indices.size() ) );
					WriteF32( output, static_cast<float>( face.normal.x ) );
					WriteF32( output, static_cast<float>( face.normal.y ) );
					WriteF32( output, static_cast<float>( face.normal.z ) );
					WriteF32( output, static_cast<float>( face.dist ) );
					for( size_t vertex = 0; vertex < face.indices.size(); ++vertex )
						WriteU32( output, face.indices[vertex] );
				}
			}
			if( output.size() > XASH_JPHYS_MAX_FILE_BYTES )
			{
				std::cerr << "Generated sidecar exceeds the 128 MiB safety limit.\n";
				return false;
			}
		}

		std::ofstream file( path.c_str(), std::ios::binary | std::ios::trunc );
		if( !file )
		{
			std::cerr << "Unable to create sidecar: " << path << "\n";
			return false;
		}
		file.write( reinterpret_cast<const char *>( output.data() ),
			static_cast<std::streamsize>( output.size() ) );
		if( !file )
		{
			std::cerr << "Failed while writing sidecar: " << path << "\n";
			return false;
		}

		std::cout << "Wrote " << output.size() << " bytes to " << path << "\n"
			<< "BSP CRC32: 0x" << std::hex << bspCRC << std::dec << "\n";
		return true;
	}

	static std::string DefaultOutputPath( const std::string &input )
	{
		const size_t slash = input.find_last_of( "/\\" );
		const size_t dot = input.find_last_of( '.' );
		if( dot != std::string::npos && ( slash == std::string::npos || dot > slash ) )
			return input.substr( 0, dot ) + ".jphys";
		return input + ".jphys";
	}
}

int main( int argc, char **argv )
{
	if( argc < 2 || argc > 3 )
	{
		std::cerr << "Usage: xash_jphys_baker <input.bsp> [output.jphys]\n";
		return 2;
	}

	const std::string inputPath = argv[1];
	const std::string outputPath = argc == 3 ? argv[2] : DefaultOutputPath( inputPath );

	std::vector<unsigned char> bspBytes;
	BSPData bsp;
	if( !ReadFile( inputPath, bspBytes ) || !ParseBSP( bspBytes, bsp ) )
		return 1;
	if( !WriteSidecar( outputPath, bspBytes, bsp.models ) )
		return 1;

	std::cout << "Collision bake complete. Runtime will load prebuilt convexes from the sidecar.\n";
	return 0;
}
