################################################################################
#
# Driver for the GDataLogRootValidity ctest. It confirms that the ROOT macro
# dietrich writes is VALID ROOT input by feeding it to the real ROOT
# interpreter (headless, via xvfb-run) and checking the rendered artifact.
#
# ROOT must touch a display even in batch mode on this host, hence xvfb-run; and its
# headless teardown returns a non-zero exit code AFTER a successful render, so this
# driver validates the produced PDF rather than ROOT's exit status.
#
# Inputs (passed via -D): GEN_EXE, ROOT_EXE, XVFB_RUN, WORKDIR.
#
################################################################################

include("${CMAKE_CURRENT_LIST_DIR}/FigureValidityCommon.cmake")

# 1. Run the generator -> WORKDIR/result.C
figure_run_generator(result.C)

# 2. Build a probe macro: the generated macro with a SaveAs + sentinel inserted before
#    its final closing brace (so a successful render leaves a verifiable artifact). The probe also
#    reports, for every sub-pad of the graph pad in order, the legend ROOT drew: the number of its
#    entries ("FIG-PAD-LEGEND n", or "none"), and an entry with a blank text, without an object or
#    with the object of an earlier entry ("FIG-LEGEND-BAD ..."). Step 5 compares the numbers with
#    the entries the macro adds per pad (legend->AddEntry(...)). For a legend placed in a corner (a fixed text size) it reports
#    whether each label fits into the box. It also counts the markers ROOT drew in the sub-pads:
#    the filled stars of 2-d pads (TMarker, style 29), the open stars of 3-d pads (TPolyMarker3D,
#    style 30) and their labels ("FIG-MARKERS n2d n3d nlabels"); the generator marks one point of
#    each and labels both. It counts the points, filled bins and markers of 2-d pads that lie outside
#    their pad's frame ("FIG-HIDDEN n of m"); there must be none.
file(READ "${WORKDIR}/result.C" _macro)
string(FIND "${_macro}" "}" _last_brace REVERSE)
if(_last_brace LESS 0)
	message(FATAL_ERROR "result.C has no closing brace -- unexpected generator output")
