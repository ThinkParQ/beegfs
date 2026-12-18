add_executable(beegfs-event-listener
  "source/beegfs-event-listener.cpp"
  "source/beegfs-file-event-log.cpp"
  "source/seqpacket-reader-new-protocol.cpp"
  "include/beegfs/beegfs_file_event_log.hpp"
  "include/beegfs/seqpacket-reader-new-protocol.hpp"
)
target_include_directories(beegfs-event-listener PRIVATE
  "include"
)


install(
  TARGETS beegfs-event-listener
  DESTINATION "opt/beegfs/sbin"
  COMPONENT utils
)
