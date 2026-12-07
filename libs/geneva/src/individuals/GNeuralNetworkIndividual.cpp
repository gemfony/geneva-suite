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

#include "common/GChecks.hpp"
#include "common/GCommonEnums.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/GCommonHelperFunctionsT.hpp"
#include "common/GCommonInterfaceT.hpp"
#include "common/GCommonMathHelperFunctionsT.hpp"
#include "common/GContainerT.hpp"
#include "common/GExceptions.hpp"
#include "common/GExpectationChecksT.hpp"
#include "common/GLogger.hpp"
#include "common/GParserBuilder.hpp"
#include "common/GSerializationHelperFunctionsT.hpp" // archiveToFile() -- training-data persistence
#include "common/GSingletonT.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <geneva/individuals/GNeuralNetworkIndividual.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <random>
#include <ranges>
#include <span>
#include <sstream>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// The nested value structs trainingSet / GNetworkData are NOT wire-polymorphic (no
// gemfony_common_root_t; they travel by value in the saveToDisk training-data path,
// off the individual's wire serialize), so only the individual itself is registered
// for GArchive polymorphic dispatch.
namespace Gem::Geneva::Individuals {

namespace {

/**
 * @brief The name of the container of a layer's weights
 * @param layer The index of the layer (0: the input layer)
 * @return "layer0" for the input layer, "layer1" for the next one, and so on
 */
std::string layerContainer(std::size_t layer) {
    return std::format("layer{}", layer);
}

/**
 * @brief The number of weights of a layer: two per node of the input layer (a multiplier and a bias);
 * for every further layer, per node, one per node of the previous layer and a bias
 * @param layer_sizes The number of nodes in each layer, from the input layer to the output layer
 * @param layer The index of the layer (0: the input layer)
 * @return The number of weights
 */
std::size_t layerWeightCount(std::span<const std::size_t> layer_sizes, std::size_t layer) {
    return (layer == 0) ? (2 * layer_sizes[0])
                        : (layer_sizes[layer] * (layer_sizes[layer - 1] + 1));
}

} // namespace

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief Initialization with the number of nodes
 *
 * Sizes the Input / Output vectors for the given dimensions and zero-initializes them.
 * All other special member functions are compiler-generated (see the class definition).
 *
 * @param n_input The number of input nodes (size of the Input vector)
 * @param n_output The number of output nodes (size of the Output vector)
 */
TrainingSet::TrainingSet(const std::size_t &n_input, const std::size_t &n_output)
  : n_input_nodes(n_input)
  , n_output_nodes(n_output)
  , input(n_input, 0.)
  , output(n_output, 0.) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Searches for compliance with expectations with respect to another object
 * of the same type
 *
 * @param cp A constant reference to another trainingSet object to compare against
 * @param e The expected outcome of the comparison
 * @param limit The maximum allowed deviation of two floating point values under FP_SIMILARITY
 */
void TrainingSet::compare(
    const TrainingSet &cp,
    const Gem::Common::Expectation &e,
    const double &limit
) const {
    using namespace Gem::Common;

    Gem::Common::GToken token("trainingSet", e, limit);

    // Compare our local data
    Gem::Common::compareIdentity(
        Gem::Common::getIdentity(n_input_nodes, cp.n_input_nodes, "nInputNodes", "cp.nInputNodes"),
        token
    );
    Gem::Common::compareIdentity(
        Gem::Common::getIdentity(
            n_output_nodes,
            cp.n_output_nodes,
            "nOutputNodes",
            "cp.nOutputNodes"
        ),
        token
    );

    // As whole vectors, so that sets of different sizes differ instead of being read past their end
    Gem::Common::compareIdentity(
        Gem::Common::getIdentity(input, cp.input, "Input", "cp.Input"),
        token
    );
    Gem::Common::compareIdentity(
        Gem::Common::getIdentity(output, cp.output, "Output", "cp.Output"),
        token
    );

    // React on deviations from the expectation
    token.evaluate();
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The default constructor. Private, as it is only needed for (de-)serialization
 * purposes.
 */
GNetworkData::GNetworkData() = default;

/******************************************************************************/
/**
 * @brief Initialization with the amount of entries
 *
 * @param array_size The desired number of training-set slots (initially empty pointers)
 */
GNetworkData::GNetworkData(const std::size_t &array_size)
  : data_(array_size) { /* nothing */
}

/******************************************************************************/
/**
 * @brief Initializes the object with data from a file
 *
 * @param network_data_file The name of a file holding the (serialized) training data to load
 */
GNetworkData::GNetworkData(const std::string &network_data_file) {
    this->loadFromDisk(network_data_file);
}

/******************************************************************************/
/**
 * @brief Deep-copies the training sets of another GNetworkData object (an empty slot stays empty).
 *
 * @param cp The source object
 * @return The deep copy of cp's training-set slots
 */
std::vector<std::shared_ptr<TrainingSet>>
GNetworkData::deepCopyOfTrainingSets(const GNetworkData &cp) {
    std::vector<std::shared_ptr<TrainingSet>> copy;
    copy.reserve(cp.data_.size());
    for(const auto &t_s : cp.data_) {
        copy.push_back(t_s ? std::make_shared<TrainingSet>(*t_s) : std::shared_ptr<TrainingSet>{});
    }
    return copy;
}

/******************************************************************************/
/**
 * @brief Initializes with data from another GNetworkData object
 *
 * @param cp A constant reference to another GNetworkData object whose data is deep-copied
 */
GNetworkData::GNetworkData(const GNetworkData &cp)
  : Gem::Common::GValueContainerT<std::size_t>(cp)
  , data_(deepCopyOfTrainingSets(cp))
  , init_range_(cp.init_range_) { /* nothing */
}

/******************************************************************************/
/**
 * A standard destructor.
 */
GNetworkData::~GNetworkData() = default;

/******************************************************************************/
/**
 * @brief Copies the data of another GNetworkData object into this object.
 *
 * Every member is assigned, init_range_ included (it is serialized and copied by the copy constructor
 * as well).
 *
 * @param cp A constant reference to another GNetworkData object whose data is deep-copied
 * @return A reference to this object
 */
GNetworkData &GNetworkData::operator=(const GNetworkData &cp) {
    if(this != &cp) {
        Gem::Common::GValueContainerT<std::size_t>::operator=(cp);
        data_ = deepCopyOfTrainingSets(cp);
        init_range_ = cp.init_range_;
    }
    return *this;
}

/******************************************************************************/
/**
 * @brief Searches for compliance with expectations with respect to another object
 * of the same type
 *
 * @param cp A constant reference to another GNetworkData object to compare against
 * @param e The expected outcome of the comparison
 * @param limit The maximum allowed deviation of two floating point values under FP_SIMILARITY
 */
void GNetworkData::compare(
    const GNetworkData &cp,
    const Gem::Common::Expectation &e,
    const double &limit
) const {
    Gem::Common::GToken token("networkData", e, limit);

    // The entry localMembers_() leaves out of the comparison: the geometry ...
    Gem::Common::compareIdentity(
        Gem::Common::getIdentity(this->data_cnt_, cp.data_cnt_, "this->data_cnt_", "cp.data_cnt_"),
        token
    );
    // ... and the members it compares, the training sets by their contents
    Gem::Common::compareMembers(localMembers_(), cp.localMembers_(), token);

    // React on deviations from the expectation
    token.evaluate();
}

/******************************************************************************/
/**
 * @brief Saves the data of this struct to disc
 *
 * @param network_data_file The name of the file the data should be saved to (GArchive JSON)
 */
void GNetworkData::saveToDisk(const std::string &network_data_file) const {
    // The GArchive JSON codec: self-describing, readable on disk
    using enum Gem::Common::SerializationMode;
    Gem::Common::archiveToFile(network_data_file, "networkData", *this, JSON);
}

/******************************************************************************/
/**
 * @brief Loads training data from the disc
 *
 * @param network_data_file The name of the file from which the data should be loaded (GArchive JSON)
 */
void GNetworkData::loadFromDisk(const std::string &network_data_file) {
    // A file that is missing or cannot be decoded (a truncated file, or -- most commonly -- a
    // training-data file written by an incompatible Geneva version) otherwise escapes as an
    // uncaught exception; catch it and bail out with an actionable diagnostic instead.
    GNetworkData loaded(0);
    try {
        using enum Gem::Common::SerializationMode;
        Gem::Common::archiveFromFile(network_data_file, "networkData", loaded, JSON);
    }
    catch(const std::exception &e) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Failed to read the training-data file" << '\n'
            << "  " << network_data_file << '\n'
            << "as a GArchive JSON archive. Reason:" << '\n'
            << "  " << e.what() << '\n'
            << "The file is missing, stale or was written by an incompatible version." << '\n'
            << "Regenerate it with:" << '\n'
            << "  GNeuralNetwork --training_data_file " << network_data_file
            << " --training_data_type <1-4> --n_data_sets <N>" << '\n'
        );
    }

