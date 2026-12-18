file(GLOB SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/*.cpp")

add_executable(test-storage ${SOURCE_FILES})
target_link_libraries(test-storage
  PRIVATE storage
  PRIVATE gtest_main
)

# required for a test
file(
  COPY "../build/dist/etc/beegfs-storage.conf"
  DESTINATION "dist/etc/"
)

include(GoogleTest)
gtest_discover_tests(test-storage)
