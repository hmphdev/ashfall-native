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
if(ANDROID)
    # Same NDK platform libraries as the app; the executable reads unpacked assets and
    # renders to an EGL pbuffer on the vendor GPU (no Activity or surface compositor).
    target_link_libraries(headless PRIVATE EGL GLESv3 android log aaudio)
    target_compile_options(headless PRIVATE -fno-exceptions -fno-rtti)
    target_link_options(headless PRIVATE -Wl,-z,max-page-size=16384)
else()
    target_link_libraries(headless PRIVATE EGL GLESv2)
    set_target_properties(headless PROPERTIES BUILD_RPATH "${GL_LIB_DIR}")
endif()

add_executable(birch_preview EXCLUDE_FROM_ALL birch_preview.cpp ${ENGINE_SRC})
target_include_directories(birch_preview PRIVATE ${ENGINE_DIR})
target_include_directories(birch_preview SYSTEM PRIVATE ${GLES_INCLUDE})
target_link_directories(birch_preview PRIVATE ${GL_LIB_DIR})
target_link_libraries(birch_preview PRIVATE EGL GLESv2)
set_target_properties(birch_preview PROPERTIES BUILD_RPATH "${GL_LIB_DIR}")
