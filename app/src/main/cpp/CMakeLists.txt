cmake_minimum_required(VERSION 3.22.1)
project(ashfall CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB ENGINE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/engine/*.cpp)
add_library(ashfall SHARED jni_bridge.cpp ${ENGINE_SRC})

# Always optimise: the debug APK is what gets installed on devices for testing, and an unoptimised
# engine spends real milliseconds of every frame in worldgen, culling and mesh building. Trade the
# debugger's line-accurate stepping for numbers that match the shipping build.
target_compile_options(ashfall PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
                       -fno-exceptions -fno-rtti -fvisibility=hidden -O2)
# 16 KB page alignment (required for new Play uploads targeting Android 15+)
target_link_options(ashfall PRIVATE -Wl,-z,max-page-size=16384 -Wl,--gc-sections -Wl,--icf=safe)
target_link_libraries(ashfall PRIVATE GLESv3 EGL android log aaudio)
