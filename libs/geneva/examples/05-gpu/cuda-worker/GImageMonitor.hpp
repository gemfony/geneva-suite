/**
 * @file GImageMonitor.hpp
 */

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

#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// Geneva headers go here
#include "common/GArchiveNamed.hpp"
#include "common/GChecks.hpp"
#include "common/GCommonHelperFunctions.hpp"
#include "common/concurrency/GContentId.hpp"
#include "geneva/genome/GGenome.hpp"
#include "geneva/oa/GPluggableOptimizationMonitors.hpp"
#include "weft/GArchivePolymorphic.hpp"

// Example-local headers
#include "GImageHelperFunctions.hpp"
#include "GImageScalar.hpp"
#include "GMonaLisaProblem.hpp"

namespace Gem::Geneva::MonaLisa {

/**
 * @brief The text of a start population (key start_population of GImageGeneral.json): one line per
 * individual, its parameter values @p individuals in genome order, each the shortest decimal that
 * reads back as the same value, separated by blanks.
 */
inline std::string startPopulationText(std::vector<std::vector<gimage_fp_t>> const &individuals) {
    std::string text;
    for(auto const &values : individuals) {
        for(std::size_t i = 0; i < values.size(); ++i) {
            text += std::format("{}{}", i == 0 ? "" : " ", values[i]);
        }
        text += '\n';
    }
    return text;
}

/**
 * @brief The individuals of the start population text @p text (startPopulationText()): one per
 * line, the last line with or without its line end. Throws on a value that is not a number (also a
 * '\r' of a Windows line end), on a line without values and on a text without an individual.
 */
inline std::vector<std::vector<gimage_fp_t>> readStartPopulation(std::string const &text) {
    std::vector<std::vector<gimage_fp_t>> individuals;
    char const *const end = text.data() + text.size();
    for(char const *at = text.data(); at < end;) {
        char const *const line_end = std::find(at, end, '\n');
        auto &values = individuals.emplace_back();
        while(at < line_end) {
            if(*at == ' ') {
                ++at;
                continue;
            }
            gimage_fp_t v{};
            auto const [next, ec] = std::from_chars(at, line_end, v);
            Gem::Common::checkThat(
                ec == std::errc{},
                "readStartPopulation(): not a number in line ",
                individuals.size()
            );
            values.push_back(v);
            at = next;
        }
        Gem::Common::checkThat(
            not values.empty(),
            "readStartPopulation(): line ",
            individuals.size(),
            " holds no value"
        );
        at = line_end == end ? end : line_end + 1;
    }
    Gem::Common::checkThat(not individuals.empty(), "readStartPopulation(): no individual");
    return individuals;
}

/** @brief An id of the text @p text (32 hexadecimal digits), to compare start populations */
inline std::string textId(std::string const &text) {
    Gem::Common::Concurrency::GContentHasher128 hasher;
    for(char const c : text) {
        hasher.absorb(static_cast<std::uint8_t>(c));
    }
    auto const id = hasher.id();
    return std::format("{:016x}{:016x}", id.hi, id.lo);
}

} /* namespace Gem::Geneva::MonaLisa */

namespace Gem::Geneva {
/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
/**
 * A small off-thread task sink for image output. The candidate rasterise (renderToRGB) and the PNG
 * encode/write are CPU-bound and, in example cuda-worker, cost ~40% of an iteration -- yet they
 * only need a by-value copy of the best genome, so they need not block the optimization loop.
 * submit() launches each task on a background thread (std::async) and keeps the loop running; a
 * small in-flight cap applies back-pressure if writing ever falls behind, and waitAll()/the
 * destructor drain outstanding writes so nothing is lost at shutdown. The host has spare cores here
 * (the GPU path leaves it ~60% idle). The mechanism is task-generic and could be lifted into a
 * reusable sink for other file-writing pluggable monitors.
 *
 * @par Invariant 2, recorded exception
 * This is a mutex plus a vector of futures, i.e. a small bounded work queue, and Invariant 2
 * asks for such a primitive to come from common/concurrency. It deliberately does not: the
 * back-pressure this needs -- block on the OLDEST outstanding task once a cap is reached -- is
 * not what GThreadPool offers, and extending the shared facility for a single example would be
 * out of proportion. Revisit if a second caller ever wants the same shape; the note is here so
 * the exception is visible rather than assumed.
 */
class AsyncImageWriter {
public:
    AsyncImageWriter() = default;
    AsyncImageWriter(const AsyncImageWriter &) = delete;
    AsyncImageWriter &operator=(const AsyncImageWriter &) = delete;
    ~AsyncImageWriter() {
        waitAll();
    }

