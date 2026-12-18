file(GLOB_RECURSE SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/source/*.cpp")
list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/Main\\.cpp$")
add_library(fsck STATIC ${SOURCE_FILES})

target_include_directories(fsck PUBLIC "source")
target_link_libraries(fsck
  PUBLIC common
)
add_config_generator(fsck "source")
add_tidy_target(fsck ${SOURCE_FILES})
  
add_executable(beegfs-fsck "source/program/Main.cpp")
target_link_libraries(beegfs-fsck PRIVATE fsck)


if(ENABLE_TESTING)
  add_subdirectory(tests)
endif()

install(
  TARGETS beegfs-fsck
  DESTINATION "opt/beegfs/sbin"
  COMPONENT utils
)
