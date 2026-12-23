include(GoogleTest)

add_executable(editor_cpu_test
    editor_asset_browser_cpu_test.cpp
    editor_command_feedback_cpu_test.cpp
    editor_operations_cpu_test.cpp
    editor_history_scene_cpu_test.cpp
    editor_controller_cpu_test.cpp
    editor_widgets_cpu_test.cpp
    editor_viewport_tools_cpu_test.cpp
    editor_user_data_cpu_test.cpp
    editor_studio_recovery_cpu_test.cpp
    editor_primitives_cpu_test.cpp
    editor_script_creation_cpu_test.cpp
    editor_script_navigation_cpu_test.cpp
    editor_lua_definitions_cpu_test.cpp
    editor_alignment_cpu_test.cpp
    camera_bookmarks_cpu_test.cpp
    orientation_gizmo_cpu_test.cpp
)
target_link_libraries(editor_cpu_test PRIVATE GTest::gtest_main IncubatorEditorSupport)
target_include_directories(editor_cpu_test PRIVATE "${CMAKE_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/test")
target_compile_definitions(editor_cpu_test PRIVATE INCUBATOR_LUA_DEFINITIONS_SOURCE="${CMAKE_SOURCE_DIR}/docs/scripting/incubator.lua")
add_dependencies(editor_cpu_test editor_resources)
set_target_properties(editor_cpu_test PROPERTIES FOLDER "UnitTest/app/editor")
gtest_discover_tests(editor_cpu_test WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" PROPERTIES LABELS "cpu\\;editor")

add_executable(editor_test
    editor_game_frame_test.cpp
    editor_play_test.cpp
    editor_movement_test.cpp
    editor_asset_workflow_test.cpp
    editor_script_creation_test.cpp
    editor_script_navigation_test.cpp
    editor_lua_definitions_test.cpp
    editor_script_workflow_test.cpp
    editor_command_feedback_test.cpp
    editor_workspace_docs_test.cpp
    editor_workspace_layout_test.cpp
    editor_interaction_test.cpp
    editor_panel_controls_test.cpp
    editor_editing_workflow_test.cpp
    editor_render_wiring_test.cpp
    editor_resources_test.cpp
    editor_material_env_wiring_test.cpp
    editor_project_workflow_test.cpp
    editor_render_settings_persistence_test.cpp
    editor_user_data_test.cpp
    editor_studio_test.cpp
)
target_link_libraries(editor_test PRIVATE GTest::gtest_main IncubatorEditorSupport vulkan)
target_include_directories(editor_test PRIVATE "${CMAKE_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/test")
target_compile_definitions(editor_test PRIVATE RUNTIME_TEST_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}")
add_dependencies(editor_test test_fixtures test_shaders editor_resources incubator_assets)
set_target_properties(editor_test PROPERTIES FOLDER "UnitTest/app/editor")
gtest_discover_tests(editor_test WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;editor")

# 独立隔离内置展示场景端到端对照与截图导出回归，支持日常按标签跳过。
add_executable(editor_showcase_test editor_showcase_test.cpp)
target_link_libraries(editor_showcase_test PRIVATE GTest::gtest_main IncubatorEditorSupport vulkan)
target_include_directories(editor_showcase_test PRIVATE "${CMAKE_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/test")
target_compile_definitions(editor_showcase_test PRIVATE RUNTIME_TEST_ASSET_DIR="${TEST_FIXTURE_ASSET_DIR}")
add_dependencies(editor_showcase_test test_fixtures test_shaders incubator_assets)
set_target_properties(editor_showcase_test PROPERTIES FOLDER "UnitTest/app/editor")
gtest_discover_tests(editor_showcase_test
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    PROPERTIES RUN_SERIAL TRUE TIMEOUT 120 LABELS "gpu\\;editor\\;showcase")

# 编辑器的独立进程恢复检查使用配对脚本纳入 CTest，并在隔离目录执行后清理临时文件。
add_executable(editor_scene_restart scene_restart_test.cpp scene_restart_play.cpp)
target_link_libraries(editor_scene_restart PRIVATE IncubatorEditorSupport vulkan)
target_include_directories(editor_scene_restart PRIVATE "${CMAKE_SOURCE_DIR}")
add_dependencies(editor_scene_restart test_fixtures test_shaders incubator_assets editor_resources)
set_target_properties(editor_scene_restart PROPERTIES FOLDER "UnitTest/app/editor")
add_test(
    NAME EditorSceneRestart.PersistenceAndHierarchy
    COMMAND "${CMAKE_COMMAND}"
        "-DEXE=$<TARGET_FILE:editor_scene_restart>"
        "-DBUILD_DIR=${CMAKE_BINARY_DIR}"
        "-DFIXTURE_ASSET_DIR=${TEST_FIXTURE_ASSET_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/run_scene_restart.cmake"
)
set_tests_properties(EditorSceneRestart.PersistenceAndHierarchy PROPERTIES
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    RUN_SERIAL TRUE
    TIMEOUT 120
    LABELS "gpu;editor"
)
