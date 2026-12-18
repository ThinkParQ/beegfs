file(GLOB_RECURSE SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/source/*.cpp")
list(FILTER SOURCE_FILES EXCLUDE REGEX ".*/Main\\.cpp$")
add_library(storage STATIC ${SOURCE_FILES})

pkg_check_modules(BLKID REQUIRED blkid)

# Check if used stdlibc++ already supports std::filesystem.
# If not we have to link explicitly against it (needed for GCC-8)
# This check can be removed as soon as we can assume GCC-9.1
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-std=c++17")
check_cxx_source_compiles("
  #include <filesystem>
  int main() { return std::filesystem::exists(\"/\") ? 0 : 1; }
" STD_FS_NO_EXTRA_LIB)
unset(CMAKE_REQUIRED_FLAGS)

target_include_directories(storage
  PUBLIC "source"
  PRIVATE ${BLKID_INCLUDE_DIRS}
)
target_link_libraries(storage
  PUBLIC common
  PRIVATE ${BLKID_LIBRARIES}
)

# link explicitly against std::filesystem lib if required.
if(NOT STD_FS_NO_EXTRA_LIB)
  target_link_libraries(storage PUBLIC stdc++fs)
endif()

target_compile_options(storage
  PRIVATE ${BLKID_CFLAGS_OTHER}
)
add_config_generator(storage)
add_tidy_target(storage ${SOURCE_FILES})

add_executable(beegfs-storage "source/program/Main.cpp")
target_link_libraries(beegfs-storage PRIVATE storage)


if(ENABLE_TESTING)
  add_subdirectory(tests)
endif()


install(
  TARGETS beegfs-storage
  DESTINATION "opt/beegfs/sbin"
  COMPONENT storage
)
install(
  PROGRAMS "build/dist/sbin/beegfs-setup-storage"
  DESTINATION "opt/beegfs/sbin"
  COMPONENT storage
)
if(SYSTEMD_UNIT_DIR)
  install(
    FILES
      "build/dist/usr/lib/systemd/system/beegfs-storage.service"
      "build/dist/usr/lib/systemd/system/beegfs-storage@.service"
    DESTINATION "${SYSTEMD_UNIT_DIR}"
    COMPONENT storage
  )
endif()
install(
  FILES "build/dist/etc/beegfs-storage.conf"
  DESTINATION "etc/beegfs"
  COMPONENT storage
)
install(
  FILES "build/dist/etc/default/beegfs-storage"
  DESTINATION "etc/default"
  COMPONENT storage
)