    // Copy the data over, using our own operator=()
    *this = loaded;
}

/******************************************************************************/
/**
 * @brief Adds a new training set to the collection. Note that the training set isn't
 * cloned, simply a copy of the smart pointer is stored in the internal array.
 *
 * @param t_s A std::shared_ptr<trainingSet> object, pointing to the training set to store (shared, not cloned)
 * @param pos The position in the internal array in which the data set should be stored (must be < array size)
 */
void GNetworkData::addTrainingSet(std::shared_ptr<TrainingSet> t_s, const std::size_t &pos) {
    if(pos >= data_.size()) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "pos = " << pos << " exceeds end of array (size = " << data_.size() << ")" << '\n'
        );
    }
    data_[pos] = std::move(t_s);
}

/******************************************************************************/
/**
 * @brief Retrieves a training set at a given position. If the position exceeds the size of the array,
 * a std::nullopt is returned which evaluates to "false".
 *
 * @param pos The position from which an item should be retrieved
 * @return The training set at the requested position, or std::nullopt if pos is out of range
 */
std::optional<std::shared_ptr<TrainingSet>>
GNetworkData::trainingSet(const std::size_t &pos) const {
    if(pos >= data_.size()) {
        return std::nullopt;
    }
    return data_[pos];
}

/******************************************************************************/
/**
 * Retrieves the number of input nodes of this network
 *
 * @return The number of input nodes (the first stored layer size)
 */
