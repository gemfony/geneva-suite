################################################################################
#
# Driver for the GDataLogRenderValidity ctest. It confirms that the EXTERNAL
# renderer (scripts/gem_plot_render.py) reproduces a figure from a Geneva data
# export -- i.e. that rendering can live entirely OUTSIDE the C++ library, consuming
# only the raw series data plus the self-describing manifest the CSV and NPZ backends write.
#
# It renders BOTH a comprehensive .npz (result_data_full.npz: every kind the renderer
# understands -- GRAPH_2D + a secondary overlay, GRAPH_2D_ERR, GRAPH_3D, GRAPH_4D,
# HIST_1D, HIST_2D, on a 2x3 canvas) AND the human-inspectable .csv (result_data.csv),
# proving both input paths. Success is asserted via a zero exit code, a produced
# (non-trivial) PNG AND the absence of a Python traceback / error; the figure the manifest's
# matplotlib script draws from the export is then checked for logarithmic scales, the legend,
# the histogram ranges and bins, and names that come back whole.
#
# Inputs (passed via -D): GEN_EXE, RENDER_PY, PYTHON_EXE, WORKDIR.
#
################################################################################

include("${CMAKE_CURRENT_LIST_DIR}/FigureValidityCommon.cmake")

# 1. Run the generator -> WORKDIR/result_data_full.npz and result_data.csv (among others).
figure_run_generator(result_data_full.npz result_data.csv result_data_names.csv)

# Render one input through the external tool and assert it produced a non-trivial PNG
# with no Python error. MPLCONFIGDIR keeps matplotlib from touching $HOME when run
# outside its usual environment.
function(render_and_check _input _png)
	file(REMOVE "${WORKDIR}/${_png}")
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -E env
			"MPLBACKEND=Agg" "MPLCONFIGDIR=${WORKDIR}/.mplconfig" "PYTHONDONTWRITEBYTECODE=1"
			"${PYTHON_EXE}" "${RENDER_PY}" "--run-script" "${_input}" "-o" "${_png}"
		WORKING_DIRECTORY "${WORKDIR}"
		RESULT_VARIABLE _py_rc
		OUTPUT_VARIABLE _out
		ERROR_VARIABLE _err
		TIMEOUT 300
	)
	if(_err MATCHES "Traceback" OR _err MATCHES "Error")
		message(FATAL_ERROR
			"gem_plot_render reported an error rendering ${_input}.\n"
			"stdout:\n${_out}\nstderr:\n${_err}")
	endif()
	figure_check_picture(gem_plot_render "${_py_rc}" "${_png}" "${_out}" "${_err}")
	message(STATUS "GDataLogRenderValidity: rendered ${_input} -> ${FIGURE_PICTURE_SIZE}-byte PNG.")
endfunction()

# 2. Render the comprehensive .npz and the .csv.
render_and_check("result_data_full.npz" "render_full.png")
render_and_check("result_data.csv" "render_csv.png")

# Without --run-script the renderer writes the export's script beside it, named after the whole
# input, and runs nothing. A file of the export's stem (result_data.py, which the matplotlib backend
# may have written for the same plot) is left alone; a script the renderer wrote before is replaced
# with a note.
file(REMOVE "${WORKDIR}/result_data.csv.py" "${WORKDIR}/result_data.png")
file(WRITE "${WORKDIR}/result_data.py" "# the matplotlib backend's script\n")
foreach(_round first second)
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -E env "MPLBACKEND=Agg" "MPLCONFIGDIR=${WORKDIR}/.mplconfig"
			"PYTHONDONTWRITEBYTECODE=1" "${PYTHON_EXE}" "${RENDER_PY}" "result_data.csv"
		WORKING_DIRECTORY "${WORKDIR}"
		RESULT_VARIABLE _py_rc
		OUTPUT_VARIABLE _out
		ERROR_VARIABLE _err
		TIMEOUT 300
	)
	if(NOT _py_rc EQUAL 0 OR NOT EXISTS "${WORKDIR}/result_data.csv.py"
	   OR EXISTS "${WORKDIR}/result_data.png")
		message(FATAL_ERROR
			"without --run-script gem_plot_render must write result_data.csv.py and draw nothing "
			"(${_round} run, rc=${_py_rc}).\nstdout:\n${_out}\nstderr:\n${_err}")
	endif()
endforeach()
if(NOT _out MATCHES "replaces the one that was there")
	message(FATAL_ERROR "a second run must say that it replaced its script:\n${_out}")
endif()
file(READ "${WORKDIR}/result_data.py" _stem_file)
if(NOT _stem_file STREQUAL "# the matplotlib backend's script\n")
	message(FATAL_ERROR "gem_plot_render overwrote result_data.py:\n${_stem_file}")
endif()
file(READ "${WORKDIR}/result_data.csv.py" _script)
if(NOT _script MATCHES "_data\\[\"series_0\"\\]")
	message(FATAL_ERROR "result_data.csv.py does not hold the export's script:\n${_script}")
endif()
message(STATUS "GDataLogRenderValidity: without --run-script the script is written, not run.")

