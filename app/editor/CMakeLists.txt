# 编辑工具构建目标，同时作为输出程序名称。
set(TARGET_NAME Editor)

# 编辑工具自身的头文件与源文件。
set(EDITOR_HEADERS
    asset_thumbnail_cache.h
    editor_app.h
    editor_asset_browser.h
    editor_asset_drag.h
    editor_command_palette.h
    editor_controller.h
    editor_icons.h
    editor_log_buffer.h
    editor_resources.h
    editor_scene.h
    editor_operations.h
    editor_selection.h
    editor_theme.h
    editor_toasts.h
    editor_widgets.h
    gizmo.h
    selection_overlay.h
    viewport_debug_lines.h
    viewport_screenshot.h
    workspace.h
)
set(EDITOR_SOURCES
    asset_thumbnail_cache.cpp
    editor_app.cpp
    editor_asset_browser.cpp
    editor_command_palette.cpp
    editor_controller.cpp
    editor_controller_assets.cpp
    editor_controller_viewport.cpp
    editor_resources.cpp
    editor_scene.cpp
    editor_scene_console.cpp
    editor_scene_dialogs.cpp
    editor_scene_feedback.cpp
    editor_scene_material.cpp
    editor_scene_outliner.cpp
    editor_scene_panels.cpp
    editor_scene_properties.cpp
    editor_scene_toolbar.cpp
    editor_operations.cpp
    editor_theme.cpp
    editor_widgets.cpp
    gizmo.cpp
    selection_overlay.cpp
    viewport_debug_lines.cpp
    viewport_screenshot.cpp
)

# 让编辑器及其测试共用同一份编译后的应用实现。
add_library(IncubatorEditorSupport STATIC
    ${EDITOR_HEADERS}
    ${EDITOR_SOURCES}
)
target_link_libraries(IncubatorEditorSupport PUBLIC IncubatorAppCommon PRIVATE comdlg32)
target_compile_definitions(IncubatorEditorSupport PRIVATE INCUBATOR_EDITOR_VERSION="${PROJECT_VERSION}")
set_target_properties(IncubatorEditorSupport PROPERTIES FOLDER "app/editor")

add_executable(${TARGET_NAME} main.cpp)
set_target_properties(${TARGET_NAME} PROPERTIES
    FOLDER "app/editor"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)

target_link_libraries(${TARGET_NAME} PRIVATE IncubatorEditorSupport)

# 编辑器品牌资源独立部署，用户资产浏览器仅扫描 assets。
set(EDITOR_RESOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resources")
set(EDITOR_RESOURCE_OUTPUTS)
foreach(RESOURCE_FILE IN ITEMS app_icon.png SOURCE.md)
    set(RESOURCE_OUTPUT "${CMAKE_BINARY_DIR}/editor_resources/${RESOURCE_FILE}")
    add_custom_command(OUTPUT "${RESOURCE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/editor_resources"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${EDITOR_RESOURCE_DIR}/${RESOURCE_FILE}" "${RESOURCE_OUTPUT}"
        DEPENDS "${EDITOR_RESOURCE_DIR}/${RESOURCE_FILE}"
        COMMENT "部署编辑器资源 ${RESOURCE_FILE}"
        VERBATIM)
    list(APPEND EDITOR_RESOURCE_OUTPUTS "${RESOURCE_OUTPUT}")
endforeach()
add_custom_target(editor_resources DEPENDS ${EDITOR_RESOURCE_OUTPUTS})
add_dependencies(${TARGET_NAME} incubator_assets editor_resources)
