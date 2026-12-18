# if version is not set, derive from current git.
# debian epoch for unversioned builds (usually dev builds) is 19 because it was 18 previously.
# versioned builds (usually from tags) are set to epoch 20, allowing upgrades from all previous versions.
ifndef BEEGFS_VERSION
  BEEGFS_VERSION := $(shell git describe --tags --match '*.*' --abbrev=10)
  BEEGFS_EPOCH := 19
else
  BEEGFS_EPOCH := 20
endif

# underscores are not allowed in version strings, because they are not valid semver
ifneq (,$(findstring _,$(BEEGFS_VERSION)))
  $(error Underscores not allowed in versions. BEEGFS_VERSION is $(BEEGFS_VERSION))
endif

# dashes in semver for pre-releases should be converted to tildes for package managers in the
# distributions we support
BEEGFS_VERSION_RPM := $(subst -,~,$(BEEGFS_VERSION))
BEEGFS_VERSION_DEB := $(BEEGFS_EPOCH):$(subst -,~,$(BEEGFS_VERSION))
export BEEGFS_VERSION

ifneq ($(NVFS_INCLUDE_PATH),)
BEEGFS_NVFS=1
endif
export BEEGFS_NVFS

all: default
	@

.PHONY: configure
configure:
	@echo "Configuring quick default build with CMake in ./build. For custom build options use CMake directly."
	cmake -B ./build

# Quick default build shortcut. This passes MAKEFLAGS to the invoked make commans, so concurrency
# can be set like normally using -jX.
.PHONY: default
default: configure
	+cmake --build ./build

# Quick test shortcut. This passes MAKEFLAGS to the invoked make commands, so concurrency can be set
# like normally using -jX.
.PHONY: test
test: default
	+cmake --build ./build -t test

.PHONY: client
client:
	$(MAKE) -C client_module/build

# use DEBUILD_OPTS to pass more options to debuild, eg
#   DEBUILD_OPTS='-j32 --prepend-path=/usr/lib/ccache'
# for greater concurrency during build and ccache support
.PHONY: package-deb
package-deb:
	[ '$(PACKAGE_DIR)' ] || { echo need a PACKAGE_DIR >&2; false; }
	! [ -d '$(PACKAGE_DIR)' ] || { echo choose a new directory for PACKAGE_DIR, please >&2; false; }
	mkdir -p '$(PACKAGE_DIR)/src'
	# Export the sources known to git instead of copying the working directory. This keeps build
	# directories (wherever they live) and other untracked files out of the source package.
	# `git stash create` captures uncommitted changes to tracked files without touching the working
	# tree; it prints nothing on a clean tree, hence the fallback to HEAD.
	commit=$$(git stash create); \
		git archive $${commit:-HEAD} | tar -x -C '$(PACKAGE_DIR)/src'
	cd '$(PACKAGE_DIR)' && \
		dpkg-source -z1 -b src && \
		rm -rf src build && \
		dpkg-source -x *.dsc build && \
		( \
			cd build; \
			sed -i -e 's/beegfs (.*)/beegfs ($(BEEGFS_VERSION_DEB))/' debian/changelog; \
			sed -i -e 's/@DATE/$(shell date -R)/' debian/changelog; \
			debuild -eBEEGFS_\* $(DEBUILD_OPTS) -us -uc -b 2>&1 | grep -Ev "dir-or-file-in-opt" \
		) && \
		rm -rf build *.dsc *.tar.gz \
		# Replace tilde in package filename with hypens.
		# Github release action and api substitutes tilde (~) with dot (.) in file names when uploaded to Github packages.
		find -type f -name "*~*.deb" -exec bash -c 'mv "$$1" "$${1//\~/-}"' _ {} \;

# use RPMBUILD_OPTS to pass more options to rpmuild, eg
#   RPMBUILD_OPTS='-D "MAKE_CONCURRENCY 32"'
# for greater concurrency during build
.PHONY: package-rpm
package-rpm:
	[ '$(PACKAGE_DIR)' ] || { echo need a PACKAGE_DIR >&2; false; }
	! [ -d '$(PACKAGE_DIR)' ] || { echo choose a new directory for PACKAGE_DIR, please >&2; false; }
	mkdir -p $(PACKAGE_DIR)/SOURCES
	# Export the sources known to git instead of archiving the working directory (see package-deb).
	commit=$$(git stash create); \
		git archive --format=tar \
			--output='$(PACKAGE_DIR)/SOURCES/beegfs-$(BEEGFS_VERSION_RPM).tar' \
			$${commit:-HEAD}
	rpmbuild --clean -bb beegfs.spec \
		--define '_topdir $(abspath $(PACKAGE_DIR))' \
		--define 'EPOCH $(BEEGFS_EPOCH)' \
		--define 'BEEGFS_VERSION $(BEEGFS_VERSION_RPM)' \
		$(RPMBUILD_OPTS) \
	# Replace tilde in package filename with hypens.
	# Github release action and api substitutes tilde (~) with dot (.) in file names when uploaded to Github packages.
	find $(PACKAGE_DIR)/RPMS -type f -name "*~*.rpm" -exec bash -c 'mv "$$1" "$${1//\~/-}"' _ {} \;