endif()
string(SUBSTRING "${_macro}" 0 ${_last_brace} _head)
set(_legend_probe [=[
   {
      TIter l1(cc->GetListOfPrimitives());
      while(TObject *o1 = l1()) {
         TPad *p1 = dynamic_cast<TPad *>(o1); if(!p1) continue;
         TIter l2(p1->GetListOfPrimitives());
         while(TObject *o2 = l2()) {
            TPad *p2 = dynamic_cast<TPad *>(o2); if(!p2) continue;
            TLegend *l = nullptr;
            TIter l3(p2->GetListOfPrimitives());
            while(TObject *o3 = l3()) {
               if(TLegend *candidate = dynamic_cast<TLegend *>(o3)) l = candidate;
            }
            if(!l) { printf("FIG-PAD-LEGEND none\n"); continue; }
            printf("FIG-PAD-LEGEND %d\n", l->GetListOfPrimitives()->GetSize());
            TList seen;
            TIter l4(l->GetListOfPrimitives());
            while(TObject *o4 = l4()) {
               TLegendEntry *e = static_cast<TLegendEntry *>(o4);
               if(TString(e->GetLabel()).Strip(TString::kBoth).IsNull()) printf("FIG-LEGEND-BAD blank text\n");
               if(!e->GetObject() && TString(e->GetOption()).Length() > 0) printf("FIG-LEGEND-BAD no object for %s\n", e->GetLabel());
               else if(!e->GetObject()) {} // a note without a sample (a crowded band's last row)
               else if(seen.FindObject(e->GetObject())) printf("FIG-LEGEND-BAD %s repeats an object\n", e->GetLabel());
               else seen.Add(e->GetObject());
               if(e->GetObject()) printf("FIG-ENTRY %s %s\n", e->GetOption(), e->GetObject()->GetName());
            }
            // A legend that grew for a long label stays within the frame's width, left of a palette;
            // a legend outside the frame (in the pad's right margin) lies wholly right of the frame,
            // within the pad.
            if(l->GetX1NDC() >= 1. - p2->GetRightMargin() - 1e-9) {
               if(l->GetX2NDC() > 1. + 1e-9) printf("FIG-LEGEND-OUTSIDE %g\n", l->GetX2NDC());
               printf("FIG-LEGEND-BESIDE-FRAME\n");
            }
            else if(l->GetX2NDC() > 1. - p2->GetRightMargin() + 1e-9) printf("FIG-LEGEND-OUTSIDE %g\n", l->GetX2NDC());
            { // the points of the pad's graphs under the legend's box (and along their lines)
               p2->cd();
               const double ux1 = p2->GetX1() + l->GetX1NDC() * (p2->GetX2() - p2->GetX1());
               const double ux2 = p2->GetX1() + l->GetX2NDC() * (p2->GetX2() - p2->GetX1());
               const double uy1 = p2->GetY1() + l->GetY1NDC() * (p2->GetY2() - p2->GetY1());
               const double uy2 = p2->GetY1() + l->GetY2NDC() * (p2->GetY2() - p2->GetY1());
               int covered = 0;
               TIter l6(p2->GetListOfPrimitives());
               while(TObject *o6 = l6()) {
                  TGraph *g = dynamic_cast<TGraph *>(o6); if(!g || p2->GetView()) continue;
                  for(int i = 0; i < g->GetN(); ++i) {
                     for(int k = 0; k <= (i + 1 < g->GetN() ? 20 : 0); ++k) { // the point, and along to the next
                        double x = g->GetX()[i], y = g->GetY()[i];
                        if(k > 0) { const double t = k / 20.; x += t * (g->GetX()[i + 1] - x); y += t * (g->GetY()[i + 1] - y); }
                        if(p2->GetLogx()) x = TMath::Log10(x);
                        if(p2->GetLogy()) y = TMath::Log10(y);
                        if(x >= ux1 && x <= ux2 && y >= uy1 && y <= uy2) ++covered;
                     }
                  }
               }
               printf("FIG-PAD-COVERED %d\n", covered);
            }
            if(l->GetTextSize() <= 0.) continue; // ROOT sizes the text to the box itself
            // The floor of a placed legend's text: 0.035, and 0.025 in the crowded band of a 3-d pad
            // (six or seven rows; the band alone starts at the pad's left edge).
            const double floor_size = (p2->GetView() && l->GetX1NDC() < 0.05 && l->GetListOfPrimitives()->GetSize() > 5) ? 0.025 : 0.035;
            if(l->GetTextSize() < floor_size - 1e-9) printf("FIG-PLACED-SMALL %g\n", l->GetTextSize());
            if(p2->GetView() && l->GetListOfPrimitives()->GetSize() > 5) printf("FIG-CROWDED-BAND %d\n", l->GetListOfPrimitives()->GetSize());
            p2->cd();
            const double room = (l->GetX2NDC() - l->GetX1NDC()) * (1. - l->GetMargin());
            TIter l5(l->GetListOfPrimitives());
            while(TObject *o5 = l5()) {
               TLatex label(0., 0., static_cast<TLegendEntry *>(o5)->GetLabel());
               label.SetTextFont(l->GetTextFont());
               label.SetTextSize(l->GetTextSize());
               const double width = label.GetXsize() / (p2->GetX2() - p2->GetX1());
               printf("FIG-PLACED-LABEL %s\n", width > room ? "overflows" : "fits");
            }
         }
      }
   }
]=])
set(_frame_probe [=[
   { // the points of the graphs and the filled bins of the histograms outside the frame of a 2-d pad
      int hidden = 0, seen = 0;
      TIter l1(cc->GetListOfPrimitives());
      while(TObject *o1 = l1()) {
         TPad *p1 = dynamic_cast<TPad *>(o1); if(!p1) continue;
         TIter l2(p1->GetListOfPrimitives());
         while(TObject *o2 = l2()) {
            TPad *p2 = dynamic_cast<TPad *>(o2); if(!p2 || p2->GetView()) continue;
            const double air = 1e-9 * (p2->GetUxmax() - p2->GetUxmin() + p2->GetUymax() - p2->GetUymin());
            const auto check = [&](double x, double y) {
               if((p2->GetLogx() && x <= 0.) || (p2->GetLogy() && y <= 0.)) return; // no place on the axis
               if(p2->GetLogx()) x = TMath::Log10(x);
               if(p2->GetLogy()) y = TMath::Log10(y);
               ++seen;
               if(x < p2->GetUxmin() - air || x > p2->GetUxmax() + air || y < p2->GetUymin() - air || y > p2->GetUymax() + air) ++hidden;
            };
            TIter l3(p2->GetListOfPrimitives());
            while(TObject *o3 = l3()) {
               if(TGraph *g = dynamic_cast<TGraph *>(o3)) {
                  for(int i = 0; i < g->GetN(); ++i) check(g->GetX()[i], g->GetY()[i]);
               }
               if(TMarker *m = dynamic_cast<TMarker *>(o3)) check(m->GetX(), m->GetY());
               TH1 *h = dynamic_cast<TH1 *>(o3);
               if(!h || h->GetEntries() == 0) continue;
               for(int i = 1; i <= h->GetNbinsX(); ++i) {
                  for(int j = 1; j <= h->GetNbinsY(); ++j) {
                     const double content = h->GetBinContent(h->GetBin(i, j));
                     if(content == 0.) continue;
                     check(h->GetXaxis()->GetBinCenter(i), h->GetDimension() == 1 ? content : h->GetYaxis()->GetBinCenter(j));
                  }
               }
            }
         }
      }
      printf("FIG-HIDDEN %d of %d\n", hidden, seen);
   }
]=])
set(_marker_probe [=[
   {
      int stars_2d = 0, stars_3d = 0, labels = 0;
      TIter l1(cc->GetListOfPrimitives());
      while(TObject *o1 = l1()) {
         TPad *p1 = dynamic_cast<TPad *>(o1); if(!p1) continue;
         TIter l2(p1->GetListOfPrimitives());
         while(TObject *o2 = l2()) {
            TPad *p2 = dynamic_cast<TPad *>(o2); if(!p2) continue;
            TIter l3(p2->GetListOfPrimitives());
            while(TObject *o3 = l3()) {
               if(TMarker *m = dynamic_cast<TMarker *>(o3); m && m->GetMarkerStyle() == 29) ++stars_2d;
               if(TPolyMarker3D *m = dynamic_cast<TPolyMarker3D *>(o3); m && m->GetMarkerStyle() == 30) ++stars_3d;
               if(TLatex *t = dynamic_cast<TLatex *>(o3)) {
                  const TString text = TString(t->GetTitle()).Strip(TString::kBoth);
                  if(text == "maximum" || text == "start") ++labels;
               }
            }
         }
      }
      printf("FIG-MARKERS %d %d %d\n", stars_2d, stars_3d, labels);
   }
]=])
file(WRITE "${WORKDIR}/figure_validate.C"
	"${_head}   cc->SaveAs(\"figure_validated.pdf\");\n${_legend_probe}${_marker_probe}${_frame_probe}   printf(\"FIG-ROOT-VALID\\n\");\n}\n")
