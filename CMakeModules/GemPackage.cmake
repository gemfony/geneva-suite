################################################################################
#
# This file is part of the Geneva library collection. The following license
# applies to this file:
#
# ------------------------------------------------------------------------------
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
# ------------------------------------------------------------------------------
#
# Note that other files in the Geneva library collection may use a different
# license. Please see the licensing information in each file.
#
################################################################################
#
# See the NOTICE file in the top-level directory of the Geneva library
# collection for a list of contributors and copyright information.
#
################################################################################
#
# What an installation carries beside the libraries and programs: the CMake package, the pkg-config files and
# the texts; and the binary packages. Included after every library, whose exported targets and install rules
# it completes, and before GemConventionTests, which checks it.
#
################################################################################

# Installed CMake config-file package.
#
# This is the modern, preferred way for downstream projects to consume an
# installed Geneva: find_package(Geneva CONFIG REQUIRED) then link an imported
# target Geneva::<library>.
#
# The exported targets carry their include directories ($<INSTALL_INTERFACE>),
# the libraries they build on, the C++23 requirement and the Boost dependency transitively. The config file
# re-finds Boost so consumers do not have to.
#
# The cmake-config directory is placed next to the installed libraries
# (<libdir>/cmake/Geneva), honouring the INSTALL_PREFIX_LIBS indirection.

INCLUDE(CMakePackageConfigHelpers)

# Where the config package lands: alongside the installed libraries.
SET(GEM_INSTALL_CMAKEDIR "${INSTALL_PREFIX_LIBS}/cmake/Geneva")

# Export the imported targets accumulated via EXPORT GenevaTargets in the
# per-library install(TARGETS ...) calls, under the Geneva:: namespace.
INSTALL(
	EXPORT GenevaTargets
	NAMESPACE Geneva::
	DESTINATION ${GEM_INSTALL_CMAKEDIR}
	FILE GenevaTargets.cmake
)

# Record whether this install was built with the MPI consumer: Geneva::courtier-mpi (and the MPI
# module) then carry MPI::MPI_CXX in their interface, and the config package must find MPI for it.
IF (GEM_MPI_CONSUMER_ENABLED)
	SET(GEM_INSTALLED_WITH_MPI TRUE)
ELSE ()
	SET(GEM_INSTALLED_WITH_MPI FALSE)
ENDIF ()

# Record whether this install was built with the CUDA backend: it is then compiled into
# Geneva::courtier. Its header is installed in any case (Inv 19), so a program can tell only from
# this variable whether using it will link.
IF (GEM_CUDA_BACKEND_ENABLED)
	SET(GEM_INSTALLED_WITH_CUDA_BACKEND TRUE)
ELSE ()
	SET(GEM_INSTALLED_WITH_CUDA_BACKEND FALSE)
ENDIF ()

# The list GENEVA_LIBRARIES of the package, and what the head of its file says of each library
LIST(TRANSFORM GEM_LIBNAMES REPLACE "^gemfony-" "Geneva::" OUTPUT_VARIABLE GEM_EXPORTED_LIBRARIES)
SET(GEM_EXPORTED_DESCRIPTIONS "")
FOREACH (_gem_lib IN LISTS GEM_LIBRARIES)
	STRING(APPEND GEM_EXPORTED_DESCRIPTIONS "#   Geneva::${_gem_lib} - ${GEM_DESCRIPTION_${_gem_lib}}\n")
ENDFOREACH ()

# Generate GenevaConfig.cmake from the template. PATH_VARS / INSTALL_DESTINATION
# allow the file to be relocatable.
CONFIGURE_PACKAGE_CONFIG_FILE(
	${PROJECT_SOURCE_DIR}/CMakeModules/GenevaConfig.cmake.in
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfig.cmake
	INSTALL_DESTINATION ${GEM_INSTALL_CMAKEDIR}
)

# Version compatibility policy: SameMinorVersion. Geneva's minor version encodes
# release vs. development series (even = production, odd = development) and the
# ABI of the shared libraries may change between minor releases, so a consumer
# that requested e.g. 2.0 must not silently be satisfied by 2.2.
WRITE_BASIC_PACKAGE_VERSION_FILE(
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfigVersion.cmake
	VERSION ${GEM_VERSION}
	COMPATIBILITY SameMinorVersion
)

SET(GEM_INSTALLED_CMAKE_MODULES
	# The individual-packaging helpers, so an out-of-tree consumer's find_package(Geneva) exposes
	# GENEVA_ADD_INDIVIDUAL_MODULE / GENEVA_DECLARE_MODULE (GenevaConfig.cmake includes this file).
	${PROJECT_SOURCE_DIR}/CMakeModules/GenevaIndividualModule.cmake
	# The config-materialization helper (GEM_MATERIALIZE_CONFIGS) and the quiet-run script it drives,
	# so an out-of-tree consumer materializes its configs from code defaults the same way the in-tree
	# examples do (GenevaConfig.cmake includes the former; the latter must sit next to it).
	${PROJECT_SOURCE_DIR}/CMakeModules/GemConfigMaterialization.cmake
	${PROJECT_SOURCE_DIR}/CMakeModules/GemRunQuiet.cmake
	# The stamp of a program (GEM_STAMP_PROGRAM; GenevaConfig.cmake includes it) and the script
	# that takes the commit of a tree for it, which must sit next to it.
	${PROJECT_SOURCE_DIR}/CMakeModules/GemProgramStamp.cmake
	${PROJECT_SOURCE_DIR}/CMakeModules/GemCommit.cmake
)
INSTALL(
	FILES
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfig.cmake
	${CMAKE_CURRENT_BINARY_DIR}/GenevaConfigVersion.cmake
	${GEM_INSTALLED_CMAKE_MODULES}
	DESTINATION ${GEM_INSTALL_CMAKEDIR}
)

