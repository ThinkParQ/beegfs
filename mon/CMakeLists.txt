file(GLOB_RECURSE SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/source/*.cpp")
list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/Main\\.cpp$")
add_library(mon STATIC ${SOURCE_FILES})

pkg_check_modules(CURL REQUIRED libcurl)

target_include_directories(mon 
  PUBLIC "source"
  PRIVATE "../thirdparty/source/datastax"
  PRIVATE ${CURL_INCLUDE_DIRS}
)
target_link_libraries(mon
  PUBLIC common
  PRIVATE ${CURL_LIBRARIES}
)
target_compile_options(mon
  PRIVATE ${CURL_CFLAGS_OTHER}
)
add_config_generator(mon)
add_tidy_target(mon ${SOURCE_FILES})

add_executable(beegfs-mon "source/app/Main.cpp")
target_link_libraries(beegfs-mon PRIVATE mon)


install(
  TARGETS beegfs-mon
  DESTINATION "opt/beegfs/sbin"
  COMPONENT mon
)
if(SYSTEMD_UNIT_DIR)
  install(
    FILES
      "build/dist/usr/lib/systemd/system/beegfs-mon.service"
      "build/dist/usr/lib/systemd/system/beegfs-mon@.service"
    DESTINATION "${SYSTEMD_UNIT_DIR}"
    COMPONENT mon
  )
endif()
install(
  FILES "build/dist/etc/beegfs-mon.conf"
  DESTINATION "etc/beegfs"
  COMPONENT mon
)
install(
  FILES "build/dist/etc/beegfs-mon.auth"
  DESTINATION "etc/beegfs"
  PERMISSIONS OWNER_READ OWNER_WRITE
  COMPONENT mon
)

install(
  FILES "build/dist/etc/default/beegfs-mon"
  DESTINATION "etc/default"
  COMPONENT mon
)

install(
  DIRECTORY "scripts/grafana"
  DESTINATION "opt/beegfs/scripts"
  COMPONENT mon_grafana
)
