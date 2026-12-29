add_executable(test_audio_tools test_audio_tools.cpp)
target_link_libraries(test_audio_tools PRIVATE lu_assets GTest::gtest_main)
target_include_directories(test_audio_tools PRIVATE ${PROJECT_SOURCE_DIR}/src)
# The end-to-end tests run the built tools.
target_compile_definitions(test_audio_tools PRIVATE
    NDAUDIO_DUMP="$<TARGET_FILE:ndaudio_dump>"
    FSB_EXTRACT="$<TARGET_FILE:fsb_extract>"
    FMOD_EXTRACT="$<TARGET_FILE:fmod_extract>"
    FEV_DOWNGRADE="$<TARGET_FILE:fev_downgrade>"
    FDP_EXPORT="$<TARGET_FILE:fdp_export>"
)
add_dependencies(test_audio_tools ndaudio_dump fsb_extract fmod_extract fev_downgrade fdp_export)
gtest_discover_tests(test_audio_tools DISCOVERY_TIMEOUT 60)

if(TARGET audio_editor_lib)
    add_executable(test_audio_editor test_audio_editor.cpp test_audio_editor_fmod.cpp test_audio_editor_edit.cpp
        test_audio_editor_create.cpp test_audio_editor_music.cpp test_audio_editor_check.cpp fmod_samples.h fmod_edit_fixtures.h)
    target_link_libraries(test_audio_editor PRIVATE audio_editor_lib GTest::gtest)
    target_compile_definitions(test_audio_editor PRIVATE TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
    # Without a screen and without a sound device.
    gtest_discover_tests(test_audio_editor DISCOVERY_TIMEOUT 60
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LU_AUDIO_OUTPUT=none")
endif()
