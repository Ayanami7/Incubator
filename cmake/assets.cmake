# 部署应用使用的模型、场景和默认启动配置；精确测试样本由 test/runtime 单独部署。
set(APP_MODEL_OUTPUTS)
foreach(MODEL_FILE IN ITEMS
    README.md
    utah_teapot/utah_teapot.obj
    ground/ground.obj
    ground/ground.mtl
    avocado/glTF/Avocado.gltf
    avocado/glTF/Avocado.bin
    avocado/glTF/Avocado_baseColor.png
    avocado/glTF/Avocado_roughnessMetallic.png
    avocado/glTF/Avocado_normal.png)
    set(MODEL_SOURCE "${ASSETS_DIR}/models/${MODEL_FILE}")
    set(MODEL_OUTPUT "${INCUBATOR_RUN_DIR}/assets/models/${MODEL_FILE}")
    get_filename_component(MODEL_OUTPUT_DIRECTORY "${MODEL_OUTPUT}" DIRECTORY)
    add_custom_command(
        OUTPUT "${MODEL_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${MODEL_OUTPUT_DIRECTORY}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${MODEL_SOURCE}" "${MODEL_OUTPUT}"
        DEPENDS "${MODEL_SOURCE}"
        COMMENT "部署示例模型 ${MODEL_FILE}"
        VERBATIM
    )
    list(APPEND APP_MODEL_OUTPUTS "${MODEL_OUTPUT}")
endforeach()
add_custom_target(incubator_models DEPENDS ${APP_MODEL_OUTPUTS})

set(APP_SCENE_OUTPUTS)
foreach(SCENE_FILE IN ITEMS mixed.json shadows.json pbr-showcase.json lighting-showcase.json)
    set(SCENE_OUTPUT "${INCUBATOR_RUN_DIR}/assets/scenes/${SCENE_FILE}")
    add_custom_command(OUTPUT "${SCENE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${INCUBATOR_RUN_DIR}/assets/scenes"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ASSETS_DIR}/scenes/${SCENE_FILE}" "${SCENE_OUTPUT}"
        DEPENDS "${ASSETS_DIR}/scenes/${SCENE_FILE}"
        COMMENT "部署示例场景 ${SCENE_FILE}"
        VERBATIM)
    list(APPEND APP_SCENE_OUTPUTS "${SCENE_OUTPUT}")
endforeach()
add_custom_target(incubator_scenes DEPENDS ${APP_SCENE_OUTPUTS})

set(APP_IBL_OUTPUTS)
foreach(IBL_FILE IN ITEMS studio_irradiance.ktx studio_prefiltered.ktx studio_brdf_lut.ktx SOURCE.md)
    set(IBL_OUTPUT "${INCUBATOR_RUN_DIR}/assets/ibl/${IBL_FILE}")
    add_custom_command(OUTPUT "${IBL_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${INCUBATOR_RUN_DIR}/assets/ibl"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ASSETS_DIR}/ibl/${IBL_FILE}" "${IBL_OUTPUT}"
        DEPENDS "${ASSETS_DIR}/ibl/${IBL_FILE}"
        COMMENT "部署固定棚拍 IBL 资源 ${IBL_FILE}"
        VERBATIM)
    list(APPEND APP_IBL_OUTPUTS "${IBL_OUTPUT}")
endforeach()
add_custom_target(incubator_ibl DEPENDS ${APP_IBL_OUTPUTS})

set(APP_CONFIG_OUTPUT "${INCUBATOR_RUN_DIR}/incubator.json")
add_custom_command(OUTPUT "${APP_CONFIG_OUTPUT}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${INCUBATOR_ROOT_DIR}/incubator.json" "${APP_CONFIG_OUTPUT}"
    DEPENDS "${INCUBATOR_ROOT_DIR}/incubator.json"
    COMMENT "部署默认启动配置"
    VERBATIM)
add_custom_target(incubator_config DEPENDS "${APP_CONFIG_OUTPUT}")

# 运行界面使用仓库内字体，许可随字体一并部署。
set(UI_FONT_OUTPUTS)
set(INCUBATOR_UI_FONT_FILES NotoSansSC-Regular.otf OFL.txt lucide.ttf lucide-LICENSE.txt)
foreach(FONT_FILE IN LISTS INCUBATOR_UI_FONT_FILES)
    set(FONT_OUTPUT "${INCUBATOR_RUN_DIR}/assets/fonts/${FONT_FILE}")
    add_custom_command(OUTPUT "${FONT_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${INCUBATOR_RUN_DIR}/assets/fonts"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ASSETS_DIR}/fonts/${FONT_FILE}" "${FONT_OUTPUT}"
        DEPENDS "${ASSETS_DIR}/fonts/${FONT_FILE}"
        COMMENT "部署界面字体及许可 ${FONT_FILE}"
        VERBATIM)
    list(APPEND UI_FONT_OUTPUTS "${FONT_OUTPUT}")
endforeach()
add_custom_target(runtime_ui_fonts DEPENDS ${UI_FONT_OUTPUTS})

# 应用直接依赖共同资源，单独构建 Editor 不需要构建 Demo。
add_custom_target(incubator_assets)
add_dependencies(incubator_assets incubator_models incubator_scenes incubator_ibl incubator_config incubator_shaders runtime_ui_fonts)
