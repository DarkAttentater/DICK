cmake_minimum_required(VERSION 3.21)
set(DICK_VERSION "1.0.0")  # numeric part, keep in sync with SKSEPluginInfo in src/main.cpp and vcpkg.json
set(DICK_VERSION_LABEL "1.0.0")  # shown in the log and HUD; betas carry a -betaN suffix
project(DICKSort VERSION ${DICK_VERSION} LANGUAGES CXX)

option(DICK_BUILD_PLUGIN "Build the SKSE plugin (needs CommonLibSSE-NG)" ON)
option(DICK_BUILD_TESTS "Build the core unit tests" ON)
# CommonLibSSE-NG checkout (own copy under extern/, no longer shared with DAEDRA).
set(DICK_COMMONLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/extern/CommonLibSSE-NG" CACHE PATH "CommonLibSSE-NG source folder")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(nlohmann_json CONFIG REQUIRED)

add_library(dick_core STATIC core/src/SortRender.cpp)
target_include_directories(dick_core PUBLIC core/include)
target_link_libraries(dick_core PUBLIC nlohmann_json::nlohmann_json)
if(MSVC)
	target_compile_options(dick_core PRIVATE /W4 /permissive- /utf-8)
endif()

# Effect-source rule engine (formerly the separate DAEDRA plugin; no game types).
add_library(dick_fx_core STATIC core/src/Facts.cpp core/src/Rules.cpp core/src/Engine.cpp core/src/TypeClass.cpp)
target_include_directories(dick_fx_core PUBLIC core/include)
target_link_libraries(dick_fx_core PUBLIC nlohmann_json::nlohmann_json)
if(MSVC)
	target_compile_options(dick_fx_core PRIVATE /W4 /permissive- /utf-8)
endif()

if(DICK_BUILD_TESTS)
	enable_testing()
	find_package(doctest CONFIG REQUIRED)
	add_executable(dick_fx_tests tests/test_engine.cpp)
	target_link_libraries(dick_fx_tests PRIVATE dick_fx_core doctest::doctest)
	if(MSVC)
		target_compile_options(dick_fx_tests PRIVATE /W4 /permissive- /utf-8)
	endif()
	add_test(NAME dick_fx_tests COMMAND dick_fx_tests)
	add_executable(dick_tests tests/test_render.cpp)
	target_link_libraries(dick_tests PRIVATE dick_core)
	if(MSVC)
		target_compile_options(dick_tests PRIVATE /W4 /permissive- /utf-8)
	endif()
	add_test(NAME dick_tests COMMAND dick_tests ${CMAKE_CURRENT_SOURCE_DIR}/testdata)
endif()

if(DICK_BUILD_PLUGIN)
	set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
	set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
	add_subdirectory(${DICK_COMMONLIB_DIR} commonlib)
	include(${DICK_COMMONLIB_DIR}/cmake/CommonLibSSE.cmake)

	# One DLL: sort menu (src/main.cpp, the only SKSEPluginLoad/SKSEPluginInfo) + Active Effects module (effects/).
	add_library(DICK SHARED
		src/main.cpp
		effects/Effects.cpp
		effects/Adapter.cpp
		effects/Dump.cpp
		effects/MenuHook.cpp
		effects/Apply.cpp
		effects/Reset.cpp)
	target_link_libraries(DICK PUBLIC CommonLibSSE::CommonLibSSE)
	target_link_libraries(DICK PRIVATE dick_core dick_fx_core)
	target_compile_definitions(DICK PRIVATE __CMAKE_COMMONLIBSSE_PLUGIN=1 NOMINMAX WIN32_LEAN_AND_MEAN DICK_VERSION_STR="${DICK_VERSION_LABEL}")
	target_include_directories(DICK PRIVATE src effects)
	if(MSVC)
		target_compile_options(DICK PRIVATE /utf-8 /permissive- /Zc:preprocessor /EHsc "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/ForceInclude.h")
	endif()
endif()
