cmake_minimum_required(VERSION 3.25)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
project(audio-tools VERSION 0.1.0 LANGUAGES CXX DESCRIPTION "LEGO Universe FMOD audio tools")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
FetchContent_Declare(lu_assets
    GIT_REPOSITORY https://github.com/LU-Rebuilt/lu-assets.git
    GIT_TAG main
)
FetchContent_MakeAvailable(lu_assets)

add_executable(fsb_extract src/fsb_extract.cpp)
target_link_libraries(fsb_extract PRIVATE lu_assets)

add_executable(fev_downgrade src/fev_downgrade.cpp)
target_link_libraries(fev_downgrade PRIVATE lu_assets)

add_executable(fdp_export src/fdp_export.cpp)
target_link_libraries(fdp_export PRIVATE lu_assets)

add_executable(fmod_extract src/fmod_extract.cpp)
target_link_libraries(fmod_extract PRIVATE lu_assets)

add_executable(fsb_splice src/fsb_splice.cpp)
target_link_libraries(fsb_splice PRIVATE lu_assets)

add_executable(fmod_diff src/fmod_diff.cpp)
target_link_libraries(fmod_diff PRIVATE lu_assets)

add_executable(ndaudio_dump src/ndaudio_dump.cpp)
target_link_libraries(ndaudio_dump PRIVATE lu_assets)

# Tests (top-level builds only): unit tests of the shared helpers plus end-to-end runs
# of the tools on files the tests build themselves. Set LU_CLIENT_DIR to a client's
# root to also run them on its real audio.
option(AUDIO_TOOLS_BUILD_TESTS "Build the audio-tools tests" ${PROJECT_IS_TOP_LEVEL})
if(AUDIO_TOOLS_BUILD_TESTS)
    if(NOT TARGET GTest::gtest_main)
        FetchContent_Declare(googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG v1.15.2
        )
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(googletest)
    endif()
    enable_testing()
    include(GoogleTest)
    add_subdirectory(tests)
endif()
