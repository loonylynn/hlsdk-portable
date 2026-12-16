/*
 * Shared GoldSrc BSP30 -> Xash Jolt convex collision builder.
 * Runtime and offline generation use the same bounded decomposition.
 */
#pragma once

#include <stddef.h>
#include <string>
#include <vector>

bool XASH_Jphys_BuildFromBSP(
	const unsigned char *bspData,
	size_t bspLength,
	std::vector<unsigned char> &sidecarData,
	std::string &diagnostic
);
