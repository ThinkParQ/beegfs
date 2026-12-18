file(GLOB_RECURSE SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/*.cpp")
add_library(beegfs_ib SHARED ${SOURCE_FILES})

pkg_check_modules(RDMACM REQUIRED librdmacm)
pkg_check_modules(IBVERBS REQUIRED libibverbs)

add_dependencies(beegfs_ib generate-config-common)
target_include_directories(beegfs_ib SYSTEM
  PRIVATE "${PROJECT_SOURCE_DIR}/thirdparty/source/boost"
  PRIVATE "${PROJECT_SOURCE_DIR}/thirdparty/source/nu/include"
)
target_include_directories(beegfs_ib
  PRIVATE "."
  PRIVATE "${PROJECT_SOURCE_DIR}/base/include"
  PRIVATE "${PROJECT_SOURCE_DIR}/common/source"
  PRIVATE "${CMAKE_BINARY_DIR}/common/include"
  PRIVATE ${RDMACM_INCLUDE_DIRS}
  PRIVATE ${IBVERBS_INCLUDE_DIRS}
)
target_link_libraries(beegfs_ib
  PRIVATE ${RDMACM_LIBRARIES}
  PRIVATE ${IBVERBS_LIBRARIES}
)
target_compile_options(beegfs_ib
  PRIVATE ${RDMACM_CFLAGS_OTHER}
  PRIVATE ${IBVERBS_CFLAGS_OTHER}
)
# beegfs_ib uses common's headers directly (without linking the static library), so inherit
# common's interface compile definitions to pick up COMMON_CONFIG_HEADER.
target_compile_definitions(beegfs_ib
  PRIVATE $<TARGET_PROPERTY:common,INTERFACE_COMPILE_DEFINITIONS>
)

install(
  TARGETS beegfs_ib
  DESTINATION "opt/beegfs/lib"
  COMPONENT ib_lib
)
