cmake_minimum_required(VERSION 3.22.1)
project(ashfall CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB ENGINE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/engine/*.cpp)
add_library(ashfall SHARED jni_bridge.cpp ${ENGINE_SRC})
option(ASH_TRAIL_LIGHT_STUDY "Preview lighting and ground cover at the review trail only" OFF)
option(ASH_FOREST_BUDGET "Balanced mobile forest budget (all seeds; needs ASH_TRAIL_LIGHT_STUDY)" OFF)
if(ASH_FOREST_BUDGET AND NOT ASH_TRAIL_LIGHT_STUDY)
    message(FATAL_ERROR "ASH_FOREST_BUDGET requires ASH_TRAIL_LIGHT_STUDY")
endif()
if(ASH_FOREST_BUDGET)
    target_compile_definitions(ashfall PRIVATE ASH_FOREST_BUDGET=1)
endif()
option(ASH_WOODLAND_KIT "Test reference-modeled rocks, understory and deadwood in the trail clearing" OFF)
if(ASH_WOODLAND_KIT AND NOT ASH_TRAIL_LIGHT_STUDY)
    message(FATAL_ERROR "ASH_WOODLAND_KIT requires ASH_TRAIL_LIGHT_STUDY")
endif()
if(ASH_WOODLAND_KIT)
    target_compile_definitions(ashfall PRIVATE ASH_WOODLAND_KIT=1)
endif()
if(ASH_TRAIL_LIGHT_STUDY)
    target_compile_definitions(ashfall PRIVATE ASH_TRAIL_LIGHT_STUDY=1)
endif()

# Always optimise: the debug APK is what gets installed on devices for testing, and an unoptimised
# engine spends real milliseconds of every frame in worldgen, culling and mesh building. Trade the
# debugger's line-accurate stepping for numbers that match the shipping build.
target_compile_options(ashfall PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
                       -fno-exceptions -fno-rtti -fvisibility=hidden -O2)
# 16 KB page alignment (required for new Play uploads targeting Android 15+)
target_link_options(ashfall PRIVATE -Wl,-z,max-page-size=16384 -Wl,--gc-sections -Wl,--icf=safe)
target_link_libraries(ashfall PRIVATE GLESv3 EGL android log aaudio)
