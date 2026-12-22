# 在隔离运行目录中顺序执行 editor_scene_restart 双进程持久化与层级恢复验证，并在结束前清理临时副本。
if(NOT DEFINED EXE OR NOT DEFINED BUILD_DIR OR NOT DEFINED FIXTURE_ASSET_DIR)
    message(FATAL_ERROR "EXE, BUILD_DIR and FIXTURE_ASSET_DIR must be defined")
endif()

set(WORKDIR "${BUILD_DIR}/review/scene-restart-ctest")
file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}/scenes")
file(COPY "${FIXTURE_ASSET_DIR}" DESTINATION "${WORKDIR}")

function(_run_restart_step mode scene_file)
    execute_process(
        COMMAND "${EXE}" "${mode}" "${scene_file}"
        WORKING_DIRECTORY "${WORKDIR}"
        RESULT_VARIABLE step_exit
    )
    if(NOT step_exit EQUAL 0)
        file(REMOVE_RECURSE "${WORKDIR}")
        message(FATAL_ERROR "editor_scene_restart failed in mode '${mode}' with exit code ${step_exit}")
    endif()
endfunction()

_run_restart_step("write" "restart-scene.json")
_run_restart_step("read" "restart-scene.json")
_run_restart_step("write-hierarchy" "restart-hierarchy.json")
_run_restart_step("read-hierarchy" "restart-hierarchy.json")
_run_restart_step("write-play" "scenes/play.json")
_run_restart_step("read-play" "scenes/play.json")

file(REMOVE_RECURSE "${WORKDIR}")
