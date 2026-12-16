cmake_minimum_required(VERSION 3.20)
project(xash_jphys_baker LANGUAGES CXX)

add_executable(xash_jphys_baker main.cpp)
target_include_directories(xash_jphys_baker PRIVATE "\${CMAKE_CURRENT_SOURCE_DIR}/../../common")
set_target_properties(xash_jphys_baker PROPERTIES
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF
)
