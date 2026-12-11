# Stage assets only for applications that request them. The sync runs even when the
# executable is up to date so added, changed, and removed assets are reflected immediately.
function(copy_assets_for_target target)
    add_custom_target("${target}_copy_assets"
        COMMAND "${CMAKE_COMMAND}"
            "-DASSETS_SOURCE_DIR=${CMAKE_SOURCE_DIR}/Assets"
            "-DASSETS_OUTPUT_DIR=$<TARGET_FILE_DIR:${target}>/Assets"
            "-DASSETS_MANIFEST=${CMAKE_CURRENT_BINARY_DIR}/${target}_assets_$<CONFIG>.txt"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/SyncAssets.cmake"
        COMMENT "Synchronizing assets for ${target}"
        VERBATIM
    )
    # TARGET_FILE_DIR does not add a target dependency (CMP0112), avoiding a cycle.
    add_dependencies(${target} "${target}_copy_assets")
endfunction()
