/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/

#include "GPlotDetail.hpp"
#include "common/GChecks.hpp"
#include "common/GClassicStream.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GEnumerate.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <ios>
#include <locale>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, serialization helpers,
// exception types, makeMember, GClassicStream, ...); make them visible here without
// per-name qualification. This affects lookup only within Gem::Dietrich.
using namespace Gem::Common;

namespace {

/******************************************************************************/
/**
 * Escape a user-supplied string for safe inclusion inside a ROOT C-string literal (axis/plot/canvas
 * labels, TF1/TF2 formulae) or a // comment. Without this, a label containing a double quote,
 * backslash or newline would produce a non-compiling macro (or, inside a comment, inject code past
 * the comment). Only the C-string metacharacters are touched, so ROOT TLatex markup (\#frac, \#sqrt,
 * braces) passes through unchanged.
 */
std::string rootEscape(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for(char const c : in) {
        switch(c) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\r':
            break; // drop bare CRs
        default:
            out += c;
            break;
        }
    }
    return out;
}

/******************************************************************************/
/**
 * Builds the "// <marker>" ROOT comment for a data-set marker, or an empty string when no marker was
 * set. The graph and histogram plotters share it.
 *
 * @param ds_marker The (unescaped) data-set marker; may be empty
 * @return The escaped ROOT comment line content, or an empty string
 */
std::string dsMarkerComment(const std::string &ds_marker) {
    return ds_marker.empty() ? std::string{} : "// " + rootEscape(ds_marker);
}

/******************************************************************************/
/**
 * The ROOT colour of the n-th series of a pad that holds several: the primary plotter is series 0,
 * its overlays follow. ROOT draws every graph in black unless it is told otherwise; the other
 * backends choose their colours themselves.
 *
 * @param series The position of the series in its pad
 * @return A ROOT colour index
 */
int rootSeriesColour(std::size_t series) {
    static constexpr std::array<int, 8> COLOURS{4, 2, 8, 6, 7, 9, 28, 1}; // blue, red, green, ...
    return COLOURS.at(series % COLOURS.size());
}

/******************************************************************************/
/**
 * Emits the two ROOT lines that give a graph the colour of its series (line and marker).
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param obj The ROOT object variable name
 * @param series The position of the series in its pad
 */
void emitRootSeriesColour(
    std::ostream &s,
    const std::string &indent,
    const std::string &obj,
    std::size_t series
) {
    s << indent << obj << "->SetLineColor(" << rootSeriesColour(series) << ");" << '\n'
      << indent << obj << "->SetMarkerColor(" << rootSeriesColour(series) << ");" << '\n';
}

/******************************************************************************/
/**
 * Emits the ROOT line that gives an object the style of its line; a solid line, ROOT's default,
 * needs none. The values of LineStyle are ROOT's line styles.
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param obj The ROOT object variable name
 * @param line_style The style of the line
 */
void emitRootLineStyle(
    std::ostream &s,
    const std::string &indent,
    const std::string &obj,
    LineStyle line_style
) {
    if(line_style != LineStyle::STRAIGHT) {
        s << indent << obj << "->SetLineStyle(" << static_cast<int>(line_style) << ");" << '\n';
    }
}

/******************************************************************************/
/**
 * One entry of a ROOT legend: the entry of the description (GLegendEntry) together with the
 * name of the object in the script whose look its sample copies.
 */
struct RootLegendEntry {
    std::string object;  ///< the name of the series' object in the script
    std::string label;   ///< the text of the entry
    LegendSample sample; ///< what the sample shows
};

/**
 * @param sample A legend sample
 * @return ROOT's TLegend::AddEntry() option that draws it from the series' object
 */
std::string_view rootLegendOption(LegendSample sample) {
    switch(sample) {
    case LegendSample::LINE:
        return "l";
    case LegendSample::MARKER:
        return "p";
    case LegendSample::LINE_AND_MARKER:
        return "lp";
    case LegendSample::FILL:
    case LegendSample::COLOUR_MAP:
        return "f";
    }
    return "l";
}

/******************************************************************************/
/**
 * Emits the ROOT block that builds the legend of the current pad from its description
 * (PlotPad::legend): one AddEntry() per entry, in its order, with its text, and a
 * sample drawn from the series' own object as the description says -- a line, markers, both, the
 * series' fill, or, for a series drawn with a colour map, a box in the middle colour of the
 * palette (a small TGraph that is not drawn, for the sample alone). TPad::BuildLegend() is not used:
 * it makes an entry of every object with line, marker or fill attributes (a projected map alone
 * gave it hundreds of cells) and shows line, marker and fill for each.
 *
 * AUTO is ROOT's own placement on a 2-d pad, as BuildLegend() makes it: a box of 0.3 x 0.21 of the
 * pad, put by TPad::PlaceBox() at painting time where the drawn objects seem to leave room, with
 * its text sized to the box -- it does not guarantee to avoid data (FREEST, resolved before, does
 * from the data). On a 3-d
 * pad ROOT's placement sees only the pad's 2-d grid and put the box over the front-left axis;
 * there AUTO is the band at the top left (legendBox3D()). A corner puts the box of legendBox()
 * there.
 *
 * Every box but ROOT's own has a fixed text size, so that pads of one size show their legends
 * alike: LEGEND_TEXT_SIZE in a corner, legendTextSize3D() in the 3-d band. A label too long for the
 * box at that size would run out of it over the pad; then the legend is drawn smaller, just small
 * enough for its widest label (ROOT measures the labels), but never smaller than
 * LEGEND_MIN_TEXT_SIZE, ROOT's default size of axis labels (in a crowded band, its own size). Where
 * the widest label does not fit even at that size, the box grows instead, away from the side of
 * the pad it is placed at (a box at the left grows to the right, one at the right to the left),
 * at most to the pad's frame -- on a 3-d pad that keeps it left of the palette -- and the samples
 * keep their width. A label that does not fit even the grown box is shortened at its end and
 * marked with "...". The band of a 3-d pad shows at most LEGEND_3D_MAX_ROWS rows: with more series
 * the last row says how many more there are, without a sample.
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param position Where the legend lies
 * @param entries The entries (not empty)
 * @param three_d Whether the pad is a 3-d box (isThreeDimensional())
 */
// NOLINTNEXTLINE(readability-function-size) -- one ROOT block, emitted line by line in the order ROOT reads it
void emitRootLegend(
    std::ostream &s,
    const std::string &indent,
    LegendPosition position,
    const std::vector<RootLegendEntry> &entries,
    bool three_d
) {
    s << indent << "{ // the legend: one entry per series of the pad that carries a label" << '\n';
    const bool roots_own = position == LegendPosition::AUTO and not three_d;
    const bool band = position == LegendPosition::AUTO and three_d;
    // A crowded band: its first rows, and a last one that sums up the rest.
    const std::size_t shown = band ? std::min(entries.size(), LEGEND_3D_MAX_ROWS) : entries.size();
    const std::size_t listed = shown < entries.size() ? shown - 1 : shown;
    double box_x1 = 0.;
    double box_x2 = 0.;
    if(roots_own) {
        s << indent << "   TLegend *legend = new TLegend(0.3, 0.21); // placed by ROOT" << '\n';
    }
    else {
        const auto [x1, y1, x2, y2] =
            band ? legendBox3D(shown) : legendBox(position, entries.size());
        box_x1 = x1;
        box_x2 = x2;
        std::ostringstream box;
        box.imbue(std::locale::classic());
        box << "new TLegend(" << x1 << ", " << y1 << ", " << x2 << ", " << y2 << ");";
        std::ostringstream text_size;
        text_size.imbue(std::locale::classic());
        text_size << (band ? legendTextSize3D(shown) : LEGEND_TEXT_SIZE);
        s << indent << "   TLegend *legend = " << box.str()
          << (band ? " // a 3-d pad: the band at the top left" : "") << '\n'
          << indent << "   legend->SetTextSize(" << text_size.str() << ");" << '\n';
    }
    for(const auto &e : entries | std::views::take(listed)) {
        const std::string label = "\"" + rootEscape(e.label) + "\"";
        if(e.sample == LegendSample::COLOUR_MAP) {
            s << indent
              << "   { // a colour map: a box in the middle colour of the palette, a sample object "
                 "never drawn"
              << '\n'
              << indent << "      TGraph *sample = new TGraph();" << '\n'
              << indent << "      sample->SetName(\"sample\");" << '\n'
              << indent
              << "      sample->SetFillColor(gStyle->GetColorPalette(gStyle->GetNumberOfColors() / "
                 "2));"
              << '\n'
              << indent << "      sample->SetFillStyle(1001);" << '\n'
              << indent << "      sample->SetLineColor(0);" << '\n'
              << indent << "      legend->AddEntry(sample, " << label << ", \"f\");" << '\n'
              << indent << "   }" << '\n';
        }
        else {
            // The object is named after its variable, so that a reader of the drawn canvas can tell it.
            s << indent << "   " << e.object << "->SetName(\"" << e.object << "\");" << '\n'
              << indent << "   legend->AddEntry(" << e.object << ", " << label << ", \""
              << rootLegendOption(e.sample) << "\");" << '\n';
        }
        // What the description gives the entry, for a reader of the script that checks what ROOT
        // drew (the validity test of the plotting library).
        s << indent << "   // legend entry: " << Gem::Common::enumName(e.sample) << " "
          << (e.sample == LegendSample::COLOUR_MAP ? std::string("sample") : e.object) << '\n';
    }
    if(listed < entries.size()) {
        s << indent << "   legend->AddEntry((TObject *)nullptr, \"and " << (entries.size() - listed)
          << R"( more series", ""); // a note: no sample)" << '\n';
    }
    if(not roots_own) {
        // The room of a label is the box less the margin of the samples, and a little air. The
        // box is written out: the legend knows its coordinates in the pad only once it is painted.
        const bool grows_left = position == LegendPosition::TOP_RIGHT or
                                position == LegendPosition::BOTTOM_RIGHT or
                                position == LegendPosition::CENTER_RIGHT;
        std::ostringstream box;
        box.imbue(std::locale::classic());
        box << "const double x1 = " << box_x1 << ", x2 = " << box_x2
            << ", floor_size = " << (band ? legendTextSize3D(shown) : LEGEND_MIN_TEXT_SIZE) << ";";
        s << indent
          << "   { // labels too long for the box are drawn smaller, down to a readable size; then "
             "the box grows"
          << '\n'
          << indent << "      " << box.str() << '\n'
          << indent << "      const double sample_width = legend->GetMargin() * (x2 - x1);" << '\n'
          << indent << "      const double room = 0.95 * ((x2 - x1) - sample_width);" << '\n'
          << indent << "      const auto width_of = [&](const char *text, double size) {" << '\n'
          << indent << "         TLatex label(0., 0., text);" << '\n'
          << indent << "         label.SetTextFont(legend->GetTextFont());" << '\n'
          << indent << "         label.SetTextSize(size);" << '\n'
          << indent << "         return label.GetXsize() / (gPad->GetX2() - gPad->GetX1());" << '\n'
          << indent << "      };" << '\n'
          << indent << "      const auto widest_at = [&](double size) {" << '\n'
          << indent << "         double widest = 0.;" << '\n'
          << indent << "         TIter next_label(legend->GetListOfPrimitives());" << '\n'
          << indent
          << "         while(TLegendEntry *e = static_cast<TLegendEntry *>(next_label())) {" << '\n'
          << indent << "            widest = TMath::Max(widest, width_of(e->GetLabel(), size));"
          << '\n'
          << indent << "         }" << '\n'
          << indent << "         return widest;" << '\n'
          << indent << "      };" << '\n'
          << indent << "      double size = legend->GetTextSize();" << '\n'
          << indent << "      double widest = widest_at(size);" << '\n'
          << indent
          << "      for(int pass = 0; pass < 8 && widest > room && size > floor_size; ++pass) { // "
             "a font's width is not quite proportional to its size"
          << '\n'
          << indent << "         size = TMath::Max(floor_size, size * room / widest);" << '\n'
          << indent << "         widest = widest_at(size);" << '\n'
          << indent << "      }" << '\n'
          << indent << "      legend->SetTextSize(size);" << '\n'
          << indent
          << "      if(widest > room) { // too wide even at the smallest size: the box grows, the "
             "samples keep their width"
          << '\n'
          << indent << "         const double width = (widest / 0.95) + sample_width;" << '\n';
        if(grows_left) {
            s << indent << "         // at most to the frame's left edge" << '\n'
              << indent
              << "         legend->SetX1(TMath::Max(TMath::Min(x1, gPad->GetLeftMargin() + 0.01), "
                 "x2 - width));"
              << '\n'
              << indent << "         legend->SetMargin(sample_width / (x2 - legend->GetX1()));"
              << '\n';
        }
        else {
            s << indent << "         // at most to the frame's right edge, left of a palette"
              << '\n'
              << indent
              << "         legend->SetX2(TMath::Min(TMath::Max(x2, 1. - gPad->GetRightMargin() - "
                 "0.02), x1 + width));"
              << '\n'
              << indent << "         legend->SetMargin(sample_width / (legend->GetX2() - x1));"
              << '\n';
        }
        s << indent
          << "         // a label that does not fit even the grown box: shortened at its end, "
             "marked with \"...\""
          << '\n'
          << indent
          << "         const double grown_room = 0.95 * ((legend->GetX2() - legend->GetX1()) - "
             "sample_width);"
          << '\n'
          << indent << "         TIter next_long(legend->GetListOfPrimitives());" << '\n'
          << indent
          << "         while(TLegendEntry *e = static_cast<TLegendEntry *>(next_long())) {" << '\n'
          << indent << "            TString text = e->GetLabel();" << '\n'
          << indent << "            if(width_of(text.Data(), size) <= grown_room) continue;" << '\n'
          << indent
          << "            while(text.Length() > 1 && width_of((text + \"...\").Data(), size) > "
             "grown_room) text.Remove(text.Length() - 1);"
          << '\n'
          << indent << "            e->SetLabel((text + \"...\").Data());" << '\n'
          << indent << "         }" << '\n'
          << indent << "      }" << '\n'
          << indent << "   }" << '\n';
    }
    s << indent << "   legend->Draw();" << '\n' << indent << "}" << '\n';
}