    /** @brief Launches @p task on a background thread; reaps finished ones and caps the in-flight set. */
    template <typename fn_type>
    void submit(fn_type &&task) {
        std::scoped_lock const lock(mutex_);
        reapDone();
        if(pending_.size() >= MAX_IN_FLIGHT) {
            // Back-pressure: writing has fallen behind the optimizer -- wait for the oldest to finish.
            pending_.front().wait();
            pending_.erase(pending_.begin());
        }
        pending_.push_back(std::async(std::launch::async, std::forward<fn_type>(task)));
    }

    /** @brief Blocks until every outstanding write has completed (called at finalization). */
    void waitAll() {
        std::scoped_lock const lock(mutex_);
        for(auto const &f : pending_) {
            if(f.valid()) {
                f.wait();
            }
        }
        pending_.clear();
    }

private:
    void reapDone() {
        std::erase_if(pending_, [](const std::future<void> &f) {
            return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        });
    }

    std::mutex mutex_;
    std::vector<std::future<void>> pending_;
    static constexpr std::size_t MAX_IN_FLIGHT = 4;
};

/******************************************************************************/
/**
 * A pluggable optimization monitor that saves the iteration's best candidate image to disk. The best
 * candidate's flat genome is rasterised with the shared CPU renderer (the same alpha-blend math the
 * GPU kernel uses, see GMonaLisaProblem.hpp) and written as a PNG -- so the evolving superimposition
 * of triangles can be watched as it converges towards the target. No GPU read-back is needed: the
 * picture is reconstructed purely from the candidate's parameters.
 *
 * It reads the best candidate through the flat-genome base (Genome::GGenome): only parameterValues() and
 * rawFitness() are needed, so the monitor is problem-type-agnostic and can be registered by a program
 * that loads the concrete image individual from a runtime module (it never names GImageIndividual).
 */
class GImageMonitor final : public OA::GMonitorBase {
    ///////////////////////////////////////////////////////////////////////

    /**
     * @brief Single declaration of this class'es local data members
     * @return A tuple of named member references driving serialize(), load_() and compare_()
     */
    template <typename self_type>
    auto localMembers_(this self_type &self) {
        return std::make_tuple(
            Gem::Common::make_member("result_image_directory_", self.result_image_directory_),
            Gem::Common::make_member("emit_best_only_", self.emit_best_only_),
            Gem::Common::make_member("start_population_file_", self.start_population_file_)
        );
    }

    friend struct Gem::Weft::access;

    template <typename archive_type>
    void serialize(archive_type &ar, [[maybe_unused]] const unsigned int version) {
        // The member list is derived from the single localMembers() declaration
        // so serialize()/load_()/compare_() stay in sync (no silently-dropped member).
        Gem::Common::archive_named_base<OA::GMonitorBase>(ar, "GMonitorBase", *this);
        Gem::Common::serialize_members(ar, this->localMembers_());
    }

    ///////////////////////////////////////////////////////////////////////

public:
    /***************************************************************************/
    /**
     * The standard constructor.
     *
     * @param result_directory The directory to which result images should be written
     * @param emit_best_only Whether only images for improved iterations should be emitted
     * @param start_population_file Where the start population is written if no such file exists
     *        yet (empty: nowhere)
     */
    GImageMonitor(
        const std::string &result_directory,
        bool emit_best_only,
        std::string start_population_file = {}
    )
      : result_image_directory_(GImageMonitor::trailingSlash(result_directory))
      , emit_best_only_(emit_best_only)
      , start_population_file_(std::move(start_population_file)) {
        /* nothing */
    }

    /***************************************************************************/
    /**
     * @brief The copy constructor. Copies the configuration but NOT the async writer: the
     * in-flight output queue is per-instance runtime state, so a clone starts with its own
     * (lazily created) writer rather than sharing the original's queue.
     */
    GImageMonitor(const GImageMonitor &cp)
      : OA::GMonitorBase(cp)
      , result_image_directory_(cp.result_image_directory_)
      , emit_best_only_(cp.emit_best_only_)
      , start_population_file_(cp.start_population_file_) {
        /* writer_ intentionally left null */
    }

