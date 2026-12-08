################################################################################
#
# Driver for the GDataLogOctaveValidity ctest. It confirms that the Octave /
# MATLAB script dietrich writes (via the OCTAVE backend) is VALID, RENDERING
# input by running it through the real `octave` and checking the rendered artifact.
#
# The generated script is terminal-agnostic (it builds the figure but does NOT call
# print / saveas); this driver prepends a headless setup (invisible figures + the
# gnuplot graphics toolkit when available, so no X display is needed) and appends a
# `print('-dpng', 'figure_oct.png')`. Success is asserted via a zero exit code, a produced
# (non-trivial) PNG AND the absence of an Octave error in stderr; a probe after the print
# then checks every legend against the line objects of its axes, which is what catches an
# backend whose legend names nothing the figure draws.
#
# Inputs (passed via -D): GEN_EXE, OCTAVE_EXE, WORKDIR.
#
################################################################################

include("${CMAKE_CURRENT_LIST_DIR}/FigureValidityCommon.cmake")

# 1. Run the generator -> WORKDIR/result.m (it also writes result.C / result.gp / result.py).
figure_run_generator(result.m)

# 2. Build a probe script: a headless preamble (invisible figures + the gnuplot toolkit
#    when present, both no-ops when unsupported), the generated terminal-agnostic body,
#    then a print of a known PNG.
file(READ "${WORKDIR}/result.m" _script)
#    After the print the probe checks every legend against what the gnuplot toolkit can key: it
#    keys line objects only, so every text of a legend must name a line object of its axes (a
#    sample drawn as a patch was silently dropped from the key).
set(_legend_probe [=[
lines_ = findobj(gcf, 'Type', 'line');
shown_ = get(lines_, 'displayname');
if ischar(shown_), shown_ = {shown_}; end
for leg_ = findobj(gcf, 'Tag', 'legend')'
   names_ = get(leg_, 'string');
   if ischar(names_), names_ = {names_}; end
   keyed_ = 0;
   for k_ = 1:numel(names_)
      if any(strcmp(shown_, names_{k_})), keyed_ = keyed_ + 1; end
   end
   printf('FIG-OCT-LEGEND %d %d\n', numel(names_), keyed_);
end
% The generator marks one point of a 2-d and one of a 3-d pad with a labelled star
stars_ = numel(findobj(gcf, 'Type', 'line', 'Marker', 'p'));
labels_ = 0;
for t_ = findobj(gcf, 'Type', 'text')'
   if any(strcmp(strtrim(get(t_, 'string')), {'maximum', 'start'})), labels_ = labels_ + 1; end
end
printf('FIG-OCT-MARKERS %d %d\n', stars_, labels_);
]=])
file(WRITE "${WORKDIR}/figure_oct_validate.m"
	"set(0, 'defaultfigurevisible', 'off');\ntry; graphics_toolkit('gnuplot'); catch; end;\n${_script}\nprint('-dpng', 'figure_oct.png');\n${_legend_probe}")
file(REMOVE "${WORKDIR}/figure_oct.png")

# 3. Run it through octave headless (no window system needed).
execute_process(
	COMMAND "${OCTAVE_EXE}" --norc --no-window-system figure_oct_validate.m
	WORKING_DIRECTORY "${WORKDIR}"
	RESULT_VARIABLE _oct_rc
	OUTPUT_VARIABLE _out
	ERROR_VARIABLE _err
	TIMEOUT 300
)

# 4. Reject an Octave error even if it somehow still produced a PNG: an octave error /
#    parse-error line means the script did not render cleanly. The match is line-anchored
#    so a benign environment line (e.g. "Fontconfig error:") is not mistaken for one.
#
#    Octave can also emit "error: ignoring const execution_exception& while preparing to
#    exit" from its at-exit cleanup -- e.g. when the gnuplot toolkit tears down its pipe in
#    a headless or polluted-FONTCONFIG environment. That message is benign: it appears AFTER
#    a successful render, octave still exits 0, and the PNG below is produced. So it must not
#    be mistaken for a script error. Strip that one known line before the check; a genuine
#    render error still surfaces as a different error:/parse error: line, a non-zero exit
#    code (step 5), or a missing/too-small PNG.
string(REGEX REPLACE "[^\n]*ignoring const execution_exception[^\n]*(\n|$)" "" _err_check "${_err}")
if(_err_check MATCHES "(^|\n)error:" OR _err_check MATCHES "(^|\n)parse error:")
	message(FATAL_ERROR
		"octave reported an error while running the generated script.\n"
		"stdout:\n${_out}\nstderr:\n${_err}")
endif()

# 5. Validate via both octave's exit code and the rendered artifact.
figure_check_picture(octave "${_oct_rc}" figure_oct.png "${_out}" "${_err}")
# 6. Every text of every legend names a line object, which the gnuplot toolkit keys.
string(REGEX MATCHALL "FIG-OCT-LEGEND [0-9]+ [0-9]+" _legends "${_out}")
if(NOT _legends)
	message(FATAL_ERROR "octave reported no legend, but the generated script has pads with one.\nstdout:\n${_out}")
endif()
foreach(_legend IN LISTS _legends)
	string(REGEX REPLACE "FIG-OCT-LEGEND ([0-9]+) ([0-9]+)" "\\1" _names "${_legend}")
	string(REGEX REPLACE "FIG-OCT-LEGEND ([0-9]+) ([0-9]+)" "\\2" _keyed "${_legend}")
	if(NOT _names EQUAL _keyed)
		message(FATAL_ERROR "A legend names ${_names} series but only ${_keyed} line objects carry them; the others never reach the gnuplot toolkit's key.\nstdout:\n${_out}")
	endif()
endforeach()
if(NOT _out MATCHES "FIG-OCT-MARKERS 2 2")
	string(REGEX MATCH "FIG-OCT-MARKERS [0-9]+ [0-9]+" _markers "${_out}")
	message(FATAL_ERROR "Octave drew other markers than the generator marked (want \"FIG-OCT-MARKERS 2 2\": "
		"stars, labels), got \"${_markers}\".\nstdout:\n${_out}")
endif()
message(STATUS "GDataLogOctaveValidity: octave rendered a ${FIGURE_PICTURE_SIZE}-byte PNG from the generated script.")
