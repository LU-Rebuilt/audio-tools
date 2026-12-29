cmake_minimum_required(VERSION 3.25)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
project(audio-tools VERSION 1.0.0 LANGUAGES CXX DESCRIPTION "LEGO Universe FMOD audio tools")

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

add_executable(fmod_diff src/fmod_diff/main_cli.cpp src/fmod_diff/diff_common.cpp)
target_link_libraries(fmod_diff PRIVATE lu_assets)

# The programs with a window, FMOD Diff and the LU Audio Editor, when Qt 6 is there.
option(AUDIO_TOOLS_BUILD_APP "Build the programs with a window (needs Qt 6)" ON)
if(AUDIO_TOOLS_BUILD_APP)
    find_package(Qt6 QUIET COMPONENTS Widgets)
    if(Qt6_FOUND)
        FetchContent_Declare(tool_common
            GIT_REPOSITORY https://github.com/LU-Rebuilt/tool-common.git
            GIT_TAG main
        )
        FetchContent_MakeAvailable(tool_common)
        qt_add_executable(fmod_diff_app WIN32 MACOSX_BUNDLE
            src/fmod_diff/main_app.cpp
            src/fmod_diff/diff_window.cpp src/fmod_diff/diff_window.h
            src/fmod_diff/diff_common.cpp)
        set_target_properties(fmod_diff_app PROPERTIES
            AUTOMOC ON
            AUTORCC ON
            MACOSX_BUNDLE_BUNDLE_NAME "FMOD Diff"
            MACOSX_BUNDLE_GUI_IDENTIFIER com.lu-rebuilt.fmod-diff
            MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
            MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
        target_link_libraries(fmod_diff_app PRIVATE qt_common lu_assets Qt6::Widgets)
        qt_add_resources(fmod_diff_app icon PREFIX / BASE packaging FILES packaging/fmod-diff.png)

        # Sound output, and reading .wav and .mp3. Only its header is used, so its own build is
        # not added. stb, for .ogg, comes with lu-assets.
        FetchContent_Declare(miniaudio
            GIT_REPOSITORY https://github.com/mackron/miniaudio.git
            GIT_TAG 0.11.25
            GIT_SHALLOW TRUE
            SOURCE_SUBDIR not-its-own-build
        )
        FetchContent_MakeAvailable(miniaudio)
        FetchContent_GetProperties(stb SOURCE_DIR stb_dir)
        find_package(Threads REQUIRED)
        # All but main(), for the program and its tests.
        add_library(audio_editor_lib STATIC
            src/audio_editor/document.cpp src/audio_editor/document.h
            src/audio_editor/seq_document.cpp src/audio_editor/seq_document.h
            src/audio_editor/seq_timing.cpp src/audio_editor/seq_timing.h
            src/audio_editor/sound_library.cpp src/audio_editor/sound_library.h
            src/audio_editor/sound_file.cpp src/audio_editor/sound_file.h
            src/audio_editor/mixer.cpp src/audio_editor/mixer.h
            src/audio_editor/player.cpp src/audio_editor/player.h
            src/audio_editor/fsb_banks.cpp src/audio_editor/fsb_banks.h
            src/audio_editor/fmod_document.cpp src/audio_editor/fmod_document.h
            src/audio_editor/event_plan.cpp src/audio_editor/event_plan.h
            src/audio_editor/event_playback.cpp src/audio_editor/event_playback.h
            src/audio_editor/music_playback.cpp src/audio_editor/music_playback.h
            src/audio_editor/music_objects.cpp src/audio_editor/music_objects.h
            src/audio_editor/music_player.cpp src/audio_editor/music_player.h
            src/audio_editor/music_view.cpp
            src/audio_editor/music_map.cpp src/audio_editor/music_map.h
            src/audio_editor/audio_source.h
            src/audio_editor/miniaudio.cpp src/audio_editor/miniaudio_config.h
            src/audio_editor/document_view.cpp src/audio_editor/document_view.h
            src/audio_editor/seq_view.cpp src/audio_editor/seq_view.h
            src/audio_editor/safe_files.cpp src/audio_editor/safe_files.h
            src/audio_editor/fmod_objects.cpp src/audio_editor/fmod_objects.h
            src/audio_editor/sound_encoder.cpp src/audio_editor/sound_encoder.h
            src/audio_editor/game_check.cpp src/audio_editor/game_check.h
            src/audio_editor/fmod_settings.cpp src/audio_editor/fmod_settings.h
            src/audio_editor/fmod_properties.cpp src/audio_editor/fmod_properties.h
            src/audio_editor/fmod_changes.cpp src/audio_editor/fmod_changes.h
            src/audio_editor/fmod_dialogs.cpp src/audio_editor/fmod_dialogs.h
            src/audio_editor/fmod_questions.cpp src/audio_editor/fmod_questions.h
            src/audio_editor/fmod_actions.cpp
            src/audio_editor/fmod_view.cpp src/audio_editor/fmod_view.h
            src/audio_editor/seq_list.cpp src/audio_editor/seq_list.h
            src/audio_editor/main_window.cpp src/audio_editor/main_window.h)
        set_target_properties(audio_editor_lib PROPERTIES AUTOMOC ON)
        target_include_directories(audio_editor_lib PUBLIC src/audio_editor)
        target_include_directories(audio_editor_lib SYSTEM PRIVATE ${miniaudio_SOURCE_DIR} ${stb_dir})
        target_link_libraries(audio_editor_lib PUBLIC qt_common lu_widgets lu_assets Qt6::Widgets
            PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
        qt_add_executable(audio_editor WIN32 MACOSX_BUNDLE src/audio_editor/main.cpp)
        set_target_properties(audio_editor PROPERTIES
            AUTORCC ON
            MACOSX_BUNDLE_BUNDLE_NAME "LU Audio Editor"
            MACOSX_BUNDLE_GUI_IDENTIFIER com.lu-rebuilt.audio-editor
            MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
            MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
        target_compile_definitions(audio_editor PRIVATE AUDIO_TOOLS_VERSION="${PROJECT_VERSION}")
        target_link_libraries(audio_editor PRIVATE audio_editor_lib)
        qt_add_resources(audio_editor audio_editor_icon PREFIX / BASE packaging FILES packaging/audio-editor.png)
    else()
        message(STATUS "Qt 6 not found: not building FMOD Diff and the LU Audio Editor")
    endif()
endif()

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
