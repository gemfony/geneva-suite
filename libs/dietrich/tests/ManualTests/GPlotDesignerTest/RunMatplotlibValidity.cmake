################################################################################
#
# Driver for the GPlotDesignerMatplotlibValidity ctest. It confirms that the
# Python/matplotlib script GPlotDesigner generates (via the MATPLOTLIB backend) is
# VALID, RENDERING matplotlib input by running it through the real python3 +
# matplotlib and checking the rendered artifact.
#
# The generated script is terminal-agnostic (it selects the headless Agg backend and
# builds `fig` but does NOT call savefig); this driver appends a
# `fig.savefig('gpd_mpl.png')` before running it. Success is asserted via a zero exit
# code, a produced (non-trivial) PNG, the absence of a Python traceback / error in
# stderr, and a probe that every plot axes of the figure holds a data artist. The first
# three catch a script that does not run; only the probe catches one that runs and draws
# frames without data.
#
# Inputs (passed via -D): GEN_EXE, PYTHON_EXE, WORKDIR.
#
################################################################################

# 1. Run the generator -> WORKDIR/result.py (it also writes result.C / result.gp).
execute_process(
	COMMAND "${GEN_EXE}"
	WORKING_DIRECTORY "${WORKDIR}"
	RESULT_VARIABLE gen_rc
)
if(NOT gen_rc EQUAL 0)
	message(FATAL_ERROR "GPlotDesignerTest generator failed (rc=${gen_rc})")
endif()
if(NOT EXISTS "${WORKDIR}/result.py")
	message(FATAL_ERROR "generator did not produce result.py in ${WORKDIR}")
endif()

# 2. Build a probe script: the generated, terminal-agnostic body (which already sets
#    the Agg backend and builds `fig`) followed by a savefig of a known PNG.
file(READ "${WORKDIR}/result.py" _script)
#    Before the savefig, a probe counts for every axes of the figure the artists that carry data
#    (lines, collections, patches, images): an emitter that draws the frames and titles but drops
#    the data calls still renders a large PNG without an error. The generator registers seven
#    plotters, and so the figure must hold seven plot axes (a colour bar has an axes of its own,
#    labelled "<colorbar>", and is not counted), each with data.
set(_probe [=[

_axes = [_a for _a in fig.get_axes() if _a.get_label() != '<colorbar>']
assert len(_axes) == 7, 'expected 7 plot axes, found ' + str(len(_axes))
for _i, _ax in enumerate(_axes):
    _artists = len(_ax.lines) + len(_ax.collections) + len(_ax.patches) + len(_ax.images)
    assert _artists > 0, 'axes ' + str(_i) + ' holds no data artist'
print('GPD-MPL-AXES-WITH-DATA', len(_axes))
]=])
file(WRITE "${WORKDIR}/gpd_mpl_validate.py"
	"${_script}\n${_probe}\nfig.savefig('gpd_mpl.png')\n")
file(REMOVE "${WORKDIR}/gpd_mpl.png")

# 3. Run it through python3 headless (Agg is forced both in the script and via env).
execute_process(
	COMMAND "${CMAKE_COMMAND}" -E env "MPLBACKEND=Agg" "${PYTHON_EXE}" gpd_mpl_validate.py
	WORKING_DIRECTORY "${WORKDIR}"
	RESULT_VARIABLE _py_rc
	OUTPUT_VARIABLE _out
	ERROR_VARIABLE _err
	TIMEOUT 300
)

# 4. Reject a Python error even if it somehow still produced a PNG: a Traceback or an
#    "Error" in stderr means the script did not render cleanly.
if(_err MATCHES "Traceback" OR _err MATCHES "Error")
	message(FATAL_ERROR
		"python/matplotlib reported an error while running the generated script.\n"
		"stdout:\n${_out}\nstderr:\n${_err}")
endif()

# 5. Validate via both python's exit code and the rendered artifact.
if(NOT _py_rc EQUAL 0)
	message(FATAL_ERROR
		"python3 exited non-zero (rc=${_py_rc}) -- the generated script is not valid matplotlib input.\n"
		"stdout:\n${_out}\nstderr:\n${_err}")
endif()
if(NOT EXISTS "${WORKDIR}/gpd_mpl.png")
	message(FATAL_ERROR
		"matplotlib did not render the generated script -- no PNG was produced.\n"
		"stdout:\n${_out}\nstderr:\n${_err}")
endif()
file(SIZE "${WORKDIR}/gpd_mpl.png" _sz)
if(_sz LESS 1000)
	message(FATAL_ERROR "matplotlib produced a suspiciously small PNG (${_sz} bytes); the script likely did not render.")
endif()
message(STATUS "GPlotDesignerMatplotlibValidity: matplotlib rendered a ${_sz}-byte PNG from the generated script.")
