# Desktop build of the engine for headless screenshots and smoke tests.
#   cmake -S tools/headless -B build/headless -DGLES_INCLUDE=<dir with GLES3/EGL/KHR> -DGL_LIB_DIR=<dir with libEGL.so libGLESv2.so>
cmake_minimum_required(VERSION 3.18)
project(ashfall_headless CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ENGINE_DIR ${CMAKE_CURRENT_LIST_DIR}/../../app/src/main/cpp/engine)
file(GLOB ENGINE_SRC CONFIGURE_DEPENDS ${ENGINE_DIR}/*.cpp)

add_executable(headless headless.cpp ${ENGINE_SRC})
target_include_directories(headless SYSTEM PRIVATE ${GLES_INCLUDE})
target_compile_options(headless PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
# ASH_WORLDTEST builds the world selftest (worldgen.cpp worldSelftest) in; the app leaves it out.
target_compile_definitions(headless PRIVATE ASH_WORLDTEST)
target_link_directories(headless PRIVATE ${GL_LIB_DIR})
target_link_libraries(headless PRIVATE EGL GLESv2)
set_target_properties(headless PROPERTIES BUILD_RPATH "${GL_LIB_DIR}")

add_executable(birch_preview EXCLUDE_FROM_ALL birch_preview.cpp ${ENGINE_SRC})
target_include_directories(birch_preview PRIVATE ${ENGINE_DIR})
target_include_directories(birch_preview SYSTEM PRIVATE ${GLES_INCLUDE})
target_link_directories(birch_preview PRIVATE ${GL_LIB_DIR})
target_link_libraries(birch_preview PRIVATE EGL GLESv2)
set_target_properties(birch_preview PROPERTIES BUILD_RPATH "${GL_LIB_DIR}")

# Painted grass cards on the real Plains atmosphere (tools/assets/grass_painted.py output).
add_executable(grass_preview EXCLUDE_FROM_ALL grass_preview.cpp ${ENGINE_SRC})
target_include_directories(grass_preview PRIVATE ${ENGINE_DIR})
target_include_directories(grass_preview SYSTEM PRIVATE ${GLES_INCLUDE})
target_link_directories(grass_preview PRIVATE ${GL_LIB_DIR})
target_link_libraries(grass_preview PRIVATE EGL GLESv2)
set_target_properties(grass_preview PROPERTIES BUILD_RPATH "${GL_LIB_DIR}")
