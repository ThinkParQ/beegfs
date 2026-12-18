file(GLOB SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/*.cpp")

add_executable(test-meta ${SOURCE_FILES})
target_link_libraries(test-meta
  PRIVATE meta
  PRIVATE gtest_main
)

# required for a test
file(
  COPY "../build/dist/etc/beegfs-meta.conf"
  DESTINATION "dist/etc/"
)

include(GoogleTest)
gtest_discover_tests(test-meta)