file(REMOVE "${WORKDIR}/figure_validated.pdf")

# 3. Run it through ROOT headless.
execute_process(
	COMMAND "${XVFB_RUN}" -a "${ROOT_EXE}" -l -b -q figure_validate.C
	WORKING_DIRECTORY "${WORKDIR}"
	OUTPUT_VARIABLE _out
	ERROR_VARIABLE _err
	TIMEOUT 300
)

# 4. Validate via the rendered artifact (NOT ROOT's exit code -- see header note).
if(NOT EXISTS "${WORKDIR}/figure_validated.pdf")
	message(FATAL_ERROR
		"ROOT did not render the generated macro -- it is not valid ROOT input.\n"
		"stdout:\n${_out}\nstderr:\n${_err}")
endif()
file(SIZE "${WORKDIR}/figure_validated.pdf" _sz)
if(_sz LESS 1000)
	message(FATAL_ERROR "ROOT produced a suspiciously small PDF (${_sz} bytes); the macro likely did not render.")
endif()

# 4a. ROOT reports a bad call on an object (a wrong argument, a title set on a missing axis) as
#     "Error in <...>" or "Warning in <...>" and carries on, so the canvas is still saved. A clean
#     macro makes ROOT print neither, and the probe's sentinel shows that the interpreter ran the
#     macro to its last line.
if(_out MATCHES "(Error|Warning) in <" OR _err MATCHES "(Error|Warning) in <")
	message(FATAL_ERROR "ROOT complained about the generated macro.\nstdout:\n${_out}\nstderr:\n${_err}")
endif()
if(NOT _out MATCHES "FIG-ROOT-VALID")
	message(FATAL_ERROR "ROOT did not run the generated macro to its last line (no FIG-ROOT-VALID).\nstdout:\n${_out}\nstderr:\n${_err}")
endif()

# 4b. Each surface function names its z axis and keeps the title "y" on its y axis; a z title
#     set on the y axis instead leaves the z axis with its default title.
foreach(_surface "Schwefel function" "Noisy parabola")
	if(NOT _macro MATCHES "GetZaxis\\(\\)->SetTitle\\(\"${_surface}\"\\)")
		message(FATAL_ERROR "The surface '${_surface}' has no z axis title of that name in the macro.")
	endif()
	if(_macro MATCHES "GetYaxis\\(\\)->SetTitle\\(\"${_surface}\"\\)")
		message(FATAL_ERROR "The surface '${_surface}' names its y axis instead of its z axis.")
	endif()
