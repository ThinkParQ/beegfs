file(GLOB SOURCE_FILES "${CMAKE_CURRENT_LIST_DIR}/*.cpp")

add_executable(test-fsck ${SOURCE_FILES})
target_link_libraries(test-fsck
  PRIVATE fsck
  PRIVATE gtest_main
)

# required for a test
file(
  COPY "../../client_module/build/dist/etc/beegfs-client.conf"
  DESTINATION "dist/etc/"
)

include(GoogleTest)
gtest_discover_tests(test-fsck)
