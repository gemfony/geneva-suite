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

# The code of docs/writing-optimization-problems.md, compiled (Invariant 27): each marked region of
# these files is a code block of the guide (or, in class_comments.cpp, of a class comment), which the
# test ApiSurfaceUnchanged compares with the guide.
# guide_sections.cpp holds sections 1 to 5, MyOptimizer.cpp the program of section 4, MyProblem* the
# problem of section 6, built by the guide's own GENEVA_DECLARE_INDIVIDUAL (below) as the object
# library MyProblem-obj and the module libMyProblem.so. The guide's calls of GEM_STAMP_PROGRAM are
# alternatives; here they run one after the other on MyOptimizer, so that each is configured.

#! [guide-declare-individual]
GENEVA_DECLARE_INDIVIDUAL(MyProblem
    MODE    both                       # load | compile | both
    SOURCES MyProblem.cpp              # the individual (class + its archive tag); into both targets
    GLUE    MyProblemModule.cpp)       # the glue TU above; into the module .so ONLY
#! [guide-declare-individual]

ADD_EXECUTABLE ( MyOptimizer MyOptimizer.cpp )
TARGET_LINK_LIBRARIES ( MyOptimizer MyProblem-obj ${GENEVA_LIBRARIES} ${Boost_LIBRARIES} )
#! [guide-stamp]
GEM_STAMP_PROGRAM(MyOptimizer)                        # the commit of this project's sources
GEM_STAMP_PROGRAM(MyOptimizer IDENTITY "release-7")   # or a text of one's own
#! [guide-stamp]
#! [guide-stamp-identity]
GEM_STAMP_PROGRAM(MyOptimizer IDENTITY "release-7-float")
#! [guide-stamp-identity]

ADD_EXECUTABLE ( geneva_guide_sections guide_sections.cpp )
TARGET_LINK_LIBRARIES ( geneva_guide_sections ${GENEVA_LIBRARIES} ${Boost_LIBRARIES} )

# The @code blocks of three class comments, which the same test compares with the regions of
# class_comments.cpp
ADD_EXECUTABLE ( geneva_class_comments class_comments.cpp )
TARGET_LINK_LIBRARIES ( geneva_class_comments ${GENEVA_LIBRARIES} ${Boost_LIBRARIES} )

# The programs run in the build tree, where they write their configuration files (Invariant 17);
# MyOptimizer with the defaults of its algorithm, a short run.
FOREACH ( _program geneva_guide_sections geneva_class_comments MyOptimizer )
	ADD_TEST ( NAME ${_program} COMMAND ${_program} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} )
	SET_TESTS_PROPERTIES ( ${_program} PROPERTIES LABELS "geneva;docprogram" TIMEOUT 120
		RESOURCE_LOCK geneva_guide_workdir )
	GEM_TEST_SIZE ( ${_program} S )
ENDFOREACH ()
# The module the guide builds is loaded by the generic optimizer
ADD_TEST ( NAME MyProblemModule
	COMMAND $<TARGET_FILE:geneva-optimize> --individual $<TARGET_FILE:MyProblem>
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/module )
FILE ( MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/module )
SET_TESTS_PROPERTIES ( MyProblemModule PROPERTIES LABELS "geneva;docprogram" TIMEOUT 120 )
GEM_TEST_SIZE ( MyProblemModule S )
