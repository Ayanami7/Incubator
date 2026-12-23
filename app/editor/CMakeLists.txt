# 编辑工具构建目标，同时作为输出程序名称。
set(TARGET_NAME Incubator)

# 编辑工具自身的头文件与源文件。
set(EDITOR_HEADERS
    assets/asset_thumbnail_cache.h
    assets/editor_asset_browser.h
    assets/editor_asset_drag.h
    assets/editor_lua_definitions.h
    assets/editor_primitives.h
    assets/editor_script_creation.h
    assets/editor_script_navigation.h
    editing/editor_alignment.h
    editing/editor_controller.h
    editing/editor_operations.h
    editing/editor_selection.h
    editor_app.h
    editor_resources.h
    editor_user_data.h
    ui/editor_command_palette.h
    ui/editor_icons.h
    ui/editor_log_buffer.h
    ui/editor_theme.h
    ui/editor_toasts.h
    ui/editor_view.h
    ui/editor_widgets.h
    ui/workspace.h
    viewport/camera_bookmarks.h
    viewport/gizmo.h
    viewport/orientation_gizmo.h
    viewport/selection_overlay.h
    viewport/viewport_debug_lines.h
    viewport/viewport_screenshot.h
)
set(EDITOR_SOURCES
    assets/asset_thumbnail_cache.cpp
    assets/editor_asset_browser.cpp
    assets/editor_lua_definitions.cpp
    assets/editor_primitives.cpp
    assets/editor_script_creation.cpp
    assets/editor_script_navigation.cpp
    editing/editor_alignment.cpp
    editing/editor_controller.cpp
    editing/editor_controller_assets.cpp
    editing/editor_controller_project.cpp
    editing/editor_controller_viewport.cpp
    editing/editor_operations.cpp
    editing/editor_operations_camera.cpp
    editor_app.cpp
    editor_resources.cpp
    editor_user_data.cpp
    ui/editor_command_palette.cpp
    ui/editor_theme.cpp
    ui/editor_view.cpp
    ui/editor_view_assets.cpp
    ui/editor_view_console.cpp
    ui/editor_view_dialogs.cpp
    ui/editor_view_feedback.cpp
    ui/editor_view_material.cpp
    ui/editor_view_outliner.cpp
    ui/editor_view_play.cpp
    ui/editor_view_properties.cpp
    ui/editor_view_toolbar.cpp
    ui/editor_widgets.cpp
    viewport/camera_bookmarks.cpp
    viewport/gizmo.cpp
    viewport/orientation_gizmo.cpp
    viewport/selection_overlay.cpp
    viewport/viewport_debug_lines.cpp
    viewport/viewport_screenshot.cpp
)

# 让编辑器及其测试共用同一份编译后的应用实现。
add_library(IncubatorEditorSupport STATIC
    ${EDITOR_HEADERS}
    ${EDITOR_SOURCES}
)
target_link_libraries(IncubatorEditorSupport PUBLIC IncubatorAppCommon PRIVATE comdlg32)
target_include_directories(IncubatorEditorSupport PRIVATE "${CMAKE_SOURCE_DIR}/3rdparty/assimp/contrib/rapidjson/include")
if(WIN32)
    target_link_libraries(IncubatorEditorSupport PRIVATE ole32 shell32)
endif()
target_compile_definitions(IncubatorEditorSupport PRIVATE INCUBATOR_EDITOR_VERSION="${PROJECT_VERSION}")
set_target_properties(IncubatorEditorSupport PROPERTIES FOLDER "app/editor")

add_executable(${TARGET_NAME} main.cpp)
set_target_properties(${TARGET_NAME} PROPERTIES
    FOLDER "app/editor"
    RUNTIME_OUTPUT_DIRECTORY "${INCUBATOR_RUN_DIR}"
    VS_DEBUGGER_WORKING_DIRECTORY "${INCUBATOR_RUN_DIR}"
)

target_link_libraries(${TARGET_NAME} PRIVATE IncubatorEditorSupport)

# 编辑器品牌资源独立部署，用户资产浏览器仅扫描 assets。
set(EDITOR_RESOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resources")
set(EDITOR_RESOURCE_OUTPUTS)
foreach(RESOURCE_FILE IN ITEMS app_icon.png SOURCE.md)
    set(RESOURCE_OUTPUT "${INCUBATOR_RUN_DIR}/editor_resources/${RESOURCE_FILE}")
    add_custom_command(OUTPUT "${RESOURCE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${INCUBATOR_RUN_DIR}/editor_resources"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${EDITOR_RESOURCE_DIR}/${RESOURCE_FILE}" "${RESOURCE_OUTPUT}"
        DEPENDS "${EDITOR_RESOURCE_DIR}/${RESOURCE_FILE}"
        COMMENT "部署编辑器资源 ${RESOURCE_FILE}"
        VERBATIM)
    list(APPEND EDITOR_RESOURCE_OUTPUTS "${RESOURCE_OUTPUT}")
endforeach()
# 唯一 LuaLS 声明源部署至 editor_resources，按需由用户导出到项目 .incubator/scripting/。
set(LUA_DEFS_SOURCE "${CMAKE_SOURCE_DIR}/docs/scripting/incubator.lua")
set(LUA_DEFS_OUTPUT "${INCUBATOR_RUN_DIR}/editor_resources/incubator.lua")
add_custom_command(OUTPUT "${LUA_DEFS_OUTPUT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${INCUBATOR_RUN_DIR}/editor_resources"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${LUA_DEFS_SOURCE}" "${LUA_DEFS_OUTPUT}"
    DEPENDS "${LUA_DEFS_SOURCE}"
    COMMENT "部署 LuaLS 类型声明 incubator.lua"
    VERBATIM)
list(APPEND EDITOR_RESOURCE_OUTPUTS "${LUA_DEFS_OUTPUT}")
add_custom_target(editor_resources DEPENDS ${EDITOR_RESOURCE_OUTPUTS})
add_dependencies(${TARGET_NAME} incubator_assets editor_resources)