    /***************************************************************************/
    /** @brief The destructor */
    ~GImageMonitor() override = default;

    /** @brief Not assignable: the async writer belongs to the instance that created it */
    GImageMonitor &operator=(const GImageMonitor &) = delete;

    /***************************************************************************/
    /** @brief Allows to specify whether only images for improved iterations should be emitted */
    [[maybe_unused]] void setEmitBestOnly(const bool &emit_best_only) {
        emit_best_only_ = emit_best_only;
    }

    /***************************************************************************/
    /** @brief Allows to check whether only images for improved iterations should be emitted */
    [[maybe_unused]] [[nodiscard]] bool getEmitBestOnly() const {
        return emit_best_only_;
    }

protected:
    /************************************************************************/
    /** @brief Loads the data of another object */
    void load_(const OA::GMonitorBase *cp) override {
        // Check that we are dealing with a GImageMonitor reference independent of this object
        const GImageMonitor *p_load = Gem::Common::g_convert_and_compare(cp, this);

        // Load the parent classes' data ...
        OA::GMonitorBase::load_(cp);

        // ... and then our local data
        Gem::Common::g_load_members(this->localMembers_(), p_load->localMembers_());
    }

    /** @brief Allow access to this classes compare_ function */
    // NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)
    friend void Gem::Common::compare_base_t<GImageMonitor>(
        GImageMonitor const &,
        GImageMonitor const &,
        Gem::Common::GToken &
    );

    /** @brief Searches for compliance with expectations with respect to another object of the same type */
    void compare_(
        const OA::GMonitorBase &cp,
        const Gem::Common::expectation &e,
        const double &limit
    ) const final {
        using namespace Gem::Common;

        // Check that we are dealing with a GImageMonitor reference independent of this object
        const GImageMonitor *p_load = Gem::Common::g_convert_and_compare(cp, this);

        GToken token("GImageMonitor", e, limit);

        // Compare our parent data ...
        Gem::Common::compare_base_t<OA::GMonitorBase>(*this, *p_load, token);

        // ... and then our local data
        g_compare_members(this->localMembers_(), p_load->localMembers_(), token);

        // React on deviations from the expectation
        token.evaluate();
    }

    /***************************************************************************/

private:
    /***************************************************************************/
    /** @brief Emits a name for this class / object */
    [[nodiscard]] std::string name_() const override {
        return {"GImageMonitor"};
    }

    /************************************************************************/
    /** @brief Creates a deep clone of this object */
    [[nodiscard]] OA::GMonitorBase *clone_() const override {
        return new GImageMonitor(*this);
    }

    /***************************************************************************/
    /** @brief The default constructor. Intentionally private; only needed for (de-)serialization. */
    GImageMonitor() = default;

