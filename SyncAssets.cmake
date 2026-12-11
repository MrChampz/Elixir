cmake_minimum_required(VERSION 3.30)

# The manifest records only files staged by this script. Keep unrelated output files.
foreach(variable IN ITEMS ASSETS_SOURCE_DIR ASSETS_OUTPUT_DIR ASSETS_MANIFEST)
    if(NOT DEFINED ${variable} OR "${${variable}}" STREQUAL "")
        message(FATAL_ERROR "${variable} must be set")
    endif()
endforeach()

if(NOT IS_DIRECTORY "${ASSETS_SOURCE_DIR}")
    message(FATAL_ERROR "Asset source directory does not exist: ${ASSETS_SOURCE_DIR}")
endif()

file(REAL_PATH "${ASSETS_SOURCE_DIR}" source_path)
file(REAL_PATH "${ASSETS_OUTPUT_DIR}" output_path)
if(source_path STREQUAL output_path)
    message(FATAL_ERROR "Asset source and output directories must differ")
endif()

file(GLOB_RECURSE assets LIST_DIRECTORIES false
    RELATIVE "${ASSETS_SOURCE_DIR}" "${ASSETS_SOURCE_DIR}/*")

if(EXISTS "${ASSETS_MANIFEST}")
    file(STRINGS "${ASSETS_MANIFEST}" previous_assets)
    foreach(asset IN LISTS previous_assets)
        # Do not let a stale or modified manifest remove files outside the output tree.
        if(IS_ABSOLUTE "${asset}" OR asset MATCHES "(^|/)\\.\\.(/|$)")
            message(FATAL_ERROR "Invalid asset manifest entry: ${asset}")
        endif()
        if(NOT asset IN_LIST assets)
            file(REMOVE "${ASSETS_OUTPUT_DIR}/${asset}")
        endif()
    endforeach()
endif()

foreach(asset IN LISTS assets)
    get_filename_component(parent "${ASSETS_OUTPUT_DIR}/${asset}" DIRECTORY)
    file(MAKE_DIRECTORY "${parent}")
    file(COPY_FILE "${ASSETS_SOURCE_DIR}/${asset}" "${ASSETS_OUTPUT_DIR}/${asset}"
        ONLY_IF_DIFFERENT)
endforeach()

get_filename_component(manifest_parent "${ASSETS_MANIFEST}" DIRECTORY)
file(MAKE_DIRECTORY "${manifest_parent}")
string(JOIN "\n" manifest_content ${assets})
file(WRITE "${ASSETS_MANIFEST}" "${manifest_content}")
