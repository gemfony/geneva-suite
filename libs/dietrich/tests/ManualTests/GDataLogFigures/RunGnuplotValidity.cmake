################################################################################
#
# Driver for the GDataLogGnuplotValidity ctest. It confirms that the gnuplot
# script dietrich writes (via the GNUPLOT backend) is VALID gnuplot input
# by feeding it to the real gnuplot interpreter and checking the rendered artifact.
#
# The generated script is terminal-agnostic; this driver prepends a pngcairo
# terminal + output file before handing it to gnuplot. gnuplot renders reliably
# headless (no xvfb needed), so success is asserted via both a produced PNG and a
# zero exit code.
#
# Inputs (passed via -D): GEN_EXE, GNUPLOT_EXE, WORKDIR.
#
################################################################################

include("${CMAKE_CURRENT_LIST_DIR}/FigureValidityCommon.cmake")

# 1. Run the generator -> WORKDIR/result.gp (it also writes result.C).
figure_run_generator(result.gp)

# 2. Build a probe script: a pngcairo terminal + output prepended to the generated,
#    terminal-agnostic body (the body already ends with `unset multiplot`).
file(READ "${WORKDIR}/result.gp" _script)
file(WRITE "${WORKDIR}/figure_gnuplot_validate.gp"
	"set terminal pngcairo size 800,600\nset output 'figure_gnuplot.png'\n${_script}")
file(REMOVE "${WORKDIR}/figure_gnuplot.png")

# 3. Run it through gnuplot headless.
execute_process(
	COMMAND "${GNUPLOT_EXE}" figure_gnuplot_validate.gp
	WORKING_DIRECTORY "${WORKDIR}"
	RESULT_VARIABLE _gp_rc
	OUTPUT_VARIABLE _out
	ERROR_VARIABLE _err
	TIMEOUT 300
)

# 4. Reject the "data silently dropped" case: a script that reads inline `'-'` data from inside a
#    `set multiplot` block makes gnuplot warn "Reading from '-' inside a multiplot not supported" and
#    render EMPTY plots, yet it still exits 0 and produces a PNG. Treat that warning as a failure so the
#    backend is forced to use datablocks.
if(_err MATCHES "not supported" OR _err MATCHES "inside a multiplot")
	message(FATAL_ERROR
		"gnuplot could not read the script's inline data -- the plots would be empty "
		"(use datablocks, not '-' inside multiplot).\nstderr:\n${_err}")
endif()

# 5. Validate via both gnuplot's exit code and the rendered artifact.
figure_check_picture(gnuplot "${_gp_rc}" figure_gnuplot.png "${_out}" "${_err}")
message(STATUS "GDataLogGnuplotValidity: gnuplot rendered a ${FIGURE_PICTURE_SIZE}-byte PNG from the generated script.")
