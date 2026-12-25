################################################################################
#
# Driver for the GDataLogMatplotlibValidity ctest. It confirms that the
# Python/matplotlib script dietrich writes (via the MATPLOTLIB backend) is
# VALID, RENDERING matplotlib input by running it through the real python3 +
# matplotlib and checking the rendered artifact.
#
# The generated script is terminal-agnostic (it selects the headless Agg backend and
# builds `fig` but does NOT call savefig); this driver appends a
# `fig.savefig('figure_mpl.png')` before running it. Success is asserted via a zero exit
# code, a produced (non-trivial) PNG, the absence of a Python traceback / error in
# stderr, and a probe that every plot axes of the figure holds a data artist. The first
# three catch a script that does not run; only the probe catches one that runs and draws
# frames without data.
#
# Inputs (passed via -D): GEN_EXE, PYTHON_EXE, WORKDIR.
#
################################################################################

include("${CMAKE_CURRENT_LIST_DIR}/FigureValidityCommon.cmake")

# 1. Run the generator -> WORKDIR/result.py (it also writes result.C / result.gp).
figure_run_generator(result.py)

# 2. Build a probe script: the generated, terminal-agnostic body (which already sets
#    the Agg backend and builds `fig`) followed by a savefig of a known PNG.
file(READ "${WORKDIR}/result.py" _script)
#    Before the savefig, a probe counts for every axes of the figure the artists that carry data
#    (lines, collections, patches, images): a backend that draws the frames and titles but drops
#    the data calls still renders a large PNG without an error. The generator declares 17
#    pads, and so the figure must hold as many plot axes (a colour bar has an axes of its own,
#    labelled "<colorbar>", and is not counted), each with data. One pad places its legend
#    outside its axes, at their right: the probe finds that legend wholly right of them.
set(_probe [=[

_axes = [_a for _a in fig.get_axes() if _a.get_label() != '<colorbar>']
assert len(_axes) == 17, 'expected 17 plot axes, found ' + str(len(_axes))
for _i, _ax in enumerate(_axes):
    _artists = len(_ax.lines) + len(_ax.collections) + len(_ax.patches) + len(_ax.images)
    assert _artists > 0, 'axes ' + str(_i) + ' holds no data artist'
print('FIG-MPL-AXES-WITH-DATA', len(_axes))
# The generator marks one point of a 2-d and one of a 3-d pad with a labelled star; a marker and
# its label are drawn above the data (zorder 5)
_stars = sum(1 for _ax in _axes for _l in _ax.lines if _l.get_marker() == '*' and _l.get_zorder() == 5)
_labels = sum(1 for _ax in _axes for _t in _ax.texts
              if _t.get_zorder() == 5 and _t.get_text().strip() in ('maximum', 'start'))
assert _stars == 2, 'expected 2 marked stars, found ' + str(_stars)
assert _labels == 2, 'expected 2 marker labels, found ' + str(_labels)
print('FIG-MPL-MARKERS', _stars, _labels)
fig.canvas.draw()
_renderer = fig.canvas.get_renderer()
_beside = sum(1 for _ax in _axes if _ax.get_legend() is not None
              and _ax.get_legend().get_window_extent(_renderer).x0 >= _ax.get_window_extent(_renderer).x1)
assert _beside == 1, 'expected 1 legend right of its axes, found ' + str(_beside)
print('FIG-MPL-LEGEND-BESIDE', _beside)
]=])
file(WRITE "${WORKDIR}/figure_mpl_validate.py"
	"${_script}\n${_probe}\nfig.savefig('figure_mpl.png')\n")
file(REMOVE "${WORKDIR}/figure_mpl.png")

# 3. Run it through python3 headless (Agg is forced both in the script and via env).
execute_process(
	COMMAND "${CMAKE_COMMAND}" -E env "MPLBACKEND=Agg" "${PYTHON_EXE}" figure_mpl_validate.py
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
figure_check_picture(matplotlib "${_py_rc}" figure_mpl.png "${_out}" "${_err}")
if(NOT _out MATCHES "FIG-MPL-MARKERS 2 2")
	message(FATAL_ERROR "matplotlib did not report the two marked stars and their labels.\nstdout:\n${_out}")
endif()
message(STATUS "GDataLogMatplotlibValidity: matplotlib rendered a ${FIGURE_PICTURE_SIZE}-byte PNG from the generated script.")