std::size_t GNetworkData::nInputNodes() const {
    return this->front();
}

/******************************************************************************/
/**
 * Retrieves the number of output nodes of this network
 *
 * @return The number of output nodes (the last stored layer size)
 */
std::size_t GNetworkData::nOutputNodes() const {
    return this->back();
}

/******************************************************************************/
/**
 * @brief The figure of the training data: the input points of all training sets in the plane of
 * the two inputs, as two series -- the sets whose desired output is below 0.5, and those at or above
 * it. A series without points is left out. The frame holds all points. Every dietrich backend can
 * draw the figure. Training data without exactly two input nodes and one output node have no such
 * figure and are refused.
 *
 * @return The figure, to be written through any dietrich backend
 */
Gem::Dietrich::GPlotDesigner GNetworkData::trainingDataPlot() const {
    Gem::Common::checkThat(
        nInputNodes() == 2 and nOutputNodes() == 1,
        "The figure of the training data needs two input nodes and one output node; got ",
        nInputNodes(),
        " and ",
        nOutputNodes()
    );

    std::array<std::vector<std::tuple<double, double>>, 2> points; // output < 0.5, output >= 0.5
    for(const auto &t_s : data_) {
        if(t_s) { // a slot that holds no training set has nothing to show
            points.at(t_s->output[0] < 0.5 ? 0 : 1).emplace_back(t_s->input[0], t_s->input[1]);
        }
    }

    const std::array<std::string, 2> labels{"desired output < 0.5", "desired output >= 0.5"};
    std::shared_ptr<Gem::Dietrich::GGraph2D> primary;
    for(std::size_t i = 0; i < points.size(); ++i) {
        if(points.at(i).empty()) {
            continue;
        }
        const auto series = std::make_shared<Gem::Dietrich::GGraph2D>();
        series->setPlotMode(Gem::Dietrich::GraphPlotMode::SCATTER);
        series->setPlotLabel(labels.at(i));
        series->setXAxisLabel("input 1");
        series->setYAxisLabel("input 2");
        (*series) & points.at(i);
        if(primary) {
            primary->registerSecondaryPlotter(series);
        }
        else {
            primary = series;
        }
    }
    Gem::Common::checkThat(primary != nullptr, "The training data hold no training set");
    primary->setPadTitle("Training data in the plane of the two inputs");
    primary->setLegendPosition(Gem::Dietrich::LegendPosition::FREEST);

    Gem::Dietrich::GPlotDesigner gpd("Original training data", 1, 1);
    gpd.setCanvasDimensions(1024, 1024);
    gpd.registerPlotter(primary);
    return gpd;
}

/******************************************************************************/
/**
 * @brief Writes the figure of the training data (trainingDataPlot()) as a ROOT macro, for visual
 * inspection. Training data without two input nodes and one output node have no such figure; the
 * function then warns and writes nothing.
 *
 * @param output_file The name of the file the ROOT macro is written to
 */
void GNetworkData::toROOT(const std::string &output_file) const {
    if(nInputNodes() != 2 || nOutputNodes() != 1) {
        GEM_LOGGER << "Got inappropriate number of input and/or output nodes: " << nInputNodes()
                   << "/" << nOutputNodes() << '\n'
                   << "We need 2/1. The function will return without further action." << '\n'
                   << GEM_WARNING;
        return;
    }

    Gem::Dietrich::GPlotDesigner gpd = this->trainingDataPlot();
    gpd.setPlotBackend(Gem::Dietrich::PlotBackend::ROOT);
    gpd.writeToFile(output_file);
}

/******************************************************************************/
/**
 * @brief Allows to check whether an initialization range has been set
 *
 * @return true if an initialization range has been registered, false otherwise
 */
bool GNetworkData::initRangeSet() const {
    return not init_range_.empty();
}

/******************************************************************************/
/**
 * @brief Allows to set the initialization range
 *
 * @param init_range A vector of (lower, upper) tuples, one per input dimension, defining the init range
 */
void GNetworkData::setInitRange(const std::vector<std::tuple<double, double>> &init_range) {
    init_range_ = init_range;
}