/******************************************************************************/
/**
 * Emits what a ROOT pad needs to show a title set apart from the label of its first series
 * (GBasePlotter::setPadTitle()): ROOT takes a pad's title from the first object drawn into it,
 * the object whose title is also its legend entry. The emitted block runs after the legend has
 * been built (the legend keeps its own copy of each entry's text) and gives the first object
 * of the pad the pad's title.
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param title The title of the pad
 */
void emitRootPadTitle(std::ostream &s, const std::string &indent, const std::string &title) {
    s << indent << "{ // the title of the pad, apart from the label of its first series" << '\n'
      << indent << "   TIter next(gPad->GetListOfPrimitives());" << '\n'
      << indent << "   while(TObject *o = next()) {" << '\n'
      << indent << "      if(TNamed *n = dynamic_cast<TNamed *>(o)) {" << '\n'
      << indent << "         n->SetTitle(\"" << rootEscape(title) << "\");" << '\n'
      << indent << "         break;" << '\n'
      << indent << "      }" << '\n'
      << indent << "   }" << '\n'
      << indent << "   gPad->Modified();" << '\n'
      << indent << "}" << '\n';
}

/******************************************************************************/
/**
 * Emits what a ROOT pad with overlaid graphs needs after all of them are drawn: one frame that
 * holds every graph, and a legend. ROOT takes the frame from the first graph alone, so a graph
 * drawn "same" that reaches beyond it would be cut off. The emitted block looks at the graphs of
 * the current pad (it needs no names), takes in their points and their error bars, widens the
 * first one's frame by a twentieth -- by a factor on a logarithmic axis -- and, if the pad's
 * legend has entries, builds it (see emitRootLegend()).
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param position Where the legend lies (AUTO: where ROOT puts it)
 * @param entries The entries of the pad's legend (PlotPad::legend); none: the pad
 *        gets no legend
 * @param three_d Whether the pad is a 3-d box (isThreeDimensional()), for where AUTO puts the legend
 * @param room Whether the frame leaves a legend in a corner a band of its own below or above the
 *        data (GBasePlotter::setLegendRoom())
 */
void emitRootOverlayFrameAndLegend(
    std::ostream &s,
    const std::string &indent,
    LegendPosition position,
    const std::vector<RootLegendEntry> &entries,
    bool three_d,
    bool room = false
) {
    s << indent << "{ // one frame for all graphs of this pad"
      << (entries.empty() ? "" : ", and a legend") << '\n'
      << indent << "   TGraph *first = nullptr;" << '\n'
      << indent << "   double xlo = 0., xhi = 0., ylo = 0., yhi = 0.;" << '\n'
      << indent << "   TIter next(gPad->GetListOfPrimitives());" << '\n'
      << indent << "   while(TObject *o = next()) {" << '\n'
      << indent << "      TGraph *g = dynamic_cast<TGraph *>(o);" << '\n'
      << indent << "      if(!g || g->GetN() == 0) continue;" << '\n'
      << indent << "      double gxlo = 0., gxhi = 0., gylo = 0., gyhi = 0.;" << '\n'
      << indent << "      for(int i = 0; i < g->GetN(); ++i) {" << '\n'
      << indent
      << "         // the error bars belong into the frame (a graph without them reports -1)"
      << '\n'
      << indent << "         const double x = g->GetX()[i], y = g->GetY()[i];" << '\n'
      << indent << "         double xl = x - TMath::Max(0., g->GetErrorXlow(i));" << '\n'
      << indent << "         double yl = y - TMath::Max(0., g->GetErrorYlow(i));" << '\n'
      << indent << "         const double xh = x + TMath::Max(0., g->GetErrorXhigh(i));" << '\n'
      << indent << "         const double yh = y + TMath::Max(0., g->GetErrorYhigh(i));" << '\n'
      << indent << "         if(gPad->GetLogx() && xl <= 0.) xl = x; // no room below zero" << '\n'
      << indent << "         if(gPad->GetLogy() && yl <= 0.) yl = y;" << '\n'
      << indent << "         if(i == 0) { gxlo = xl; gxhi = xh; gylo = yl; gyhi = yh; continue; }"
      << '\n'
      << indent << "         gxlo = TMath::Min(gxlo, xl); gxhi = TMath::Max(gxhi, xh);" << '\n'
      << indent << "         gylo = TMath::Min(gylo, yl); gyhi = TMath::Max(gyhi, yh);" << '\n'
      << indent << "      }" << '\n'
      << indent << "      if(!first) { first = g; xlo = gxlo; xhi = gxhi; ylo = gylo; yhi = gyhi; }"
      << '\n'
      << indent << "      xlo = TMath::Min(xlo, gxlo); xhi = TMath::Max(xhi, gxhi);" << '\n'
      << indent << "      ylo = TMath::Min(ylo, gylo); yhi = TMath::Max(yhi, gyhi);" << '\n'
      << indent << "   }" << '\n'
      << indent << "   if(first) {" << '\n'
      << indent << "      if(gPad->GetLogx()) first->GetXaxis()->SetLimits(xlo / 1.1, xhi * 1.1);"
      << '\n'
      << indent
      << "      else first->GetXaxis()->SetLimits(xlo - 0.05 * (xhi - xlo), xhi + 0.05 * (xhi - "
         "xlo));"
      << '\n'
      << indent
      << "      if(gPad->GetLogy()) { first->SetMinimum(ylo / 1.1); first->SetMaximum(yhi * 1.1); }"
      << '\n'
      << indent
      << "      else { first->SetMinimum(ylo - 0.05 * (yhi - ylo)); first->SetMaximum(yhi + 0.05 * "
         "(yhi - ylo)); }"
      << '\n';
    const bool bottom =
        position == LegendPosition::BOTTOM_LEFT or position == LegendPosition::BOTTOM_RIGHT;
    const bool top = position == LegendPosition::TOP_LEFT or position == LegendPosition::TOP_RIGHT;
    if(room and not entries.empty() and not three_d and (bottom or top)) {
        // A band of the legend's own: the frame is extended so that the data lie above (or below)
        // the legend's box and a little air, whatever the data are.
        const auto [x1, y1, x2, y2] = legendBox(position, entries.size());
        std::ostringstream edge;
        edge.imbue(std::locale::classic());
        edge << (bottom ? y2 + 0.02 : y1 - 0.02);
        s << indent << "      { // the legend's band: no data under the legend, by construction"
          << '\n'
          << indent << "         const double edge = " << edge.str() << "; // of the pad" << '\n'
          << indent
          << "         const double r = (edge - gPad->GetBottomMargin()) / (1. - "
             "gPad->GetBottomMargin() - gPad->GetTopMargin());"
          << '\n'
          << indent << "         const bool log_y = gPad->GetLogy();" << '\n'
          << indent
          << "         const auto f = [&](double v) { return log_y ? TMath::Log10(v) : v; };"
          << '\n'
          << indent
          << "         const auto g = [&](double v) { return log_y ? TMath::Power(10., v) : v; };"
          << '\n'
          << indent
          << "         const double lo = f(first->GetMinimum()), hi = f(first->GetMaximum());"
          << '\n';
        if(bottom) {
            s << indent
              << "         const double new_lo = (f(ylo) - r * hi) / (1. - r); // the lowest datum "
                 "at the band's top"
              << '\n'
              << indent << "         if(new_lo < lo) first->SetMinimum(g(new_lo));" << '\n';
        }
        else {
            s << indent
              << "         const double new_hi = lo + ((f(yhi) - lo) / r); // the highest datum at "
                 "the band's bottom"
              << '\n'
              << indent << "         if(new_hi > hi) first->SetMaximum(g(new_hi));" << '\n';
        }
        s << indent << "      }" << '\n';
    }
    s << indent << "   }" << '\n';
    if(not entries.empty()) {
        emitRootLegend(s, indent + "   ", position, entries, three_d);
    }
    s << indent << "   gPad->Modified();" << '\n' << indent << "}" << '\n';
}

