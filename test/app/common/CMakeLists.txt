include(GoogleTest)
add_executable(app_common_cpu_test
    orbit_camera_test.cpp
    startup_config_test.cpp
    ui_input_lighting_test.cpp
)
target_link_libraries(app_common_cpu_test PRIVATE GTest::gtest_main IncubatorAppCommon)
set_target_properties(app_common_cpu_test PROPERTIES FOLDER "UnitTest/app/common")
gtest_discover_tests(app_common_cpu_test WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" PROPERTIES LABELS "cpu\\;common")

add_executable(app_common_test
    app_session_test.cpp
)
target_link_libraries(app_common_test PRIVATE GTest::gtest_main IncubatorAppCommon vulkan)
target_include_directories(app_common_test PRIVATE "${CMAKE_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/test")
target_compile_definitions(app_common_test PRIVATE RUNTIME_TEST_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}")
add_dependencies(app_common_test test_fixtures test_shaders)
set_target_properties(app_common_test PROPERTIES FOLDER "UnitTest/app/common")
gtest_discover_tests(app_common_test
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;common")
