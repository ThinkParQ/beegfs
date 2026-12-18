add_library(config-generator
  "source/ConfigCodegen.cpp"
)
target_include_directories(config-generator
  PRIVATE "include"
  PRIVATE "${PROJECT_SOURCE_DIR}/base/include"
)

# ConfigCodegen.cpp uses std::filesystem, which needs an explicit library on gcc < 9. PUBLIC so it
# propagates to the config-generator-* executables that link config-gen.
if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.0)
  target_link_libraries(config-generator PUBLIC stdc++fs)
endif()

# Convenience target to generate all config
add_custom_target(generate-config)

# Configure, build and run the config code generator for the given target. Automatically adds the
# generated file and the required include directories to the targets dependencies. The function
# defines macros ${target}_CONFIG_(HEADER|DEF)_FILE (all uppercase) that contains the paths to the
# generated config and must be included by the target. The macro is per target since some targets
# use multiple includes (e.g. meta uses meta and common).
function(add_config_generator target)
  # Construct the generated config file paths
  set(include_dir "${CMAKE_CURRENT_BINARY_DIR}/include")
  set(relative_header "generated/${target}_config_fields.h")
  set(relative_def "generated/${target}_config_fields.inc")
  set(output_header "${include_dir}/${relative_header}")
  set(output_def "${include_dir}/${relative_def}")

  # Build the config generator
  add_executable(config-generator-${target} codegen/GenerateConfigFields.cpp)
  target_compile_definitions(config-generator-${target}
    PRIVATE OUTPUT_HEADER_FILE="${output_header}"
    PRIVATE OUTPUT_DEF_FILE="${output_def}"
  )
  target_include_directories(config-generator-${target}
    PRIVATE "${PROJECT_SOURCE_DIR}/codegen/include"
    PRIVATE "${PROJECT_SOURCE_DIR}/base/include"
  )
  # Add extra include directories from extra function argument if given
  if(ARGV1)
    target_include_directories(config-generator-${target} PRIVATE ${ARGV1})
  endif()

  target_link_libraries(config-generator-${target} PRIVATE config-generator)

  # Run the config generator to produce the config code. Note that we set the OUTPUT (and DEPENDS
  # on the target below) to a dummy stamp file that is touched every time and declare the actual
  # outputs as BYPRODUCTS. That is to avoid unnecessary reruns in the case that the generator binary
  # has a newer mtime than the generated files but there is no actual change (e.g. when it gets
  # rebuilt in case of a rebase). The generated files are not touched if they don't change, so this
  # would lead to a rerun on every build.
  set(stamp_file "${CMAKE_CURRENT_BINARY_DIR}/${target}_config.stamp")
  add_custom_command(
    OUTPUT "${stamp_file}"
    BYPRODUCTS "${output_header}" "${output_def}"
    COMMAND config-generator-${target}
    COMMAND ${CMAKE_COMMAND} -E touch "${stamp_file}"
    DEPENDS config-generator-${target}
    COMMENT "Generating ${target} config fields (${relative_header}, ${relative_def})"
  )

  add_custom_target(generate-config-${target}
    DEPENDS "${stamp_file}"
  )

  # Add required settings to the target
  add_dependencies(${target} generate-config-${target})
  target_include_directories(${target}
    PUBLIC "${include_dir}"
    PUBLIC "${PROJECT_SOURCE_DIR}/base/include"
  )

  # Define the strings with the generated config file paths and pass to the compiler. The paths are
  # relative to the include directory added above so that no absolute build tree paths end up in
  # the compiler command lines (which would make caches like ccache unshareable across build
  # directories and machines).
  string(TOUPPER "${target}" target_upper)
  set(include_header_macro "${target_upper}_CONFIG_HEADER_FILE")
  set(include_def_macro "${target_upper}_CONFIG_DEF_FILE")
  target_compile_definitions(${target}
    PUBLIC ${include_header_macro}="${relative_header}"
    PUBLIC ${include_def_macro}="${relative_def}"
  )

  # Add to convenience target
  add_dependencies(generate-config generate-config-${target})
endfunction()
