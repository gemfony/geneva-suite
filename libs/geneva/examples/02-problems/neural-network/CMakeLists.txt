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

SET ( EXECUTABLENAME GNeuralNetwork )

SET ( ${EXECUTABLENAME}_SRCS
	GNeuralNetwork.cpp
)

ADD_EXECUTABLE(${EXECUTABLENAME}
	${${EXECUTABLENAME}_SRCS}
)

SET(LIBRARIES_TO_LINK
		${GENEVA_LIBRARIES}
		${Boost_LIBRARIES}
		# GNeuralNetworkIndividual is not in the geneva library; this example compiles it in via its
		# object library (the alternative to loading it as a module).
		GNeuralNetworkIndividual-obj)


TARGET_LINK_LIBRARIES (${EXECUTABLENAME}
		${LIBRARIES_TO_LINK}
		)


GEM_MATERIALIZE_CONFIGS ( ${EXECUTABLENAME} ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/config )

# The four sample training sets are MATERIALIZED FROM CODE at build time -- the same model
# GEM_MATERIALIZE_CONFIGS applies to configuration -- instead of being shipped as data files. This
# example writes them itself (--training_data_type selects the distribution and the run also emits the
# matching ROOT visualization macro "<name>.dat.C"), so a checked-in copy is a hand-synced duplicate of
# what the code already produces, in a format that changes with the archive.
# Generation costs a fraction of a second and cannot go stale.
SET ( _nn_data_dir ${CMAKE_CURRENT_BINARY_DIR}/DataSets )
SET ( _nn_data_sets 2000 )
# Exist at configure time so the INSTALL(DIRECTORY) rule below is valid; the POST_BUILD steps
# (re)populate it from code.
FILE ( MAKE_DIRECTORY ${_nn_data_dir} )
ADD_CUSTOM_COMMAND ( TARGET ${EXECUTABLENAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${_nn_data_dir}
	COMMAND ${CMAKE_COMMAND} -E make_directory ${_nn_data_dir}
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMENT "Generating ${EXECUTABLENAME} sample training data from code"
	VERBATIM )
# The names are listed in the order of the TrainingDataType enumeration (HYPERCUBE=1 ... SINUS=4); each
# run is routed through GemRunQuiet.cmake, so its output is replayed only if it fails.
SET ( _nn_type 1 )
FOREACH ( _nn_name hyper_cube hyper_sphere axis_centric sinus )
	ADD_CUSTOM_COMMAND ( TARGET ${EXECUTABLENAME} POST_BUILD
		COMMAND ${CMAKE_COMMAND}
			"-DRQ_CMD=$<TARGET_FILE:${EXECUTABLENAME}>|--training_data_file|./DataSets/${_nn_name}.dat|--training_data_type|${_nn_type}|--n_data_sets|${_nn_data_sets}"
			"-DRQ_WD=${CMAKE_CURRENT_BINARY_DIR}"
			"-DRQ_LOG=${CMAKE_CURRENT_BINARY_DIR}/dataset-${_nn_name}.log"
			"-DRQ_DESC=Training-data generation for ${_nn_name}"
			-P ${GEM_RUN_QUIET_SCRIPT}
		WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
		VERBATIM )
	MATH ( EXPR _nn_type "${_nn_type} + 1" )
ENDFOREACH ()
INSTALL ( DIRECTORY ${_nn_data_dir}/ DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME}/DataSets )

# The adaption file shipped for GNeuralNetworkIndividual, beside the program
GEM_COPY_ADAPTION_FILE ( GNeuralNetworkIndividual )

# At most 100 iterations for the two tests below: a run that ends on the stall criterion alone takes 120
# to 900 of them, minutes under a sanitizer. The file leaves the other keys at the defaults of the
# evolutionary algorithm, as the example does.
SET ( _test_settings ${CMAKE_CURRENT_BINARY_DIR}/test-settings/ea-100-iterations.json )
FILE ( WRITE ${_test_settings} "{ \"max_iterations\": { \"value\": 100 } }\n" )
SET ( _test_algorithm "ea(settings=${_test_settings}, adaption=GNeuralNetworkIndividual.json)" )

# The run trains against ./DataSets/hyper_sphere.dat (materialized above).
# The result is checked: one of 6 runs ends with a best result of at most 300 (the training error; a
# run starts at 320 to 1450, about 510 in the median). After 100 iterations about one run in eight is
# still above the bound.
GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME} ATTEMPTS 6 BEST_BELOW 300
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMAND ${EXECUTABLENAME} -a "${_test_algorithm}")
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME} PROPERTIES LABELS "geneva;example" TIMEOUT 300
	RESOURCE_LOCK GNeuralNetwork-workdir )
GEM_TEST_SIZE(${EXECUTABLENAME} M)

# The same individual loaded as a module by the generic optimizer geneva-optimize. Nothing sets its
# "training_data_file" option there, so it reads its default data file, ./DataSets/hyper_cube.dat,
# materialized above; the test fails if the default names a file this example does not write. It
# shares the working directory with the run above, hence the lock.
# The result is checked as above.
GEM_ADD_BEST_OF_TEST(NAME ${EXECUTABLENAME}-module ATTEMPTS 6 BEST_BELOW 300
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
	COMMAND $<TARGET_FILE:geneva-optimize> --individual $<TARGET_FILE:GNeuralNetworkIndividual>
		-a "${_test_algorithm}")
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}-module PROPERTIES LABELS "geneva;example" TIMEOUT 300
	RESOURCE_LOCK GNeuralNetwork-workdir )
GEM_TEST_SIZE(${EXECUTABLENAME}-module M)

# A network of three inputs has no figure of its output; the run says that it wrote none. It shares
# the working directory with the runs above, hence the lock.
ADD_TEST ( NAME ${EXECUTABLENAME}-without-figure
	COMMAND ${CMAKE_COMMAND} -DNN_EXE=$<TARGET_FILE:${EXECUTABLENAME}>
		-P ${CMAKE_CURRENT_SOURCE_DIR}/RunWithoutFigure.cmake
	WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} )
SET_TESTS_PROPERTIES ( ${EXECUTABLENAME}-without-figure PROPERTIES LABELS "geneva;example"
	TIMEOUT 300 RESOURCE_LOCK GNeuralNetwork-workdir )
GEM_TEST_SIZE(${EXECUTABLENAME}-without-figure S)

INSTALL ( TARGETS ${EXECUTABLENAME} DESTINATION ${INSTALL_PREFIX_DATA}/examples/${EXECUTABLENAME} )
