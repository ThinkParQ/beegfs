file(GLOB SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/*.cpp")

add_executable(test-common ${SOURCE_FILES})
target_link_libraries(test-common
  PRIVATE common
  PRIVATE gtest_main
)

include(GoogleTest)
gtest_discover_tests(test-common)
