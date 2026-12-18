/*
 * xash_jphys_baker - optional offline sidecar generator.
 * Runtime uses this same shared builder when no valid cache exists.
 */
#include "xash_jphys_builder.h"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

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
	if( length <= 0 || static_cast<uint64_t>( length ) > 0xFFFFFFFFu )
	{
		std::cerr << "Input BSP size is invalid.\n";
		return false;
	}
	input.seekg( 0, std::ios::beg );
	bytes.resize( static_cast<size_t>( length ) );
	input.read( reinterpret_cast<char *>( bytes.data() ), static_cast<std::streamsize>( length ) );
	if( !input )
	{
		std::cerr << "Failed to read the complete BSP file.\n";
		return false;
	}
	return true;
}

static bool WriteFile( const std::string &path, const std::vector<unsigned char> &bytes )
{
	std::ofstream output( path.c_str(), std::ios::binary | std::ios::trunc );
	if( !output )
	{
		std::cerr << "Unable to create sidecar: " << path << "\n";
		return false;
	}
	output.write( reinterpret_cast<const char *>( bytes.data() ),
		static_cast<std::streamsize>( bytes.size() ) );
	if( !output )
	{
		std::cerr << "Failed while writing sidecar: " << path << "\n";
		return false;
	}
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
	std::vector<unsigned char> sidecarBytes;
	std::string diagnostic;

	if( !ReadFile( inputPath, bspBytes ) ||
		!XASH_Jphys_BuildFromBSP( bspBytes.data(), bspBytes.size(), sidecarBytes, diagnostic ) )
	{
		std::cerr << diagnostic;
		return 1;
	}
	std::cout << diagnostic;
	if( !WriteFile( outputPath, sidecarBytes ) )
		return 1;

	std::cout << "Wrote " << sidecarBytes.size() << " bytes to " << outputPath << "\n";
	return 0;
}
