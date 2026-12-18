install(
  PROGRAMS "scripts/lib/beegfs-ondemand-stoplocal" "scripts/lib/beeond-lib"
  DESTINATION "opt/beegfs/lib"
  COMPONENT beeond
)
install(
  PROGRAMS "source/beeond" "source/beeond-cp"
  DESTINATION "opt/beegfs/sbin"
  COMPONENT beeond
)
