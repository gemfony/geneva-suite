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
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <ios>
#include <locale>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, exception types, GClassicStream,
// ...); make them visible here without per-name qualification. This affects lookup only within
// Gem::Dietrich.
using namespace Gem::Common;

namespace {

/******************************************************************************/
/**
 * Escape a user-supplied string for safe inclusion inside a ROOT C-string literal (axis/plot/canvas
 * labels, TF1/TF2 formulae) or a // comment. Without this, a label containing a double quote,
 * backslash or newline would produce a non-compiling macro (or, inside a comment, inject code past
 * the comment). ROOT TLatex markup (\#frac, \#sqrt, braces) passes through unchanged. ROOT reads a text
 * as Latin-1, so a letter of UTF-8 that Latin-1 has (an umlaut, an accent, a micro sign) is written as
 * its Latin-1 byte; for others ROOT has its markup (\#mu, \#rightarrow).
 */
std::string rootEscape(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    for(std::size_t i = 0; i < in.size(); ++i) {
        char const c = in[i];
        // U+00A0 to U+00FF: the lead byte 0xc2 or 0xc3 holds the upper two bits
        const auto lead = static_cast<unsigned char>(c);
        if((lead == 0xc2 or lead == 0xc3) and i + 1 < in.size()) {
            const unsigned low = static_cast<unsigned char>(in[++i]) & 0x3fU;
            out += std::format("\\{:03o}", ((lead & 0x3U) << 6U) | low);
            continue;
        }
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
 * A title of a ROOT object: rootEscape(), with each semicolon as "#;" -- ROOT takes what follows a plain
 * one as the title of the x axis.
 *
 * @param title The title
 * @return The text for the literal
 */
std::string rootTitle(const std::string &title) {
    std::string out;
    for(char const c : rootEscape(title)) {
        out += c == ';' and not out.ends_with('#') ? "#;" : std::string(1, c);
    }
    return out;
}

/******************************************************************************/
/**
 * Emits the ROOT lines that give an object the colours of its series: its line's and its markers'
 * own colours where the series has them (GDrawStyle::line_colour, GDrawStyle::marker_colour), else,
 * in a pad that holds several series, the colour of the series' place; an object alone in its pad
 * without colours of its own keeps ROOT's.
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param obj The ROOT object variable name
 * @param style How the series is drawn
 * @param place The position of the series in its pad, if the pad holds several series
 */
void emitRootSeriesColour(
    std::ostream &s,
    const std::string &indent,
    const std::string &obj,
    const GDrawStyle &style,
    std::optional<std::size_t> place
) {
    const auto colour_of = [&place](std::optional<Color> own) -> std::optional<int> {
        if(own.has_value()) {
            return std::to_underlying(*own);
        }
        if(place.has_value()) {
            return placeColour(*place).root;
        }
        return std::nullopt;
    };
    if(const auto line = colour_of(style.line_colour); line.has_value()) {
        s << indent << obj << "->SetLineColor(" << *line << ");" << '\n';
    }
    if(const auto marker = colour_of(style.marker_colour); marker.has_value()) {
        s << indent << obj << "->SetMarkerColor(" << *marker << ");" << '\n';
    }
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
/** The gap between the frame and a legend outside it (OUTSIDE_RIGHT), in coordinates of the pad */
constexpr double OUTSIDE_LEGEND_GAP = 0.02;
/**
 * The leftmost a legend outside the frame (OUTSIDE_RIGHT) reaches when a long label widens it, in
 * coordinates of the pad: the frame keeps at least the left half of the pad
 */
constexpr double OUTSIDE_LEGEND_MIN_X1 = 0.5;

/******************************************************************************/
/**
 * One entry of a ROOT legend: the entry of the description (GLegendEntry) together with the
 * name of the object in the script whose look its sample copies.
 */
struct RootLegendEntry {
    std::string object;  ///< the name of the series' or marker's object in the script
    std::string label;   ///< the text of the entry
    LegendSample sample; ///< what the sample shows
    bool marker;         ///< whether it names a marker, whose class (TMarker) has no name to set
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
 * there. OUTSIDE_RIGHT puts legendBox()'s box right of the frame, and widens the pad's right margin
 * so that the frame ends left of the box, also where a long label widens the box; the pad is
 * painted once, with its final margin.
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
 * the last row says how many more there are, without a sample. (These are the pad's series and
 * markers with a label.)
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
    s << indent << "{ // the legend: the series and markers of the pad that carry a label" << '\n';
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
        if(position == LegendPosition::OUTSIDE_RIGHT) {
            std::ostringstream margin;
            margin.imbue(std::locale::classic());
            margin << (1. - x1) + OUTSIDE_LEGEND_GAP;
            s << indent << "   gPad->SetRightMargin(" << margin.str()
              << "); // the frame ends left of the legend" << '\n';
        }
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
            if(not e.marker) {
                // The object is named after its variable, so that a reader of the drawn canvas can
                // tell it.
                s << indent << "   " << e.object << "->SetName(\"" << e.object << "\");" << '\n';
            }
            s << indent << "   legend->AddEntry(" << e.object << ", " << label << ", \""
              << rootLegendOption(e.sample) << "\");" << '\n';
        }
    }
    if(listed < entries.size()) {
        s << indent << "   legend->AddEntry((TObject *)nullptr, \"and " << (entries.size() - listed)
          << R"( more", ""); // a note: no sample)" << '\n';
    }
    if(not roots_own) {
        // The room of a label is the box less the margin of the samples, and a little air. The
        // box is written out: the legend knows its coordinates in the pad only once it is painted.
        const bool outside = position == LegendPosition::OUTSIDE_RIGHT;
        const bool grows_left = position == LegendPosition::TOP_RIGHT or
                                position == LegendPosition::BOTTOM_RIGHT or
                                position == LegendPosition::CENTER_RIGHT or outside;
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
        if(outside) {
            std::ostringstream limits;
            limits.imbue(std::locale::classic());
            limits << "legend->SetX1(TMath::Min(x1, TMath::Max(" << OUTSIDE_LEGEND_MIN_X1
                   << ", x2 - width)));";
            std::ostringstream margin;
            margin.imbue(std::locale::classic());
            margin << "gPad->SetRightMargin(1. - legend->GetX1() + " << OUTSIDE_LEGEND_GAP << ");";
            s << indent << "         // at most to the middle of the pad; the frame ends left of it"
              << '\n'
              << indent << "         " << limits.str() << '\n'
              << indent << "         legend->SetMargin(sample_width / (x2 - legend->GetX1()));"
              << '\n'
              << indent << "         " << margin.str() << '\n';
        }
        else if(grows_left) {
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
 * (GPlotSpec::pad_title): ROOT takes a pad's title from the first object drawn into it,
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
      << indent << "         n->SetTitle(\"" << rootTitle(title) << "\");" << '\n'
      << indent << "         break;" << '\n'
      << indent << "      }" << '\n'
      << indent << "   }" << '\n'
      << indent << "   gPad->Modified();" << '\n'
      << indent << "}" << '\n';
}

/******************************************************************************/
/**
 * The ends of an axis that leaves some room around what the pad holds: a twentieth of it, or on a
 * logarithmic axis a factor.
 *
 * @param span The lowest and the highest value on the axis
 * @param log Whether the axis is logarithmic
 * @return The ends of the axis
 */
PadRange::Span withRoom(PadRange::Span span, bool log) {
    const auto [lo, hi] = span;
    if(log) {
        return {lo / 1.1, hi * 1.1};
    }
    const double room = 0.05 * (hi - lo);
    return {lo - room, hi + room};
}

/******************************************************************************/
/**
 * Emits what a ROOT pad of 2-d graphs needs after all of them are drawn where they do not all lie in
 * the frame of the first: a frame that holds the range of the pad (rangeOf()). ROOT takes the frame from
 * the first graph alone, and begins a logarithmic axis at a thousandth of its upper end if a value
 * is 0.
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param first The name of the pad's first graph, whose frame is the pad's
 * @param pad The pad
 * @param room Whether the frame leaves a legend in a corner a band of its own below or above the
 *        data (GPlotSpec::legend_room)
 */
void emitRootGraphFrame(
    std::ostream &s,
    const std::string &indent,
    const std::string &first,
    const PlotPad &pad,
    bool room
) {
    const GPlotSpec &axes = pad.primary().spec;
    const LegendPosition position = pad.legend_place;
    const PadRange range = rangeOf(pad);
    const auto [x_lo, x_hi] = withRoom(range.x, axes.x_log);
    const auto [y_lo, y_hi] = withRoom(range.y, axes.y_log);
    s << indent << "{ // one frame for all graphs and markers of this pad" << '\n'
      << indent << "   " << first << "->GetXaxis()->SetLimits(" << x_lo << ", " << x_hi << ");"
      << '\n'
      << indent << "   " << first << "->SetMinimum(" << y_lo << ");" << '\n'
      << indent << "   " << first << "->SetMaximum(" << y_hi << ");" << '\n';
    const bool bottom =
        position == LegendPosition::BOTTOM_LEFT or position == LegendPosition::BOTTOM_RIGHT;
    const bool top = position == LegendPosition::TOP_LEFT or position == LegendPosition::TOP_RIGHT;
    if(room and not pad.legend.empty() and (bottom or top)) {
        // A band of the legend's own: the frame is extended so that the data lie above (or below)
        // the legend's box and a little air, whatever the data are.
        const auto [x1, y1, x2, y2] = legendBox(position, pad.legend.size());
        const auto &[lowest, highest] = range.y;
        std::ostringstream edge;
        edge.imbue(std::locale::classic());
        edge << (bottom ? y2 + 0.02 : y1 - 0.02);
        s << indent << "   { // the legend's band: no data under the legend, by construction"
          << '\n'
          << indent << "      const double edge = " << edge.str() << "; // of the pad" << '\n'
          << indent
          << "      const double r = (edge - gPad->GetBottomMargin()) / (1. - "
             "gPad->GetBottomMargin() - gPad->GetTopMargin());"
          << '\n'
          << indent << "      const bool log_y = gPad->GetLogy();" << '\n'
          << indent << "      const auto f = [&](double v) { return log_y ? TMath::Log10(v) : v; };"
          << '\n'
          << indent
          << "      const auto g = [&](double v) { return log_y ? TMath::Power(10., v) : v; };"
          << '\n'
          << indent << "      const double lo = f(" << y_lo << "), hi = f(" << y_hi << ");" << '\n';
        if(bottom) {
            s << indent << "      const double new_lo = (f(" << lowest
              << ") - r * hi) / (1. - r); // the lowest datum at the band's top" << '\n'
              << indent << "      if(new_lo < lo) " << first << "->SetMinimum(g(new_lo));" << '\n';
        }
        else {
            s << indent << "      const double new_hi = lo + ((f(" << highest
              << ") - lo) / r); // the highest datum at the band's bottom" << '\n'
              << indent << "      if(new_hi > hi) " << first << "->SetMaximum(g(new_hi));" << '\n';
        }
        s << indent << "   }" << '\n';
    }
    s << indent << "   gPad->Modified();" << '\n' << indent << "}" << '\n';
}

/******************************************************************************/
/** @brief The least offset of the title of an x axis labelled with powers of ten (ROOT's own: 1) */
constexpr double LOG_TITLE_OFFSET = 1.3;

/**
 * Emits what a ROOT pad with a logarithmic axis needs after everything is drawn. ROOT labels a
 * logarithmic axis at the powers of ten only, so an axis that lies between two of them would
 * carry no number at all. For an axis of fewer than three decades the emitted block asks for the
 * labels in between and has them written out (300 instead of 3x10^2). The raised exponents of the
 * other labels make them higher than plain numbers, so the title of such an x axis is moved down to
 * LOG_TITLE_OFFSET, clear of them. The block looks at the objects of the current pad and needs no
 * names.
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
      << indent << "      else if(gPad->GetLogx()) h->GetXaxis()->SetTitleOffset(TMath::Max("
      << LOG_TITLE_OFFSET
      << ", double(h->GetXaxis()->GetTitleOffset()))); // clear of the exponents" << '\n'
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
 * single-space placeholder ROOT needs to suppress its default object title. The footers of the
 * graphs and histograms share it.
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
        s << indent << obj << "->SetTitle(\"" << rootTitle(label) << "\");" << '\n';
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
 * its columns and its draw style -- and where it stands in the pad.
 */
struct RootSeries {
    const PadSeries *series = nullptr;            ///< the series of the document
    const PlotPad *plot_pad = nullptr;            ///< the pad of the document it is drawn into
    GPlotSpec spec;                               ///< what to draw (the series' spec)
    std::span<const std::vector<double>> columns; ///< its data (the series' columns)
    bool secondary = false;                       ///< an overlay of the pad's primary series
    std::size_t parent_id = 0;                    ///< the place of the pad (an overlay's)
    std::size_t own_id =
        0; ///< the place of the pad (a primary), or of the overlay among the overlays
    bool shares_pad = false; ///< the pad holds several series
    bool on_frame = false;   ///< it is drawn into the pad's empty frame (emitRootFlatFrame())
};

/**
 * @param s A series
 * @return The suffix that makes the names of its objects in the macro unique: "_<id>" for a primary
 *         series, "_<parent id>_<place>" for an overlay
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
    return s.columns.empty() ? 0 : s.columns[0].size();
}

/**
 * @param s A series
 * @param i The index of one of its columns
 * @return The column
 */
const std::vector<double> &doublesOf(const RootSeries &s, std::size_t i) {
    Gem::Common::checkThat(
        i < s.columns.size(),
        "the ROOT macro: column ",
        i,
        " of a plot of kind \"",
        Gem::Common::enumName(s.spec.kind),
        "\" is missing"
    );
    return s.columns[i];
}

/**
 * @param s A 3-d graph
 * @return true if a line joins its points
 */
bool curveOf(const RootSeries &s) {
    return s.spec.plot_mode == GraphPlotMode::CURVE and pointsOf(s) >= 2;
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
        // is the sample, unless there is only the best one.
        return "pm3d_" + suffix + (pointsOf(s) == 1 ? "_0" : "_1");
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
 * @param option A ROOT draw option
 * @return Whether it holds "same" (in any case): it is then drawn over what the pad holds
 */
bool holdsSame(const std::string &option) {
    return Detail::upperCase(option).contains("SAME");
}

/**
 * ROOT's draw option of a series: its spec's drawing arguments, or one made from its draw
 * style or its kind. An overlay, and a series in the pad's empty frame, is drawn with "same" and
 * without axes of its own, whatever its drawing arguments say: ROOT would clear the pad first.
 *
 * @param s The series
 * @return The draw option
 */
std::string drawOptionOf(const RootSeries &s) {
    const PlotKind kind = s.spec.kind;
    if(kind == PlotKind::GRAPH_4D) {
        return {}; // drawn marker by marker
    }
    const bool graph_2d = kind == PlotKind::GRAPH_2D or kind == PlotKind::GRAPH_2D_ERR;
    const bool over = s.secondary or s.on_frame;
    std::string option = s.spec.drawing_args;
    if(option.empty() and graph_2d) {
        // Markers, and a line through them for a curve, as the series' draw style says. ROOT draws
        // no axes for a graph of neither (a pad without a point to draw), so its markers are drawn,
        // in white (graph2DLook()).
        const GDrawStyle style = s.series->style;
        option = std::string(over ? "" : "A") + (style.markers or not style.line ? "P" : "") +
                 (style.line ? "L" : "");
    }
    else if(option.empty() and kind == PlotKind::GRAPH_3D) {
        option = "P";
    }
    if(not over) {
        return option;
    }
    if(graph_2d) {
        // "A" draws axes; the "a" of "same" is none
        std::string bare = option;
        if(const auto same = Detail::upperCase(bare).find("SAME"); same != std::string::npos) {
            bare.erase(same, 4);
        }
        if(std::erase_if(bare, [](char c) { return c == 'A' or c == 'a'; }) > 0) {
            option = bare.substr(0, bare.find_last_not_of(", ") + 1);
        }
    }
    if(not holdsSame(option)) {
        option += option.empty() ? "same" : ",same";
    }
    return option;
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
 * @return The declarations of its arrays
 */
std::string graphHeader(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const std::string n = to_string(pointsOf(s));
    for(const auto &[c, name] : Gem::Common::enumerate(arraysOf(s))) {
        out << indent << "double " << name << "[" << n << "];" << '\n';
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
 * @param s A series
 * @return Its place in its pad (the primary 0, an overlay its place among the overlays plus one), if
 *         the pad holds several series
 */
std::optional<std::size_t> placeOf(const RootSeries &s) {
    if(not s.shares_pad) {
        return std::nullopt;
    }
    return s.secondary ? s.own_id + 1 : 0;
}

/**
 * The axis titles, the plot title, the colours of the series (its own, or in a shared pad its
 * place's), and the width and style of its line.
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
    // In a pad that holds several graphs each one gets a colour of its own: the series' own, or
    // that of its place.
    const GDrawStyle style = s.series->style;
    emitRootSeriesColour(out, indent, graph, style, placeOf(s));
    if(s.spec.drawing_args.empty() and not(style.markers or style.line)) {
        out << indent << graph << "->SetMarkerColor(" << std::to_underlying(Color::WHITE) << ");"
            << '\n';
    }
    if(s.spec.line_width.has_value()) {
        out << indent << graph << "->SetLineWidth(" << *s.spec.line_width << ");" << '\n';
    }
    emitRootLineStyle(out, indent, graph, style.line_style);
    // The points of a scatter plot are small filled circles. ROOT's own default marker is a dot of
    // one pixel: a cloud of points came out faint and its legend sample invisible. A draw option of
    // the spec's own that names ROOT's star marker ("*") still decides, in shape and size.
    // A curve whose points all lie at one place would be such a dot as well.
    const bool one_place = std::ranges::all_of(s.columns, [](const std::vector<double> &c) {
        return std::ranges::adjacent_find(c, std::ranges::not_equal_to{}) == c.end();
    });
    if(style.markers and (one_place or not style.line) and not s.spec.drawing_args.contains('*')) {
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
 * The box of a pad of 3-d graphs. ROOT makes it for the primary alone and leaves out the points of an
 * overlay, and the markers, that lie beside it.
 */
struct RootBox {
    PadRange range;     ///< what the box holds (rangeOf())
    PadRange data;      ///< the range of the primary's points
    bool wider = false; ///< whether the box reaches beyond the primary's points along x or y
};

/**
 * @param pad A pad of 3-d graphs
 * @return Its box
 */
RootBox boxOf(const PlotPad &pad) {
    RootBox box{.range = rangeOf(pad), .data = rangeOf(pad, false)};
    box.wider = box.range.x != box.data.x or box.range.y != box.data.y;
    return box;
}

/**
 * The statements that give a 3-d graph a box that reaches beyond its points along x or y: the empty
 * histogram ROOT interpolates it onto, in cells of the size it would have over the points alone.
 *
 * @param s The primary of the pad
 * @param graph The name of its graph
 * @param box The box
 * @param indent The indentation of every line
 * @return The statements
 */
std::string widerBox(
    const RootSeries &s,
    const std::string &graph,
    const RootBox &box,
    const std::string &indent
) {
    const auto cells = [](std::optional<std::size_t> n, PadRange::Span whole, PadRange::Span data) {
        constexpr std::size_t ROOTS_OWN = 40;
        constexpr double MOST_CELLS = 500.; // ROOT's limit
        const double ratio = (whole.second - whole.first) / (data.second - data.first);
        const double wanted = static_cast<double>(n.value_or(ROOTS_OWN)) * ratio;
        return static_cast<std::size_t>(std::ceil(std::min(wanted, MOST_CELLS)));
    };
    const auto &[x, y, z, leaves_out] = box.range;
    GClassicStream out;
    out << indent << "TH2D *box_" << graph << " = new TH2D(\"box_" << graph << R"(", "", )"
        << cells(s.spec.n_bins_x, x, box.data.x) << ", " << x.first << ", " << x.second << ", "
        << cells(s.spec.n_bins_y, y, box.data.y) << ", " << y.first << ", " << y.second << ");"
        << '\n'
        << indent << "box_" << graph << "->SetDirectory(nullptr);" << '\n'
        << indent << graph << "->SetHistogram(box_" << graph << ");" << '\n';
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
 * The z range of the box is pinned to the lowest and highest value of the pad's 3-d graphs and markers,
 * so that the map lies at exactly those heights and an overlay drawn there sits on it. In a box wider
 * than the surface (RootBox::wider) its triangles are drawn (TRI1), as ROOT would continue an
 * interpolated surface at 0 to the walls of the box.
 *
 * @param s A 3-d graph with a projection (the primary of its pad)
 * @param graph The name of its graph
 * @param box The box of the pad (boxOf())
 * @param indent The indentation of every line
 * @return The statements that draw the projected surface
 */
std::string projectedSurface(
    const RootSeries &s,
    const std::string &graph,
    const RootBox &box,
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

    const auto [z_min, z_max] = box.range.z;
    const SurfaceProjection projection = s.spec.projection.value_or(SurfaceProjection::NONE);
    const bool surface = s.spec.surface.value_or(true);

    GClassicStream out;
    out << indent << graph << "->SetMinimum(" << z_min << ");" << '\n'
        << indent << graph << "->SetMaximum(" << z_max << ");" << '\n';

    if(projection == SurfaceProjection::CEILING and surface and not box.wider) {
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
        out << indent << graph << "->Draw(\"" << (box.wider ? "TRI1Z" : "SURF1Z") << "\");" << '\n';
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
        << indent << "         const double z_p = " << plane << ";" << '\n';
    if(box.wider) {
        // Beside the data the interpolation has no value
        out << indent << "         const double x_c = (x0 + x1) / 2., y_c = (y0 + y1) / 2.;" << '\n'
            << indent << "         if(x_c < " << box.data.x.first << " || x_c > "
            << box.data.x.second << " || y_c < " << box.data.y.first << " || y_c > "
            << box.data.y.second << ") continue;" << '\n';
    }
    out << indent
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
        out << indent << graph << "->Draw(\"" << (box.wider ? "TRI1 same" : "SURF1 same") << "\");"
            << '\n';
    }
    return out.str();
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
    out << '\n' << indent << lines << "->SetLineWidth(3);" << '\n';
    if(const auto colour = s.series->style.line_colour; colour.has_value()) {
        out << indent << lines << "->SetLineColor(" << std::to_underlying(*colour) << ");" << '\n';
    }
    out << indent << lines << "->Draw();" << '\n'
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
 * @param indent The indentation of every line
 * @return The statements that draw it: its points, their shadows, a projected surface, a line
 *         through the points
 */
std::string graph3DFooter(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const auto arrays = arraysOf(s);
    const std::string graph = "graph_" + suffixOf(s);
    const std::size_t n = pointsOf(s);
    const bool shadow = s.spec.floor_shadow.value_or(false);
    const std::optional<Color> marker_colour = s.series->style.marker_colour;
    // Every TGraph2D is born with the name "Graph2D" and filed under it in the current directory: a
    // second one in the macro would replace the first there (ROOT warns of a leak). A name of its
    // own avoids that.
    out << indent << "TGraph2D *" << graph << " = new TGraph2D(" << n << ", " << arrays[0] << ", "
        << arrays[1] << ", " << arrays[2] << ");" << '\n'
        << indent << graph << "->SetName(\"" << graph << "\");" << '\n'
        << indent << graph << "->SetMarkerStyle(20);" << '\n'
        << indent << graph << "->SetMarkerSize(1);" << '\n'
        << indent << graph << "->SetMarkerColor("
        << (marker_colour.has_value() ? std::to_underlying(*marker_colour)
                                      : placeColour(placeOf(s).value_or(1)).root)
        << ");" << '\n';
    // The grid a surface, colour map or contour is interpolated onto (ROOT's default: 40 x 40).
    if(s.spec.n_bins_x.has_value()) {
        out << indent << graph << "->SetNpx(" << *s.spec.n_bins_x << ");" << '\n';
    }
    if(s.spec.n_bins_y.has_value()) {
        out << indent << graph << "->SetNpy(" << *s.spec.n_bins_y << ");" << '\n';
    }
    const RootBox box = boxOf(*s.plot_pad);
    std::string option = drawOptionOf(s);
    const std::string view = Detail::upperCase(option);
    const bool flat = view.starts_with("COL") or view.starts_with("CONT");
    const bool wider = box.wider and not flat and not s.secondary;
    if(wider) {
        out << widerBox(s, graph, box, indent);
        if(view.starts_with("SURF")) { // see projectedSurface()
            option = view.contains('Z') ? "TRI1Z" : "TRI1";
        }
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
    if(flat and view.contains('Z') and not s.secondary) {
        out << indent << "gPad->SetRightMargin(" << "0.17" << ");" << '\n';
    }
    if(s.spec.projection.value_or(SurfaceProjection::NONE) == SurfaceProjection::NONE) {
        // The box of a primary is widened where something lies below or above it; otherwise ROOT
        // keeps its own range.
        if(not s.secondary and box.range.z != box.data.z) {
            out << indent << graph << "->SetMinimum(" << box.range.z.first << ");" << '\n'
                << indent << graph << "->SetMaximum(" << box.range.z.second << ");" << '\n';
        }
        if(shadow and s.secondary) {
            out << floorShadow(s, graph, indent);
        }
        out << indent << graph << "->Draw(\"" << option << "\");" << '\n';
        if(shadow and not s.secondary) {
            out << indent << "gPad->Update();" << '\n'
                << floorShadow(s, graph, indent) << indent << graph << "->Draw(\"P,same\");"
                << '\n';
        }
    }
    else {
        out << projectedSurface(s, graph, box, indent);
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
 * and blue.
 *
 * @param s A 4-d graph
 * @param indent The indentation of every line
 * @return The statements that draw it
 */
std::string
// NOLINTNEXTLINE(readability-function-size) -- one ROOT block, emitted line by line in the order ROOT reads it
graph4DFooter(const RootSeries &s, const std::string &indent) {
    const auto &x_col = doublesOf(s, 0);
    const auto &y_col = doublesOf(s, 1);
    const auto &z_col = doublesOf(s, 2);
    const auto &w_col = doublesOf(s, 3);
    const std::size_t data_size = pointsOf(s);
    const auto [min_marker_size, max_marker_size] = s.spec.marker_size.value_or(
        std::make_tuple(DEFAULT_MIN_MARKER_SIZE, DEFAULT_MAX_MARKER_SIZE)
    );
    const bool small_w_large_marker = s.spec.small_w_large_marker.value_or(true);
    const std::string suffix = suffixOf(s);

    // The w-ordered index permutation, the best first
    std::vector<std::size_t> order =
        std::views::iota(0uz, data_size) | std::ranges::to<std::vector<std::size_t>>();
    std::ranges::sort(order, [&w_col, small_w_large_marker](std::size_t a, std::size_t b) {
        return small_w_large_marker ? w_col[a] < w_col[b] : w_col[a] > w_col[b];
    });
    const auto [w_min, w_max] = s.series->w_range.value_or(columnRange(w_col));

    GClassicStream out;

    // The frame of a pad's primary holds the points of every 4-d graph laid over it, and the markers:
    // an overlay draws no frame of its own, and its points outside the primary's would lie outside
    // the box.
    if(not s.secondary) {
        const auto &[x, y, z, leaves_out] = rangeOf(*s.plot_pad);
        // The frame's name carries the plot's suffix, so two 4-d plots on one canvas do not collide.
        const std::string frame = "fr_" + suffix;
        out << indent << "TH3F *" << frame << " = new TH3F(\"" << frame << "\",\"" << frame << "\","
            << "10, " << x.first << ", " << x.second << ", "
            << "10, " << y.first << ", " << y.second << ", "
            << "10, " << z.first << ", " << z.second << ");" << '\n'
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

    // The best point is blue and the others red; in a pad of several graphs each has the colour of its
    // place, and its best point is told by its size
    const std::optional<std::size_t> place = placeOf(s);
    const int best_colour = placeColour(place.value_or(0)).root;
    const int colour = placeColour(place.value_or(1)).root;
    const double w_range = w_max - w_min;
    // Where every w is the same, every point is as good as the best and gets the largest marker
    const double share_of_equals = small_w_large_marker ? 0. : 1.;
    std::size_t pos = 0;
    for(std::size_t const idx : order) {
        const std::string marker = "pm3d_" + suffix + "_" + to_string(pos);
        const double w = w_col[idx];

        // The w value as a marker size: by default, the smallest w gets the largest marker
        const double share = w_range > 0. ? (w - w_min) / w_range : share_of_equals;
        double marker_size = 0.;
        if(0 == pos) {
            marker_size = 2 * max_marker_size;
        }
        else if(small_w_large_marker) {
            marker_size =
                min_marker_size + ((max_marker_size - min_marker_size) * std::pow(1. - share, 8.));
        }
        else {
            marker_size =
                min_marker_size + ((max_marker_size - min_marker_size) * std::pow(share, 8));
        }

        // The marker's only point: a TPolyMarker3D(1) given point n > 0 grows to n + 1 points, the
        // ones before at the origin, which every marker after the first painted there.
        out << indent << "TPolyMarker3D *" << marker << " = new TPolyMarker3D(1);" << '\n'
            << indent << marker << "->SetPoint(0, " << x_col[idx] << ", " << y_col[idx] << ", "
            << z_col[idx] << "); // w = " << w << '\n'
            << indent << marker << "->SetMarkerSize(" << marker_size << ");" << '\n'
            << indent << marker << "->SetMarkerColor(" << (0 == pos ? best_colour : colour) << ");"
            << '\n'
            << indent << marker << "->SetMarkerStyle(8);" << '\n'
            << indent << marker << "->Draw();" << '\n'
            << '\n';

        pos++;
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
    const std::size_t n_x = s.spec.n_bins_x.value_or(DEFAULT_N_BINS);
    const auto [lo_x, hi_x] = binnedRange(*s.series);
    if(s.spec.kind == PlotKind::HIST_2D) {
        const std::size_t n_y = s.spec.n_bins_y.value_or(DEFAULT_N_BINS);
        const auto [lo_y, hi_y] = binnedRange(*s.series, true);
        out << indent << "TH2D *" << hist << " = new TH2D(\"" << hist << "\", \"" << hist << "\","
            << n_x << ", " << lo_x << ", " << hi_x << "," << n_y << ", " << lo_y << ", " << hi_y
            << ");" << '\n'
            << '\n';
    }
    else {
        out << indent << (s.spec.kind == PlotKind::HIST_1I ? "TH1I *" : "TH1D *") << hist
            << " = new " << (s.spec.kind == PlotKind::HIST_1I ? "TH1I" : "TH1D") << "(\"" << hist
            << "\", \"" << hist << "\"," << n_x << ", " << lo_x << ", " << hi_x << ");" << '\n'
            << '\n';
    }
    return out.str();
}

/**
 * The value a histogram is filled with: the entry itself, but for one on the upper edge of a fixed
 * range, which ROOT would count as beyond it; it gets the middle of the last bin, as the other backends
 * count it there.
 *
 * @param value The entry
 * @param range The fixed range of the axis, if it has one
 * @param n_bins The number of its bins
 * @return The value
 */
double filledValue(
    double value,
    const std::optional<std::tuple<double, double>> &range,
    std::optional<std::size_t> n_bins
) {
    if(not range.has_value() or value != std::get<1>(*range)) {
        return value;
    }
    const auto [lo, hi] = *range;
    return hi - ((hi / 2. - lo / 2.) / static_cast<double>(n_bins.value_or(DEFAULT_N_BINS)));
}

/**
 * @param s A histogram
 * @param indent The indentation of every line
 * @return The statements that fill it, an entry per line
 */
std::string histogramBody(const RootSeries &s, const std::string &indent) {
    GClassicStream out;
    const std::string hist = legendObjectOf(s);
    for(std::size_t i = 0; i < pointsOf(s); ++i) {
        const double x = filledValue(doublesOf(s, 0)[i], s.spec.range_x, s.spec.n_bins_x);
        out << indent << hist << "->Fill(";
        switch(s.spec.kind) {
        case PlotKind::HIST_1I:
            // A whole number, as the int32 the series holds
            out << x;
            break;
        case PlotKind::HIST_2D:
            out << std::showpoint << x << ", "
                << filledValue(doublesOf(s, 1)[i], s.spec.range_y, s.spec.n_bins_y);
            break;
        default:
            out << std::showpoint << x;
            break;
        }
        out << ");" << '\n';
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
    // Of several histograms in a pad each has the colour of its place
    emitRootSeriesColour(out, indent, hist, s.series->style, placeOf(s));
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
        "the ROOT backend: the function \"",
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
    out << ");" << '\n';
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
    // A function alone in its pad without a colour of its own keeps ROOT's.
    emitRootSeriesColour(out, indent, function, s.series->style, placeOf(s));
    emitRootTitle(out, indent, function, s.spec.name);
    out << indent << function << "->Draw(\"" << drawOptionOf(s) << "\");" << '\n' << '\n';
    return out.str();
}

/******************************************************************************/
/**
 * Emits the empty frame of a pad of flat histograms or functions, into which all of its series are
 * drawn: ROOT would take the axes of the first and cut the others off. The frame holds the range of the
 * pad (rangeOf()); the values of 1-d functions, whose formulas ROOT alone can compute, are looked up
 * by the macro.
 *
 * @param s The stream the ROOT macro lines are written to
 * @param indent The indentation prefix of the emitted lines
 * @param pad The series of the pad
 */
void emitRootFlatFrame(
    std::ostream &s,
    const std::string &indent,
    const std::vector<RootSeries> &pad
) {
    const GPlotSpec &spec = pad[0].spec;
    const PadRange range = rangeOf(*pad[0].plot_pad);
    const auto [x_lo, x_hi] = withRoom(range.x, spec.x_log);
    const auto [y_lo, y_hi] = withRoom(range.y, spec.y_log);
    const bool histogram = spec.kind == PlotKind::HIST_1D or spec.kind == PlotKind::HIST_1I;
    s << indent << "{ // one frame for all series and markers of this pad" << '\n';
    if(spec.kind == PlotKind::FUNCTION_1D) {
        // The markers' heights, if there are any, and the functions' values
        const bool known = range.y != PadRange::NOTHING;
        s << indent << "   double y_lo = " << (known ? range.y.first : 1e300)
          << ", y_hi = " << (known ? range.y.second : -1e300) << ";" << '\n'
          << indent << "   for(TF1 *f : {";
        for(const auto &[pos, function] : Gem::Common::enumerate(pad)) {
            s << (pos == 0 ? "" : ", ") << legendObjectOf(function);
        }
        s << "}) {" << '\n'
          << indent << "      for(int i = 0; i <= 1000; ++i) {" << '\n'
          << indent
          << "         const double y = f->Eval(f->GetXmin() + i * (f->GetXmax() - f->GetXmin()) / "
             "1000.);"
          << '\n'
          << indent << "         if(!TMath::Finite(y)" << (spec.y_log ? " || y <= 0." : "")
          << ") continue;" << '\n'
          << indent << "         y_lo = TMath::Min(y_lo, y); y_hi = TMath::Max(y_hi, y);" << '\n'
          << indent << "      }" << '\n'
          << indent << "   }" << '\n'
          << indent << "   if(y_lo >= y_hi) { y_lo "
          << (spec.y_log ? "/= 2.; y_hi *= 2." : "-= .5; y_hi += .5") << "; }" << '\n'
          << indent << "   const double room = "
          << (spec.y_log ? "0.05 * TMath::Log10(y_hi / y_lo)" : "0.05 * (y_hi - y_lo)") << ";"
          << '\n';
    }
    s << indent << "   TH1F *frame = gPad->DrawFrame(" << x_lo << ", ";
    if(spec.kind != PlotKind::FUNCTION_1D) {
        // The bars of a histogram stand on the axis
        s << (histogram ? range.y.first : y_lo) << ", " << x_hi << ", " << y_hi;
    }
    else if(spec.y_log) {
        s << "y_lo * TMath::Power(10., -room), " << x_hi << ", y_hi * TMath::Power(10., room)";
    }
    else {
        s << "y_lo - room, " << x_hi << ", y_hi + room";
    }
    s << ");" << '\n';
    emitRootTitle(s, indent + "   ", "frame", spec.name);
    s << indent << "   frame->GetXaxis()->SetTitle(\"" << rootEscape(spec.x_label) << "\");" << '\n'
      << indent << "   frame->GetYaxis()->SetTitle(\"" << rootEscape(spec.y_label) << "\");" << '\n'
      << indent << "}" << '\n';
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
 * @param indent The indentation of every line
 * @return The statements that draw the series
 */
std::string footerOf(const RootSeries &s, const std::string &indent) {
    switch(s.spec.kind) {
    case PlotKind::GRAPH_2D:
        return graph2DFooter(s, indent);
    case PlotKind::GRAPH_2D_ERR:
        return graph2EDFooter(s, indent);
    case PlotKind::GRAPH_3D:
        return graph3DFooter(s, indent);
    case PlotKind::GRAPH_4D:
        return graph4DFooter(s, indent);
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
 * Whether a pad is drawn into an empty frame of its range (emitRootFlatFrame()): one of 1-d or flat 2-d
 * histograms or functions that hold more than the primary's own axes show -- several series, or a
 * marker beside the first.
 *
 * @param pad The pad
 * @return true for such a pad
 */
bool needsFlatFrame(const PlotPad &pad) {
    const GPlotSpec &spec = pad.primary().spec;
    if(spec.kind == PlotKind::GRAPH_2D or spec.kind == PlotKind::GRAPH_2D_ERR or
       isThreeDimensional(spec)) {
        return false;
    }
    return pad.series.size() > 1 or rangeOf(pad) != rangeOf(pad, false);
}

/**
 * The series of a pad: the primary first, then its overlays in their order.
 *
 * @param plot_pad The pad
 * @param place The place of the pad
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
         .shares_pad = plot_pad.series.size() > 1,
         .on_frame = needsFlatFrame(plot_pad)}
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
    out << indent << "// " << section << " data for the primary series" << '\n'
        << of(pad[0], indent);
    for(const auto &s : pad | std::views::drop(1)) {
        out << indent << "// " << section << " data for overlay " << s.own_id << " of "
            << Gem::Common::enumName(pad[0].spec.kind) << '\n'
            << of(s, indent) << '\n';
    }
    return out.str();
}

/**
 * The name of the object of a marker in the macro.
 *
 * @param place The place of its pad
 * @param pos Its place among the markers of the pad (padMarkers())
 * @return The name
 */
std::string rootMarkerName(std::size_t place, std::size_t pos) {
    return "marker_" + std::to_string(place) + "_" + std::to_string(pos);
}

/**
 * What a pad draws after its series and markers: one frame and the legend for a pad of several
 * series or with markers the legend names, and a pad title set apart from the first series' label.
 *
 * @param pad The series of the pad
 * @param place The place of the pad (names its markers)
 * @param indent The indentation of every line
 * @return The statements
 */
std::string
padFinish(const std::vector<RootSeries> &pad, std::size_t place, const std::string &indent) {
    GClassicStream out;
    const PlotPad &plot_pad = *pad[0].plot_pad;
    const GPlotSpec &spec = pad[0].spec;
    // Graphs that do not all lie in the frame of the first, on a logarithmic axis or beside it, and
    // several graphs in any case, get one frame.
    if(spec.kind == PlotKind::GRAPH_2D or spec.kind == PlotKind::GRAPH_2D_ERR) {
        const PadRange range = rangeOf(plot_pad);
        if(pad.size() > 1 or not plot_pad.legend.empty() or range.leaves_out or
           range != rangeOf(plot_pad, false)) {
            emitRootGraphFrame(
                out,
                indent,
                legendObjectOf(pad[0]),
                plot_pad,
                spec.legend_room.value_or(false)
            );
        }
    }
    // The legend the description lists, each sample drawn from its series' object
    if(not plot_pad.legend.empty()) {
        std::vector<RootLegendEntry> root_entries;
        root_entries.reserve(plot_pad.legend.size());
        for(const auto &e : plot_pad.legend) {
            root_entries.push_back(
                {.object = e.marker.has_value() ? rootMarkerName(place, *e.marker)
                                                : legendObjectOf(pad.at(e.series)),
                 .label = e.label,
                 .sample = e.sample,
                 .marker = e.marker.has_value()}
            );
        }
        emitRootLegend(out, indent, plot_pad.legend_place, root_entries, isThreeDimensional(spec));
        out << indent << "gPad->Modified();" << '\n';
    }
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
        const std::string name = rootMarkerName(place, static_cast<std::size_t>(pos));
        if(m.shape != Marker::NONE and m.z.has_value()) {
            // On a 3-d pad: a poly-marker of one point in the pad's 3-d view
            out << indent << "TPolyMarker3D *" << name << " = new TPolyMarker3D(1, "
                << std::to_underlying(m.shape) << ");" << '\n'
                << indent << name << "->SetPoint(0, " << markerCoordinates(m, true, ", ") << ");"
                << '\n'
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
                << indent << "Double_t " << name << "_at[3] = {" << markerCoordinates(m, true, ", ")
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
 * The ROOT macro of a document: the canvas and its pads, then, for every pad, the declarations of
 * its series' data, the data, and the drawing (see the declaration).
 */
std::string emitRoot(const PlotDocument &document, const std::filesystem::path &plot_name) {
    const PlotCanvas &canvas = document.canvas;
    const std::string indent{SCRIPT_INDENT};

    GClassicStream result;
    std::size_t const max_plots = canvas.x_div * canvas.y_div;

    warnPadOverflow("the ROOT macro", canvas.label, document.pads.size(), max_plots);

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
        if(pad[0].on_frame) {
            emitRootFlatFrame(result, indent, pad);
        }
        result << padSection(pad, "Footer", footerOf, indent)
               << rootMarkers(*pad[0].plot_pad, static_cast<std::size_t>(idx), indent)
               << padFinish(pad, static_cast<std::size_t>(idx), indent);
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