/******************************************************************************/
/**
 * Emits what a ROOT pad with a logarithmic axis needs after everything is drawn. ROOT labels a
 * logarithmic axis at the powers of ten only, so an axis that lies between two of them would
 * carry no number at all. For an axis of fewer than three decades the emitted block asks for the
 * labels in between and has them written out (300 instead of 3x10^2). It looks at the objects of
 * the current pad and needs no names.
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 */
void emitRootLogAxisLabels(std::ostream &s, const std::string &indent) {
    s << indent << "{ // a logarithmic axis over few decades: more labels, written out" << '\n'
      << indent << "   gPad->Update();" << '\n'
      << indent
      << "   const bool few_x = gPad->GetLogx() && gPad->GetUxmax() - gPad->GetUxmin() < 3.;"
      << '\n'
      << indent
      << "   const bool few_y = gPad->GetLogy() && gPad->GetUymax() - gPad->GetUymin() < 3.;"
      << '\n'
      << indent << "   TIter next(gPad->GetListOfPrimitives());" << '\n'
      << indent << "   while(TObject *o = next()) {" << '\n'
      << indent << "      TH1 *h = dynamic_cast<TH1 *>(o);" << '\n'
      << indent << "      if(TGraph *g = dynamic_cast<TGraph *>(o)) h = g->GetHistogram();" << '\n'
      << indent << "      if(TF1 *f = dynamic_cast<TF1 *>(o)) h = f->GetHistogram();" << '\n'
      << indent << "      if(!h) continue;" << '\n'
      << indent
      << "      if(few_x) { h->GetXaxis()->SetMoreLogLabels(); h->GetXaxis()->SetNoExponent(); }"
      << '\n'
      << indent
      << "      if(few_y) { h->GetYaxis()->SetMoreLogLabels(); h->GetYaxis()->SetNoExponent(); }"
      << '\n'
      << indent << "   }" << '\n'
      << indent << "   gPad->Modified();" << '\n'
      << indent << "}" << '\n';
}

/******************************************************************************/
/**
 * Emits one ROOT SetTitle line for @p obj into @p s: the escaped @p label if one was set, else the
 * single-space placeholder ROOT needs to suppress its default object title. The footers of the graph
 * and histogram plotters share it.
 *
 * @param s The stream the ROOT macro line is written to
 * @param indent The indentation prefix of the emitted line
 * @param obj The ROOT object variable name the title is set on
 * @param label The (unescaped) plot label; may be empty
 */
void emitRootTitle(
    std::ostream &s,
    const std::string &indent,
    const std::string &obj,
    const std::string &label
) {
    if(!label.empty()) {
        s << indent << obj << "->SetTitle(\"" << rootEscape(label) << "\");" << '\n';
    }
    else {
        s << indent << obj << "->SetTitle(\" \");" << '\n';
    }
}

/** @brief The offset of an axis title of a 3-d graph seen from above (a colour map or contours) */
constexpr double GRAPH_3D_FLAT_TITLE_OFFSET = 1.25;

/******************************************************************************/
/**
 * One series of a pad as the ROOT macro draws it: the series of the document -- its plot spec,
 * its columns, its draw style and its data-structure marker -- and where it stands in the pad.
 */
struct RootSeries {
    const PadSeries *series = nullptr; ///< the series of the document
    const PlotPad *plot_pad = nullptr; ///< the pad of the document it is drawn into
    GPlotSpec spec;                    ///< what to draw (the series' spec)
    std::vector<GPlotColumn> columns;  ///< its data (the series' columns)
    bool secondary = false;            ///< an overlay of the pad's primary series
    std::size_t parent_id = 0;         ///< the place of the pad (an overlay's)
    std::size_t own_id =
        0; ///< the place of the pad (a primary), or of the overlay among the overlays
    bool shares_pad = false; ///< the pad holds several series
};

/**
 * @param s A series
 * @return The suffix that makes the names of its objects in the macro unique: "_<id>" for a primary
 *         plotter, "_<parent id>_<place>" for an overlay
 */
std::string suffixOf(const RootSeries &s) {
    if(not s.secondary) {
        return "_" + to_string(s.own_id);
    }
    return "_" + to_string(s.parent_id) + "_" + to_string(s.own_id);
}

/**
 * @param s A series
 * @return The number of its data points (0 for a function)
 */
std::size_t pointsOf(const RootSeries &s) {
    return s.columns.empty() ? 0 : columnSize(s.columns[0]);
}

/**
 * @param s A series
 * @param i The index of one of its columns
 * @return The column, which must hold doubles
 */
const std::vector<double> &doublesOf(const RootSeries &s, std::size_t i) {
    Gem::Common::checkThat(
        i < s.columns.size() and std::holds_alternative<const std::vector<double> *>(s.columns[i]),
        "GRootEmitter: column ",
        i,
        " of a plot of kind \"",
        Gem::Common::enumName(s.spec.kind),
        "\" is missing or holds no doubles"
    );
    return *std::get<const std::vector<double> *>(s.columns[i]);
}

/**
 * Writes the data-structure marker of a series as a comment line of its own, if it has one.
 *
 * @param out The macro text
 * @param s The series
 */
void markerLine(std::ostream &out, const RootSeries &s) {
    if(not s.series->ds_marker.empty()) {
        out << "// " + rootEscape(s.series->ds_marker) << '\n';
    }
}

/**
 * @param s A 3-d graph
 * @return true if a line joins its points
 */
bool curveOf(const RootSeries &s) {
    return s.spec.plot_mode == GraphPlotMode::CURVE and pointsOf(s) >= 2;
}

/**
 * The number of columns ROOT reads for a plot kind; a plotter that reports fewer cannot be drawn.
 *
 * @param kind A plot kind
 * @return The number of data columns its series needs
 */
std::size_t columnsNeeded(PlotKind kind) {
    switch(kind) {
    case PlotKind::GRAPH_2D:
    case PlotKind::HIST_2D:
        return 2;
    case PlotKind::GRAPH_2D_ERR:
    case PlotKind::GRAPH_4D:
        return 4;
    case PlotKind::GRAPH_3D:
        return 3;
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
        return 1;
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        return 0;
    }
    return 0;
}

/**
 * The automatic range of a histogram axis: from the smallest value to one bin width above the
 * largest, since ROOT's upper edge is exclusive -- a range that ended at the largest value would put
 * every entry equal to it into the overflow bin, which is not drawn. One value alone gets the range
 * [value - 0.5, value + 0.5].
 *
 * @param column The values of the axis (not empty)
 * @param n_bins The number of bins of the axis
 * @return The lower and the upper edge
 */
std::tuple<double, double> rangeHolding(const GPlotColumn &column, std::size_t n_bins) {
    const auto [lo, hi] = columnRange(column);
    if(hi <= lo) {
        return {lo - 0.5, hi + 0.5};
    }
    return {lo, hi + ((hi - lo) / static_cast<double>(std::max<std::size_t>(n_bins, 1)))};
}

/**
 * Refuses a histogram without data whose range is to come from its data.
 *
 * @param s A histogram
 */
void requireData(const RootSeries &s) {
    Gem::Common::checkThat(
        pointsOf(s) > 0,
        "Cannot determine the data range of the empty histogram \"",
        s.spec.name,
        "\"; give it a range or data"
    );
}

/******************************************************************************/
/**
 * The name of the object in the macro whose look the legend sample of a series copies: the graph,
 * histogram or function its footer draws (a 4-d graph: one of its markers; a 3-d curve: a sample
 * object of its own, never drawn).
 *
 * @param s The series
 * @return The name of the object
 */
std::string legendObjectOf(const RootSeries &s) {
    const std::string suffix = suffixOf(s);
    switch(s.spec.kind) {
    case PlotKind::GRAPH_2D:
        return "graph" + suffix;
    case PlotKind::GRAPH_2D_ERR:
        return "graph_" + suffix;
    case PlotKind::GRAPH_3D:
        // A curve through the points has a sample object of its own (see graph3DFooter()).
        return (curveOf(s) ? "legend_graph_" : "graph_") + suffix;
    case PlotKind::GRAPH_4D:
        // A 4-d graph draws one marker per point, the best one larger and blue; an ordinary point
        // is the sample, unless only the best one is drawn.
        return "pm3d_" + suffix + (s.spec.n_best.value_or(0) == 1 ? "_0" : "_1");
    case PlotKind::HIST_1D:
        return "histD" + suffix;
    case PlotKind::HIST_1I:
        return "histI" + suffix;
    case PlotKind::HIST_2D:
        return "hist2D" + suffix;
    case PlotKind::FUNCTION_1D:
        return "func1D" + suffix;
    case PlotKind::FUNCTION_2D:
        return "func2D" + suffix;
    }
    return {};
}

/**
 * ROOT's draw option of a series: the plotter's own drawing arguments, or one made from its draw
 * style or its kind, with "same" for an overlay where ROOT needs it.
 *
 * @param s The series
 * @return The draw option
 */
std::string drawOptionOf(const RootSeries &s) {
    const std::string &own = s.spec.drawing_args;
    switch(s.spec.kind) {
    case PlotKind::GRAPH_2D:
    case PlotKind::GRAPH_2D_ERR: {
        if(not own.empty()) {
            return own;
        }
        // Markers, and a line through them for a curve, as the series' draw style says.
        const GDrawStyle style = s.series->style;
        const std::string d_a = std::string(style.markers ? "P" : "") + (style.line ? "L" : "");
        return s.secondary ? d_a + ",same" : "A" + d_a;
    }
    case PlotKind::GRAPH_3D:
        if(not own.empty()) {
            return own;
        }
        return s.secondary ? "P,same" : "P";
    case PlotKind::GRAPH_4D:
        return {}; // drawn marker by marker
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
        if(not own.empty()) {
            return own;
        }
        return s.secondary ? "same" : "";
    case PlotKind::HIST_2D:
        // The spec reports a setDrawOption() choice as the drawing arguments: such a choice is laid over
        // the pad's primary with "same"; arguments of the plotter's own are taken as they are.
        if(own.empty() or GHistogram2D::drawingOptionNamed(own).has_value()) {
            return s.secondary ? own + ",same" : own;
        }
        return own;
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        if(not s.secondary) {
            return own;
        }
        return own.empty() ? "same" : own + ",same";
    }
    return own;
}

