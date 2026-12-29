find_package(Git REQUIRED)
set(tgcalls_source "${third_party_loc}/tgcalls/tgcalls/desktop_capturer/DesktopCaptureSourceHelper.cpp")
set(tgcalls_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tgcalls.patch")
set(tgcalls_gen "${CMAKE_CURRENT_BINARY_DIR}/tgcalls")
configure_file("${tgcalls_source}" "${tgcalls_gen}/work/DesktopCaptureSourceHelper.cpp" COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${tgcalls_patch}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env --unset=GIT_DIR --unset=GIT_WORK_TREE
        "GIT_CEILING_DIRECTORIES=${tgcalls_gen}"
        "${GIT_EXECUTABLE}" apply --no-index --ignore-space-change -p3 "${tgcalls_patch}"
    WORKING_DIRECTORY "${tgcalls_gen}/work"
    COMMAND_ERROR_IS_FATAL ANY)
configure_file("${tgcalls_gen}/work/DesktopCaptureSourceHelper.cpp" "${tgcalls_gen}/DesktopCaptureSourceHelper.cpp" COPYONLY)
set_source_files_properties("${tgcalls_source}" PROPERTIES HEADER_FILE_ONLY ON)
target_sources(lib_tgcalls PRIVATE "${tgcalls_gen}/DesktopCaptureSourceHelper.cpp")
