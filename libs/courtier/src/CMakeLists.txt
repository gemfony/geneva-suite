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

SET(COMMUNICATIONSOURCES
        GProcessable.cpp
        GCourtierEnums.cpp
        GLauncher.cpp
        GMPIPeerTransport.cpp
        GMPIPollCore.cpp
        GWebsocketPeer.cpp
        GWebsocketPeerTransport.cpp
        batch/GProgramBackend.cpp
        )

# The MPI consumer is header-only here (consumers/GMPIConsumerT.hpp, transport/GMPITransportT.hpp):
# this library links no MPI. Its user instantiates it, e.g. in a module loaded at run time (a user
# such as Geneva's MPI module), so that no program needs libmpi to start. What
# must exist once per process and calls MPI lives in courtier's MPI library (below). The MPI poll
# and the transport's peers (GMPIPollCore.cpp, GMPIPeerTransport.cpp) are compiled here all the
# same: they make their MPI calls through transport/GMPICallsI.hpp, whose binding to MPI is part of
# courtier's MPI library.

# The batch consumer (headers only, batch/) is always built. Its CUDA backend is optional and is
# folded into this one courtier library, built only when GEM_CUDA_BACKEND_ENABLED, which a usable
# CUDA toolkit implies (top-level CMakeLists.txt): NVRTC + the driver API, no nvcc compilation
# here. The CUDA headers are confined to these .cpp, so they do not leak into courtier's public
# interface; the backend joins the backend registry when the library is loaded.
IF (GEM_CUDA_BACKEND_ENABLED)
    SET( COMMUNICATIONSOURCES
            ${COMMUNICATIONSOURCES}
            batch/GCUDABackendT.cpp
            batch/GCUDADriver.cpp)
ENDIF ()

# The MQTT transport is optional (GEM_MQTT_CONSUMER_ENABLED, see CMakeModules/CommonGemBuild.cmake):
# it needs Boost.MQTT5, which is header-only and slow to compile, so every use of it is in this one
# file; its headers include none of it.
IF (GEM_MQTT_CONSUMER_ENABLED)
    SET( COMMUNICATIONSOURCES
            ${COMMUNICATIONSOURCES}
            GMqttPeerTransport.cpp)
ENDIF ()

set_source_files_properties(
        ${COMMUNICATIONSOURCES}
        PROPERTIES
        LANGUAGE CXX
)

ADD_LIBRARY(${COURTIER_LIBNAME} SHARED ${COMMUNICATIONSOURCES})

SET_TARGET_PROPERTIES(
        ${COURTIER_LIBNAME}
        PROPERTIES
        VERSION ${GEM_VERSION}
        EXPORT_NAME courtier
)

# Export the include directory. The C++ standard is selected centrally in
# CMakeModules/CommonGemBuild.cmake.
TARGET_INCLUDE_DIRECTORIES(
        ${COURTIER_LIBNAME}
        PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/libs/courtier/include>
        $<INSTALL_INTERFACE:${INSTALL_PREFIX_INCLUDES}>
)

# Inter-library dependency: courtier builds on common (and through it on weft) -- not on hap, dietrich
# or geneva (tests CourtierNeedsOnlyCommon and LibraryLayersRespected).
TARGET_LINK_LIBRARIES(${COURTIER_LIBNAME} PUBLIC ${COMMON_LIBNAME})

# The CUDA backend's device dependencies (CUDA driver/NVRTC) are implementation details of the
# backend .cpp files -> link them PRIVATE so they do not leak into courtier's exported interface.
IF (GEM_CUDA_BACKEND_ENABLED)
    # NVRTC (a toolkit library) for runtime kernel compilation is linked. The CUDA driver API is
    # NOT: libcuda.so.1 comes with the NVIDIA driver, so linking it would keep every Geneva program
    # from starting on a machine without one, even for a run with another backend. batch/GCUDADriver
    # loads it with Boost.DLL when a CUDA backend is first initialized; the CUDA headers come with
    # CUDA::nvrtc, and Boost.DLL needs only the dynamic loading library.
    TARGET_LINK_LIBRARIES(${COURTIER_LIBNAME} PRIVATE CUDA::nvrtc ${CMAKE_DL_LIBS})
    MESSAGE(STATUS "${COURTIER_LIBNAME}: CUDA backend of the batch consumer enabled (NVRTC; CUDA driver loaded at run time)")
ENDIF ()

INSTALL(TARGETS ${COURTIER_LIBNAME} EXPORT GenevaTargets DESTINATION ${INSTALL_PREFIX_LIBS})

################################################################################
# Courtier's MPI library (libgemfony-courtier-mpi, out of tree Geneva::courtier-mpi), built only
# with the MPI consumer. It holds the binding of the MPI transport's calls to MPI (mpi/GMPICalls.cpp,
# the GMPICallsI of the poll in libgemfony-courtier), the MPI cascade (mpi/GMPICascade.cpp: a client
# shares each evaluation with a group of MPI processes) with its polled waits
# (mpi/GMPIPolledCalls.cpp), and the process's one MPI environment (mpi/GMPIEnvironmentAccess.cpp):
# that state must be defined in exactly one shared object, so that a program, a module it loads
# and any other library of the process share it, and it calls MPI, which libgemfony-courtier must
# not link (tests/CheckNoDriverLink.cmake). Nothing links it unless it uses MPI: a module or a
# program that names the functions of courtier/mpi/. Its headers include mpi.h,
# so MPI is part of its interface.
IF (GEM_MPI_CONSUMER_ENABLED)
    ADD_LIBRARY(${COURTIER_MPI_LIBNAME} SHARED
            mpi/GMPICalls.cpp
            mpi/GMPICascade.cpp
            mpi/GMPIEnvironmentAccess.cpp
            mpi/GMPIPolledCalls.cpp)
    SET_TARGET_PROPERTIES(
            ${COURTIER_MPI_LIBNAME}
            PROPERTIES
            VERSION ${GEM_VERSION}
            EXPORT_NAME courtier-mpi
    )
    TARGET_LINK_LIBRARIES(${COURTIER_MPI_LIBNAME} PUBLIC ${COURTIER_LIBNAME} MPI::MPI_CXX)
    INSTALL(TARGETS ${COURTIER_MPI_LIBNAME} EXPORT GenevaTargets DESTINATION ${INSTALL_PREFIX_LIBS})
ENDIF ()
