file(GLOB_RECURSE SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/source/*.cpp")
list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/Main\\.cpp$")
add_library(meta STATIC ${SOURCE_FILES})

pkg_check_modules(BLKID REQUIRED blkid)

target_include_directories(meta
  PUBLIC "source"
  PRIVATE ${BLKID_INCLUDE_DIRS}
)
target_link_libraries(meta
  PUBLIC common
  PRIVATE ${BLKID_LIBRARIES}
)
target_compile_options(meta
  PRIVATE ${BLKID_CFLAGS_OTHER}
)
add_config_generator(meta)
add_tidy_target(meta ${SOURCE_FILES})

add_executable(beegfs-meta "source/program/Main.cpp")
target_link_libraries(beegfs-meta  PRIVATE meta)


if (ENABLE_TESTING)
  add_subdirectory(tests)
endif()


install(
  TARGETS beegfs-meta
  DESTINATION "opt/beegfs/sbin"
  COMPONENT meta
)
install(
  PROGRAMS "build/dist/sbin/beegfs-setup-meta"
  DESTINATION "opt/beegfs/sbin"
  COMPONENT meta
)
if(SYSTEMD_UNIT_DIR)
  install(
    FILES
      "build/dist/usr/lib/systemd/system/beegfs-meta.service"
      "build/dist/usr/lib/systemd/system/beegfs-meta@.service"
    DESTINATION "${SYSTEMD_UNIT_DIR}"
    COMPONENT meta
  )
endif()
install(
  FILES "build/dist/etc/beegfs-meta.conf"
  DESTINATION "etc/beegfs"
  COMPONENT meta
)
install(
  FILES "build/dist/etc/default/beegfs-meta"
  DESTINATION "etc/default"
  COMPONENT meta
)
