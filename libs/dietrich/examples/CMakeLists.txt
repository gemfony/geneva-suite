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
#
# Small, self-contained demos illustrating the Dietrich plotting library for the
# manual. Each is a single .cpp that writes one or more plot scripts / data files
# to the working directory. They use only the standard library for any sample
# data, so they link ONLY the dietrich + common libraries (dietrich is a leaf peer
# on common -- never hap / courtier / geneva).
################################################################################

# DIETRICH_EXAMPLE(<name> <files> <text>): the program dietrich_<name> of <name>.cpp and its test
# (RunExample.cmake): it must end with status 0 and write every file the examples README names for it,
# each holding <text>, the name of one of its plots. Every run takes well under a second.
FUNCTION(DIETRICH_EXAMPLE _ex _files _label)
	GEM_ADD_PROGRAM(dietrich_${_ex} LIBRARY dietrich SOURCES ${_ex}.cpp INSTALL examples/dietrich)
	GEM_REGISTER_TEST(dietrich_${_ex} LIBRARY dietrich KIND example SIZE S
		COMMAND ${CMAKE_COMMAND}
			-DEXE=$<TARGET_FILE:dietrich_${_ex}>
			-DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/run/${_ex}
			-DFILES=${_files}
			-DLABEL=${_label}
			-P ${CMAKE_CURRENT_SOURCE_DIR}/RunExample.cmake)
ENDFUNCTION()

# The GDataLog API: one series -> every backend
DIETRICH_EXAMPLE(quickstart
	"quickstart.C,quickstart.gp,quickstart.py,quickstart.m,quickstart.csv" "sin(x)")
# One multi-pad canvas: graphs + histograms
DIETRICH_EXAMPLE(gallery "gallery.C,gallery.py,gallery.m" "2-d Gaussian")
# A primary and an overlay series; CURVE vs SCATTER plot modes
DIETRICH_EXAMPLE(overlays "overlays.C,overlays.gp" "fit: 2 sin(x)")
# Formula-driven functions (ROOT-only capability)
DIETRICH_EXAMPLE(functions "functions.C" "cos(x)*sin(y)")
# The CSV and NPZ backends for the external renderer
DIETRICH_EXAMPLE(external_render "exported.csv,exported.npz" "y = x^2")
# A marker with a label: a curve with its minimum marked
DIETRICH_EXAMPLE(markers "markers.C,markers.gp,markers.py,markers.m,markers.csv"
	"f(x) = (x - 1)^2 + 0.5")