/******************************************************************************/
// The graphs: their data are declared and filled as arrays, one per column.

/**
 * @param s A graph
 * @return The names of the arrays of its columns, in the order of the columns
 */
std::vector<std::string> arraysOf(const RootSeries &s) {
    std::vector<std::string> names;
    switch(s.spec.kind) {
    case PlotKind::GRAPH_2D:
        names = {"x", "y"};
        break;
    case PlotKind::GRAPH_2D_ERR:
        names = {"x", "ex", "y", "ey"};
        break;
    case PlotKind::GRAPH_3D:
        names = {"x", "y", "z"};
        break;
    default:
        break;
    }
    for(auto &name : names) {
        name += "_array_" + suffixOf(s);
    }
    return names;
}

/**
 * @param s A graph
 * @param indent The indentation of every line
 * @return The declarations of its arrays, the first carrying the data-structure marker
 */
std::string graphHeader(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const std::string n = to_string(pointsOf(s));
    for(const auto &[c, name] : Gem::Common::enumerate(arraysOf(s))) {
        out << indent << "double " << name << "[" << n << "];"
            << (c == 0 ? dsMarkerComment(s.series->ds_marker) : std::string{}) << '\n';
    }
    out << '\n';
    return out.str();
}

/**
 * @param s A graph
 * @param indent The indentation of every line
 * @return The statements that fill its arrays: a point per line (a graph with errors: a value per
 *         line)
 */
std::string graphBody(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    markerLine(out, s);
    const auto names = arraysOf(s);
    const bool point_per_line = s.spec.kind != PlotKind::GRAPH_2D_ERR;
    for(std::size_t i = 0; i < pointsOf(s); ++i) {
        for(const auto &[c, name] : Gem::Common::enumerate(names)) {
            const auto column = static_cast<std::size_t>(c);
            out << ((point_per_line and column > 0) ? std::string("\t") : indent) << name << "["
                << i << "] = " << doublesOf(s, column)[i] << ";" << (point_per_line ? "" : "\n");
        }
        if(point_per_line) {
            out << '\n';
        }
    }
    out << '\n';
    return out.str();
}

/**
 * The axis titles, the plot title, the colour of the series in a shared pad, and the width and
 * style of its line.
 *
 * @param out The macro text
 * @param s A 2-d graph
 * @param graph The name of its graph
 * @param indent The indentation of every line
 */
void graph2DLook(
    std::ostream &out,
    const RootSeries &s,
    const std::string &graph,
    const std::string &indent
) {
    out << indent << graph << "->GetXaxis()->SetTitle(\"" << rootEscape(s.spec.x_label) << "\");"
        << '\n'
        << indent << graph << "->GetYaxis()->SetTitle(\"" << rootEscape(s.spec.y_label) << "\");"
        << '\n';
    emitRootTitle(out, indent, graph, s.spec.name);
    // In a pad that holds several graphs each one gets a colour of its own.
    if(s.shares_pad) {
        emitRootSeriesColour(out, indent, graph, s.secondary ? s.own_id + 1 : 0);
    }
    if(s.spec.line_width.has_value()) {
        out << indent << graph << "->SetLineWidth(" << *s.spec.line_width << ");" << '\n';
    }
    const GDrawStyle style = s.series->style;
    emitRootLineStyle(out, indent, graph, style.line_style);
    // The points of a scatter plot are small filled circles. ROOT's own default marker is a dot of
    // one pixel: a cloud of points came out faint and its legend sample invisible. A draw option of
    // the plotter's own that names ROOT's star marker ("*") still decides, in shape and size.
    if(style.markers and not style.line and not s.spec.drawing_args.contains('*')) {
        out << indent << graph << "->SetMarkerStyle(" << 20 << ");" << '\n'
            << indent << graph << "->SetMarkerSize(" << 0.5 << ");" << '\n';
    }
}

/**
 * @param s A 2-d graph
 * @param indent The indentation of every line
 * @return The statements that draw it, with arrows between its points if it has them
 */
std::string graph2DFooter(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const auto arrays = arraysOf(s);
    const std::string graph = legendObjectOf(s);
    const std::size_t n = pointsOf(s);
    markerLine(out, s);
    out << indent << "TGraph *" << graph << " = new TGraph(" << n << ", " << arrays[0] << ", "
        << arrays[1] << ");" << '\n';
    graph2DLook(out, s, graph, indent);
    out << indent << graph << "->Draw(\"" << drawOptionOf(s) << "\");" << '\n' << '\n';
    if(s.spec.arrows.value_or(false) and n >= 2) {
        const auto &x = doublesOf(s, 0);
        const auto &y = doublesOf(s, 1);
        // One arrow per pair of neighbouring points; the pair's index names the arrow.
        for(std::size_t i = 0; i + 1 < n; ++i) {
            const std::string arrow = "ta_" + graph + "_" + to_string(i);
            out << indent << "TArrow * " << arrow << " = new TArrow(" << x[i] << ", " << y[i] << ","
                << x[i + 1] << ", " << y[i + 1] << ", " << 0.05 << ", \"|>\");" << '\n'
                << indent << arrow << "->SetArrowSize(0.01);" << '\n'
                << indent << arrow << "->Draw();" << '\n';
        }
        out << '\n';
    }
    out << '\n';
    return out.str();
}

/**
 * @param s A 2-d graph with errors
 * @param indent The indentation of every line
 * @return The statements that draw it
 */
std::string graph2EDFooter(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const auto arrays = arraysOf(s); // x, ex, y, ey
    const std::string graph = legendObjectOf(s);
    markerLine(out, s);
    out << indent << "TGraphErrors *" << graph << " = new TGraphErrors(" << pointsOf(s) << ", "
        << arrays[0] << ", " << arrays[2] << ", " << arrays[1] << " ," << arrays[3] << ");" << '\n';
    graph2DLook(out, s, graph, indent);
    out << indent << graph << "->Draw(\"" << drawOptionOf(s) << "\");" << '\n' << '\n';
    return out.str();
}

/**
 * The points' shadows: every point again, small and grey, at the floor of the plot box, which the
 * 3-d view of the pad already in place defines.
 *
 * @param s A 3-d graph
 * @param graph The name of its graph
 * @param indent The indentation of every line
 * @return The statements that draw the shadows
 */
std::string floorShadow(const RootSeries &s, const std::string &graph, const std::string &indent) {
    const auto arrays = arraysOf(s);
    const std::string shadow = "shadow_" + graph;
    GClassicStream out;
    out << indent << "{" << '\n'
        << indent
        << "   const double z_floor = gPad->GetView() ? gPad->GetView()->GetRmin()[2] : 0.;" << '\n'
        << indent << "   TPolyMarker3D *" << shadow << " = new TPolyMarker3D(" << pointsOf(s)
        << ");" << '\n'
        << indent << "   for(int k = 0; k < " << pointsOf(s) << "; ++k) {" << '\n'
        << indent << "      " << shadow << "->SetPoint(k, " << arrays[0] << "[k], " << arrays[1]
        << "[k], z_floor);" << '\n'
        << indent << "   }" << '\n'
        << indent << "   " << shadow << "->SetMarkerStyle(20);" << '\n'
        << indent << "   " << shadow << "->SetMarkerSize(0.35);" << '\n'
        << indent << "   " << shadow << "->SetMarkerColor(kGray + 1);" << '\n'
        << indent << "   " << shadow << "->Draw();" << '\n'
        << indent << "}" << '\n';
    return out.str();
}

/**
 * A projected surface: the data as a colour-mapped surface, and its colour map on the ceiling
 * (ROOT's own SURF3 option) or on the floor of the plot box.
 *
 * ROOT has no floor counterpart of SURF3, so the floor map is drawn here: once the surface has been
 * painted and the 3-d view exists, every cell of the surface's interpolated histogram is projected
 * onto the floor plane through the view and filled with the palette colour of its value. The surface
 * is then painted again on top, so it hides the parts of the map that lie behind it.
 *
 * The z range of the box is pinned to the lowest and highest value of the pad's 3-d graphs, so that
 * the map lies at exactly those heights and an overlay drawn there sits on it.
 *
 * @param s A 3-d graph with a projection (the primary of its pad)
 * @param graph The name of its graph
 * @param z_range The lowest and highest value of the pad's 3-d graphs (zRangeOfPad())
 * @param indent The indentation of every line
 * @return The statements that draw the projected surface
 */
