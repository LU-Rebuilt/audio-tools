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
