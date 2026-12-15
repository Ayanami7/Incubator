# 跨测试模块共享的静态输入部署目标。
# 场景目录与资产目录分开部署，避免与正式应用资产混淆。
set(TEST_FIXTURE_ROOT "${CMAKE_BINARY_DIR}/test-fixtures")
set(TEST_FIXTURE_ASSET_DIR "${TEST_FIXTURE_ROOT}/assets")
set(TEST_FIXTURE_SCENE_DIR "${TEST_FIXTURE_ROOT}/scenes")
set(TEST_FIXTURE_SOURCE_TEXTURE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures")

set(TEST_FIXTURE_OUTPUTS)

# 测试界面复用生产字体及许可。
foreach(FONT_FILE IN LISTS INCUBATOR_UI_FONT_FILES)
    set(FONT_OUTPUT "${TEST_FIXTURE_ASSET_DIR}/fonts/${FONT_FILE}")
    add_custom_command(OUTPUT "${FONT_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${TEST_FIXTURE_ASSET_DIR}/fonts"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ASSETS_DIR}/fonts/${FONT_FILE}" "${FONT_OUTPUT}"
        DEPENDS "${ASSETS_DIR}/fonts/${FONT_FILE}"
        COMMENT "部署测试界面字体及许可 ${FONT_FILE}"
        VERBATIM)
    list(APPEND TEST_FIXTURE_OUTPUTS "${FONT_OUTPUT}")
endforeach()

# 场景夹具部署到独立场景目录，与模型/纹理资产目录分离。
foreach(SCENE_FILE IN ITEMS serialization.json invalid-camera.json)
    set(SCENE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/scenes/${SCENE_FILE}")
    set(SCENE_OUTPUT "${TEST_FIXTURE_SCENE_DIR}/${SCENE_FILE}")
    add_custom_command(OUTPUT "${SCENE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${TEST_FIXTURE_SCENE_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SCENE_SOURCE}" "${SCENE_OUTPUT}"
        DEPENDS "${SCENE_SOURCE}"
        COMMENT "部署场景测试夹具 ${SCENE_FILE}"
        VERBATIM)
    list(APPEND TEST_FIXTURE_OUTPUTS "${SCENE_OUTPUT}")
endforeach()

# 模型测试夹具保留内部相对路径。
foreach(MODEL_FILE IN ITEMS
    minimal_gltf/model.gltf
    minimal_gltf/geometry/mesh.bin
    embedded_textures.glb
    minimal_obj/model.obj
    minimal_obj/materials/model.mtl
    normals/folded.bin
    normals/folded.gltf
    normals/folded.obj
    normals/source.obj
    shadows/caster.obj
    shadows/receiver.obj)
    set(MODEL_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/assets/models/${MODEL_FILE}")
    set(MODEL_OUTPUT "${TEST_FIXTURE_ASSET_DIR}/models/${MODEL_FILE}")
    get_filename_component(MODEL_OUTPUT_DIRECTORY "${MODEL_OUTPUT}" DIRECTORY)
    add_custom_command(
        OUTPUT "${MODEL_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${MODEL_OUTPUT_DIRECTORY}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${MODEL_SOURCE}" "${MODEL_OUTPUT}"
        DEPENDS "${MODEL_SOURCE}"
        COMMENT "部署模型测试夹具 ${MODEL_FILE}"
        VERBATIM
    )
    list(APPEND TEST_FIXTURE_OUTPUTS "${MODEL_OUTPUT}")
endforeach()

# 过渡期保留 Avocado 模型副本，供相关加载和渲染测试读取。
foreach(AVOCADO_FILE IN ITEMS Avocado.gltf Avocado.bin Avocado_baseColor.png Avocado_normal.png Avocado_roughnessMetallic.png)
    set(AVOCADO_SOURCE "${ASSETS_DIR}/models/avocado/glTF/${AVOCADO_FILE}")
    set(AVOCADO_OUTPUT "${TEST_FIXTURE_ASSET_DIR}/models/avocado/glTF/${AVOCADO_FILE}")
    add_custom_command(
        OUTPUT "${AVOCADO_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${TEST_FIXTURE_ASSET_DIR}/models/avocado/glTF"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${AVOCADO_SOURCE}" "${AVOCADO_OUTPUT}"
        DEPENDS "${AVOCADO_SOURCE}"
        COMMENT "部署 Avocado 模型资产 ${AVOCADO_FILE}"
        VERBATIM
    )
    list(APPEND TEST_FIXTURE_OUTPUTS "${AVOCADO_OUTPUT}")
endforeach()

# 部署精确纹理样本。
foreach(TEXTURE_FILE IN ITEMS reference_rgba.png direction_rgba.png reference_rgb.jpg)
    set(TEXTURE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/${TEXTURE_FILE}")
    set(TEXTURE_OUTPUT "${TEST_FIXTURE_ASSET_DIR}/textures/${TEXTURE_FILE}")
    add_custom_command(
        OUTPUT "${TEXTURE_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${TEST_FIXTURE_ASSET_DIR}/textures"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${TEXTURE_SOURCE}" "${TEXTURE_OUTPUT}"
        DEPENDS "${TEXTURE_SOURCE}"
        COMMENT "部署纹理测试夹具 ${TEXTURE_FILE}"
        VERBATIM
    )
    list(APPEND TEST_FIXTURE_OUTPUTS "${TEXTURE_OUTPUT}")
endforeach()

add_custom_target(test_fixtures DEPENDS ${TEST_FIXTURE_OUTPUTS})

# 复用生产 SPIR-V 1.6 Shader 到测试资产根。
set(TEST_SHADER_OUTPUTS)
foreach(SHADER_FILE IN LISTS INCUBATOR_SHADER_SPIRV_FILES)
    set(SHADER_SOURCE "${INCUBATOR_RUN_DIR}/assets/shaders/${SHADER_FILE}")
    set(SHADER_OUTPUT "${TEST_FIXTURE_ASSET_DIR}/shaders/${SHADER_FILE}")
    add_custom_command(
        OUTPUT "${SHADER_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${TEST_FIXTURE_ASSET_DIR}/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SHADER_SOURCE}" "${SHADER_OUTPUT}"
        DEPENDS "${SHADER_SOURCE}"
        COMMENT "部署生产 Shader 夹具 ${SHADER_FILE}"
        VERBATIM
    )
    list(APPEND TEST_SHADER_OUTPUTS "${SHADER_OUTPUT}")
endforeach()

add_custom_target(test_shaders DEPENDS ${TEST_SHADER_OUTPUTS})
add_dependencies(test_shaders incubator_shaders)

set(TEST_FIXTURE_ASSET_DIR "${TEST_FIXTURE_ASSET_DIR}" PARENT_SCOPE)
set(TEST_FIXTURE_SCENE_DIR "${TEST_FIXTURE_SCENE_DIR}" PARENT_SCOPE)
set(TEST_FIXTURE_SOURCE_TEXTURE_DIR "${TEST_FIXTURE_SOURCE_TEXTURE_DIR}" PARENT_SCOPE)
