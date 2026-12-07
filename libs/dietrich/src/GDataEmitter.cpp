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

#include "common/GClassicStream.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GEnumerate.hpp"
#include "common/GErrorStreamer.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GJsonIO.hpp"
#include "common/GLogger.hpp"
#include "dietrich/GPlotDesigner.hpp"
#include "dietrich/plotting/detail/GPlotDetail.hpp"
#include "weft/GByteOrder.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <ios>
#include <istream>
#include <limits>
#include <locale>
#include <memory>
#include <optional>
#include <ostream>
#include <ranges>
#include <sstream>
#include <tuple>
#include <utility>
#include <vector>

namespace Gem::Dietrich {

// The plotting library builds on common's facilities (logging, serialization helpers,
// exception types, makeMember, GClassicStream, ...); make them visible here without
// per-name qualification. This affects lookup only within Gem::Dietrich.
using namespace Gem::Common;

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
// The DATA backend (GDataEmitter): exports the raw columnar series data (NOT a
// rendered plot) as either human-inspectable CSV text or a binary numpy .npz archive.

namespace {

/******************************************************************************/
/**
 * A single exportable series: one plotter's columnar data captured generically. `name`
 * is the plotter's plot label, `kind` its plotterName(), `column_names` the per-axis
 * labels (x, y, ...) and `columns` the per-axis value vectors (all equal length). The
 * DATA backend reads everything through the public column<I>() accessor, so the series
 * is decoupled from the concrete plotter type once captured.
 */
struct DataSeries {
    std::string name;                      ///< the plotter's plot label
    std::string kind;                      ///< the plotter's plotterName()
    std::vector<std::string> column_names; ///< per-axis names (x, ex, y, ...)
    std::vector<GPlotColumn> columns;      ///< per-axis value vectors (type-tagged, parallel)
    GPlotSpec spec;                        ///< the plotter's full reported plot spec
    std::size_t pad = 0;                   ///< the canvas pad this series draws into
    bool secondary = false;                ///< true if it overlays a primary in the same pad
    std::optional<LegendSample> legend; ///< its sample, if the pad's legend lists it (by its name)
    GDrawStyle style; ///< how it is drawn (scriptStyle(), as the external renderer draws it)
};

/**
 * @brief A draw style as its parts joined by '+' (line+markers, ...), "none" for none, as the
 * export carries it for the external renderer
 */
std::string styleTokens(const GDrawStyle &style) {
    std::string out;
    const auto add = [&out](bool on, const char *name) {
        if(on) {
            out += (out.empty() ? "" : "+") + std::string(name);
        }
    };
    add(style.line, "line");
    add(style.markers, "markers");
    add(style.error_bars, "error_bars");
    add(style.fill, "fill");
    add(style.colour_map, "colour_map");
    return out.empty() ? "none" : out;
}

/**
 * @brief The canvas-level layout the data export records so an external renderer can
 * reproduce the multi-pad figure: the canvas title and the pad grid (columns x rows).
 */
struct CanvasInfo {
    std::string label;       ///< the canvas title
    std::size_t c_x_div = 1; ///< number of pad columns
    std::size_t c_y_div = 1; ///< number of pad rows
};

/**
 * @brief Capture a plotter's columns as a DataSeries, or std::nullopt for a plotter that
 * carries no exportable sampled data (the function plotters). The column data (float64
 * or int32) and names are read generically through dataColumns() / plotSpec(), so the
 * capture is decoupled from the concrete plotter type.
 */
std::optional<DataSeries> captureSeries(const GBasePlotter &p) {
    DataSeries s;
    s.name = p.plotLabel();
    s.kind = p.plotterName();
    s.spec = p.plotSpec();
    s.style = scriptStyle(p);
    s.columns = p.dataColumns();

    // A plotter with no exportable columns (a function plotter) reports nothing here --
    // those are dataless and are skipped.
    if(s.columns.empty()) {
        return std::nullopt;
    }

    // The per-axis names are the spec's column labels, in the same storage order as
    // dataColumns() (e.g. {"x","ex","y","ey"} for GGraph2ED, {"value"} for GHistogram1D).
    s.column_names = s.spec.columns;
    return s;
}

/** @brief The number of data rows in a captured series (the common column length). */
std::size_t seriesRows(const DataSeries &s) {
    return s.columns.empty() ? 0 : columnSize(s.columns.front());
}

/******************************************************************************/
// CSV mode.

/**
 * @brief A label as a JSON string literal for a CSV comment line: quoted, with `"`, `\` and control
 * characters escaped, so that the line stays single and a reader gets the label back whole, whatever
 * it holds (a quote, or text that looks like the line's `key=value` pairs).
 */
std::string csvQuoted(const std::string &in) {
    return boost::json::serialize(boost::json::string_view(in));
}

/**
 * @brief The `# series ...` comment line of one CSV section, without its line end: the series'
 * name (a JSON string), kind, role, columns and pad, its `draw_style`, its `line_width` and
 * `line_style` if set, if the pad's legend lists it its `legend_sample`, and a histogram's bin
 * counts `n_bins_x` / `n_bins_y` and fixed range `range_x` / `range_y` (as `lo,hi`).
 */
std::string csvSeriesHeader(const DataSeries &s, std::size_t si) {
    GClassicStream out;
    // Comma-list of column names for the header comment.
    std::string const col_list =
        s.column_names | std::views::join_with(',') | std::ranges::to<std::string>();

    out << "# series " << si << ": " << csvQuoted(s.name) << " kind=" << s.kind
        << " plotkind=" << Gem::Common::enumName(s.spec.kind) << " role=" << s.spec.role
        << " columns=" << col_list << " pad=" << s.pad << " secondary=" << (s.secondary ? 1 : 0);
    // How the series is drawn (scriptStyle()), and whether and with which sample the pad's
    // legend lists it (scriptLegendEntries()): an external renderer draws both from these.
    out << " draw_style=" << styleTokens(s.style);
    if(s.style.line_width > 0) {
        out << " line_width=" << s.style.line_width;
    }
    if(s.style.line_style != LineStyle::STRAIGHT) {
        out << " line_style=" << Gem::Common::enumName(s.style.line_style);
    }
    if(s.legend.has_value()) {
        out << " legend_sample=" << Gem::Common::enumName(*s.legend);
    }
    // A histogram's bin counts and fixed range, which an external renderer bins with
    for(const auto &[key, n_bins] :
        {std::pair{"n_bins_x", s.spec.n_bins_x}, {"n_bins_y", s.spec.n_bins_y}}) {
        if(n_bins.has_value()) {
            out << " " << key << "=" << *n_bins;
        }
    }
    for(const auto &[key, range] :
        {std::pair{"range_x", s.spec.range_x}, {"range_y", s.spec.range_y}}) {
        if(range.has_value()) {
            out << " " << key << "=" << std::get<0>(*range) << "," << std::get<1>(*range);
        }
    }
    return out.str();
}

/**
 * @brief Render all captured series as the CSV document: one section per series separated
 * by a blank line; each section a `# series ...` comment header (csvSeriesHeader()), a
 * column-name header row, then the data rows. Values are full-precision and locale-independent
 * (GClassicStream).
 */
std::string emitCsv(const std::vector<DataSeries> &series, const CanvasInfo &canvas) {
    GClassicStream out;

    // A leading canvas comment so an external reader can reproduce the pad grid.
    out << "# canvas: " << csvQuoted(canvas.label) << " c_x_div=" << canvas.c_x_div
        << " c_y_div=" << canvas.c_y_div << '\n';

    for(std::size_t si = 0; si < series.size(); ++si) {
        const DataSeries &s = series[si];
        if(si != 0) {
            out << '\n'; // blank line between sections
        }

        out << csvSeriesHeader(s, si) << '\n';

        // Column-name header row.
        for(std::size_t c = 0; c < s.column_names.size(); ++c) {
            out << (c == 0 ? "" : ",") << s.column_names[c];
        }
        out << '\n';

        // Data rows. Each cell streams its column's value at row r -- an int32 column
        // prints integers, a float64 column full-precision doubles.
        const std::size_t rows = seriesRows(s);
        for(std::size_t r = 0; r < rows; ++r) {
            for(std::size_t c = 0; c < s.columns.size(); ++c) {
                out << (c == 0 ? "" : ",");
                std::visit([&out, r](const auto *v) { out << (*v)[r]; }, s.columns[c]);
            }
            out << '\n';
        }
    }
    return out.str();
}

/******************************************************************************/
// NPZ mode: build a numpy .npz (an uncompressed ZIP of float64 .npy members) by hand,
// with no new C++ dependency. Every number is written little-endian on every host, as the
// ZIP format and the `<f8` / `<i4` of the .npy header say.

/** @brief Append a uint16 little-endian to a byte buffer. */
void putU16(std::string &buf, std::uint16_t v) {
    Gem::Weft::appendLittleEndian(buf, v);
}

/** @brief Append a uint32 little-endian to a byte buffer. */
void putU32(std::string &buf, std::uint32_t v) {
    Gem::Weft::appendLittleEndian(buf, v);
}

/** @brief A table-based CRC-32 (the ISO-HDLC / ZIP polynomial 0xEDB88320), built once. */
const std::array<std::uint32_t, 256> &crc32Table() {
    static const std::array<std::uint32_t, 256> TABLE = [] {
        std::array<std::uint32_t, 256> t{};
        for(std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for(int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[n] = c;
        }
        return t;
    }();
    return TABLE;
}

/** @brief CRC-32 of a byte range (ZIP local/central-directory checksum). */
std::uint32_t crc32(const std::string &data) {
    const auto &table = crc32Table();
    std::uint32_t crc = 0xFFFFFFFFu;
    for(unsigned char const byte : data) {
        crc = table[(crc ^ byte) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

/**
 * @brief Build the bytes of a numpy `.npy` (format v1.0) for a 2-D C-order little-endian
 * array of shape (rows, cols). The dtype is taken from the columns: a series whose
 * columns are int32 is written as `<i4` (a real numpy int32 array), otherwise `<f8`
 * float64. A series' columns are uniform dtype (a plotter's axes are all double or all
 * int32). The column-major `columns` are interleaved into the row-major payload; a
 * 1-column series is still written as shape (rows, 1).
 */
std::string buildNpy(const std::vector<GPlotColumn> &columns, std::size_t rows) {
    const std::size_t cols = columns.size();

    const bool is_int = !columns.empty() &&
                        std::holds_alternative<const std::vector<std::int32_t> *>(columns.front());
    const char *descr = is_int ? "<i4" : "<f8";
    const std::size_t elem_size = is_int ? sizeof(std::int32_t) : sizeof(double);

    // The ASCII dict header describing the array.
    std::string dict = std::string("{'descr': '") + descr + "', 'fortran_order': False, 'shape': (";
    dict += std::to_string(rows);
    dict += ", ";
    dict += std::to_string(cols);
    dict += "), }";

    // The header must be padded with spaces so that magic(6)+version(2)+len(2)+header is a
    // multiple of 64, with the final header byte a newline.
    const std::size_t prefix = 6 + 2 + 2;               // magic + version + uint16 length field
    std::size_t const total = prefix + dict.size() + 1; // +1 for the trailing '\n'
    const std::size_t pad = (64 - (total % 64)) % 64;
    dict.append(pad, ' ');
    dict.push_back('\n');

    std::string npy;
    npy.append("\x93NUMPY", 6);                           // magic
    npy.push_back('\x01');                                // version major
    npy.push_back('\x00');                                // version minor
    putU16(npy, static_cast<std::uint16_t>(dict.size())); // header length (LE)
    npy += dict;

    // The raw payload in C order: row-major, i.e. all columns of row 0, then row 1...
    // Each value is written little-endian at the width `descr` names, whatever the host.
    npy.reserve(npy.size() + rows * cols * elem_size);
    for(std::size_t r = 0; r < rows; ++r) {
        for(std::size_t c = 0; c < cols; ++c) {
            std::visit(
                [&npy, r](const auto *v) { Gem::Weft::appendLittleEndian(npy, (*v)[r]); },
                columns[c]
            );
        }
    }
    return npy;
}

/** @brief One member to be stored in the .npz ZIP: its archive name and raw bytes. */
struct ZipMember {
    std::string name;
    std::string data;
};

/**
 * @brief Pack the members into a single uncompressed ("store", method 0) ZIP -- which IS a
 * .npz. Each member gets a local file header + its bytes; a central directory and an
 * end-of-central-directory record close the archive. DOS date/time are left zero (numpy
 * ignores them) so the bytes are deterministic.
 */
// NOLINTNEXTLINE(readability-function-size) -- one coherent ZIP binary-format kernel (local file headers, central directory, end-of-central-directory record); splitting would scatter the tightly-coupled offset/size bookkeeping across functions
std::string buildZip(const std::vector<ZipMember> &members) {
    std::string out;
    struct CdEntry {
        std::string name;
        std::uint32_t crc;
        std::uint32_t size;
        std::uint32_t offset;
    };
    std::vector<CdEntry> directory;

    for(const auto &m : members) {
        const auto offset = static_cast<std::uint32_t>(out.size());
        const std::uint32_t crc = crc32(m.data);
        const auto size = static_cast<std::uint32_t>(m.data.size());

        // Local file header.
        putU32(out, 0x04034b50u);                               // local file header signature
        putU16(out, 20);                                        // version needed to extract (2.0)
        putU16(out, 0);                                         // general purpose bit flag
        putU16(out, 0);                                         // compression method 0 (store)
        putU16(out, 0);                                         // last mod file time
        putU16(out, 0);                                         // last mod file date
        putU32(out, crc);                                       // CRC-32
        putU32(out, size);                                      // compressed size (== uncompressed)
        putU32(out, size);                                      // uncompressed size
        putU16(out, static_cast<std::uint16_t>(m.name.size())); // file name length
        putU16(out, 0);                                         // extra field length
        out += m.name;                                          // file name
        out += m.data;                                          // the member bytes

        directory.push_back({.name = m.name, .crc = crc, .size = size, .offset = offset});
    }

    // Central directory.
    const auto cd_offset = static_cast<std::uint32_t>(out.size());
    for(const auto &e : directory) {
        putU32(out, 0x02014b50u);                               // central file header signature
        putU16(out, 20);                                        // version made by
        putU16(out, 20);                                        // version needed to extract
        putU16(out, 0);                                         // general purpose bit flag
        putU16(out, 0);                                         // compression method 0 (store)
        putU16(out, 0);                                         // last mod file time
        putU16(out, 0);                                         // last mod file date
        putU32(out, e.crc);                                     // CRC-32
        putU32(out, e.size);                                    // compressed size
        putU32(out, e.size);                                    // uncompressed size
        putU16(out, static_cast<std::uint16_t>(e.name.size())); // file name length
        putU16(out, 0);                                         // extra field length
        putU16(out, 0);                                         // file comment length
        putU16(out, 0);                                         // disk number start
        putU16(out, 0);                                         // internal file attributes
        putU32(out, 0);                                         // external file attributes
        putU32(out, e.offset);                                  // relative offset of local header
        out += e.name;                                          // file name
    }
    const std::uint32_t cd_size = static_cast<std::uint32_t>(out.size()) - cd_offset;

    // End of central directory record.
    putU32(out, 0x06054b50u);                                  // EOCD signature
    putU16(out, 0);                                            // number of this disk
    putU16(out, 0);                                            // disk where CD starts
    putU16(out, static_cast<std::uint16_t>(directory.size())); // CD records on this disk
    putU16(out, static_cast<std::uint16_t>(directory.size())); // total CD records
    putU32(out, cd_size);                                      // size of central directory
    putU32(out, cd_offset);                                    // offset of central directory
    putU16(out, 0);                                            // comment length
    return out;
}

/**
 * @brief Render all captured series as a numpy .npz: one float64 .npy member per series
 * (`series_0`, `series_1`, ...) plus a `manifest.json`. The manifest is a self-describing
 * object -- the canvas (title + pad grid) and an ordered `series` array -- so (data +
 * manifest) fully describes the multi-pad figure for an external renderer. Each series
 * entry is the plotter's GPlotSpec augmented with the `pad` it draws into, a
 * `secondary` flag (true if it overlays a primary in that pad), its `draw_style`
 * (scriptStyle()) and, if the pad's legend lists the series (scriptLegendEntries()), its
 * `legend_sample`; an external renderer draws each series and the legend of the series that
 * carry a sample, in their order, with their names, from these.
 */
std::string emitNpz(const std::vector<DataSeries> &series, const CanvasInfo &canvas) {
    std::vector<ZipMember> members;

    boost::json::object manifest;
    manifest["canvas"] = boost::json::object{
        {"label", canvas.label},
        {"c_x_div", canvas.c_x_div},
        {"c_y_div", canvas.c_y_div}
    };
    boost::json::array entries;
    for(const auto &[si, s] : Gem::Common::enumerate(series)) {
        const std::size_t rows = seriesRows(s);

        // The .npy member.
        ZipMember member;
        member.name = "series_" + std::to_string(si) + ".npy";
        member.data = buildNpy(s.columns, rows);
        members.push_back(std::move(member));

        // The manifest entry: the plotter's GPlotSpec augmented with its pad / secondary placement
        boost::json::object entry = s.spec.toJsonObject();
        entry["pad"] = s.pad;
        entry["secondary"] = s.secondary;
        // Whether and with which sample the pad's legend lists the series (by its name), from
        // GBasePlotter::legendEntries(): an external renderer draws the same legend.
        entry["draw_style"] = styleTokens(s.style);
        if(s.legend.has_value()) {
            entry["legend_sample"] = Gem::Common::enumName(*s.legend);
        }
        entries.emplace_back(std::move(entry));
    }
    manifest["series"] = std::move(entries);

    members.push_back(
        {.name = "manifest.json", .data = Gem::Common::prettyPrintJson(manifest) + '\n'}
    );

    return buildZip(members);
}

/**
 * @brief Collect the exportable series from an ordered list of plotters (skipping the
 * dataless function plotters), including each plotter's secondary plotters. Shared by
 * both the CSV and NPZ paths; the plotter list is supplied by the friend emitter member
 * (free functions cannot reach GPlotDesigner's private plotter container).
 */
std::vector<DataSeries> collectSeries(const std::vector<std::shared_ptr<GBasePlotter>> &plotters) {
    std::vector<DataSeries> series;
    // The pad index is the primary's registration index (matching the render emitters,
    // which place plotter i into pad i); its secondary plotters overlay the same pad. A
    // dataless plotter (function plotter) still consumes its pad index, so the exported
    // pad numbers line up with where ROOT / matplotlib would draw each plot.
    for(const auto &[idx, p] : Gem::Common::enumerate(plotters)) {
        const auto pad = static_cast<std::size_t>(idx);
        const auto entries = scriptLegendEntries(*p);
        const auto sample_of =
            [&entries](std::size_t series_in_pad) -> std::optional<LegendSample> {
            for(const auto &e : entries) {
                if(e.series == series_in_pad) {
                    return e.sample;
                }
            }
            return std::nullopt;
        };
        if(auto s = captureSeries(*p)) {
            s->pad = pad;
            s->secondary = false;
            s->legend = sample_of(0);
            series.push_back(std::move(*s));
        }
        // Secondary plotters are independent datasets sharing the primary's pad.
        for(const auto &[pos, sp] : Gem::Common::enumerate(p->secondaryPlotters())) {
            if(auto s = captureSeries(*sp)) {
                s->pad = pad;
                s->secondary = true;
                s->legend = sample_of(static_cast<std::size_t>(pos) + 1);
                series.push_back(std::move(*s));
            }
        }
    }
    return series;
}

} // anonymous namespace

/******************************************************************************/
/**
 * Constructs the emitter in the requested export format (CSV or NPZ).
 *
 * @param format The on-disk format to export (CSV or NPZ)
 */
GDataEmitter::GDataEmitter(DataFormat format)
  : format_(format) { /* nothing */
}

/******************************************************************************/
/**
 * The file extension for the selected format.
 *
 * @return ".csv" in CSV mode, ".npz" in NPZ mode
 */
std::string GDataEmitter::fileExtension() const {
    return format_ == DataFormat::NPZ ? std::string(".npz") : std::string(".csv");
}

/******************************************************************************/
/**
 * The export format this emitter was constructed with.
 *
 * @return The current DataFormat (CSV or NPZ)
 */
DataFormat GDataEmitter::dataFormat() const {
    return format_;
}

/******************************************************************************/
/**
 * Exports each registered plotter's raw columnar series data (NOT a rendered plot). The
 * graph plotters (GGraph2D / GGraph2ED / GGraph3D / GGraph4D) and the histogram plotters
 * (GHistogram1D / GHistogram1I / GHistogram2D) export their axis columns; the function plotters
 * (GFunctionPlotter1D / GFunctionPlotter2D) carry no sampled data and are skipped. The
 * result is either a human-inspectable CSV document or the raw bytes of a numpy .npz
 * archive (which numpy.load() reads back as a dict of float64 arrays).
 *
 * @param gpd The designer holding the plotters
 * @return The CSV text or the raw .npz bytes (a std::string holds embedded NULs intact)
 */
std::string GDataEmitter::emitDocument(const GPlotDesigner &gpd) const {
    const std::vector<DataSeries> series = collectSeries(gpd.plotters_cnt_);
    const CanvasInfo canvas{
        .label = gpd.canvasLabel(),
        .c_x_div = gpd.c_x_div_,
        .c_y_div = gpd.c_y_div_
    };
    return format_ == DataFormat::NPZ ? emitNpz(series, canvas) : emitCsv(series, canvas);
}

/******************************************************************************/
} /* namespace Gem::Dietrich */
