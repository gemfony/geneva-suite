################################################################################
#
# Driver for the GPlotDesignerRenderValidity ctest. It confirms that the EXTERNAL
# renderer (scripts/gem_plot_render.py) reproduces a figure from a Geneva DATA
# export -- i.e. that rendering can live entirely OUTSIDE the C++ library, consuming
# only the raw series data plus the self-describing manifest the DATA backend writes.
#
# It renders BOTH a comprehensive .npz (result_data_full.npz: every kind the renderer
# understands -- GRAPH_2D + a secondary overlay, GRAPH_2D_ERR, GRAPH_3D, GRAPH_4D,
# HIST_1D, HIST_2D, on a 2x3 canvas) AND the human-inspectable .csv (result_data.csv),
# proving both input paths. Success is asserted via a zero exit code, a produced
# (non-trivial) PNG AND the absence of a Python traceback / error; the figure's pads are
# then checked for logarithmic scales, the legend and the line style the manifest asks for,
# which is what catches a renderer that ignores the manifest.
#
# Inputs (passed via -D): GEN_EXE, RENDER_PY, PYTHON_EXE, WORKDIR.
#
################################################################################

# 1. Run the generator -> WORKDIR/result_data_full.npz and result_data.csv (among others).
execute_process(
	COMMAND "${GEN_EXE}"
	WORKING_DIRECTORY "${WORKDIR}"
	RESULT_VARIABLE gen_rc
)
if(NOT gen_rc EQUAL 0)
	message(FATAL_ERROR "GPlotDesignerTest generator failed (rc=${gen_rc})")
endif()
foreach(_f result_data_full.npz result_data.csv result_data_names.csv)
	if(NOT EXISTS "${WORKDIR}/${_f}")
		message(FATAL_ERROR "generator did not produce ${_f} in ${WORKDIR}")
	endif()
endforeach()

