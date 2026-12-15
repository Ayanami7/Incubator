include(GoogleTest)

# 1. Core 与 Platform 纯 CPU 测试目标（零 Assimp/Vulkan 依赖）。
add_executable(runtime_core_cpu_test
    aabb_test.cpp
    clock_test.cpp
    error_test.cpp
    hash_test.cpp
    log_test.cpp
    path_test.cpp
    utf8_test.cpp
    fileio_test.cpp
    input_test.cpp
    input_state_test.cpp
)
target_link_libraries(runtime_core_cpu_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime)
target_include_directories(runtime_core_cpu_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
set_target_properties(runtime_core_cpu_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(runtime_core_cpu_test PROPERTIES LABELS "cpu\\;runtime\\;core\\;platform")

# 2. Resource 与 Model 导入/加载纯 CPU 测试目标。
add_executable(runtime_asset_cpu_test
    asset_source_test.cpp
    assimp_fileio_test.cpp
    resource_id_test.cpp
    resource_registry_test.cpp
    resource_access_test.cpp
    shader_loader_test.cpp
    texture_loader_test.cpp
    texture_resource_test.cpp
    model_reference_test.cpp
    model_resource_test.cpp
    asset_importer_test.cpp
    model_loader_gltf_test.cpp
    model_loader_obj_test.cpp
)
target_link_libraries(runtime_asset_cpu_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime assimp::assimp)
target_include_directories(runtime_asset_cpu_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
target_include_directories(runtime_asset_cpu_test SYSTEM PRIVATE "${THIRD_PARTY_DIR}/assimp/contrib/rapidjson/include")
target_compile_definitions(runtime_asset_cpu_test PRIVATE
    MODEL_BUILD_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}"
    TEXTURE_TEST_FIXTURE_DIR="${TEST_FIXTURE_SOURCE_TEXTURE_DIR}"
    TEXTURE_REFERENCE_FILE="${TEST_FIXTURE_ASSET_DIR}/textures/reference_rgba.png"
    TEXTURE_BUILD_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}"
)
add_dependencies(runtime_asset_cpu_test test_fixtures test_shaders incubator_models incubator_ibl)
set_target_properties(runtime_asset_cpu_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(runtime_asset_cpu_test PROPERTIES LABELS "cpu\\;runtime\\;resource\\;model")

# 3. Scene 与 Render 输入纯 CPU 测试目标。
add_executable(runtime_scene_cpu_test
    frustum_test.cpp
    scene_transform_camera_test.cpp
    scene_test.cpp
    scene_file_test.cpp
    scene_frame_test.cpp
    render_input_test.cpp
    runtime_render_cpu_test.cpp
)
target_link_libraries(runtime_scene_cpu_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime vulkan)
target_include_directories(runtime_scene_cpu_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
target_compile_definitions(runtime_scene_cpu_test PRIVATE SCENE_FIXTURE_DIR="${TEST_FIXTURE_SCENE_DIR}")
add_dependencies(runtime_scene_cpu_test test_fixtures incubator_scenes)
set_target_properties(runtime_scene_cpu_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(runtime_scene_cpu_test PROPERTIES LABELS "cpu\\;runtime\\;scene\\;render")

# 4. 窗口与 Vulkan GPU 独立测试目标，保持工作目录与串行属性注册。
add_executable(window_test window_test.cpp)
target_link_libraries(window_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime)
target_include_directories(window_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
set_target_properties(window_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(window_test PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "window\\;runtime\\;platform")

add_executable(vulkan_review_test
    vulkan_lifecycle_test.cpp
    vulkan_shading_test.cpp
    vulkan_lighting_test.cpp
    vulkan_ibl_test.cpp
    vulkan_shadow_test.cpp
    vulkan_postprocess_test.cpp
    vulkan_diagnostics_test.cpp
    vulkan_batching_test.cpp
)
target_link_libraries(vulkan_review_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime vulkan imgui)
target_include_directories(vulkan_review_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
target_compile_definitions(vulkan_review_test PRIVATE RUNTIME_TEST_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}")
add_dependencies(vulkan_review_test test_fixtures test_shaders incubator_ibl incubator_scenes incubator_models)
set_target_properties(vulkan_review_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(vulkan_review_test
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/test-fixtures"
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;runtime\\;render")

add_executable(model_preparation_test
    model_preparation_lifecycle_test.cpp
    model_scene_integration_test.cpp
)
target_link_libraries(model_preparation_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime vulkan imgui)
target_include_directories(model_preparation_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
target_compile_definitions(model_preparation_test PRIVATE RUNTIME_TEST_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}")
add_dependencies(model_preparation_test test_fixtures test_shaders incubator_models)
set_target_properties(model_preparation_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(model_preparation_test
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;runtime\\;model\\;scene")

add_executable(imgui_integration_test imgui_integration_test.cpp)
target_link_libraries(imgui_integration_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime vulkan imgui)
target_include_directories(imgui_integration_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
target_compile_definitions(imgui_integration_test PRIVATE RUNTIME_TEST_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}")
add_dependencies(imgui_integration_test test_fixtures test_shaders)
set_target_properties(imgui_integration_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(imgui_integration_test
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/test-fixtures"
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;runtime\\;render\\;ui")
