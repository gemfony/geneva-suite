# Copyright (c) Gemfony scientific UG (haftungsbeschraenkt)
#
# A network without two input nodes has no figure of its output: the example says so when it writes
# none. Runs in the example's build directory, where the program finds its configuration.
#
# NN_EXE   the example program

if(NOT DEFINED NN_EXE)
	message(FATAL_ERROR "RunWithoutFigure.cmake needs NN_EXE")
endif()
set(_data "./without-figure.dat")
set(_figure "without-figure.C")
file(REMOVE "${_data}" "${_figure}")
execute_process(
	COMMAND "${NN_EXE}" --training_data_file "${_data}" --training_data_type HYPERCUBE
		--architecture 3-4-1 --n_data_sets 50
	RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
if(NOT _rc EQUAL 0)
	message(FATAL_ERROR "generating a training set of three inputs failed (rc=${_rc}):\n${_out}")
endif()
execute_process(
	COMMAND "${NN_EXE}" --training_data_file "${_data}" -a nm
		--result_program without-figure.hpp --visualization_file "${_figure}"
	RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
if(NOT _rc EQUAL 0)
	message(FATAL_ERROR "the run with three inputs failed (rc=${_rc}):\n${_out}")
endif()
if(EXISTS "${_figure}")
	message(FATAL_ERROR "a network of three inputs wrote a figure")
endif()
if(NOT _out MATCHES "needs two input nodes; the network has 3. No file was written.")
	message(FATAL_ERROR "the run did not say that it wrote no figure:\n${_out}")
endif()