# The same for a program built without CMake: <libdir>/pkgconfig/gemfony-<library>.pc
GEM_INSTALL_PKGCONFIG_FILES()

################################################################################
# Additional information files to be copied

SET ( INFORMATIONFILES
	${PROJECT_SOURCE_DIR}/docs/CHANGES-2.0.md
	${PROJECT_SOURCE_DIR}/CHANGES
	${PROJECT_SOURCE_DIR}/CREDITS
	${PROJECT_SOURCE_DIR}/INSTALL
	${PROJECT_SOURCE_DIR}/LICENSE
	${PROJECT_SOURCE_DIR}/NOTICE
	${PROJECT_SOURCE_DIR}/README
)

INSTALL ( FILES ${INFORMATIONFILES} DESTINATION ${INSTALL_PREFIX_DOCS} )

################################################################################
# Binary packages: after a build, "cpack -G DEB" (needs dpkg-dev) or "cpack -G RPM" (needs rpm-build)
# in the build directory packs what "make install" installs, below CMAKE_INSTALL_PREFIX. The package
# depends on the distribution's Boost development packages, which find_package(Geneva) needs, and,
# with the MPI consumer, on its Open MPI development package; dpkg-shlibdeps and rpmbuild add the
# run-time libraries that the packed libraries and programs link. The test PackageSettings checks
# the generated CPackConfig.cmake.

SET(CPACK_PACKAGE_NAME "geneva-opt")
SET(CPACK_PACKAGE_DESCRIPTION_SUMMARY "The Geneva optimization library")

# The long description; each generator puts the summary above it and formats it itself.
SET(CPACK_PACKAGE_DESCRIPTION
"This is the Geneva optimization library. As the name suggests --it stands for
'Grid-enabled evolutionary algorithms'--, Geneva aims to provide the necessary
tools to perform parametric optimization in parallel on devices ranging from
multi-processor machines over clusters all the way to Grids and Cloud installations.
Geneva does not want to be the fastest library of evolutionary algorithms on
single-processor machines, but is instead targeted at large scale problems,
where the evaluation of a single candidate solution will typically take longer
than a few seconds."
)

SET(CPACK_PACKAGE_VENDOR "The Geneva project")
SET(CPACK_PACKAGE_CONTACT "The Geneva project <geneva@gemfony.eu>")
SET(CPACK_PACKAGE_VERSION_MAJOR ${VERSION_MAJOR})
SET(CPACK_PACKAGE_VERSION_MINOR ${VERSION_MINOR})
SET(CPACK_PACKAGE_VERSION_PATCH ${VERSION_PATCH})
SET(CPACK_PACKAGE_VERSION ${GEM_VERSION_PACKAGE})
SET(CPACK_PACKAGING_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")
# The directories of a package do not follow the umask of whoever builds it
SET(CPACK_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
	OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

# DEB specific variables. The Boost packages follow GEM_BOOST_LIBS (libboost-<component>-dev, "_"
# written as "-"), beside libboost-dev for the headers.
SET(CPACK_DEBIAN_PACKAGE_SECTION "science")
SET(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
SET(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
SET(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
SET(_gem_deb_depends "libboost-dev (>= ${GEM_MIN_BOOST_VERSION})")
SET(_gem_rpm_requires "boost-devel >= ${GEM_MIN_BOOST_VERSION}")
FOREACH(_gem_component IN LISTS GEM_BOOST_LIBS)
	STRING(REPLACE "_" "-" _gem_component "${_gem_component}")
	STRING(APPEND _gem_deb_depends ", libboost-${_gem_component}-dev (>= ${GEM_MIN_BOOST_VERSION})")
ENDFOREACH()
IF(GEM_INSTALLED_WITH_MPI)
	STRING(APPEND _gem_deb_depends ", libopenmpi-dev")
	STRING(APPEND _gem_rpm_requires ", openmpi-devel")
ENDIF()
SET(CPACK_DEBIAN_PACKAGE_DEPENDS "${_gem_deb_depends}")

# RPM specific variables. boost-devel carries every Boost component's development files.
SET(CPACK_RPM_PACKAGE_DESCRIPTION "${CPACK_PACKAGE_DESCRIPTION}")
SET(CPACK_RPM_PACKAGE_LICENSE "Apache-2.0")
SET(CPACK_RPM_PACKAGE_GROUP "Sciences/Libraries")
SET(CPACK_RPM_PACKAGE_REQUIRES "${_gem_rpm_requires}")
SET(CPACK_RPM_FILE_NAME RPM-DEFAULT)
# The installed run paths end with the absolute library directory (CommonGemBuild.cmake), which
# rpmbuild's check-rpaths rejects outside the system's library directories unless QA_RPATHS
# allows it (0x0002).
SET(CPACK_RPM_SPEC_MORE_DEFINE "%global __brp_check_rpaths QA_RPATHS=0x0002 %{?__brp_check_rpaths}")

INCLUDE(CPack)
