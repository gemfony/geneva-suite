################################################################################
#
# The steps the validity drivers of the GDataLogFigures generator share: running the
# generator, and checking the picture a tool drew from what it wrote. A driver includes this
# file; GEN_EXE and WORKDIR are passed to it via -D.
#
################################################################################

# figure_run_generator(<file> ...): runs the generator in WORKDIR and fails unless it ends with
# exit status 0 and has written every named file there.
function(figure_run_generator)
	execute_process(
		COMMAND "${GEN_EXE}"
		WORKING_DIRECTORY "${WORKDIR}"
		RESULT_VARIABLE _gen_rc
	)
	if(NOT _gen_rc EQUAL 0)
		message(FATAL_ERROR "GDataLogFigures generator failed (rc=${_gen_rc})")
	endif()
	foreach(_file IN LISTS ARGN)
		if(NOT EXISTS "${WORKDIR}/${_file}")
			message(FATAL_ERROR "generator did not produce ${_file} in ${WORKDIR}")
		endif()
	endforeach()
endfunction()

# figure_check_picture(<tool> <exit status> <picture> <stdout> <stderr>): fails unless the tool
# ended with exit status 0 and drew a picture of at least 1000 bytes into WORKDIR/<picture>; a
# smaller one means the script did not render. Sets FIGURE_PICTURE_SIZE to the picture's size.
function(figure_check_picture _tool _rc _picture _out _err)
	if(NOT _rc EQUAL 0)
		message(FATAL_ERROR
			"${_tool} exited non-zero (rc=${_rc}) -- the generated script is not valid ${_tool} input.\n"
			"stdout:\n${_out}\nstderr:\n${_err}")
	endif()
	if(NOT EXISTS "${WORKDIR}/${_picture}")
		message(FATAL_ERROR
			"${_tool} did not render the generated script -- no ${_picture} was produced.\n"
			"stdout:\n${_out}\nstderr:\n${_err}")
	endif()
	file(SIZE "${WORKDIR}/${_picture}" _size)
	if(_size LESS 1000)
		message(FATAL_ERROR
			"${_tool} produced a suspiciously small ${_picture} (${_size} bytes); the script likely did not render.")
	endif()
	set(FIGURE_PICTURE_SIZE ${_size} PARENT_SCOPE)
endfunction()
