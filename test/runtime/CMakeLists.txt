# 精确测试输入部署到独立资产根；测试界面复用同一份生产字体及许可。
set(RUNTIME_TEST_ASSET_DIR "${CMAKE_BINARY_DIR}/test-fixtures/assets")
set(RUNTIME_TEST_FIXTURE_OUTPUTS)
foreach(FONT_FILE IN ITEMS NotoSansSC-Regular.otf OFL.txt)
    set(FONT_OUTPUT "${RUNTIME_TEST_ASSET_DIR}/fonts/${FONT_FILE}")
    add_custom_command(OUTPUT "${FONT_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${RUNTIME_TEST_ASSET_DIR}/fonts"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ASSETS_DIR}/fonts/${FONT_FILE}" "${FONT_OUTPUT}"
        DEPENDS "${ASSETS_DIR}/fonts/${FONT_FILE}"
        COMMENT "部署测试界面字体及许可 ${FONT_FILE}"
        VERBATIM)
    list(APPEND RUNTIME_TEST_FIXTURE_OUTPUTS "${FONT_OUTPUT}")
endforeach()
foreach(SCENE_FILE IN ITEMS mixed.json invalid-camera.json)
    set(SCENE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/scenes/${SCENE_FILE}")
    set(SCENE_OUTPUT "${RUNTIME_TEST_ASSET_DIR}/scenes/${SCENE_FILE}")
    add_custom_command(OUTPUT "${SCENE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${RUNTIME_TEST_ASSET_DIR}/scenes"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SCENE_SOURCE}" "${SCENE_OUTPUT}"
        DEPENDS "${SCENE_SOURCE}" VERBATIM)
    list(APPEND RUNTIME_TEST_FIXTURE_OUTPUTS "${SCENE_OUTPUT}")