/******************************************************************************/
/**
 * @brief Allows to retrieve the initialization range
 *
 * @return A vector of (lower, upper) tuples, one per input dimension (empty if none was set)
 */
std::vector<std::tuple<double, double>> GNetworkData::getInitRange() const {
    return init_range_;
}

/******************************************************************************/
/**
 * @brief Allows to retrieve a string that describes the network geometry
 *
 * @return A dash-separated string of the per-layer node counts (e.g. "2-4-4-1")
 */
std::string GNetworkData::getNetworkGeometryString() const {
    std::ostringstream result;

    for(std::size_t i = 0; i < this->size() - 1; i++) {
        result << this->at(i) << "-";
    }
    result << this->at(this->size() - 1);
    return result.str();
}

/******************************************************************************/
/**
 * @brief Creates a deep clone of this object
 *
 * @return A std::shared_ptr to a newly allocated deep copy of this GNetworkData object
 */
std::shared_ptr<GNetworkData> GNetworkData::clone() const {
    // Lock access to this function
    std::scoped_lock<std::mutex> const lock(m_);
    auto result = std::make_shared<GNetworkData>(*this);
    return result;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * The default constructor
 */
GNeuralNetworkIndividual::GNeuralNetworkIndividual()
  : t_f_(GNN_DEF_TRANSFER)
  , n_d_(nnTrainingDataStore()) { /* nothing */
}

/******************************************************************************/
/**
 * @brief A constructor which initializes the individual with a suitable set of network layers. It
 * also loads the training data from file.
 *
 * The arguments are forwarded to init(), which builds the flat weight genome for the network
 * geometry held in the global training-data store with the given init range.
 *
 * @param min The lower boundary of the initialization range for the weight parameters
 * @param max The upper boundary of the initialization range for the weight parameters
 */
GNeuralNetworkIndividual::GNeuralNetworkIndividual(const double &min, const double &max)
  : t_f_(GNN_DEF_TRANSFER)
  , n_d_(nnTrainingDataStore()) {
    this->init(min, max);
}

/******************************************************************************/
/**
 * @brief A function which initializes the individual with a suitable set of network
 * layers, according to user-specifications.
 *
 * Builds the weight genome (via the static buildGenome() hook) for the network geometry
 * held in the global data store.
 *
 * @param min The lower boundary of the initialization range for the weight parameters
 * @param max The upper boundary of the initialization range for the weight parameters
 */
void GNeuralNetworkIndividual::init(const double &min, const double &max) {
    Gem::Common::checkThat(nullptr != n_d_, "No network data appears to have been registered.");

    // Build the weight genome for the network geometry held in the global data store, with the
    // supplied init range. The genome construction is shared with the factory path
    // through the static buildGenome() hook.
    Config c;
    c.min_var = min;
    c.max_var = max;

    this->setGenome(buildGenome(c));
}

/******************************************************************************/
/**
 * @brief Sets the type of the transfer function
 *
 * @param t_f The transfer function to use (SIGMOID or RBF)
 */
void GNeuralNetworkIndividual::setTransferFunction(TransferFunction t_f) {
    t_f_ = t_f;
}

/******************************************************************************/
/**
 * @brief Retrieves the type of the transfer function
 *
 * @return The currently configured transfer function (SIGMOID or RBF)
 */
TransferFunction GNeuralNetworkIndividual::transferFunction() const {
    return t_f_;
}

/******************************************************************************/
/**
 * @brief The figure of the network's output over its two input dimensions: the output of the first
 * output node at OUTPUT_PLOT_POINTS_PER_AXIS x OUTPUT_PLOT_POINTS_PER_AXIS points of a regular grid
 * over the range of the training data, drawn as a surface whose colour map is projected onto the
 * floor of the plot box. Every dietrich backend can draw it.
 *
 * The range is the one the training data report (GNetworkData::getInitRange()), [0, 1] in both
 * dimensions if they report none. A network without two input nodes has no such figure and is
 * refused.
 *
 * @return The figure, to be written through any dietrich backend
 */
Gem::Dietrich::GPlotDesigner GNeuralNetworkIndividual::outputPlot() const {
    Gem::Common::checkThat(
        n_d_->nInputNodes() == 2,
        "The figure of the network's output needs two input nodes; the network has ",
        n_d_->nInputNodes()
    );

    std::tuple<double, double> x_range{0., 1.};
    std::tuple<double, double> y_range{0., 1.};
    if(const auto range = n_d_->getInitRange(); range.size() == 2) {
        x_range = range[0];
        y_range = range[1];
    }
    // The i-th of the grid's points in a range
    const auto grid_point = [](const std::tuple<double, double> &range, std::size_t i) {
        const auto [low, high] = range;
        return low + ((high - low) * static_cast<double>(i) /
                      static_cast<double>(OUTPUT_PLOT_POINTS_PER_AXIS - 1));
    };

    auto const layers = this->layerWeights();
    const auto surface = std::make_shared<Gem::Dietrich::GGraph3D>();
    for(std::size_t i = 0; i < OUTPUT_PLOT_POINTS_PER_AXIS; ++i) {
        for(std::size_t j = 0; j < OUTPUT_PLOT_POINTS_PER_AXIS; ++j) {
            const std::array<double, 2> input{grid_point(x_range, i), grid_point(y_range, j)};
            const double output = this->networkOutput(layers, input).front();
            (*surface) & std::tuple<double, double, double>(input[0], input[1], output);
        }
    }
    surface->setSurfaceProjection(Gem::Dietrich::SurfaceProjection::FLOOR);
    surface->setXAxisLabel("input 1");
    surface->setYAxisLabel("input 2");
    surface->setZAxisLabel("network output");
    surface->setPlotLabel("Network output over the range of the training data");

    Gem::Dietrich::GPlotDesigner gpd(
        "Output of the feed-forward network with geometry " + n_d_->getNetworkGeometryString(),
        1,
        1
    );
    gpd.setCanvasDimensions(1024, 1024);
    gpd.registerPlotter(surface);
    return gpd;
}

/******************************************************************************/
/**
 * @brief Writes the figure of the network's output over its two input dimensions (outputPlot())
 * to a file, through a dietrich backend: a ROOT macro by default, a gnuplot, matplotlib or Octave
 * script, or the plain data. A network without two input nodes has no such figure; the function
 * then warns and writes nothing.
 *
 * @param vis_file The name of the file the figure is written to
 * @param backend The dietrich backend the figure is written through
 */
void GNeuralNetworkIndividual::writeVisualizationFile(
    const std::string &vis_file,
    Gem::Dietrich::PlotBackend backend
) const {
    Gem::Common::checkThat(not vis_file.empty(), "Received empty file name.");

    if(n_d_->nInputNodes() != 2) {
        GEM_LOGGER << "The figure of the network's output needs two input nodes; the network has "
                   << n_d_->nInputNodes() << ". No file was written." << '\n'
                   << GEM_WARNING;
        return;
    }

    Gem::Dietrich::GPlotDesigner gpd = this->outputPlot();
    gpd.setPlotBackend(backend);
    gpd.writeToFile(vis_file);
}

/******************************************************************************/
/**
 * @brief Creates a C++ output file for the trained network, suitable for usage in
 * other projects.
 *
 * @param header_file The name of the header file the network should be saved in
 */
// NOLINTNEXTLINE(readability-function-size) -- single coherent C++ header code generator for the trained network; weight-offset computation and literal source emission are tightly interleaved with the generated output's layout, so splitting would scatter it
void GNeuralNetworkIndividual::writeTrainedNetwork(const std::string &header_file) {
    Gem::Common::checkThat(not header_file.empty(), "Received empty file name.");

    // Written as a whole at the end (Gem::Common::replaceFileAtomically()): a program that
    // includes the file never sees a part of it
    std::ostringstream header;

    header
        << "/**" << '\n'
        << " * @file " << header_file << '\n'
        << " *" << '\n'
        << " * This file represents the results of a feedforward neural network trained" << '\n'
        << " * using the Geneva library. It has been auto-generated by the GNeuralNetworkIndividual"
        << '\n'
        << " * class." << '\n'
        << " */" << '\n'
        << '\n'
        << "/*" << '\n'
        << " * This file is part of the Geneva library collection." << '\n'
        << " * The same license applies to this generated file." << '\n'
        << " */" << '\n'
        << '\n'
        << "#include <cmath>" << '\n'
        << "#include <vector>" << '\n'
        << '\n'
        << "#ifndef GENEVANEURALNETHEADER_HPP_" << '\n'
        << "#define GENEVANEURALNETHEADER_HPP_" << '\n'
        << '\n'
        << "namespace Gem" << '\n'
        << "{" << '\n'
        << "  namespace NeuralNetwork" << '\n'
        << "  {" << '\n'
        << "    double transfer(double value) {" << '\n';

    switch(t_f_) {
    case TransferFunction::SIGMOID:
        header << "      return 1./(1.+exp(-value));" << '\n';
        break;
    case TransferFunction::RBF:
        header << "      return exp(-value*value);" << '\n';
        break;
    }

    header << "    }" << '\n'
           << '\n'
           << "    bool network(const std::vector<double>& in, std::vector<double>& out){" << '\n'
           << "      double node_result=0.;" << '\n'
           << '\n'
           << "      std::size_t node_counter = 0;" << '\n'
           << "      std::size_t prev_node_counter = 0;" << '\n'
           << '\n'
           << "      const std::size_t n_layers = " << n_d_->size() << ";" << '\n'
           << "      const std::size_t architecture[n_layers] = {" << '\n';

    header << (*n_d_ |
               std::views::transform([](std::size_t n) { return std::format("        {}", n); }) |
               std::views::join_with(std::string_view{",\n"}) | std::ranges::to<std::string>())
           << '\n';

    std::size_t weight_offset = 0;

    header << "      };" << '\n'
           << "      const std::size_t weight_offset[n_layers] = {" << '\n'
           << "        " << weight_offset << "," << '\n';

    weight_offset += 2 * (*n_d_)[0];
    header << "       " << weight_offset << "," << '\n';

    for(std::size_t i = 1; i < n_d_->size() - 1; i++) {
        weight_offset += (*n_d_)[i] * ((*n_d_)[i - 1] + 1);
        header << "        " << weight_offset;

        if(i == n_d_->size() - 1) {
            header << '\n';
        }
        else {
            header << "," << '\n';
        }
    }

    header << "      };" << '\n';

    std::size_t n_weights = 2 * (*n_d_)[0]; // NOLINT(cppcoreguidelines-init-variables)
    for(std::size_t i = 1; i < n_d_->size(); i++) {
        n_weights += (*n_d_)[i] * ((*n_d_)[i - 1] + 1);
    }

    header << "      const std::size_t n_weights = " << n_weights << ";" << '\n'
           << "      const double weights[n_weights] = {" << '\n';

    // The weights of all layers, one layer after the other (weight_offset above)
    auto const layers = this->layerWeights();
    header << (layers | std::views::join |
               std::views::transform([](double w) { return std::format("        {:g}", w); }) |
               std::views::join_with(std::string_view{",\n"}) | std::ranges::to<std::string>())
           << '\n';

    header << "      };" << '\n'
           << '\n'
           << "      // Rudimentary error check" << '\n'
           << "      if(in.size() != architecture[0]) return false;" << '\n'
           << '\n'
           << "      // Clear the result vector" << '\n'
           << "      out.clear();" << '\n'
           << '\n'
           << "      // The input layer" << '\n'
           << "      std::vector<double> prev_results;" << '\n'
           << "      std::size_t n_layer_nodes = architecture[0];" << '\n'
           << "      std::size_t n_prev_layer_nodes = 0;" << '\n'
           << '\n'
           << "      for(node_counter=0; node_counter<n_layer_nodes; node_counter++){" << '\n'
           << "        node_result=in[node_counter] * weights[2*node_counter] - "
              "weights[2*node_counter+1];"
           << '\n'
           << "        node_result=transfer(node_result);" << '\n'
           << "        prev_results.push_back(node_result);" << '\n'
           << "      }" << '\n'
           << '\n'
           << "      // All other layers" << '\n'
           << "      for(std::size_t layer_counter=1; layer_counter<n_layers; "
              "layer_counter++){"
           << '\n'
           << "        std::vector<double> current_results;" << '\n'
           << "        n_layer_nodes=architecture[layer_counter];" << '\n'
           << "        n_prev_layer_nodes=architecture[layer_counter-1];" << '\n'
           << '\n'
           << "        // For each node" << '\n'
           << "        for(node_counter=0; node_counter<n_layer_nodes; node_counter++){" << '\n'
           << "          node_result=0.;" << '\n'
           << "          // Loop over all nodes of the previous layer" << '\n'
           << "          for(prev_node_counter=0; prev_node_counter<n_prev_layer_nodes; "
              "prev_node_counter++){"
           << '\n'
           << "            node_result += "
              "prev_results[prev_node_counter]*weights[weight_offset[layer_counter] + "
              "node_counter*(n_prev_layer_nodes+1)+prev_node_counter];"
           << '\n'
           << "          }" << '\n'
           << "          node_result -= weights[weight_offset[layer_counter] + "
              "node_counter*(n_prev_layer_nodes+1)+n_prev_layer_nodes];"
           << '\n'
           << "          node_result = transfer(node_result);" << '\n'
           << "          current_results.push_back(node_result);" << '\n'
           << "        }" << '\n'
           << '\n'
           << "        prev_results=current_results;" << '\n'
           << "      }" << '\n'
           << '\n'
           << "      // At this point prev_results should contain the output values of the output "
              "layer"
           << '\n'
           << "      out=prev_results;" << '\n'
           << '\n'
           << "      return true;" << '\n'
           << "    }" << '\n'
           << '\n'
           << "  } /* namespace NeuralNetwork */" << '\n'
           << "} /* namespace Gem */" << '\n'
           << '\n'
           << "#endif /* GENEVANEURALNETHEADER_HPP_ */" << '\n';

    Gem::Common::replaceFileAtomically(
        header_file,
        [&header](std::ostream &out) { out << header.view(); },
        "GNeuralNetworkIndividual::writeTrainedNetwork()"
    );
}

/******************************************************************************/
/**
 * @brief The weights of the network, one vector per layer, each read from the layer's container
 * (Detail::networkGenome()) in the order of the parameters in the genome.
 *
 * @return The weights of the layers, from the input layer to the output layer
 * @throws GException if the genome has no container for a layer of the network's geometry, or a
 *         layer's container holds another number of weights than the geometry gives the layer
 */
std::vector<std::vector<double>> GNeuralNetworkIndividual::layerWeights() const {
    const auto layer_sizes = *n_d_ | std::ranges::to<std::vector<std::size_t>>();
    std::vector<std::vector<double>> layers;
    layers.reserve(layer_sizes.size());
    for(std::size_t layer = 0; layer < layer_sizes.size(); ++layer) {
        layers.push_back(
            this->parameterValues<double>(Genome::ContainerPath{layerContainer(layer)})
        );
        Gem::Common::checkThat(
            layers.back().size() == layerWeightCount(layer_sizes, layer),
            "The container ",
            layerContainer(layer),
            " holds ",
            layers.back().size(),
            " weights; the layer of the network's geometry ",
            n_d_->getNetworkGeometryString(),
            " has ",
            layerWeightCount(layer_sizes, layer)
        );
    }
    return layers;
}

/******************************************************************************/
/**
 * @brief The actual fitness calculation (i.e. the error calculation) takes place here. In the
 * case of a feed-forward network this fitness is equivalent to the error a network makes
 * for a given weight-set when trying to categorize a training set with known network output.
 * Minimizing this error means training the network.
 *
 * The error is implemented using the formula
 *
 * \f[
 * E(weights)=\sum_{\nu=1}^{p}\sum_{k}(y_{k}^{\nu}-s_{k}(x^{\nu}))^{2}
 * \f]
 *
 * where \f$p\f$ is the number of training patters (pairs of input/output
 * values), \f$k\f$ is the number of output nodes, \f$y_{k}^{\nu}\f$ is
 * the desired output value of output node \f$k\f$ for input pattern
 * \f$x^{\nu}\f$ and \f$s_{k}(x^{\nu})\f$ is the real output of output
 * node \f$k\f$ for input pattern \f$x^{\nu}\f$.
 *
 * The function "transfer()" used in this function can be either radial basis
 * or sigmoid; the forward pass through the network is networkOutput(), which
 * the figure of outputPlot() shares.
 *
 * @return The training error as a one-element vector (single criterion)
 */
std::vector<double> GNeuralNetworkIndividual::evaluate() const {
    double result = 0;

    // Read the weights of every layer from its container once, for all patterns
    auto const layers = this->layerWeights();

    // Now loop over all data sets
    std::size_t current_pos = 0;
    std::optional<std::shared_ptr<TrainingSet>> o;
    while((o = n_d_->trainingSet(current_pos++))) {
        // Retrieve a constant reference to the training data set for faster access
        const TrainingSet &t_s = **o;

        // Calculate the error made and add it to the result
        const std::vector<double> outputs = this->networkOutput(layers, t_s.input);
        for(std::size_t node_counter = 0; node_counter < outputs.size(); node_counter++) {
            result += Gem::Common::gsquared(outputs[node_counter] - t_s.output[node_counter]);
        }
    }

    // Let the audience know
    return {result};
}

/******************************************************************************/
/**
 * @brief The forward pass of the network: the values of the output nodes for one input pattern,
 * with the weights of its layers. The caller reads them from the genome once (layerWeights()) and
 * passes them for every pattern.
 *
 * @param layers The weights of the network, one vector per layer (layerWeights())
 * @param input One input pattern, a value per input node
 * @return The values of the output nodes
 */
std::vector<double> GNeuralNetworkIndividual::networkOutput(
    const std::vector<std::vector<double>> &layers,
    std::span<const double> input
) const {
    const GNetworkData &n_d = *n_d_;
    Gem::Common::checkThat(
        input.size() == n_d[0],
        "Got an input pattern of ",
        input.size(),
        " values for a network with ",
        n_d[0],
        " input nodes"
    );

    // The input layer (layer 0): two weights per input node (multiplier + bias).
    std::vector<double> prev_results;
    std::size_t n_layer_nodes = n_d[0];
    double node_result = 0;
    const std::vector<double> &input_weights = layers[0];
    for(std::size_t node_counter = 0; node_counter < n_layer_nodes; node_counter++) {
        node_result = (input[node_counter] * input_weights[2 * node_counter]) -
                      input_weights[(2 * node_counter) + 1];
        node_result = transfer(node_result);
        prev_results.push_back(node_result);
    }

    // All other layers: one weight per previous-layer node plus a bias, per node.
    for(std::size_t layer_counter = 1; layer_counter < n_d.size(); layer_counter++) {
        std::vector<double> current_results;
        n_layer_nodes = n_d[layer_counter];
        std::size_t const n_prev_layer_nodes = n_d[layer_counter - 1];
        const std::vector<double> &w = layers[layer_counter];

        for(std::size_t node_counter = 0; node_counter < n_layer_nodes; node_counter++) {
            // Loop over all nodes of the previous layer
            node_result = 0.;
            for(std::size_t prev_node_counter = 0; prev_node_counter < n_prev_layer_nodes;
                prev_node_counter++) {
                node_result += prev_results.at(prev_node_counter) *
                               w[(node_counter * (n_prev_layer_nodes + 1)) + prev_node_counter];
            }
            node_result -= w[(node_counter * (n_prev_layer_nodes + 1)) + n_prev_layer_nodes];
            node_result = transfer(node_result);
            current_results.push_back(node_result);
        }

        prev_results = current_results;
    }

    // At this point prev_results contains the output values of the output layer
    return prev_results;
}

/******************************************************************************/
/**
 * @brief The transfer function, used to switch between radial basis and
 * sigmoid networks
 *
 * @param value The activation input to the node (weighted sum minus bias)
 * @return The node output after applying the configured transfer function (SIGMOID or RBF)
 */
double GNeuralNetworkIndividual::transfer(const double &value) const {
    switch(t_f_) {
    case TransferFunction::SIGMOID: {
        return 1. / (1. + exp(-value));
    } break;

    case TransferFunction::RBF: {
        return exp(-Gem::Common::gsquared(value));
    } break;

    default: {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer() << "Got invalid transfer function " << t_f_ << '\n'
        );
    } break;
    }

    // Make the compiler happy
    return 0.;
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////

/******************************************************************************/
/**
 * @brief Builds the weight genome (structure and start values) for the network geometry held in the
 * global training-data store: one container per layer (Detail::networkGenome()). How the weights
 * change is the adapting algorithm's (the adaption file GNeuralNetworkIndividual.json).
 *
 * @param c The Config providing the [min_var, max_var) init range for each weight
 * @return The genome, one double per network weight
 */
Genome::GGenomeData GNeuralNetworkIndividual::buildGenome(const Config &c) {
    return Detail::networkGenome(
        *nnTrainingDataStore() | std::ranges::to<std::vector<std::size_t>>(),
        c.min_var,
        c.max_var
    );
}

/******************************************************************************/
// The genome of a feed-forward network of a given geometry (documented at its declaration)
Genome::GGenomeData
Detail::networkGenome(std::span<const std::size_t> layer_sizes, double min_var, double max_var) {
    // Two layers are required at the minimum (3 and 4 layers are useful)
    if(layer_sizes.size() < 2) {
        throw Gem::Common::GException(
            Gem::Common::GErrorStreamer()
            << "Invalid number of layers supplied (" << layer_sizes.size() << ")." << '\n'
            << "Did you set up the network architecture ?" << '\n'
        );
    }

    Gem::Hap::GRandom gr_l;
    std::uniform_real_distribution<double> uniform_real_distribution(min_var, max_var);

    Genome::GGenomeBuilder gb;
    for(std::size_t layer = 0; layer < layer_sizes.size(); ++layer) {
        if(layer_sizes[layer] == 0) {
            throw Gem::Common::GException(
                Gem::Common::GErrorStreamer()
                << "Found invalid number of nodes in layer " << layer << ": 0" << '\n'
                << "Did you set up the network architecture ?" << '\n'
            );
        }

        auto container = gb.addContainer(layerContainer(layer));
        for(std::size_t i = 0; i < layerWeightCount(layer_sizes, layer); i++) {
            container.add<double>(
                         Genome::Unbounded{.init_range = {min_var, max_var}}
            ).init(uniform_real_distribution(gr_l));
        }
    }

    return gb.build();
}

/******************************************************************************/
/**
 * @brief Per-object post-config hook (called by GIndividualFactoryT::configureProduct_ after the genome is
 * installed): applies the non-genome transfer function to a produced individual.
 *
 * @param ind The individual to configure (its transfer function is set)
 * @param c The Config providing the transfer function to apply
 */
void GNeuralNetworkIndividual::applyConfig(GNeuralNetworkIndividual &ind, const Config &c) {
    ind.setTransferFunction(c.t_f);
}

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/

} /* namespace Gem::Geneva::Individuals */

namespace Gem::Common {

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * @brief A factory function for GNetworkData objects, used by GSingletonT. It
 * queries a global options store for the name of the network data file
 *
 * @return A std::shared_ptr to a newly created GNetworkData object (loaded from the configured
 *         training-data file, or from the default data file if none is configured)
 */
template <>
std::shared_ptr<Gem::Geneva::Individuals::GNetworkData> singletonFactory() {
    if(neuralNetworkOptions()->contains("training_data_file")) {
        return std::make_shared<Gem::Geneva::Individuals::GNetworkData>(
            neuralNetworkOptions()->at("training_data_file")
        );
    }
    return std::make_shared<Gem::Geneva::Individuals::GNetworkData>("./DataSets/hyper_cube.dat");
}

} /* namespace Gem::Common */

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
