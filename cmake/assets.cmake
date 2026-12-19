# 部署应用内置 Studio 模板、IBL 与默认启动配置；四个技术场景及测试模型由 test/fixtures 单独部署。
set(APP_STUDIO_TEMPLATE_OUTPUTS)
foreach(TEMPLATE_FILE IN ITEMS
    scenes/studio.json
    assets/models/studio/README.md
    assets/models/studio/backdrop.obj
    assets/models/studio/backdrop.mtl
    assets/models/studio/pedestal.obj
    assets/models/studio/pedestal.mtl
    assets/models/studio/scifi_helmet/README.md
    assets/models/studio/scifi_helmet/SciFiHelmet.gltf
    assets/models/studio/scifi_helmet/SciFiHelmet.bin
    assets/models/studio/scifi_helmet/SciFiHelmet_BaseColor.png
    assets/models/studio/scifi_helmet/SciFiHelmet_MetallicRoughness.png
    assets/models/studio/scifi_helmet/SciFiHelmet_Normal.png
    assets/models/studio/scifi_helmet/SciFiHelmet_AmbientOcclusion.png)
    set(TEMPLATE_SOURCE "${ASSETS_DIR}/templates/studio/${TEMPLATE_FILE}")
    set(TEMPLATE_OUTPUT "${INCUBATOR_RUN_DIR}/assets/templates/studio/${TEMPLATE_FILE}")
    get_filename_component(TEMPLATE_OUTPUT_DIRECTORY "${TEMPLATE_OUTPUT}" DIRECTORY)
    add_custom_command(
        OUTPUT "${TEMPLATE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${TEMPLATE_OUTPUT_DIRECTORY}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${TEMPLATE_SOURCE}" "${TEMPLATE_OUTPUT}"
        DEPENDS "${TEMPLATE_SOURCE}"
        COMMENT "部署内置 Studio 模板 ${TEMPLATE_FILE}"
        VERBATIM
    )
    list(APPEND APP_STUDIO_TEMPLATE_OUTPUTS "${TEMPLATE_OUTPUT}")
endforeach()
add_custom_target(incubator_studio_template DEPENDS ${APP_STUDIO_TEMPLATE_OUTPUTS})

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

# 内置单位尺寸 PBR 基础几何体原型，供 Editor 按需幂等复制到当前项目 assets/primitives/。
set(APP_PRIMITIVES_OUTPUTS)
foreach(PRIMITIVE_FILE IN ITEMS cube.glb sphere.glb plane.glb cylinder.glb torus.glb SOURCE.md)
    set(PRIMITIVE_OUTPUT "${INCUBATOR_RUN_DIR}/assets/primitives/${PRIMITIVE_FILE}")
    add_custom_command(OUTPUT "${PRIMITIVE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${INCUBATOR_RUN_DIR}/assets/primitives"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ASSETS_DIR}/primitives/${PRIMITIVE_FILE}" "${PRIMITIVE_OUTPUT}"
        DEPENDS "${ASSETS_DIR}/primitives/${PRIMITIVE_FILE}"
        COMMENT "部署内置基础几何体 ${PRIMITIVE_FILE}"
        VERBATIM)
    list(APPEND APP_PRIMITIVES_OUTPUTS "${PRIMITIVE_OUTPUT}")
endforeach()
add_custom_target(incubator_primitives DEPENDS ${APP_PRIMITIVES_OUTPUTS})

# 应用直接依赖共同资源，单独构建 Editor 不需要构建 Demo。
add_custom_target(incubator_assets)
add_dependencies(incubator_assets incubator_studio_template incubator_ibl incubator_config incubator_shaders runtime_ui_fonts incubator_primitives)