std::string projectedSurface(
    const RootSeries &s,
    const std::string &graph,
    std::pair<double, double> z_range,
    const std::string &indent
) {
    Gem::Common::checkThat(
        not s.secondary,
        "a surface projection was requested for an overlay -- only the primary plot of a pad can ",
        "be drawn as a projected surface"
    );
    Gem::Common::checkThat(
        s.spec.drawing_args.empty(),
        "a surface projection decides the drawing itself and cannot be combined with the custom ",
        "drawing arguments \"",
        s.spec.drawing_args,
        "\""
    );
    Gem::Common::checkThat(
        pointsOf(s) >= 3,
        "a surface needs at least three points, got ",
        pointsOf(s)
    );

    const auto [z_min, z_max] = z_range;
    const SurfaceProjection projection = s.spec.projection.value_or(SurfaceProjection::NONE);
    const bool surface = s.spec.surface.value_or(true);

    GClassicStream out;
    out << indent << graph << "->SetMinimum(" << z_min << ");" << '\n'
        << indent << graph << "->SetMaximum(" << z_max << ");" << '\n';

    if(projection == SurfaceProjection::CEILING && surface) {
        out << indent << graph << "->Draw(\"SURF3Z\");" << '\n';
        return out.str();
    }

    // The map is drawn cell by cell onto the floor (or, without the surface, the ceiling): paint once
    // to obtain the view, draw the map, and paint the surface again on top if it is wanted. Without
    // the surface, the first paint draws invisible markers only -- it sets up the box and the view
    // without a surface and without the colour scale that comes with one.
    const double plane = (projection == SurfaceProjection::CEILING) ? z_max : z_min;
    const std::string h = "h_" + graph;
    const std::string v = "v_" + graph;
    if(surface) {
        out << indent << graph << "->Draw(\"SURF1Z\");" << '\n';
    }
    else {
        out << indent << graph << "->SetMarkerSize(0);" << '\n'
            << indent << graph << "->Draw(\"P\");" << '\n';
    }
    out << indent << "gPad->Update();" << '\n'
        << indent << "{" << '\n'
        << indent << "   TH2 *" << h << " = " << graph << "->GetHistogram();" << '\n'
        << indent << "   TView *" << v << " = gPad->GetView();" << '\n'
        << indent << "   const int n_colours = gStyle->GetNumberOfColors();" << '\n'
        << indent << "   const double z_lo = " << z_min << ";" << '\n'
        << indent << "   const double z_hi = " << z_max << ";" << '\n'
        << indent << "   for(int i = 1; i <= " << h << "->GetNbinsX(); ++i) {" << '\n'
        << indent << "      for(int j = 1; j <= " << h << "->GetNbinsY(); ++j) {" << '\n'
        << indent << "         const double x0 = " << h << "->GetXaxis()->GetBinLowEdge(i);" << '\n'
        << indent << "         const double x1 = " << h << "->GetXaxis()->GetBinUpEdge(i);" << '\n'
        << indent << "         const double y0 = " << h << "->GetYaxis()->GetBinLowEdge(j);" << '\n'
        << indent << "         const double y1 = " << h << "->GetYaxis()->GetBinUpEdge(j);" << '\n'
        << indent << "         const double z_p = " << plane << ";" << '\n'
        << indent
        << "         const double corners[4][3] = {{x0, y0, z_p}, {x1, y0, z_p}, {x1, y1, z_p}, "
           "{x0, y1, z_p}};"
        << '\n'
        << indent << "         double px[5];" << '\n'
        << indent << "         double py[5];" << '\n'
        << indent << "         for(int k = 0; k < 4; ++k) {" << '\n'
        << indent << "            double ndc[3];" << '\n'
        << indent << "            " << v << "->WCtoNDC(corners[k], ndc);" << '\n'
        << indent << "            px[k] = ndc[0];" << '\n'
        << indent << "            py[k] = ndc[1];" << '\n'
        << indent << "         }" << '\n'
        << indent << "         px[4] = px[0];" << '\n'
        << indent << "         py[4] = py[0];" << '\n'
        << indent << "         double frac = (" << h
        << "->GetBinContent(i, j) - z_lo) / (z_hi - z_lo);" << '\n'
        << indent << "         frac = frac < 0. ? 0. : (frac > 1. ? 1. : frac);" << '\n'
        << indent
        << "         const int colour = gStyle->GetColorPalette(int(frac * (n_colours - 1)));"
        << '\n'
        << indent << "         TPolyLine *cell = new TPolyLine(5, px, py);" << '\n'
        << indent << "         cell->SetFillColor(colour);" << '\n'
        << indent << "         cell->SetLineColor(colour);" << '\n'
        << indent << "         cell->Draw(\"f\");" << '\n'
        << indent << "      }" << '\n'
        << indent << "   }" << '\n'
        << indent << "}" << '\n';
    if(surface) {
        out << indent << graph << "->Draw(\"SURF1 same\");" << '\n';
    }
    return out.str();
}

/**
 * The z range of a pad whose primary is a 3-d graph: from the lowest to the highest value of the
 * primary and of the 3-d graphs laid over it. ROOT draws a pad's box over the primary's values alone
 * and leaves out the points of an overlay that lie below or above it.
 *
 * @param pad The series of the pad, the primary first
 * @return The lowest and the highest value (0 and 0 for a primary without a z column)
 */
std::pair<double, double> zRangeOfPad(const std::vector<RootSeries> &pad) {
    if(pad.empty() or pad.front().columns.size() < 3) {
        return {0., 0.};
    }
    auto [z_lo, z_hi] = columnRange(pad.front().columns[2]);
    for(const auto &overlay : pad | std::views::drop(1)) {
        if(overlay.spec.kind != PlotKind::GRAPH_3D or pointsOf(overlay) == 0) {
            continue;
        }
        const auto [o_lo, o_hi] = columnRange(overlay.columns[2]);
        z_lo = std::min(z_lo, o_lo);
        z_hi = std::max(z_hi, o_hi);
    }
    return {z_lo, z_hi};
}

/**
 * @param s A 3-d graph drawn as a curve
 * @param graph The name of its TGraph2D
 * @param n The number of its points
 * @param indent The indentation of every line
 * @return The statements that draw a line through its points, and its legend sample
 */
std::string graph3DCurve(
    const RootSeries &s,
    const std::string &graph,
    std::size_t n,
    const std::string &indent
) {
    GClassicStream out;
    const auto &x = doublesOf(s, 0);
    const auto &y = doublesOf(s, 1);
    const auto &z = doublesOf(s, 2);
    const std::string lines = "lines_" + graph;
    const std::string sample = legendObjectOf(s);
    out << indent << "TPolyLine3D *" << lines << " = new TPolyLine3D(" << n << ");" << '\n' << '\n';
    for(std::size_t i = 0; i < n; ++i) {
        out << indent << lines << "->SetPoint(" << i << ", " << x[i] << ", " << y[i] << ", " << z[i]
            << ");";
    }
    // The legend's sample of a curve: the graph's markers and the poly-line's line, in an
    // object of its own that is never drawn, so that the drawn objects stay as they are.
    out << '\n'
        << indent << lines << "->SetLineWidth(3);" << '\n'
        << indent << lines << "->Draw();" << '\n'
        << indent << "TGraph *" << sample << " = new TGraph();" << '\n'
        << indent << sample << "->SetMarkerStyle(" << graph << "->GetMarkerStyle());" << '\n'
        << indent << sample << "->SetMarkerSize(" << graph << "->GetMarkerSize());" << '\n'
        << indent << sample << "->SetMarkerColor(" << graph << "->GetMarkerColor());" << '\n'
        << indent << sample << "->SetLineColor(" << lines << "->GetLineColor());" << '\n'
        << indent << sample << "->SetLineWidth(" << lines << "->GetLineWidth());" << '\n'
        << '\n';
    return out.str();
}

/**
 * @param s A 3-d graph
 * @param pad The series of its pad (the box of the primary holds the points of its overlays)
 * @param indent The indentation of every line
 * @return The statements that draw it: its points, their shadows, a projected surface, a line
 *         through the points
 */
std::string
graph3DFooter(const RootSeries &s, const std::vector<RootSeries> &pad, const std::string &indent) {
    GClassicStream out;
    const auto arrays = arraysOf(s);
    const std::string graph = "graph_" + suffixOf(s);
    const std::size_t n = pointsOf(s);
    const bool shadow = s.spec.floor_shadow.value_or(false);
    markerLine(out, s);
    // Every TGraph2D is born with the name "Graph2D" and filed under it in the current directory: a
    // second one in the macro would replace the first there (ROOT warns of a leak). A name of its
    // own avoids that.
    out << indent << "TGraph2D *" << graph << " = new TGraph2D(" << n << ", " << arrays[0] << ", "
        << arrays[1] << ", " << arrays[2] << ");" << '\n'
        << indent << graph << "->SetName(\"" << graph << "\");" << '\n'
        << indent << graph << "->SetMarkerStyle(20);" << '\n'
        << indent << graph << "->SetMarkerSize(1);" << '\n'
        << indent << graph << "->SetMarkerColor(2);" << '\n';
    // The grid a surface, colour map or contour is interpolated onto (ROOT's default: 40 x 40).
    if(s.spec.n_bins_x.has_value()) {
        out << indent << graph << "->SetNpx(" << *s.spec.n_bins_x << ");" << '\n';
    }
    if(s.spec.n_bins_y.has_value()) {
        out << indent << graph << "->SetNpy(" << *s.spec.n_bins_y << ");" << '\n';
    }
    emitRootTitle(out, indent, graph, s.spec.name);

    // The draw, then a pad update, then the axis titles -- and that order is load-bearing. A
    // TGraph2D owns no axes of its own: GetXaxis() reaches into an internal histogram that ROOT
    // REBUILDS when the graph is painted with a surface or colour-map option (SURF*, COLZ, TRI*).
    // Titles set before the painting would be discarded with the replaced histogram, and the axes
    // would stay unlabelled. Update() forces the painting to happen here, so the
    // titles below land on the histogram that is finally drawn -- for every drawing option, plain
    // point clouds included.
    // A shadow is drawn under the points: an overlay's shadow before its points (the primary has
    // made the 3-d view already); a primary's after it has painted itself and the view exists, with
    // the points painted again on top.
    // Seen from above (COL*, CONT*) the box is a flat frame; its colour scale ("Z") stands in the
    // pad's right margin, which by default is too narrow for labels of four digits.
    std::string view = drawOptionOf(s);
    std::ranges::transform(view, view.begin(), [](unsigned char c) { return std::toupper(c); });
    const bool flat = view.starts_with("COL") or view.starts_with("CONT");
    if(flat and view.contains('Z') and not s.secondary) {
        out << indent << "gPad->SetRightMargin(" << "0.17" << ");" << '\n';
    }
    if(s.spec.projection.value_or(SurfaceProjection::NONE) == SurfaceProjection::NONE) {
        // The box of a primary is widened where an overlay's points lie below or above it; otherwise
        // ROOT keeps its own range.
        if(not s.secondary and n > 0) {
            const auto own = columnRange(s.columns[2]);
            const auto all = zRangeOfPad(pad);
            if(all != own) {
                out << indent << graph << "->SetMinimum(" << all.first << ");" << '\n'
                    << indent << graph << "->SetMaximum(" << all.second << ");" << '\n';
            }
        }
        if(shadow and s.secondary) {
            out << floorShadow(s, graph, indent);
        }
        out << indent << graph << "->Draw(\"" << drawOptionOf(s) << "\");" << '\n';
        if(shadow and not s.secondary) {
            out << indent << "gPad->Update();" << '\n'
                << floorShadow(s, graph, indent) << indent << graph << "->Draw(\"P,same\");"
                << '\n';
        }
    }
    else {
        out << projectedSurface(s, graph, zRangeOfPad(pad), indent);
    }
    // The titles of the two floor axes are centred on their axis and set clear of the tick labels:
    // ROOT puts them at the far end of the axis by default, where the x title ran into the colour
    // palette of a projected surface and the y title into the tick labels of its axis. Seen from
    // above, the offsets of a 3-d box would push both titles out of the pad.
    out << indent << "gPad->Update();" << '\n'
        << indent << graph << "->GetXaxis()->SetTitle(\"" << rootEscape(s.spec.x_label) << "\");"
        << '\n'
        << indent << graph << "->GetXaxis()->CenterTitle();" << '\n'
        << indent << graph << "->GetXaxis()->SetTitleOffset("
        << (flat ? GRAPH_3D_FLAT_TITLE_OFFSET : 2.0) << ");" << '\n'
        << indent << graph << "->GetYaxis()->SetTitle(\"" << rootEscape(s.spec.y_label) << "\");"
        << '\n'
        << indent << graph << "->GetYaxis()->CenterTitle();" << '\n'
        << indent << graph << "->GetYaxis()->SetTitleOffset("
        << (flat ? GRAPH_3D_FLAT_TITLE_OFFSET : 2.5) << ");" << '\n'
        << indent << graph << "->GetZaxis()->SetTitle(\"" << rootEscape(s.spec.z_label) << "\");"
        << '\n'
        << indent << graph << "->GetZaxis()->SetTitleOffset(1.5);" << '\n'
        << '\n';

    if(curveOf(s)) {
        out << graph3DCurve(s, graph, n, indent);
    }
    return out.str();
}