endforeach()

# 5. Every pad shows the legend its code adds: as many entries as the pad's legend->AddEntry(...)
#    calls (a note without an object included), none where it has none, and no entry with a blank
#    text, without an object or repeating one. The pads are the macro's stretches that start with
#    graphPad->cd(N), in their order; the macro's semicolons and brackets are masked first, so that
#    the stretches form a CMake list. A pad whose frame leaves its legend a band of its own is the
#    one whose code moves its lowest datum to the band's top (new_lo).
string(REPLACE ";" "<semicolon>" _code "${_macro}")
string(REPLACE "[" "<open>" _code "${_code}")
string(REPLACE "]" "<close>" _code "${_code}")
string(REGEX REPLACE "graphPad->cd\\([0-9]+\\)" ";" _pads "${_code}")
list(POP_FRONT _pads)
set(_expected)
set(_rooms)
foreach(_pad IN LISTS _pads)
	string(REGEX MATCHALL "legend->AddEntry\\(" _adds "${_pad}")
	list(LENGTH _adds _n_adds)
	list(APPEND _expected ${_n_adds})
	if(_pad MATCHES "const double new_lo")
		list(APPEND _rooms 1)
	else()
		list(APPEND _rooms 0)
	endif()
endforeach()
string(REGEX MATCHALL "FIG-PAD-LEGEND [a-z0-9]+" _drawn "${_out}")
list(LENGTH _expected _n_expected)
list(LENGTH _drawn _n_drawn)
if(_n_expected EQUAL 0 OR _n_drawn LESS _n_expected)
	message(FATAL_ERROR "${_n_expected} pads described, ${_n_drawn} pads drawn.\nstdout:\n${_out}")
endif()
set(_n_legends 0)
foreach(_i RANGE 0 ${_n_drawn})
	if(_i EQUAL _n_drawn)
		break()
	endif()
	list(GET _drawn ${_i} _got)
	string(REGEX REPLACE "FIG-PAD-LEGEND " "" _got "${_got}")
	set(_want "none")
	if(_i LESS _n_expected)
		list(GET _expected ${_i} _want)
		if(_want EQUAL 0)
			set(_want "none")
		endif()
	endif()
	if(NOT _got STREQUAL _want)
		message(FATAL_ERROR "Pad ${_i}: the description gives its legend ${_want} entries, ROOT drew ${_got}.\nstdout:\n${_out}")
	endif()
	if(NOT _got STREQUAL "none")
		math(EXPR _n_legends "${_n_legends} + 1")
	endif()
endforeach()
if(_n_legends EQUAL 0)
	message(FATAL_ERROR "No pad of the generator has a legend; the check proves nothing.\nstdout:\n${_out}")
endif()
# Every entry ROOT drew has the option the macro adds it with (a line "l", markers "p", both "lp",
# a fill or a colour map "f") and the object it names, in order (the note has no object).
string(REGEX MATCHALL "legend->AddEntry\\([A-Za-z0-9_]+, [^\n]*, \"[a-z]+\"\\)" _adds "${_code}")
set(_entries_wanted)
foreach(_add IN LISTS _adds)
	string(REGEX REPLACE "legend->AddEntry\\(([A-Za-z0-9_]+), .*, \"([a-z]+)\"\\)" "\\2 \\1" _add
		"${_add}")
	# A marker of a 2-d pad (TMarker) has no name of its own; ROOT gives that of its class
	string(REGEX REPLACE "^p marker_[0-9]+_[0-9]+$" "p TMarker" _add "${_add}")
	list(APPEND _entries_wanted "${_add}")
endforeach()
string(REGEX MATCHALL "FIG-ENTRY [a-z]+ [A-Za-z0-9_]+" _entries_drawn "${_out}")
string(REGEX REPLACE "FIG-ENTRY " "" _entries_drawn "${_entries_drawn}")
if(NOT _entries_wanted)
	message(FATAL_ERROR "The macro adds no legend entry; the check proves nothing.")
endif()
if(NOT _entries_wanted STREQUAL _entries_drawn)
	message(FATAL_ERROR "The legend entries ROOT drew are not the ones the macro adds.\nadded: ${_entries_wanted}\ndrawn: ${_entries_drawn}")
