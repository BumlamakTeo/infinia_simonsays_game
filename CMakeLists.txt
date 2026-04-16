#--------------------------------------------------------------------
# ***** Description   : CMakeLists.txt
# ***** Created on    : 9/10/2023
# ***** Copyright (c) : 2023 INFINIA
# ***** Notes         :
#--------------------------------------------------------------------
cmake_minimum_required(VERSION 3.22)

set(IDF_TARGET esp32s3)
set(INFINIA_SDK_FLAVOR "wifi")

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../infinia_sdk"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(GenericFlexy)

set(VERSION_MAJOR 0)
set(VERSION_MINOR 0)
set(VERSION_PATCH 1)

set(FW_TITLE "${PROJECT_NAME}")
set(FW_VERSION "${VERSION_MAJOR}_${VERSION_MINOR}_${VERSION_PATCH}")

idf_build_set_property(COMPILE_DEFINITIONS "FW_TITLE=\"${FW_TITLE}\"" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "FW_VERSION=\"${FW_VERSION}\"" APPEND)

set(VERSIONED_BIN "${PROJECT_NAME}-${VERSION_MAJOR}_${VERSION_MINOR}_${VERSION_PATCH}.bin")

set(DEFAULT_BIN "${CMAKE_BINARY_DIR}/${PROJECT_NAME}.bin")

if(TARGET gen_project_binary)
  add_custom_target(versioned_bin ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DEFAULT_BIN}"
            "${CMAKE_BINARY_DIR}/${VERSIONED_BIN}"
    DEPENDS gen_project_binary
    COMMENT "Creating versioned binary: ${VERSIONED_BIN}"
  )
else()
  add_custom_target(versioned_bin ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DEFAULT_BIN}"
            "${CMAKE_BINARY_DIR}/${VERSIONED_BIN}"
    DEPENDS ${PROJECT_NAME}.elf
    COMMENT "Creating versioned binary: ${VERSIONED_BIN}"
  )
endif()

# ---------------------------------------------------------------------
# Update 'tasks.json' file
# ---------------------------------------------------------------------
configure_file("${CMAKE_CURRENT_LIST_DIR}/config/tasks.json.in" "${CMAKE_CURRENT_LIST_DIR}/.vscode/tasks.json" @ONLY)