/**
 * A 4-d graph: a marker per point in a 3-d frame, sized by the point's w value. The points are taken
 * in the order of their w (an index permutation; the columns stay put), the best one first, larger
 * and blue; with n_best only that many are drawn.
 *
 * @param s A 4-d graph
 * @param pad The series of its pad (the frame of the primary holds the points of its overlays)
 * @param indent The indentation of every line
 * @return The statements that draw it
 */
std::string
// NOLINTNEXTLINE(readability-function-size) -- one ROOT block, emitted line by line in the order ROOT reads it
graph4DFooter(const RootSeries &s, const std::vector<RootSeries> &pad, const std::string &indent) {
    const auto &x_col = doublesOf(s, 0);
    const auto &y_col = doublesOf(s, 1);
    const auto &z_col = doublesOf(s, 2);
    const auto &w_col = doublesOf(s, 3);
    const std::size_t data_size = pointsOf(s);
    const auto [min_marker_size, max_marker_size] = s.spec.marker_size.value_or(
        std::make_tuple(DEFAULT_MIN_MARKER_SIZE, DEFAULT_MAX_MARKER_SIZE)
    );
    const bool small_w_large_marker = s.spec.small_w_large_marker.value_or(true);
    const std::size_t n_best = s.spec.n_best.value_or(0);
    const std::string suffix = suffixOf(s);

    Gem::Common::checkThat(data_size >= 2, "Got vector of invalid size ", data_size);
    // The w-ordered index permutation, so that the n best are the first
    std::vector<std::size_t> order =
        std::views::iota(0uz, data_size) | std::ranges::to<std::vector<std::size_t>>();
    std::ranges::sort(order, [&w_col, small_w_large_marker](std::size_t a, std::size_t b) {
        return small_w_large_marker ? w_col[a] < w_col[b] : w_col[a] > w_col[b];
    });
    const auto [w_min_it, w_max_it] = std::ranges::minmax_element(w_col);
    const double w_min = *w_min_it;
    const double w_max = *w_max_it;

    GClassicStream out;

    // The frame of a pad's primary holds the points of every 4-d graph laid over it: an overlay
    // draws no frame of its own, and its points outside the primary's would lie outside the box.
    if(not s.secondary) {
        auto [x_lo, x_hi] = columnRange(s.columns[0]);
        auto [y_lo, y_hi] = columnRange(s.columns[1]);
        auto [z_lo, z_hi] = columnRange(s.columns[2]);
        for(const auto &overlay : pad | std::views::drop(1)) {
            if(overlay.columns.size() != 4) {
                continue;
            }
            const auto [sx_lo, sx_hi] = columnRange(overlay.columns[0]);
            const auto [sy_lo, sy_hi] = columnRange(overlay.columns[1]);
            const auto [sz_lo, sz_hi] = columnRange(overlay.columns[2]);
            x_lo = std::min(x_lo, sx_lo);
            x_hi = std::max(x_hi, sx_hi);
            y_lo = std::min(y_lo, sy_lo);
            y_hi = std::max(y_hi, sy_hi);
            z_lo = std::min(z_lo, sz_lo);
            z_hi = std::max(z_hi, sz_hi);
        }
        // The frame's name carries the plot's suffix, so two 4-d plots on one canvas do not collide.
        const std::string frame = "fr_" + suffix;
        out << indent << "TH3F *" << frame << " = new TH3F(\"" << frame << "\",\"" << frame << "\","
            << "10, " << x_lo << ", " << x_hi << ", "
            << "10, " << y_lo << ", " << y_hi << ", "
            << "10, " << z_lo << ", " << z_hi << ");" << '\n'
            << indent << frame << "->SetTitle(\" \");" << '\n'
            << indent << frame << "->GetXaxis()->SetTitle(\"" << rootEscape(s.spec.x_label)
            << "\");" << '\n'
            << indent << frame << "->GetXaxis()->SetTitleOffset(1.6);" << '\n'
            << indent << frame << "->GetYaxis()->SetTitle(\"" << rootEscape(s.spec.y_label)
            << "\");" << '\n'
            << indent << frame << "->GetYaxis()->SetTitleOffset(1.6);" << '\n'
            << indent << frame << "->GetZaxis()->SetTitle(\"" << rootEscape(s.spec.z_label)
            << "\");" << '\n'
            << indent << frame << "->GetZaxis()->SetTitleOffset(1.6);" << '\n'
            << '\n'
            << indent << frame << "->Draw();" << '\n';
    }

    const double w_range = w_max - w_min;
    std::size_t pos = 0;
    for(std::size_t const idx : order) {
        const std::string marker = "pm3d_" + suffix + "_" + to_string(pos);
        const double w = w_col[idx];

        // The w value as a marker size: by default, the smallest w gets the largest marker
        double marker_size = 0.;
        if(0 == pos) {
            marker_size = 2 * max_marker_size;
        }
        else if(small_w_large_marker) {
            marker_size = min_marker_size + ((max_marker_size - min_marker_size) *
                                             std::pow((1. - ((w - w_min) / w_range)), 8.));
        }
        else {
            marker_size = min_marker_size + ((max_marker_size - min_marker_size) *
                                             std::pow(((w - w_min) / w_range), 8));
        }

        // The marker's only point: a TPolyMarker3D(1) given point n > 0 grows to n + 1 points, the
        // ones before at the origin, which every marker after the first painted there.
        out << indent << "TPolyMarker3D *" << marker << " = new TPolyMarker3D(1);" << '\n'
            << indent << marker << "->SetPoint(0, " << x_col[idx] << ", " << y_col[idx] << ", "
            << z_col[idx] << "); // w = " << w << '\n'
            << indent << marker << "->SetMarkerSize(" << marker_size << ");" << '\n'
            << indent << marker << "->SetMarkerColor(" << (0 == pos ? 4 : 2) << ");" << '\n'
            << indent << marker << "->SetMarkerStyle(8);" << '\n'
            << indent << marker << "->Draw();" << '\n'
            << '\n';

        pos++;
        if(n_best > 0 and pos >= n_best) {
            break;
        }
    }
    out << '\n';
    return out.str();
}

/******************************************************************************/
// The histograms: declared with their bins and range, filled entry by entry.

/**
 * @param s A histogram
 * @param indent The indentation of every line
 * @return The declaration of the histogram: its bins over its fixed range, or over the range of
 *         its data
 */
std::string histogramHeader(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const std::string hist = legendObjectOf(s);
    const std::string comment = dsMarkerComment(s.series->ds_marker);
    const std::size_t n_x = s.spec.n_bins_x.value_or(DEFAULT_N_BINS);
    const auto range = [&s](
                           const std::optional<std::tuple<double, double>> &fixed,
                           std::size_t column,
                           std::size_t n_bins
                       ) {
        if(fixed.has_value()) {
            return *fixed;
        }
        requireData(s);
        return rangeHolding(s.columns[column], n_bins);
    };
    if(s.spec.kind == PlotKind::HIST_2D) {
        const std::size_t n_y = s.spec.n_bins_y.value_or(DEFAULT_N_BINS);
        // A fixed range needs both axes; otherwise both come from the data.
        const bool fixed = s.spec.range_x.has_value() and s.spec.range_y.has_value();
        const auto [lo_x, hi_x] = range(fixed ? s.spec.range_x : std::nullopt, 0, n_x);
        const auto [lo_y, hi_y] = range(fixed ? s.spec.range_y : std::nullopt, 1, n_y);
        out << indent << "TH2D *" << hist << " = new TH2D(\"" << hist << "\", \"" << hist << "\","
            << n_x << ", " << lo_x << ", " << hi_x << "," << n_y << ", " << lo_y << ", " << hi_y
            << ");" << comment << '\n'
            << '\n';
    }
    else {
        const auto [lo_x, hi_x] = range(s.spec.range_x, 0, n_x);
        out << indent << (s.spec.kind == PlotKind::HIST_1I ? "TH1I *" : "TH1D *") << hist
            << " = new " << (s.spec.kind == PlotKind::HIST_1I ? "TH1I" : "TH1D") << "(\"" << hist
            << "\", \"" << hist << "\"," << n_x << ", " << lo_x << ", " << hi_x << ");" << comment
            << '\n'
            << '\n';
    }
    return out.str();
}

/**
 * @param s A histogram
 * @param indent The indentation of every line
 * @return The statements that fill it, an entry per line, the first carrying the data-structure
 *         marker
 */
std::string histogramBody(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const std::string hist = legendObjectOf(s);
    const std::string comment = dsMarkerComment(s.series->ds_marker);
    for(std::size_t i = 0; i < pointsOf(s); ++i) {
        out << indent << hist << "->Fill(";
        switch(s.spec.kind) {
        case PlotKind::HIST_1I:
            std::visit([&out, i](const auto *values) { out << (*values)[i]; }, s.columns[0]);
            break;
        case PlotKind::HIST_2D:
            out << std::showpoint << doublesOf(s, 0)[i] << ", " << doublesOf(s, 1)[i];
            break;
        default:
            out << std::showpoint << doublesOf(s, 0)[i];
            break;
        }
        out << ");" << (i == 0 ? comment : std::string{}) << '\n';
    }
    out << '\n';
    return out.str();
}

/**
 * @param s A histogram
 * @param indent The indentation of every line
 * @return The statements that draw it
 */
std::string histogramFooter(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const std::string hist = legendObjectOf(s);
    emitRootTitle(out, indent, hist, s.spec.name);
    markerLine(out, s);
    out << indent << hist << "->GetXaxis()->SetTitle(\"" << rootEscape(s.spec.x_label) << "\");"
        << '\n'
        << indent << hist << "->GetYaxis()->SetTitle(\"" << rootEscape(s.spec.y_label) << "\");"
        << '\n'
        << indent << hist << "->Draw(\"" << drawOptionOf(s) << "\");" << '\n'
        << '\n';
    return out.str();
}

/******************************************************************************/
// The functions: ROOT samples their formula itself.

/**
 * @param s A function
 * @param indent The indentation of every line
 * @return The declaration of the function over its range
 */