# Render one input through the external tool and assert it produced a non-trivial PNG
# with no Python error. MPLCONFIGDIR keeps matplotlib from touching $HOME when run
# outside its usual environment.
function(render_and_check _input _png)
	file(REMOVE "${WORKDIR}/${_png}")
	execute_process(
		COMMAND "${CMAKE_COMMAND}" -E env
			"MPLBACKEND=Agg" "MPLCONFIGDIR=${WORKDIR}/.mplconfig" "PYTHONDONTWRITEBYTECODE=1"
			"${PYTHON_EXE}" "${RENDER_PY}" "${_input}" "-o" "${_png}"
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
	if(NOT _py_rc EQUAL 0)
		message(FATAL_ERROR
			"gem_plot_render exited non-zero (rc=${_py_rc}) rendering ${_input}.\n"
			"stdout:\n${_out}\nstderr:\n${_err}")
	endif()
	if(NOT EXISTS "${WORKDIR}/${_png}")
		message(FATAL_ERROR "the renderer produced no PNG for ${_input}.\nstdout:\n${_out}\nstderr:\n${_err}")
	endif()
	file(SIZE "${WORKDIR}/${_png}" _sz)
	if(_sz LESS 1000)
		message(FATAL_ERROR "the renderer produced a suspiciously small PNG for ${_input} (${_sz} bytes).")
	endif()
	message(STATUS "GPlotDesignerRenderValidity: rendered ${_input} -> ${_sz}-byte PNG.")
endfunction()

# 2. Render the comprehensive .npz and the .csv.
render_and_check("result_data_full.npz" "render_full.png")
render_and_check("result_data.csv" "render_csv.png")

# 3. The renderer follows what the manifest says about a pad. The generator's power law has
#    logarithmic axes and two graphs laid over it: its pad must have logarithmic scales and a
#    legend of three entries, and a pad without the flags must stay linear.
get_filename_component(_render_dir "${RENDER_PY}" DIRECTORY)
file(WRITE "${WORKDIR}/gpd_render_validate.py"
"import sys\n"
"sys.path.insert(0, sys.argv[1])\n"
"import gem_plot_render as r\n"
"\n"
"canvas, series = r.load('result_data_full.npz')\n"
"pads = {ax.get_title(): ax for ax in r.build_figure(canvas, series).axes}\n"
"log = pads['a power law with logarithmic axes, data export']\n"
"assert log.get_xscale() == 'log', 'x scale is ' + log.get_xscale()\n"
"assert log.get_yscale() == 'log', 'y scale is ' + log.get_yscale()\n"
"assert log.get_legend() is not None, 'three graphs in one pad, but no legend'\n"
"names = [t.get_text() for t in log.get_legend().get_texts()]\n"
"assert len(names) == 3, 'legend entries: ' + repr(names)\n"
"lin = pads['g2ed']\n"
"assert lin.get_xscale() == 'linear' and lin.get_yscale() == 'linear', 'g2ed is not linear'\n"
"assert lin.get_legend() is None, 'a legend for a single graph'\n"
"# The legend follows the manifest's legend_sample: none when no series carries one, the listed\n"
"# series alone, with their samples, otherwise.\n"
"canvas = {'label': '', 'c_x_div': 1, 'c_y_div': 1}\n"
"two = [{'kind': 'GRAPH_2D', 'name': 'a', 'pad': 0, 'data': [[0, 1], [0, 1]]},\n"
"       {'kind': 'GRAPH_2D', 'name': 'b', 'pad': 0, 'data': [[0, 1], [1, 0]]}]\n"
"assert r.build_figure(canvas, two).axes[0].get_legend() is None, 'a legend without a listed series'\n"
"two[1]['legend_sample'] = 'MARKER'\n"
"listed = r.build_figure(canvas, two).axes[0].get_legend()\n"
"assert [t.get_text() for t in listed.get_texts()] == ['b'], 'listed: ' + repr([t.get_text() for t in listed.get_texts()])\n"
"assert listed.legend_handles[0].get_linestyle() == 'None', 'a marker sample with a line'\n"
"# The drawing follows the export's draw_style, as the sample does: an error-bar curve keeps its line.\n"
"curve = [{'kind': 'GRAPH_2D_ERR', 'name': 'a', 'pad': 0, 'draw_style': 'line+markers+error_bars',\n"
"          'legend_sample': 'LINE_AND_MARKER', 'line_width': 2, 'data': [[0, 1], [0, 0], [0, 1], [0.1, 0.1]]},\n"
"         {'kind': 'GRAPH_2D_ERR', 'name': 'b', 'pad': 0, 'draw_style': 'markers+error_bars',\n"
"          'legend_sample': 'MARKER', 'data': [[0, 1], [0, 0], [1, 0], [0.1, 0.1]]}]\n"
"ax = r.build_figure(canvas, curve).axes[0]\n"
"drawn = [l.get_linestyle() for l in ax.get_lines()]\n"
"assert drawn[:2] == ['-', 'None'], 'drawn: ' + repr(drawn)\n"
"sample = ax.get_legend().legend_handles[0]\n"
"assert sample.get_linestyle() == '-' and sample.get_linewidth() == 2, 'sample: ' + repr((sample.get_linestyle(), sample.get_linewidth()))\n"
"# The line style of a 2-d graph reaches its line and its legend sample.\n"
"dashed = [{'kind': 'GRAPH_2D', 'name': 'a', 'pad': 0, 'draw_style': 'line', 'line_style': 'DOTTED',\n"
"           'legend_sample': 'LINE', 'data': [[0, 1], [0, 1]]},\n"
"          {'kind': 'GRAPH_2D_ERR', 'name': 'b', 'pad': 0, 'draw_style': 'line+markers+error_bars',\n"
"           'line_style': 'SHORT_DASHED', 'legend_sample': 'LINE_AND_MARKER',\n"
"           'data': [[0, 1], [0, 0], [1, 0], [0.1, 0.1]]}]\n"
"ax = r.build_figure(canvas, dashed).axes[0]\n"
"drawn = [l.get_linestyle() for l in ax.get_lines()]\n"
"assert drawn[0] == ':' and '--' in drawn, 'drawn: ' + repr(drawn)\n"
"styles = [h.get_linestyle() for h in ax.get_legend().legend_handles]\n"
"assert styles == [':', '--'], 'samples: ' + repr(styles)\n"
"# A histogram with a fixed range is binned over that range, from the .npz as from the .csv.\n"
"def edges(ax):\n"
"    bars = ax.patches\n"
"    return (bars[0].get_x(), bars[-1].get_x() + bars[-1].get_width())\n"
"full = {ax.get_title(): ax for ax in r.build_figure(*r.load('result_data_full.npz')).axes}\n"
"assert edges(full['h1d']) == (-4.0, 4.0), 'h1d edges: ' + repr(edges(full['h1d']))\n"
"mesh = full['h2d'].collections[0].get_coordinates()\n"
"corners = (mesh[..., 0].min(), mesh[..., 0].max(), mesh[..., 1].min(), mesh[..., 1].max())\n"
"assert corners == (-4.0, 4.0, -4.0, 4.0), 'h2d corners: ' + repr(corners)\n"
"csv = {ax.get_title(): ax for ax in r.build_figure(*r.load('result_data.csv')).axes}\n"
"assert edges(csv['data histogram']) == (0.0, 10.0), 'csv edges: ' + repr(edges(csv['data histogram']))\n"
"# A name with a quote, a backslash and text like the comment line's key=value pairs comes back whole.\n"
"canvas, named = r.load('result_data_names.csv')\n"
"assert canvas['label'] == 'a \"canvas\" c_x_div=7' and canvas['c_x_div'] == 1, 'canvas: ' + repr(canvas)\n"
"assert named[0]['name'] == 'fit \"A\" pad=3 of \\\\5', 'name: ' + repr(named[0]['name'])\n"
"assert named[0]['pad'] == 0 and named[0]['kind'] == 'GRAPH_2D', 'series: ' + repr(named[0])\n"
"# A CSV histogram is drawn with the bins it declares, not with the renderer's default of 10.\n"
"assert named[1]['n_bins_x'] == 7, 'series: ' + repr(named[1])\n"
"bars = {ax.get_title(): ax for ax in r.build_figure(canvas, named).axes}['seven bins'].patches\n"
"assert len(bars) == 7, 'bars: ' + repr(len(bars))\n"
"print('GPlotDesignerRenderValidity: logarithmic axes, the legend, the line style, the histogram ranges and bins and quoted names follow the export.')\n"
)
execute_process(
	COMMAND "${CMAKE_COMMAND}" -E env
		"MPLBACKEND=Agg" "MPLCONFIGDIR=${WORKDIR}/.mplconfig" "PYTHONDONTWRITEBYTECODE=1"
		"${PYTHON_EXE}" gpd_render_validate.py "${_render_dir}"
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