    /***************************************************************************/
    /**
     * Emits information at the various stages of the information cycle (initialization, during each
     * iteration, and during finalization).
     */
    void observe_(InfoMode when, OA::GOptimizationAlgorithmBase const &algorithm) override {
        switch(when) {
        case Gem::Geneva::InfoMode::INIT: {
            // Make sure the target directory for result images exists.
            const std::filesystem::path dir(result_image_directory_);
            if(not std::filesystem::exists(dir)) {
                if(not std::filesystem::create_directories(dir)) {
                    throw Gem::Common::gem_exception(
                        Gem::Common::g_error_streamer()
                        << "GImageMonitor: could not create directory " << result_image_directory_
                        << '\n'
                    );
                }
            }
            else if(not std::filesystem::is_directory(dir)) {
                throw Gem::Common::gem_exception(
                    Gem::Common::g_error_streamer()
                    << "GImageMonitor: " << result_image_directory_ << " is not a directory" << '\n'
                );
            }
            // The start population, before its first evaluation: its id in the log, so that runs
            // can be checked to start alike; written to start_population_file_ if that is new
            std::vector<std::vector<gimage_fp_t>> individuals;
            for(auto const &ind : algorithm) {
                individuals.push_back(ind->parameterValues<gimage_fp_t>(ActivityMode::ALL));
            }
            std::string const text = MonaLisa::startPopulationText(individuals);
            GEM_LOGGER << "GImageMonitor: start population of " << individuals.size()
                       << " individuals, id " << MonaLisa::textId(text) << '\n'
                       << GEM_LOGGING;
            if(not start_population_file_.empty() &&
               not std::filesystem::exists(start_population_file_)) {
                Gem::Common::replaceFileAtomically(
                    start_population_file_,
                    [&text](std::ostream &os) { os << text; },
                    "GImageMonitor (start population)"
                );
            }
        } break;

        case Gem::Geneva::InfoMode::ITERATION: {
            // Emit an image only for improved iterations, unless every iteration was requested.
            if(emit_best_only_ && not algorithm.progress()) {
                break;
            }

            // Snapshot everything the output needs into by-value data (cheap), so the actual work --
            // the CPU rasterise (renderToRGB) and the PNG encode/write -- can run off the optimization
            // thread. The genome scalar type is selected at compile time (gimage_fp_t), so read
            // the matching channel -- parameterValues<float>() on a double genome is refused.
            auto [par_vec, fitness] = bestOfIteration_(algorithm);
            if(par_vec.empty()) {
                break; // nothing was recorded in this iteration
            }
            const MonaLisa::Target &tgt = MonaLisa::target();
            const int width = tgt.width;
            const int height = tgt.height;
            const std::uint32_t iteration =
                algorithm.Interface::GOptimizerIT<OA::GOptimizationAlgorithmBase>::getIteration();
            const std::string result_file_name = result_image_directory_ +
                                                 std::to_string(iteration) + "_" +
                                                 std::to_string(fitness) + "_bestIndividual.png";

            if(not writer_) {
                writer_ = std::make_unique<AsyncImageWriter>();
            }
            // Hand the rasterise + PNG write to a background thread; the optimizer continues at once.
            // The task is self-contained: par_vec is moved in, the rest are copied by value, and it
            // writes to a unique per-iteration filename, so concurrent writes never collide.
            writer_->submit([par_vec = std::move(par_vec), width, height, result_file_name] {
                std::vector<unsigned char> rgb;
                MonaLisa::renderToRGB(
                    par_vec.data(),
                    static_cast<int>(par_vec.size()),
                    width,
                    height,
                    rgb
                );
                Gem::Common::writeRGBtoPNG(result_file_name, rgb, width, height);
            });
        } break;

        case Gem::Geneva::InfoMode::END: {
            // Make sure every queued image has been written before the run returns.
            if(writer_) {
                writer_->waitAll();
            }
        } break;
        };
    }

    /***************************************************************************/
    /**
     * @brief The parameters and the fitness of the best individual of the iteration, read from the
     * algorithm's archive in place
     * @param algorithm The algorithm
     * @return The parameters (none if nothing was recorded) and the raw fitness
     */
    static std::pair<std::vector<gimage_fp_t>, double>
    bestOfIteration_(OA::GOptimizationAlgorithmBase const &algorithm) {
        std::pair<std::vector<gimage_fp_t>, double> snapshot{{}, 0.};
        algorithm.visitBestIterationIndividuals([&snapshot](Genome::GGenome const &best) {
            snapshot = {best.parameterValues<gimage_fp_t>(), best.rawFitness(0)};
            return false; // the best only
        });
        return snapshot;
    }

    /***************************************************************************/
    /** @brief Adds a slash to the end of the path if necessary */
    static std::string trailingSlash(const std::string &path) {
        if(path.empty() || path[path.size() - 1] != '/') {
            return path + '/';
        }
        return path;
    }

    /***************************************************************************/
    // Class data

    std::string result_image_directory_ = "./results/"; ///< The target directory for results
    bool emit_best_only_{true}; ///< Whether images are written only for improved iterations
    std::string
        start_population_file_; ///< Where a new start population is written (empty: nowhere)

    /**
     * transient: the off-thread writer for the rasterise + PNG output, runtime state. It is
     * created lazily on first use and deliberately excluded from serialize/load_/compare_ (a
     * std::future is neither copyable nor comparable, and there is nothing meaningful to
     * persist). Sole ownership: the copy constructor above deliberately does not carry the
     * writer over, so no second owner of one writer ever exists.
     */
    std::unique_ptr<AsyncImageWriter> writer_;
};

/******************************************************************************/
////////////////////////////////////////////////////////////////////////////////
/******************************************************************************/
} /* namespace Gem::Geneva */