std::string functionHeader(const RootSeries &s, const std::string &indent) {
    const bool two_d = s.spec.kind == PlotKind::FUNCTION_2D;
    Gem::Common::checkThat(
        not s.spec.function.empty() and s.spec.range_x.has_value() and
            (not two_d or s.spec.range_y.has_value()),
        "GRootEmitter: the function \"",
        s.spec.name,
        "\" reports no formula or no range to draw it over"
    );
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) -- checked by the checkThat() above
    const auto [lo_x, hi_x] = *s.spec.range_x;
    const std::string_view axis_x = two_d ? "(x)" : "";
    Gem::Common::checkThat(
        lo_x < hi_x,
        "lower boundary",
        axis_x,
        " >= upper boundary",
        axis_x,
        ": ",
        lo_x,
        " / ",
        hi_x
    );
    GClassicStream out;
    const std::string function = legendObjectOf(s);
    out << indent << (two_d ? "TF2 *" : "TF1 *") << function << " = new " << (two_d ? "TF2" : "TF1")
        << "(\"" << function << "\", \"" << rootEscape(s.spec.function) << "\"," << lo_x << ", "
        << hi_x;
    if(two_d) {
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access) -- checked by the checkThat() above
        const auto [lo_y, hi_y] = *s.spec.range_y;
        Gem::Common::checkThat(
            lo_y < hi_y,
            "lower boundary(y) >= upper boundary(y): ",
            lo_y,
            " / ",
            hi_y
        );
        out << ", " << lo_y << ", " << hi_y;
    }
    out << ");" << dsMarkerComment(s.series->ds_marker) << '\n';
    return out.str();
}

/**
 * @param s A function
 * @param indent The indentation of every line
 * @return The statements that draw it
 */
std::string functionFooter(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const bool two_d = s.spec.kind == PlotKind::FUNCTION_2D;
    const std::string function = legendObjectOf(s);
    const std::string comment = dsMarkerComment(s.series->ds_marker);
    out << indent << function << "->GetXaxis()->SetTitle(\"" << rootEscape(s.spec.x_label) << "\");"
        << '\n'
        << indent << function << "->GetYaxis()->SetTitle(\"" << rootEscape(s.spec.y_label) << "\");"
        << '\n';
    if(two_d) {
        out << indent << function << "->GetZaxis()->SetTitle(\"" << rootEscape(s.spec.z_label)
            << "\");" << '\n';
    }
    out << indent << function << "->SetNpx(" << s.spec.n_bins_x.value_or(DEFAULT_N_SAMPLES) << ");"
        << '\n';
    if(two_d) {
        out << indent << function << "->SetNpy(" << s.spec.n_bins_y.value_or(DEFAULT_N_SAMPLES)
            << ");" << '\n';
    }
    emitRootLineStyle(out, indent, function, s.series->style.line_style);
    emitRootTitle(out, indent, function, s.spec.name);
    out << indent << function << "->Draw(\"" << drawOptionOf(s) << "\");" << comment << '\n'
        << '\n';
    return out.str();
}

/******************************************************************************/
// The three sections of a series: its header declares what holds its data, its body fills it, and
// its footer draws it.

/**
 * @param s The series
 * @param indent The indentation of every line
 * @return The declarations of the series' data
 */
std::string headerOf(const RootSeries &s, const std::string &indent) {
    switch(s.spec.kind) {
    case PlotKind::GRAPH_2D:
    case PlotKind::GRAPH_2D_ERR:
    case PlotKind::GRAPH_3D:
        return graphHeader(s, indent);
    case PlotKind::GRAPH_4D:
        return {}; // drawn point by point in the footer
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
    case PlotKind::HIST_2D:
        return histogramHeader(s, indent);
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        return functionHeader(s, indent);
    }
    return {};
}

/**
 * @param s The series
 * @param indent The indentation of every line
 * @return The statements that fill the series' data
 */
std::string bodyOf(const RootSeries &s, const std::string &indent) {
    switch(s.spec.kind) {
    case PlotKind::GRAPH_2D:
    case PlotKind::GRAPH_2D_ERR:
    case PlotKind::GRAPH_3D:
        return graphBody(s, indent);
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
    case PlotKind::HIST_2D:
        return histogramBody(s, indent);
    case PlotKind::GRAPH_4D:
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        return {}; // a 4-d graph is drawn point by point; ROOT samples a function itself
    }
    return {};
}

/**
 * @param s The series
 * @param pad The series of its pad
 * @param indent The indentation of every line
 * @return The statements that draw the series
 */
std::string
footerOf(const RootSeries &s, const std::vector<RootSeries> &pad, const std::string &indent) {
    switch(s.spec.kind) {
    case PlotKind::GRAPH_2D:
        return graph2DFooter(s, indent);
    case PlotKind::GRAPH_2D_ERR:
        return graph2EDFooter(s, indent);
    case PlotKind::GRAPH_3D:
        return graph3DFooter(s, pad, indent);
    case PlotKind::GRAPH_4D:
        return graph4DFooter(s, pad, indent);
    case PlotKind::HIST_1D:
    case PlotKind::HIST_1I:
    case PlotKind::HIST_2D:
        return histogramFooter(s, indent);
    case PlotKind::FUNCTION_1D:
    case PlotKind::FUNCTION_2D:
        return functionFooter(s, indent);
    }
    return {};
}

/******************************************************************************/
/**
 * The series of the pad of a primary plotter: the primary first, then its overlays in their order.
 *
 * @param primary The pad's primary plotter
 * @return The pad's series
 */
std::vector<RootSeries> padOf(const PlotPad &plot_pad, std::size_t place) {
    const PadSeries &primary = plot_pad.primary();
    std::vector<RootSeries> pad;
    pad.push_back(
        {.series = &primary,
         .plot_pad = &plot_pad,
         .spec = primary.spec,
         .columns = primary.columns,
         .secondary = false,
         .parent_id = 0,
         .own_id = place,
         .shares_pad = plot_pad.series.size() > 1}
    );
    for(const auto &[pos, overlay] :
        Gem::Common::enumerate(plot_pad.series | std::views::drop(1))) {
        pad.push_back(
            {.series = &overlay,
             .plot_pad = &plot_pad,
             .spec = overlay.spec,
             .columns = overlay.columns,
             .secondary = true,
             .parent_id = place,
             .own_id = static_cast<std::size_t>(pos),
             .shares_pad = true}
        );
    }
    for(const auto &s : pad) {
        Gem::Common::checkThat(
            s.columns.size() >= columnsNeeded(s.spec.kind),
            "GRootEmitter: a series has ",
            s.columns.size(),
            " data columns; a plot of kind \"",
            Gem::Common::enumName(s.spec.kind),
            "\" needs ",
            columnsNeeded(s.spec.kind)
        );
    }
    return pad;
}

/**
 * One section of a pad -- its declarations, its data or its drawing -- for each of its series, each
 * introduced by a comment that names it.
 *
 * @param pad The series of the pad
 * @param section What the section holds ("Header", "Body", "Footer")
 * @param of The section of one series, from the series and the indentation
 * @param indent The indentation of every line
 * @return The section
 */
std::string padSection(
    const std::vector<RootSeries> &pad,
    const std::string &section,
    const std::function<std::string(const RootSeries &, const std::string &)> &of,
    const std::string &indent
) {
    GClassicStream out;
    out << indent << "// " << section << " data for primary plotter" << '\n' << of(pad[0], indent);
    for(const auto &s : pad | std::views::drop(1)) {
        out << indent << "// " << section << " data for secondary plotter " << s.own_id << " of "
            << Gem::Common::enumName(pad[0].spec.kind) << '\n'
            << of(s, indent) << '\n';
    }
    return out.str();
}

/**
 * What a pad draws after its series: one frame and the legend for a pad of several series, the
 * notes a reader of the macro checks it by, and a pad title set apart from the first series' label.
 *
 * @param pad The series of the pad
 * @param indent The indentation of every line
 * @return The statements
 */
std::string padFinish(const std::vector<RootSeries> &pad, const std::string &indent) {
    GClassicStream out;
    const PlotPad &plot_pad = *pad[0].plot_pad;
    const GPlotSpec &spec = pad[0].spec;
    const bool three_d = isThreeDimensional(spec);
    const bool room = spec.legend_room.value_or(false);
    // Several plotters share this pad: give them one frame, and the legend the description lists,
    // each sample drawn from its series' object.
    const auto &entries = plot_pad.legend;
    if(pad.size() > 1) {
        std::vector<RootLegendEntry> root_entries;
        root_entries.reserve(entries.size());
        for(const auto &e : entries) {
            root_entries.push_back(
                {.object = legendObjectOf(pad.at(e.series)), .label = e.label, .sample = e.sample}
            );
        }
        emitRootOverlayFrameAndLegend(
            out,
            indent,
            plot_pad.legend_place,
            root_entries,
            three_d,
            room
        );
    }
    // Whether the frame leaves the legend a band of its own, for the same reader.
    out << indent << "// legend room: " << (room ? 1 : 0) << '\n';
    // The number of rows ROOT draws of the description (the band of a 3-d pad shows at most
    // LEGEND_3D_MAX_ROWS), for a reader of the script that checks what ROOT drew (the validity test
    // of the plotting library).
    const bool band = plot_pad.legend_place == LegendPosition::AUTO and three_d;
    out << indent << "// legend entries: "
        << (band ? std::min(entries.size(), LEGEND_3D_MAX_ROWS) : entries.size()) << '\n';
    // A pad title set apart from the first series' label replaces that label as the title, once
    // the legend has taken the label.
    if(not spec.pad_title.empty()) {
        emitRootPadTitle(out, indent, spec.pad_title);
    }
    return out.str();
}

/******************************************************************************/
/**
 * The markers of a pad (padMarkers()), drawn after its data and before its legend: a TMarker each,
 * and a TLatex for a label, left-aligned beside the point.
 *
 * @param pad The pad
 * @param place The place of the pad (names the objects)
 * @param indent The indentation of every line
 * @return The statements; empty for a pad without markers
 */
