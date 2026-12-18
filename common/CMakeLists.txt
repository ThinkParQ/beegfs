file(GLOB_RECURSE SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/source/*.cpp")
add_library(common STATIC ${SOURCE_FILES})

pkg_check_modules(NL3ROUTE REQUIRED libnl-route-3.0)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# NOTE: Some parameters below are intentionally marked PUBLIC - these are inherited to everything
# that depends on common to avoid redefinition there.

target_include_directories(common SYSTEM
  PUBLIC "${PROJECT_SOURCE_DIR}/thirdparty/source/boost"
  PUBLIC "${PROJECT_SOURCE_DIR}/thirdparty/source/nu/include"
)
target_include_directories(common
  PUBLIC "source"
  PRIVATE ${NL3ROUTE_INCLUDE_DIRS}
)
target_link_libraries(common
  PUBLIC Threads::Threads
  PUBLIC ${CMAKE_DL_LIBS}
  PRIVATE ${NL3ROUTE_LIBRARIES}
)

target_compile_options(common
  PRIVATE ${NL3ROUTE_CFLAGS_OTHER}
)
add_config_generator(common)
add_tidy_target(common ${SOURCE_FILES})

target_precompile_headers(common
  PUBLIC "${CMAKE_CURRENT_LIST_DIR}/source/common/pch.h"
)


if(ENABLE_TESTING)
  add_subdirectory(tests)
endif()


add_subdirectory(ib_lib)