endforeach()
foreach(MODEL_FILE IN ITEMS
    minimal_gltf/model.gltf
    minimal_gltf/geometry/mesh.bin
    embedded_textures.glb
    minimal_obj/model.obj
    minimal_obj/materials/model.mtl
    normals/folded.gltf
    normals/folded.bin
    normals/folded.obj
    normals/source.obj
    shadows/receiver.obj
    shadows/caster.obj)
    set(MODEL_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/models/${MODEL_FILE}")
    set(MODEL_OUTPUT "${RUNTIME_TEST_ASSET_DIR}/models/${MODEL_FILE}")
    get_filename_component(MODEL_OUTPUT_DIRECTORY "${MODEL_OUTPUT}" DIRECTORY)
    add_custom_command(
        OUTPUT "${MODEL_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${MODEL_OUTPUT_DIRECTORY}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${MODEL_SOURCE}" "${MODEL_OUTPUT}"
        DEPENDS "${MODEL_SOURCE}"
        COMMENT "部署模型测试夹具 ${MODEL_FILE}"
        VERBATIM
    )
    list(APPEND RUNTIME_TEST_FIXTURE_OUTPUTS "${MODEL_OUTPUT}")
endforeach()
foreach(AVOCADO_FILE IN ITEMS Avocado.gltf Avocado.bin Avocado_baseColor.png Avocado_normal.png Avocado_roughnessMetallic.png)
    set(AVOCADO_SOURCE "${CMAKE_SOURCE_DIR}/assets/models/avocado/glTF/${AVOCADO_FILE}")
    set(AVOCADO_OUTPUT "${RUNTIME_TEST_ASSET_DIR}/models/avocado/glTF/${AVOCADO_FILE}")
    add_custom_command(
        OUTPUT "${AVOCADO_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${RUNTIME_TEST_ASSET_DIR}/models/avocado/glTF"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${AVOCADO_SOURCE}" "${AVOCADO_OUTPUT}"
        DEPENDS "${AVOCADO_SOURCE}"
        COMMENT "部署 Avocado 模型资产 ${AVOCADO_FILE}"
        VERBATIM
    )
    list(APPEND RUNTIME_TEST_FIXTURE_OUTPUTS "${AVOCADO_OUTPUT}")
endforeach()
foreach(TEXTURE_FILE IN ITEMS reference_rgba.png direction_rgba.png reference_rgb.jpg)
    set(TEXTURE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/textures/${TEXTURE_FILE}")
    set(TEXTURE_OUTPUT "${RUNTIME_TEST_ASSET_DIR}/textures/${TEXTURE_FILE}")
    add_custom_command(
        OUTPUT "${TEXTURE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${RUNTIME_TEST_ASSET_DIR}/textures"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${TEXTURE_SOURCE}" "${TEXTURE_OUTPUT}"
        DEPENDS "${TEXTURE_SOURCE}"
        COMMENT "部署纹理测试夹具 ${TEXTURE_FILE}"
        VERBATIM
    )
    list(APPEND RUNTIME_TEST_FIXTURE_OUTPUTS "${TEXTURE_OUTPUT}")
endforeach()
add_custom_target(runtime_test_fixtures DEPENDS ${RUNTIME_TEST_FIXTURE_OUTPUTS})

set(RUNTIME_TEST_SHADER_OUTPUTS)
foreach(SHADER_FILE IN LISTS INCUBATOR_SHADER_SPIRV_FILES)
    set(SHADER_SOURCE "${CMAKE_BINARY_DIR}/assets/shaders/${SHADER_FILE}")
    set(SHADER_OUTPUT "${RUNTIME_TEST_ASSET_DIR}/shaders/${SHADER_FILE}")
    add_custom_command(
        OUTPUT "${SHADER_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${RUNTIME_TEST_ASSET_DIR}/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SHADER_SOURCE}" "${SHADER_OUTPUT}"
        DEPENDS "${SHADER_SOURCE}"
        COMMENT "部署生产 Shader 夹具 ${SHADER_FILE}"
        VERBATIM
    )
    list(APPEND RUNTIME_TEST_SHADER_OUTPUTS "${SHADER_OUTPUT}")
endforeach()
add_custom_target(runtime_test_shaders DEPENDS ${RUNTIME_TEST_SHADER_OUTPUTS})
add_dependencies(runtime_test_shaders incubator_shaders)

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
    MODEL_BUILD_ASSET_DIR="${RUNTIME_TEST_ASSET_DIR}"
    MODEL_DEMO_ASSET_DIR="${CMAKE_BINARY_DIR}/assets"
    TEXTURE_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/textures"
    TEXTURE_REFERENCE_FILE="${RUNTIME_TEST_ASSET_DIR}/textures/reference_rgba.png"
    TEXTURE_BUILD_ASSET_DIR="${RUNTIME_TEST_ASSET_DIR}"
)
add_dependencies(runtime_asset_cpu_test runtime_test_fixtures runtime_test_shaders incubator_models incubator_ibl)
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
target_compile_definitions(runtime_scene_cpu_test PRIVATE SCENE_FIXTURE_DIR="${RUNTIME_TEST_ASSET_DIR}/scenes")
add_dependencies(runtime_scene_cpu_test runtime_test_fixtures incubator_scenes)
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
target_compile_definitions(vulkan_review_test PRIVATE RUNTIME_TEST_ASSET_DIR="${RUNTIME_TEST_ASSET_DIR}")
add_dependencies(vulkan_review_test runtime_test_fixtures runtime_test_shaders incubator_ibl incubator_scenes incubator_models)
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
target_compile_definitions(model_preparation_test PRIVATE RUNTIME_TEST_ASSET_DIR="${RUNTIME_TEST_ASSET_DIR}")
add_dependencies(model_preparation_test runtime_test_fixtures runtime_test_shaders incubator_models)
set_target_properties(model_preparation_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(model_preparation_test
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;runtime\\;model\\;scene")

add_executable(imgui_integration_test imgui_integration_test.cpp)
target_link_libraries(imgui_integration_test PRIVATE GTest::gtest_main GTest::gmock_main IncubatorRuntime vulkan imgui)
target_include_directories(imgui_integration_test PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/test)
target_compile_definitions(imgui_integration_test PRIVATE RUNTIME_TEST_ASSET_DIR="${RUNTIME_TEST_ASSET_DIR}")
add_dependencies(imgui_integration_test runtime_test_fixtures runtime_test_shaders)
set_target_properties(imgui_integration_test PROPERTIES FOLDER "UnitTest/runtime")
gtest_discover_tests(imgui_integration_test
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/test-fixtures"
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;runtime\\;render\\;ui")