std::string rootMarkers(const PlotPad &pad, std::size_t place, const std::string &indent) {
    GClassicStream out;
    for(const auto &[pos, m] : Gem::Common::enumerate(padMarkers(pad))) {
        const std::string id = std::to_string(place) + "_" + std::to_string(pos);
        const std::string name = "marker_" + id;
        if(m.shape != Marker::NONE and m.z.has_value()) {
            // On a 3-d pad: a poly-marker of one point in the pad's 3-d view
            out << indent << "TPolyMarker3D *" << name << " = new TPolyMarker3D(1, "
                << std::to_underlying(m.shape) << ");" << '\n'
                << indent << name << "->SetPoint(0, " << markerCoordinates(m, ", ") << ");" << '\n'
                << indent << name << "->SetMarkerColor(" << std::to_underlying(m.colour) << ");"
                << '\n'
                << indent << name << "->SetMarkerSize(" << m.size << ");" << '\n'
                << indent << name << "->Draw();" << '\n';
        }
        else if(m.shape != Marker::NONE) {
            out << indent << "TMarker *" << name << " = new TMarker(" << m.x << ", " << m.y << ", "
                << std::to_underlying(m.shape) << ");" << '\n'
                << indent << name << "->SetMarkerColor(" << std::to_underlying(m.colour) << ");"
                << '\n'
                << indent << name << "->SetMarkerSize(" << m.size << ");" << '\n'
                << indent << name << "->Draw();" << '\n';
        }
        if(not m.label.empty() and m.z.has_value()) {
            // On a 3-d pad the label lies where the view projects the point: the view exists once
            // the pad has been painted
            const std::string label = "marker_label_" + id;
            out << indent << "gPad->Update();" << '\n'
                << indent << "Double_t " << name << "_at[3] = {" << markerCoordinates(m, ", ")
                << "};" << '\n'
                << indent << "Double_t " << name << "_on[3];" << '\n'
                << indent << "gPad->GetView()->WCtoNDC(" << name << "_at, " << name << "_on);"
                << '\n'
                << indent << "TLatex *" << label << " = new TLatex(" << name << "_on[0], " << name
                << "_on[1], \"  " << rootEscape(m.label) << "\");" << '\n'
                << indent << label << "->SetTextAlign(12);" << '\n'
                << indent << label << "->SetTextSize(0.04);" << '\n'
                << indent << label << "->SetTextColor(" << std::to_underlying(m.colour) << ");"
                << '\n'
                << indent << label << "->Draw();" << '\n';
        }
        else if(not m.label.empty()) {
            const std::string name = "marker_label_" + id;
            out << indent << "TLatex *" << name << " = new TLatex(" << m.x << ", " << m.y
                << ", \"  " << rootEscape(m.label) << "\");" << '\n'
                << indent << name << "->SetTextAlign(12);" << '\n'
                << indent << name << "->SetTextSize(0.04);" << '\n'
                << indent << name << "->SetTextColor(" << std::to_underlying(m.colour) << ");"
                << '\n'
                << indent << name << "->Draw();" << '\n';
        }
    }
    return out.str();
}

/******************************************************************************/
/**
 * The canvas of the macro: ROOT's style, the canvas, its label (the title of the figure, in a box
 * above the pads; without it the pads take the whole canvas) and the pad divided into the grid of
 * the plots. The label's text has one size (CANVAS_LABEL_TEXT_SIZE), whatever its letters, unless it is
 * too wide for the box: then it is drawn just small enough (ROOT measures it, as TPaveLabel would,
 * at the size TPaveLabel derives from the box's height in pixels).
 *
 * @param c_dim The canvas' width and height in pixels
 * @param c_div The number of pads in x and y direction
 * @param label The canvas label
 * @param show_label Whether the label is shown
 * @param indent The indentation of every line
 * @return The statements
 */
std::string canvasOf(
    const std::tuple<std::uint32_t, std::uint32_t> &c_dim,
    const std::tuple<std::size_t, std::size_t> &c_div,
    const std::string &label,
    bool show_label,
    const std::string &indent
) {
    GClassicStream result;

    result << indent << "gROOT->Reset();" << '\n'
           << indent << "gStyle->SetCanvasColor(0);" << '\n'
           << indent << "gStyle->SetStatBorderSize(1);" << '\n'
           << indent << "gStyle->SetOptStat(0);" << '\n'
           << '\n'
           << indent << R"(TCanvas *cc = new TCanvas("cc", "cc",0,0,)" << std::get<0>(c_dim) << ","
           << std::get<1>(c_dim) << ");" << '\n'
           << '\n';
    if(show_label) {
        std::ostringstream size;
        size.imbue(std::locale::classic());
        size << CANVAS_LABEL_TEXT_SIZE;
        result << indent << "TPaveLabel* canvasTitle = new TPaveLabel(0.2,0.95,0.8,0.99, \""
               << rootEscape(label) << "\");" << '\n'
               << indent << "{ // one text size, whatever the letters; smaller only if too wide"
               << '\n'
               << indent << "   const double x1 = 0.2, y1 = 0.95, x2 = 0.8, y2 = 0.99;" << '\n'
               << indent << "   const double pad_w = gPad->XtoPixel(gPad->GetX2());" << '\n'
               << indent << "   const double pad_h = gPad->YtoPixel(gPad->GetY1());" << '\n'
               << indent << "   const double room = 0.95 * (x2 - x1);" << '\n'
               << indent << "   TLatex label(0., 0., canvasTitle->GetLabel());" << '\n'
               << indent << "   label.SetTextFont(canvasTitle->GetTextFont());" << '\n'
               << indent << "   const auto width_at = [&](double size) { // of the box's height"
               << '\n'
               << indent << "      const double box_h = (y2 - y1) * pad_h;" << '\n'
               << indent << "      label.SetTextSize(size * box_h / TMath::Min(pad_w, pad_h));"
               << '\n'
               << indent << "      return label.GetXsize() / (gPad->GetX2() - gPad->GetX1());"
               << '\n'
               << indent << "   };" << '\n'
               << indent << "   double size = " << size.str() << ";" << '\n'
               << indent << "   double width = width_at(size);" << '\n'
               << indent << "   for(int pass = 0; pass < 4 && width > room; ++pass) {" << '\n'
               << indent << "      size *= room / width; // a width is not quite proportional"
               << '\n'
               << indent << "      width = width_at(size);" << '\n'
               << indent << "   }" << '\n'
               << indent << "   canvasTitle->SetTextSize(size);" << '\n'
               << indent << "}" << '\n'
               << indent << "canvasTitle->Draw();" << '\n'
               << '\n'
               << indent
               << R"(TPad* graphPad = new TPad("Graphs", "Graphs", 0.01, 0.01, 0.99, 0.94);)"
               << '\n';
    }
    else {
        result << indent
               << R"(TPad* graphPad = new TPad("Graphs", "Graphs", 0.01, 0.01, 0.99, 0.99);)"
               << '\n';
    }
    result << indent << "graphPad->Draw();" << '\n'
           << indent << "graphPad->Divide(" << std::get<0>(c_div) << "," << std::get<1>(c_div)
           << ");" << '\n'
           << '\n';

    return result.str();
}

} // anonymous namespace

/******************************************************************************/
/**
 * The ROOT-macro file extension.
 *
 * @return The string ".C"
 */
std::string GRootEmitter::fileExtension() const {
    return {".C"};
}

/******************************************************************************/
/**
 * Emits the overall plot as a ROOT macro: the canvas and its pads, then, for every pad, the
 * declarations of its series' data, the data, and the drawing, each written from what the series'
 * plotters report (their plot specs, columns and draw styles), as the other backends do.
 *
 * @param gpd The designer holding the plotters and canvas configuration
 * @return The complete ROOT macro source code for the canvas and all registered plotters
 */
std::string GRootEmitter::emitDocument(const GPlotDesigner &gpd) const {
    return emitRoot(
        documentOf(gpd, gpd.plotters_cnt_, gpd.c_x_div_, gpd.c_y_div_),
        gpd.pending_plot_name_
    );
}

/******************************************************************************/
/**
 * The ROOT macro of a document (see GRootEmitter::emitDocument()).
 *
 * @param document The document
 * @param plot_name The name of the macro's file; a macro that prints itself names its picture after it
 * @return The macro
 */
std::string emitRoot(const PlotDocument &document, const std::filesystem::path &plot_name) {
    const PlotCanvas &canvas = document.canvas;
    const std::string &indent = canvas.indent;

    GClassicStream result;
    std::size_t const max_plots = canvas.x_div * canvas.y_div;

    warnPadOverflow("GRootEmitter::emitDocument()", canvas.label, document.pads.size(), max_plots);

    std::vector<std::vector<RootSeries>> pads;
    for(const auto &[place, plot_pad] :
        Gem::Common::enumerate(document.pads) | std::views::take(max_plots)) {
        pads.push_back(padOf(plot_pad, static_cast<std::size_t>(place)));
    }

    result << "{" << '\n'
           << canvasOf(
                  {canvas.x_dim, canvas.y_dim},
                  {canvas.x_div, canvas.y_div},
                  canvas.label,
                  canvas.show_canvas_label,
                  indent
              )
           << '\n';

    result << indent << "//===================  Header Section ====================" << '\n'
           << '\n';
    for(const auto &pad : pads) {
        result << padSection(pad, "Header", headerOf, indent) << '\n';
    }

    result << indent << "//===================  Data Section ======================" << '\n'
           << '\n';
    for(const auto &pad : pads) {
        result << padSection(pad, "Body", bodyOf, indent) << '\n';
    }

    result << indent << "//===================  Plot Section ======================" << '\n'
           << '\n';
    for(const auto &[idx, pad] : Gem::Common::enumerate(pads)) {
        const GPlotSpec &spec = pad[0].spec;
        result << indent << "graphPad->cd(" << static_cast<std::size_t>(idx) + 1 << ");"
               << '\n'; /* cd starts at 1 */
        // The scale of an axis belongs to the pad and is set before anything is drawn into it.
        if(spec.x_log) {
            result << indent << "gPad->SetLogx(1);" << '\n';
        }
        if(spec.y_log) {
            result << indent << "gPad->SetLogy(1);" << '\n';
        }
        const auto footer = [&pad](const RootSeries &s, const std::string &in) {
            return footerOf(s, pad, in);
        };
        result << padSection(pad, "Footer", footer, indent)
               << rootMarkers(*pad[0].plot_pad, static_cast<std::size_t>(idx), indent)
               << padFinish(pad, indent);
        // The labels of such an axis can only be arranged once the pad knows its range.
        if(spec.x_log or spec.y_log) {
            emitRootLogAxisLabels(result, indent);
        }
        result << '\n';
    }

    result << indent << "graphPad->cd();" << '\n' << indent << "cc->cd();" << '\n';

    // Check if we are supposed to output a png file
    if(canvas.add_print_command && not plot_name.empty()) {
        // The picture is named by the macro's file name alone, without its directory, so that the
        // macro works from wherever it lies (and is moved); make sure there are no white spaces
        std::string const plot_name_local =
            Gem::Common::trimWhitespace(plot_name.filename().string());
        result << '\n'
               << indent << "// Print out the data of this file to a png file" << '\n'
               << indent << "cc->Print(\"" << plot_name_local << ".png\");" << '\n';
    }

    result << "}" << '\n';

    return result.str();
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