# 3. The renderer follows what the manifest says about a pad. The generator's power law has
#    logarithmic axes and two graphs laid over it: its pad must have logarithmic scales and a
#    legend of three entries, and a pad without the flags must stay linear.
get_filename_component(_render_dir "${RENDER_PY}" DIRECTORY)
file(WRITE "${WORKDIR}/figure_render_validate.py"
"import sys\n"
"sys.path.insert(0, sys.argv[1])\n"
"import gem_plot_render as r\n"
"\n"
"# The figure of an export is the one its manifest's matplotlib script draws from the export's arrays.\n"
"pads = {ax.get_title(): ax for ax in r.build_figure(*r.load('result_data_full.npz')).axes}\n"
"log = pads['a power law with logarithmic axes, data export']\n"
"assert log.get_xscale() == 'log', 'x scale is ' + log.get_xscale()\n"
"assert log.get_yscale() == 'log', 'y scale is ' + log.get_yscale()\n"
"assert log.get_legend() is not None, 'three graphs in one pad, but no legend'\n"
"names = [t.get_text() for t in log.get_legend().get_texts()]\n"
"assert len(names) == 3, 'legend entries: ' + repr(names)\n"
"lin = pads['g2ed']\n"
"assert lin.get_xscale() == 'linear' and lin.get_yscale() == 'linear', 'g2ed is not linear'\n"
"assert lin.get_legend() is None, 'a legend for a single graph'\n"
"# A histogram with a fixed range is binned over that range, from the .npz as from the .csv.\n"
"def edges(ax):\n"
"    bars = ax.patches\n"
"    return (bars[0].get_x(), bars[-1].get_x() + bars[-1].get_width())\n"
"assert edges(pads['h1d']) == (-4.0, 4.0), 'h1d edges: ' + repr(edges(pads['h1d']))\n"
"mesh = pads['h2d'].collections[0].get_coordinates()\n"
"corners = (mesh[..., 0].min(), mesh[..., 0].max(), mesh[..., 1].min(), mesh[..., 1].max())\n"
"assert corners == (-4.0, 4.0, -4.0, 4.0), 'h2d corners: ' + repr(corners)\n"
"csv = {ax.get_title(): ax for ax in r.build_figure(*r.load('result_data.csv')).axes}\n"
"assert edges(csv['data histogram']) == (0.0, 10.0), 'csv edges: ' + repr(edges(csv['data histogram']))\n"
"# A name with a quote, a backslash and text like a key=value pair comes back whole.\n"
"manifest, data = r.load('result_data_names.csv')\n"
"assert manifest['canvas']['label'] == 'a \"canvas\" c_x_div=7' and manifest['canvas']['c_x_div'] == 1, 'canvas: ' + repr(manifest['canvas'])\n"
"named = manifest['series']\n"
"assert named[0]['name'] == 'fit \"A\" pad=3 of \\\\5', 'name: ' + repr(named[0]['name'])\n"
"assert named[0]['pad'] == 0 and named[0]['kind'] == 'GRAPH_2D', 'series: ' + repr(named[0])\n"
"# A column name with a comma is one column of the header.\n"
"assert data['series_0'].shape[1] == 2, 'columns: ' + repr(data['series_0'].shape)\n"
"# A column without a name and one with a line break in its name keep all of their rows.\n"
"assert data['series_2'].tolist() == [[1.0], [2.0], [3.0]], 'unnamed: ' + repr(data['series_2'])\n"
"assert data['series_3'].tolist() == [[1.0, 2.0], [2.0, 4.0], [3.0, 6.0]], 'line break: ' + repr(data['series_3'])\n"
"# A CSV histogram is drawn with the bins it declares.\n"
"bars = {ax.get_title(): ax for ax in r.build_figure(manifest, data).axes}['seven bins'].patches\n"
"assert len(bars) == 7, 'bars: ' + repr(len(bars))\n"
"# An export without a script is refused, with the reason the manifest gives.\n"
"try:\n"
"    r.build_figure({'canvas': {}, 'series': [], 'matplotlib_refused': 'no function plots'}, {})\n"
"    raise AssertionError('an export without a script was rendered')\n"
"except ValueError as e:\n"
"    assert 'no function plots' in str(e), str(e)\n"
"print('GDataLogRenderValidity: logarithmic axes, the legend, the histogram ranges and bins and quoted names follow the export.')\n"
)
execute_process(
	COMMAND "${CMAKE_COMMAND}" -E env
		"MPLBACKEND=Agg" "MPLCONFIGDIR=${WORKDIR}/.mplconfig" "PYTHONDONTWRITEBYTECODE=1"
		"${PYTHON_EXE}" figure_render_validate.py "${_render_dir}"
	WORKING_DIRECTORY "${WORKDIR}"
	RESULT_VARIABLE _py_rc
	OUTPUT_VARIABLE _out
	ERROR_VARIABLE _err
	TIMEOUT 300
)
if(NOT _py_rc EQUAL 0 OR _err MATCHES "Traceback" OR _err MATCHES "Error")
	message(FATAL_ERROR
		"the renderer does not follow the manifest (rc=${_py_rc}).\n"
		"stdout:\n${_out}\nstderr:\n${_err}")
endif()
message(STATUS "${_out}")
