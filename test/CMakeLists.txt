# Runtime、正式 Editor、应用共用组件与示例分别组织测试。
# 集成测试从应用运行目录读取部署副本，测试输出保留在各自的工作目录。
add_compile_definitions(TEST_APP_DIR="${INCUBATOR_RUN_DIR}")
# 为自动化测试提供空的 Vulkan 隐式图层搜索目录。
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/empty-implicit-layers")
add_subdirectory(fixtures)
add_subdirectory(runtime)
add_subdirectory(app/common)
add_subdirectory(app/editor)
add_subdirectory(examples/demo)
