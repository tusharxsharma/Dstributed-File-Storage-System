if(NOT DEFINED DFSCTL OR NOT EXISTS "${DFSCTL}")
    message(FATAL_ERROR "dfsctl executable is missing: ${DFSCTL}")
endif()
if(NOT DEFINED WORK_DIR)
    message(FATAL_ERROR "WORK_DIR was not provided")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(DATA_ROOT "${WORK_DIR}/data")
set(SOURCE_FILE "${WORK_DIR}/source.bin")
set(DOWNLOAD_FILE "${WORK_DIR}/downloaded.bin")
file(WRITE "${SOURCE_FILE}" "CMake-driven CLI lifecycle test\nwith multiple lines\n")

execute_process(
    COMMAND "${DFSCTL}" "${DATA_ROOT}" upload "${SOURCE_FILE}" "cli-smoke"
    RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR
)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "dfsctl upload failed (${RESULT}): ${ERROR}")
endif()

execute_process(
    COMMAND "${DFSCTL}" "${DATA_ROOT}" list
    RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR
)
if(NOT RESULT EQUAL 0 OR NOT OUTPUT MATCHES "cli-smoke")
    message(FATAL_ERROR "dfsctl list did not report the upload: ${ERROR}${OUTPUT}")
endif()

execute_process(
    COMMAND "${DFSCTL}" "${DATA_ROOT}" inspect "cli-smoke"
    RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR
)
if(NOT RESULT EQUAL 0 OR NOT OUTPUT MATCHES "sha256:" OR NOT OUTPUT MATCHES "chunks:")
    message(FATAL_ERROR "dfsctl inspect failed (${RESULT}): ${ERROR}${OUTPUT}")
endif()

execute_process(
    COMMAND "${DFSCTL}" "${DATA_ROOT}" download "cli-smoke" "${DOWNLOAD_FILE}"
    RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR
)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "dfsctl download failed (${RESULT}): ${ERROR}")
endif()
file(SHA256 "${SOURCE_FILE}" SOURCE_HASH)
file(SHA256 "${DOWNLOAD_FILE}" DOWNLOAD_HASH)
if(NOT SOURCE_HASH STREQUAL DOWNLOAD_HASH)
    message(FATAL_ERROR "downloaded file checksum differs from uploaded source")
endif()

execute_process(
    COMMAND "${DFSCTL}" "${DATA_ROOT}" delete "cli-smoke"
    RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR
)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "dfsctl delete failed (${RESULT}): ${ERROR}")
endif()
execute_process(
    COMMAND "${DFSCTL}" "${DATA_ROOT}" list
    RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE ERROR
)
if(NOT RESULT EQUAL 0 OR NOT OUTPUT STREQUAL "no files\n")
    message(FATAL_ERROR "dfsctl delete did not clear the catalog: ${ERROR}${OUTPUT}")
endif()
