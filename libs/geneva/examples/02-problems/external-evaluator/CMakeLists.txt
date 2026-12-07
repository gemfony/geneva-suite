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

SET ( EXECUTABLENAME GExternalEvaluator )

SET ( ${EXECUTABLENAME}_SRCS
	GExternalEvaluator.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES}
		# GExternalEvaluatorIndividual is not in the geneva library; this example compiles it in via
		# its object library (the alternative to loading it as a module).
		GExternalEvaluatorIndividual-obj)


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK})


GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )
ADD_SUBDIRECTORY (evaluator)

# This example delegates every evaluation to an EXTERNAL program -- the shipped evaluator/evaluator.py,
# started through its "#!/usr/bin/env python3" shebang. A Python 3 interpreter is therefore a genuine
# external dependency of the tests (not of the build), so they are registered only where configure
# time finds one; everything else about them is unconditional (Inv 9).
# The adaption file shipped for GExternalEvaluatorIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GExternalEvaluatorIndividual )

FIND_PACKAGE ( Python3 COMPONENTS Interpreter QUIET )
IF ( Python3_Interpreter_FOUND )
	# The path through the external program -- its setup, an evaluation per individual and the archive
	# step at the end -- is what the test checks, and a few iterations cover it (Inv 22): a settings
	# file of the test's own bounds the run to five (the shipped settings run about 80 iterations to
	# their stall criterion, over a minute under load), and one of 3 runs must end with a best result
	# below that of its first iteration (the run starts at random values of a parabola).
	SET ( _test_settings ${CMAKE_CURRENT_BINARY_DIR}/test-settings )
	FILE ( WRITE ${_test_settings}/ea-5-iterations.json "{ \"max_iterations\": { \"value\": 5 } }\n" )
	GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME} ATTEMPTS 3 IMPROVES
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
		COMMAND ${EXECUTABLENAME}
			-a "ea(settings=${_test_settings}/ea-5-iterations.json, adaption=GExternalEvaluatorIndividual.json)")
	SET_TESTS_PROPERTIES(${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 300)
	GEM_TEST_SIZE(${EXECUTABLENAME} M)
ELSE ()
	MESSAGE ( STATUS
		"Example external-evaluator (GExternalEvaluator): no Python 3 interpreter found -- its end-to-end
		test is not registered" )
ENDIF ()

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