endif()
if(_out MATCHES "FIG-LEGEND-OUTSIDE")
	message(FATAL_ERROR "A legend reaches beyond the pad's frame (over a palette).\nstdout:\n${_out}")
endif()
# The generator places one legend outside the frame: ROOT must draw it right of the narrowed frame.
if(NOT _out MATCHES "FIG-LEGEND-BESIDE-FRAME")
	message(FATAL_ERROR "No legend lies right of its pad's frame, but the generator places one there.\nstdout:\n${_out}")
endif()
if(_out MATCHES "FIG-LEGEND-BAD")
	message(FATAL_ERROR "A legend has a bad entry.\nstdout:\n${_out}")
endif()
# A pad whose frame leaves its legend a band of its own has no data under the legend: no point and
# no stretch of a line (the probe reports one count per legend, in the order of the pads).
set(_entry_counts ${_expected})
string(REGEX MATCHALL "FIG-PAD-COVERED [0-9]+" _covered "${_out}")
set(_legend_index 0)
set(_checked_rooms 0)
list(LENGTH _rooms _n_rooms)
if(_n_rooms GREATER 0)
	math(EXPR _last_room "${_n_rooms} - 1")
	foreach(_i RANGE 0 ${_last_room})
		list(GET _entry_counts ${_i} _count)
		if(_count EQUAL 0)
			continue()
		endif()
		list(GET _rooms ${_i} _room)
		list(GET _covered ${_legend_index} _cov)
		math(EXPR _legend_index "${_legend_index} + 1")
		if(_room STREQUAL "1")
			math(EXPR _checked_rooms "${_checked_rooms} + 1")
			if(NOT _cov STREQUAL "FIG-PAD-COVERED 0")
				message(FATAL_ERROR "Pad ${_i} leaves its legend a band of its own, yet ${_cov} samples of its data lie under the legend.\nstdout:\n${_out}")
			endif()
		endif()
	endforeach()
endif()
if(_checked_rooms EQUAL 0)
	message(FATAL_ERROR "No pad leaves its legend a band of its own; the check proves nothing.")
endif()
# A placed legend has a fixed text size; a label too long for its box at that size must be drawn
# smaller rather than run out of the box over the pad.
string(REGEX MATCHALL "FIG-PLACED-LABEL [a-z]+" _placed "${_out}")
if(NOT _placed)
	message(FATAL_ERROR "ROOT reported no label of a placed legend, but the generated macro has one.\nstdout:\n${_out}")
endif()
if("FIG-PLACED-LABEL overflows" IN_LIST _placed)
	message(FATAL_ERROR "A label of a placed legend runs out of its box.\nstdout:\n${_out}")
endif()
# ... but no smaller than ROOT's default size of axis labels (LEGEND_MIN_TEXT_SIZE): a label that
# does not fit at that size widens the box.
if(NOT _out MATCHES "FIG-CROWDED-BAND 7")
	message(FATAL_ERROR "The generator's crowded 3-d band was not drawn with six series and a summing row.\nstdout:\n${_out}")
endif()
if(NOT _macro MATCHES "and 3 more")
	message(FATAL_ERROR "The macro has no summing row for the crowded band.\nstdout:\n${_out}")
endif()
# Every point, filled bin and marker of a 2-d pad lies in the pad's frame
if(NOT _out MATCHES "FIG-HIDDEN 0 of [1-9]")
	string(REGEX MATCH "FIG-HIDDEN [0-9]+ of [0-9]+" _hidden "${_out}")
	message(FATAL_ERROR "Points, bins or markers lie outside the frame of their pad: \"${_hidden}\".\nstdout:\n${_out}")
endif()
# The markers: one filled star with its label on a 2-d pad, one open star with its label on a 3-d pad
if(NOT _out MATCHES "FIG-MARKERS 1 1 2")
	string(REGEX MATCH "FIG-MARKERS [0-9]+ [0-9]+ [0-9]+" _markers "${_out}")
	message(FATAL_ERROR "ROOT drew other markers than the generator marked (want \"FIG-MARKERS 1 1 2\": "
		"2-d stars, 3-d stars, labels), got \"${_markers}\".\nstdout:\n${_out}")
endif()
if(_out MATCHES "FIG-PLACED-SMALL")
	message(FATAL_ERROR "A placed legend's text is smaller than the readable floor.\nstdout:\n${_out}")
endif()
message(STATUS "GDataLogRootValidity: ROOT rendered a ${_sz}-byte PDF from the generated macro; "
	"${_n_legends} legends, each as its description states.")
