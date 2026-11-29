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
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeLayout.hpp"

namespace Gem::Geneva::Genome {

/******************************************************************************/
/**
 * The product of GGenomeBuilder::build(): the per-individual value arrays plus a handle to the
 * shared, immutable adaption layout. A flat individual is set up by handing this to
 * GGenome::setGenome(). The layout is shared (std::shared_ptr<const>) -- a factory builds it
 * once and every produced individual binds to the same instance, so per-individual cost is only the
 * value-array copy.
 */
struct GenomeData {
    std::vector<double> dv;                      ///< the double channel start values
    std::vector<float> fv;                       ///< the float channel start values
    std::vector<std::int32_t> iv;                ///< the int32 channel start values
    std::vector<std::uint8_t> bv;                ///< the bool channel start values (1/0)
    std::shared_ptr<const GGenomeLayout> layout; ///< the shared structural descriptor
};

/******************************************************************************/
/**
 * The types of a parameter that has a range: double, float and std::int32_t. A bool parameter has none,
 * so there is no Genome::bounds and no Genome::unbounded for it.
 */
template <typename T>
concept RangedParameter =
    std::same_as<T, double> || std::same_as<T, float> || std::same_as<T, std::int32_t>;

/******************************************************************************/
/**
 * The range of bounded parameters, as the argument of GGenomeBuilder's add calls:
 *
 *     builder.addDoubles(2, Genome::bounds{-5., 5.});
 *
 * A double or float parameter stays in the half-open range [lower, upper): an algorithm's step beyond it
 * is folded back, and a value assigned from outside the range is refused. An int32 parameter stays in the
 * closed range [lower, upper], so both numbers are values it takes. Equal numbers fix the parameter at
 * that value. Without a start value (ParamHandle::init()) a parameter starts at `lower`; randomInit()
 * draws it inside the range.
 *
 * The two numbers have the type of the parameter -- doubles for addDoubles(), floats for addFloats()
 * (`Genome::bounds{-5.f, 5.f}`), ints for addInt32s() (`Genome::bounds{0, 9}`). Numbers of another type
 * do not compile, and neither do bounds for a bool.
 *
 * @tparam T The type of the parameters: double, float or std::int32_t (deduced from the two numbers)
 */
template <RangedParameter T>
// NOLINTNEXTLINE(readability-identifier-naming): a word of the add call, decided 2026-11-27
struct bounds {
    T lower; ///< the lower end of the range, a value the parameter takes
    T upper; ///< the upper end: excluded for double and float, included for int32
};

/******************************************************************************/
/**
 * Says that parameters have no bounds, as the argument of GGenomeBuilder's add calls:
 *
 *     builder.addDoubles(8, Genome::unbounded{.init_range = {-1., 1.}});
 *
 * The parameters may take any value. The range only says where randomInit() draws their start (double
 * and float: from [lo, hi), int32: from [lo, hi]) and how wide a step of an adaptor is: its sigma is a
 * fraction of hi - lo. Without a start value (ParamHandle::init()) a parameter starts at the lower end.
 * The numbers have the type of the parameter, as for Genome::bounds.
 *
 * @tparam T The type of the parameters: double, float or std::int32_t (deduced from the two numbers)
 */
template <RangedParameter T>
// NOLINTNEXTLINE(readability-identifier-naming): a word of the add call, decided 2026-11-27
struct unbounded {
    /// The range of the random start, lower end first. A built-in array on purpose: from it the compiler
    /// deduces T in `{.init_range = {lo, hi}}`, which it cannot do from std::array or a nested struct.
    T init_range[2];
};

/******************************************************************************/
/**
 * What an add call for parameters of type T takes as their range: Genome::bounds or Genome::unbounded,
 * with numbers of exactly the type T.
 */
template <typename spec_type, typename T>
concept ParameterSpec = std::same_as<spec_type, bounds<T>> || std::same_as<spec_type, unbounded<T>>;

/******************************************************************************/
/**
 * A fluent handle to the parameters just added to a GGenomeBuilder. It lets the user tune them (start
 * values, one adaption group per parameter, the range of the random start, adaption mode, label) without
 * knowing the storage layout; adaptors are set on the OA-owned GAdaptionConfig. The handle is a thin view
 * onto the builder's channel + value array; it must not outlive the builder. Returned by the add calls and
 * meant to be used immediately, e.g.
 *
 *     builder.addDoubles(3, Genome::bounds{-10., 10.}).init(1.).label("position");
 *
 * Its calls may be chained in any order, between the add call and build(). separateGroups() alone has a
 * condition: it is called before further parameters of the same type are added.
 */
template <typename T>
class ParamHandle {
public:
    using adfp = adaption_fp_t<T>;

    /**
     * @brief Constructs a fluent handle onto a freshly added group (or run of groups) of a builder channel.
     * @param ch The channel the group(s) live in (owned by the builder; not owned by the handle).
     * @param values The builder's start-value array for that channel (not owned by the handle).
     * @param group_index Index of the first group this handle refers to, within the channel's group list.
     * @param group_count Number of consecutive groups this handle spans (1 for a single/group add, n for an array).
     * @param owner The owning layout, used to intern labels; may be nullptr (no label support).
     */
    ParamHandle(
        ChannelLayout<T> *ch,
        std::vector<T> *values,
        std::size_t group_index,
        std::size_t group_count = 1,
        GGenomeLayout *owner = nullptr
    )
      : ch_(ch)
      , values_(values)
      , gi_(group_index)
      , count_(group_count)
      , owner_(owner) {
        /* nothing */
    }

    // NOTE: the builder attaches no adaptors: the genome layout carries only STRUCTURE. Adaptors are
    // authored on the
    // OA-owned GAdaptionConfig via its fluent API (groupDouble(i).gauss(...) / groupInt32(i).intGauss(...) /
    // groupBool(i).flip(...) / forLabel(...)), built from the finished genome. Only the structural tuning
    // (init / perimeter / adaptionMode / label) remains on the builder handle.

    /**
     * @brief Sets the adaption mode for this group; NEVER marks it inactive (never mutated). Structural --
     * the adaptor mode itself is set on the OA config.
     * @param mode The adaption mode; any value other than adaptionMode::NEVER marks the group(s) active.
     * @return *this, for fluent chaining.
     */
    ParamHandle &adaptionMode(Gem::Geneva::adaptionMode mode) {
        this->forEachGroup([&](GroupStructure<T> &g) {
            g.active = (mode != adaptionMode::NEVER);
            for(std::uint32_t k = 0; k < g.len; ++k) {
                ch_->active.at(g.start + k) = g.active ? 1 : 0;
            }
        });
        return *this;
    }

    /**
     * @brief Sets a fixed start value for every parameter of this handle's group(s).
     * @param v The start value to write into every member of every spanned group.
     * @return *this, for fluent chaining.
     */
    ParamHandle &init(T v) {
        this->forEachGroup([&](GroupStructure<T> &g) {
            for(std::uint32_t k = 0; k < g.len; ++k) {
                values_->at(g.start + k) = v;
            }
        });
        return *this;
    }

    /**
     * @brief Sets one start value per parameter of this handle, in the order of the parameters.
     * @param starts The start values; as many as the handle has parameters, or the call throws. For a
     * bounded double or float parameter a value outside its range is refused when the genome is set.
     * @return *this, for fluent chaining.
     */
    ParamHandle &init(const std::vector<T> &starts) {
        Gem::Common::checkThat(
            starts.size() == this->parameterCount(),
            "ParamHandle::init(): ",
            starts.size(),
            " start value(s) were given for ",
            this->parameterCount(),
            " parameter(s)"
        );
        std::size_t pos = 0;
        this->forEachGroup([&](GroupStructure<T> &g) {
            for(std::uint32_t k = 0; k < g.len; ++k) {
                values_->at(g.start + k) = starts[pos++];
            }
        });
        return *this;
    }

    /**
     * @brief Gives every parameter of this handle an adaption group of its own (default: the parameters of
     * one add call share one group, so an adaptor has one step width for all of them).
     *
     * A label and an adaption mode given before stay on every new group; start values are not touched.
     * The call changes the number of groups of its channel. It is therefore made before further
     * parameters of the same type are added, and throws otherwise.
     *
     * @return *this, for fluent chaining; the handle then spans one group per parameter.
     */
    ParamHandle &separateGroups() {
        Gem::Common::checkThat(
            gi_ + count_ == ch_->groups.size(),
            "ParamHandle::separateGroups() came after further parameters of the same type were ",
            "added to the builder; it is called on the handle of an add call, before the next one"
        );
        std::vector<GroupStructure<T>> separate;
        separate.reserve(this->parameterCount());
        this->forEachGroup([&](GroupStructure<T> const &g) {
            for(std::uint32_t k = 0; k < g.len; ++k) {
                separate.push_back(
                    GroupStructure<T>{
                        .start = g.start + k,
                        .len = 1,
                        .label_id = g.label_id,
                        .active = g.active
                    }
                );
            }
        });
        ch_->groups.resize(gi_);
        ch_->groups.insert(ch_->groups.end(), separate.begin(), separate.end());
        count_ = separate.size();
        return *this;
    }

    /**
     * @brief Sets the random-initialization perimeter for this handle's group(s).
     * @param lo The lower random-init boundary applied to every member of every spanned group.
     * @param hi The upper random-init boundary applied to every member of every spanned group.
     * @return *this, for fluent chaining.
     */
    ParamHandle &perimeter(T lo, T hi) {
        this->forEachGroup([&](GroupStructure<T> &g) {
            for(std::uint32_t k = 0; k < g.len; ++k) {
                ch_->init_lower.at(g.start + k) = lo;
                ch_->init_upper.at(g.start + k) = hi;
            }
        });
        return *this;
    }

    /**
     * @brief Stamps an interned label onto every group this handle spans. The label string is
     * deduplicated into the shared layout's label table; many handles may share one label (one-to-many).
     * The OA-owned adaption config can then address these groups by name (forLabel) rather than by index.
     * @param name The label string to intern and stamp onto every spanned group (a no-op if owner is null).
     * @return *this, for fluent chaining.
     */
    ParamHandle &label(const std::string &name) {
        if(owner_ != nullptr) {
            const std::int32_t id = owner_->internLabel(name);
            this->forEachGroup([&](GroupStructure<T> &g) { g.label_id = id; });
        }
        return *this;
    }

private:
    /**
     * @brief Applies fn to every group this handle spans (1 for a single/group add, n for an array).
     * @tparam F A callable taking a GroupStructure<T>& reference.
     * @param fn The function invoked once per spanned group, with that group's GroupStructure<T>.
     */
    template <typename F>
    void forEachGroup(F fn) {
        for(std::size_t gi = gi_; gi < gi_ + count_; ++gi) {
            fn(ch_->groups.at(gi));
        }
    }

    /**
     * @brief The number of parameters this handle refers to.
     * @return The sum of the lengths of the groups the handle spans.
     */
    [[nodiscard]] std::size_t parameterCount() const {
        std::size_t n = 0;
        for(std::size_t gi = gi_; gi < gi_ + count_; ++gi) {
            n += ch_->groups.at(gi).len;
        }
        return n;
    }

    ChannelLayout<T> *ch_;   ///< the channel this group lives in (owned by the builder)
    std::vector<T> *values_; ///< the builder's start-value array for this channel
    std::size_t gi_;         ///< the index of the first group within the channel
    std::size_t count_;      ///< number of consecutive groups this handle spans
    GGenomeLayout *owner_;   ///< the owning layout (for interning labels); may be null
};

/******************************************************************************/
/**
 * The imperative authoring API for a flat genome: the user declares the parameters once and calls build()
 * to obtain a GenomeData (value arrays + shared layout).
 *
 * Every type has the same calls, and each says what its numbers are:
 *
 *     builder.addDoubles(2, Genome::bounds{-5., 5.}).init(4.);           // two doubles in [-5, 5), both 4
 *     builder.addDoubles(8, Genome::unbounded{.init_range = {-1., 1.}}); // eight doubles without bounds
 *     builder.addInt32s(3, Genome::bounds{0, 9}).separateGroups();       // three ints in [0, 9], a group each
 *     builder.addBools(4);                                               // four switches
 *     builder.addFloat(Genome::bounds{0.f, 1.f});                        // a single float in [0, 1)
 *
 * addDoubles(), addFloats(), addInt32s() and addBools() add n parameters that share one adaption group;
 * addDouble(), addFloat(), addInt32() and addBool() add one. The handle they return gives start values
 * (init()), an adaption group per parameter (separateGroups()), a label and the adaption mode.
 */
class GGenomeBuilder {
public:
    /***************************************************************************/
    // The add calls: a count, and the range by its name

    /**
     * @brief Adds n double parameters that share one adaption group.
     * @param n The number of parameters, at least 1. An integer: a floating-point number does not compile,
     * so a start value cannot be taken for a count.
     * @param spec `Genome::bounds{lower, upper}` for parameters in [lower, upper), or
     * `Genome::unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are doubles.
     * @return A handle to the new parameters, for init(), separateGroups(), label() and adaptionMode().
     */
    ParamHandle<double> addDoubles(std::integral auto n, const ParameterSpec<double> auto &spec) {
        return this->add<double>(n, spec);
    }
    /**
     * @brief Adds one double parameter.
     * @param spec `Genome::bounds{lower, upper}` or `Genome::unbounded{.init_range = {lo, hi}}`, as for
     * addDoubles().
     * @return A handle to the new parameter.
     */
    ParamHandle<double> addDouble(const ParameterSpec<double> auto &spec) {
        return this->add<double>(1, spec);
    }

    /**
     * @brief Adds n float parameters that share one adaption group.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @param spec `Genome::bounds{lower, upper}` for parameters in [lower, upper), or
     * `Genome::unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are floats
     * (`Genome::bounds{-5.f, 5.f}`).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and adaptionMode().
     */
    ParamHandle<float> addFloats(std::integral auto n, const ParameterSpec<float> auto &spec) {
        return this->add<float>(n, spec);
    }
    /**
     * @brief Adds one float parameter.
     * @param spec `Genome::bounds{lower, upper}` or `Genome::unbounded{.init_range = {lo, hi}}`, as for
     * addFloats().
     * @return A handle to the new parameter.
     */
    ParamHandle<float> addFloat(const ParameterSpec<float> auto &spec) {
        return this->add<float>(1, spec);
    }

    /**
     * @brief Adds n int32 parameters that share one adaption group.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @param spec `Genome::bounds{lower, upper}` for parameters in the closed range [lower, upper], or
     * `Genome::unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are ints
     * (`Genome::bounds{0, 9}`).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and adaptionMode().
     */
    ParamHandle<std::int32_t>
    addInt32s(std::integral auto n, const ParameterSpec<std::int32_t> auto &spec) {
        return this->add<std::int32_t>(n, spec);
    }
    /**
     * @brief Adds one int32 parameter.
     * @param spec `Genome::bounds{lower, upper}` or `Genome::unbounded{.init_range = {lo, hi}}`, as for
     * addInt32s().
     * @return A handle to the new parameter.
     */
    ParamHandle<std::int32_t> addInt32(const ParameterSpec<std::int32_t> auto &spec) {
        return this->add<std::int32_t>(1, spec);
    }

    /**
     * @brief Adds n bool parameters that share one adaption group; they start as false.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and adaptionMode().
     */
    ParamHandle<bool> addBools(std::integral auto n) {
        return this->add<bool>(n, false, true, /*fold=*/false);
    }
    /**
     * @brief Adds one bool parameter; it starts as false.
     * @return A handle to the new parameter.
     */
    ParamHandle<bool> addBool() {
        return this->add<bool>(1, false, true, /*fold=*/false);
    }

    /***************************************************************************/
    // Double channel

    /**
     * @brief Adds one constrained double parameter as its own adaption group (size 1).
     * @param init The start value of the parameter.
     * @param min The lower constraint boundary (also the lower random-init bound).
     * @param max The upper constraint boundary (also the upper random-init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double> addDouble(double init, double min, double max) {
        return addOne(layout_.d, dv_, init, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds one unbounded (Plain) double parameter as its own adaption group (size 1).
     * @param init The start value of the parameter (random-init perimeter defaults to [0, 1)).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double> addDouble(double init) {
        return addOne(layout_.d, dv_, init, 0., 1., /*fold=*/false);
    }
    /**
     * @brief Adds n constrained double parameters sharing ONE adaption group (a collection).
     * @param n The number of parameters in the group.
     * @param min The lower constraint boundary, shared by every member (also the lower init bound).
     * @param max The upper constraint boundary, shared by every member (also the upper init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double> addDoubleGroup(std::size_t n, double min, double max) {
        return addGrouped(layout_.d, dv_, n, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds n constrained double parameters, each its own adaption group of size 1.
     * @param n The number of parameters (and the number of size-1 groups created).
     * @param min The lower constraint boundary applied to every parameter (also the lower init bound).
     * @param max The upper constraint boundary applied to every parameter (also the upper init bound).
     * @return A handle spanning all n new groups, for fluent tuning.
     */
    ParamHandle<double> addDoubleArray(std::size_t n, double min, double max) {
        return addArray(layout_.d, dv_, n, min, max, /*fold=*/true);
    }
    // Unbounded (plain) collections -- like GDoubleCollection / GDoubleObjectCollection: min/max are
    // not constraints (no fold), they only set the random-init perimeter + the Gauss step range.
    /**
     * @brief Adds n unbounded (Plain) double parameters sharing ONE adaption group; min/max set only the
     * random-init perimeter and Gauss step range, NOT a constraint (no fold).
     * @param n The number of parameters in the group.
     * @param init_min The lower random-init / step-range bound (not a constraint).
     * @param init_max The upper random-init / step-range bound (not a constraint).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double> addDoublePlainGroup(std::size_t n, double init_min, double init_max) {
        return addGrouped(layout_.d, dv_, n, init_min, init_max, /*fold=*/false);
    }
    /**
     * @brief Adds n unbounded (Plain) double parameters, each its own adaption group of size 1; init_min/
     * init_max set only the random-init perimeter and Gauss step range, NOT a constraint (no fold).
     * @param n The number of parameters (and the number of size-1 groups created).
     * @param init_min The lower random-init / step-range bound (not a constraint).
     * @param init_max The upper random-init / step-range bound (not a constraint).
     * @return A handle spanning all n new groups, for fluent tuning.
     */
    ParamHandle<double> addDoublePlainArray(std::size_t n, double init_min, double init_max) {
        return addArray(layout_.d, dv_, n, init_min, init_max, /*fold=*/false);
    }

    // Convenience (§2.6): per-element start vectors (group size inferred from the vector) and random-init
    // singles that need no throwaway start value.
    /**
     * @brief Adds a constrained double GROUP of size starts.size(), each member seeded with its OWN start
     * value (the others-seeded-to-min default of addDoubleGroup does not apply here). The start values are
     * external user-coordinate values: an out-of-range start is range-validated and throws at setGenome.
     * @param starts Per-element start values (external units); the group size is starts.size().
     * @param min The lower constraint boundary, shared by every member (also the lower init bound).
     * @param max The upper constraint boundary, shared by every member (also the upper init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double> addDoubleGroup(const std::vector<double> &starts, double min, double max) {
        return addGroupedWithStarts(layout_.d, dv_, starts, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds an unbounded (Plain) double GROUP of size starts.size() from a per-element start vector;
     * init_min/init_max set the init perimeter / Gauss step range (NOT a constraint, no fold).
     * @param starts Per-element start values; the group size is starts.size().
     * @param init_min The lower random-init / step-range bound (not a constraint).
     * @param init_max The upper random-init / step-range bound (not a constraint).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double>
    addDoublePlainGroup(const std::vector<double> &starts, double init_min, double init_max) {
        return addGroupedWithStarts(layout_.d, dv_, starts, init_min, init_max, /*fold=*/false);
    }
    /**
     * @brief Adds one constrained double, randomly initialized within [min, max) at setup. A convenience
     * over addDouble(init, min, max) when the start value is irrelevant (randomInit overwrites it).
     * @param min The lower constraint boundary (also the lower random-init bound).
     * @param max The upper constraint boundary (also the upper random-init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double> addDoubleRandom(double min, double max) {
        return addOne(layout_.d, dv_, min, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds one unbounded (Plain) double with init perimeter [init_min, init_max), randomly
     * initialized within it at setup; the value may later roam outside the perimeter (no hard bound).
     * @param init_min The lower random-init / step-range bound (not a constraint).
     * @param init_max The upper random-init / step-range bound (not a constraint).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<double> addDoublePlainRandom(double init_min, double init_max) {
        return addOne(layout_.d, dv_, init_min, init_min, init_max, /*fold=*/false);
    }

    /***************************************************************************/
    // Float channel

    /**
     * @brief Adds one constrained float parameter as its own adaption group (size 1).
     * @param init The start value of the parameter.
     * @param min The lower constraint boundary (also the lower random-init bound).
     * @param max The upper constraint boundary (also the upper random-init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<float> addFloat(float init, float min, float max) {
        return addOne(layout_.f, fv_, init, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds one unbounded (Plain) float parameter as its own adaption group (size 1).
     * @param init The start value of the parameter (random-init perimeter defaults to [0, 1)).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<float> addFloat(float init) {
        return addOne(layout_.f, fv_, init, 0.f, 1.f, /*fold=*/false);
    }
    /**
     * @brief Adds n constrained float parameters sharing ONE adaption group (a collection).
     * @param n The number of parameters in the group.
     * @param min The lower constraint boundary, shared by every member (also the lower init bound).
     * @param max The upper constraint boundary, shared by every member (also the upper init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<float> addFloatGroup(std::size_t n, float min, float max) {
        return addGrouped(layout_.f, fv_, n, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds n constrained float parameters, each its own adaption group of size 1.
     * @param n The number of parameters (and the number of size-1 groups created).
     * @param min The lower constraint boundary applied to every parameter (also the lower init bound).
     * @param max The upper constraint boundary applied to every parameter (also the upper init bound).
     * @return A handle spanning all n new groups, for fluent tuning.
     */
    ParamHandle<float> addFloatArray(std::size_t n, float min, float max) {
        return addArray(layout_.f, fv_, n, min, max, /*fold=*/true);
    }

    // Convenience (§2.6), float counterparts of the double helpers above.
    /**
     * @brief Adds a constrained float GROUP of size starts.size(), each member seeded with its own start
     * value (external units; an out-of-range start throws at setGenome).
     * @param starts Per-element start values; the group size is starts.size().
     * @param min The lower constraint boundary, shared by every member.
     * @param max The upper constraint boundary, shared by every member.
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<float> addFloatGroup(const std::vector<float> &starts, float min, float max) {
        return addGroupedWithStarts(layout_.f, fv_, starts, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds one constrained float, randomly initialized within [min, max) at setup.
     * @param min The lower constraint boundary (also the lower random-init bound).
     * @param max The upper constraint boundary (also the upper random-init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<float> addFloatRandom(float min, float max) {
        return addOne(layout_.f, fv_, min, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds one unbounded (Plain) float with init perimeter [init_min, init_max), randomly
     * initialized within it at setup; the value may later roam outside the perimeter (no hard bound).
     * @param init_min The lower random-init / step-range bound (not a constraint).
     * @param init_max The upper random-init / step-range bound (not a constraint).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<float> addFloatPlainRandom(float init_min, float init_max) {
        return addOne(layout_.f, fv_, init_min, init_min, init_max, /*fold=*/false);
    }

    /***************************************************************************/
    // Int32 channel

    /**
     * @brief Adds one constrained int32 parameter as its own adaption group (size 1).
     * @param init The start value of the parameter.
     * @param min The lower constraint boundary (closed range; also the lower random-init bound).
     * @param max The upper constraint boundary (closed range; also the upper random-init bound).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<std::int32_t> addInt32(std::int32_t init, std::int32_t min, std::int32_t max) {
        return addOne(layout_.i, iv_, init, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds one unbounded (Plain) int32 parameter as its own adaption group (size 1); the bounds
     * default to the full int32 range.
     * @param init The start value of the parameter.
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<std::int32_t> addInt32(std::int32_t init) {
        // Unbounded (fold == false): there is no hard bound. The interval is only the init perimeter /
        // mutation scale, conventionally [0, 1] for a bare scalar (the integer Gauss step then scales by
        // a range of 1); the value may roam ℝ.
        return addOne(layout_.i, iv_, init, 0, 1, /*fold=*/false);
    }
    /**
     * @brief Adds n constrained int32 parameters sharing ONE adaption group (a collection).
     * @param n The number of parameters in the group.
     * @param min The lower constraint boundary, shared by every member (closed range).
     * @param max The upper constraint boundary, shared by every member (closed range).
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<std::int32_t> addInt32Group(std::size_t n, std::int32_t min, std::int32_t max) {
        return addGrouped(layout_.i, iv_, n, min, max, /*fold=*/true);
    }
    /**
     * @brief Adds n constrained int32 parameters, each its own adaption group of size 1.
     * @param n The number of parameters (and the number of size-1 groups created).
     * @param min The lower constraint boundary applied to every parameter (closed range).
     * @param max The upper constraint boundary applied to every parameter (closed range).
     * @return A handle spanning all n new groups, for fluent tuning.
     */
    ParamHandle<std::int32_t> addInt32Array(std::size_t n, std::int32_t min, std::int32_t max) {
        return addArray(layout_.i, iv_, n, min, max, /*fold=*/true);
    }

    /***************************************************************************/
    // Bool channel

    /**
     * @brief Adds one bool parameter as its own adaption group (size 1).
     * @param init The start value of the parameter.
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<bool> addBool(bool init) {
        return addOne(layout_.b, bv_bool_, init, false, true, /*fold=*/false);
    }
    /**
     * @brief Adds n bool parameters sharing ONE adaption group (a collection).
     * @param n The number of parameters in the group.
     * @return A handle to the new group, for fluent tuning.
     */
    ParamHandle<bool> addBoolGroup(std::size_t n) {
        return addGrouped(layout_.b, bv_bool_, n, false, true, /*fold=*/false);
    }
    /**
     * @brief Adds n bool parameters, each its own adaption group of size 1.
     * @param n The number of parameters (and the number of size-1 groups created).
     * @return A handle spanning all n new groups, for fluent tuning.
     */
    ParamHandle<bool> addBoolArray(std::size_t n) {
        return addArray(layout_.b, bv_bool_, n, false, true, /*fold=*/false);
    }

    /***************************************************************************/
    /**
     * @brief Produces the value arrays + an interned, shared adaption layout.
     * @return A GenomeData carrying copies of the four channels' start-value arrays plus a
     * std::shared_ptr<const GGenomeLayout> to the freshly interned structural descriptor.
     */
    GenomeData build() const {
        GenomeData g;
        g.dv = dv_;
        g.fv = fv_;
        g.iv = iv_;
        g.bv.reserve(bv_bool_.size());
        for(bool const v : bv_bool_) {
            g.bv.push_back(v ? static_cast<std::uint8_t>(1) : static_cast<std::uint8_t>(0));
        }
        g.layout = std::make_shared<const GGenomeLayout>(layout_);
        return g;
    }

    /**
     * @brief Produces the shared layout only (for factories that bind value arrays separately).
     * @return A std::shared_ptr<const GGenomeLayout> to a freshly interned copy of the built structure.
     */
    std::shared_ptr<const GGenomeLayout> buildLayout() const {
        return std::make_shared<const GGenomeLayout>(layout_);
    }

private:
    /***************************************************************************/
    /**
     * @brief The one template under the add calls: n bounded parameters of type T in one group.
     * @tparam T The type of the parameters (double, float or std::int32_t).
     * @param n The number of parameters, at least 1.
     * @param spec The bounds of the parameters.
     * @return A handle to the new group.
     */
    template <typename T>
    ParamHandle<T> add(std::integral auto n, const bounds<T> &spec) {
        return this->add<T>(n, spec.lower, spec.upper, /*fold=*/true);
    }

    /**
     * @brief The one template under the add calls: n parameters of type T without bounds in one group.
     * @tparam T The type of the parameters (double, float or std::int32_t).
     * @param n The number of parameters, at least 1.
     * @param spec The range of the random start of the parameters.
     * @return A handle to the new group.
     */
    template <typename T>
    ParamHandle<T> add(std::integral auto n, const unbounded<T> &spec) {
        return this->add<T>(n, spec.init_range[0], spec.init_range[1], /*fold=*/false);
    }

    /**
     * @brief Checks the count and the range and appends one group of n parameters to the channel of T;
     * every parameter starts at `lower`.
     * @tparam T The type of the parameters (double, float, std::int32_t or bool).
     * @param n The number of parameters; 0 or a negative number throws.
     * @param lower The lower end of the range; a range with lower > upper throws.
     * @param upper The upper end of the range.
     * @param fold Whether the parameters fold into the range (bounded) or roam freely (unbounded).
     * @return A handle to the new group.
     */
    template <typename T>
    ParamHandle<T> add(std::integral auto n, T lower, T upper, bool fold) {
        Gem::Common::checkThat(
            n > 0,
            "GGenomeBuilder: an add call was asked for ",
            n,
            " parameter(s); it adds at least one"
        );
        Gem::Common::checkThat(
            not(upper < lower),
            "GGenomeBuilder: the range [",
            lower,
            ", ",
            upper,
            "] of an add call is inverted (the lower end comes first)"
        );
        // The channel of T and its start values: the member of each row that has the type asked for
        return addGroupImpl(
            std::get<ChannelLayout<T> &>(std::tie(layout_.d, layout_.f, layout_.i, layout_.b)),
            std::get<std::vector<T> &>(std::tie(dv_, fv_, iv_, bv_bool_)),
            static_cast<std::size_t>(n),
            lower,
            lower,
            upper,
            fold
        );
    }

    /***************************************************************************/
    /**
     * @brief One parameter = one group of size 1; delegates to addGroupImpl with len == 1.
     * @tparam T The channel's value type (double / float / int32 / bool).
     * @param ch The channel to append to.
     * @param values The channel's start-value array to append to.
     * @param init The start value of the parameter.
     * @param min The lower end of the parameter's interval [min, max].
     * @param max The upper end of the parameter's interval [min, max].
     * @param fold Whether the parameter folds into [min, max) (bounded) or roams freely (unbounded).
     * @return A handle to the single new group.
     */
    template <typename T>
    ParamHandle<T>
    addOne(ChannelLayout<T> &ch, std::vector<T> &values, T init, T min, T max, bool fold) {
        return addGroupImpl(ch, values, 1, init, min, max, fold);
    }

    /**
     * @brief n parameters sharing one group; the start value of every member is set to min.
     * @tparam T The channel's value type.
     * @param ch The channel to append to.
     * @param values The channel's start-value array to append to.
     * @param n The number of parameters in the group.
     * @param min The lower end of the interval; also seeds the start value of every member.
     * @param max The upper end of the interval.
     * @param fold Whether the parameters fold into [min, max) (bounded) or roam freely (unbounded).
     * @return A handle to the single new group.
     */
    template <typename T>
    ParamHandle<T> addGrouped(
        ChannelLayout<T> &ch,
        std::vector<T> &values,
        std::size_t n,
        T min,
        T max,
        bool fold
    ) {
        return addGroupImpl(ch, values, n, min, min, max, fold);
    }

    /**
     * @brief n parameters, each its own group of size 1; returns a handle spanning all n new groups.
     * @tparam T The channel's value type.
     * @param ch The channel to append to.
     * @param values The channel's start-value array to append to.
     * @param n The number of size-1 groups to create.
     * @param min The lower end of the interval; also seeds the start value of every parameter.
     * @param max The upper end of the interval.
     * @param fold Whether the parameters fold into [min, max) (bounded) or roam freely (unbounded).
     * @return A handle spanning all n freshly-created groups.
     */
    template <typename T>
    ParamHandle<T>
    addArray(ChannelLayout<T> &ch, std::vector<T> &values, std::size_t n, T min, T max, bool fold) {
        const std::size_t first_group = ch.groups.size();
        for(std::size_t k = 0; k < n; ++k) {
            addGroupImpl(ch, values, 1, min, min, max, fold);
        }
        // The handle spans all n freshly-created groups, so an adaptor / init / perimeter applied to it
        // configures every one of them (not just the first).
        return ParamHandle<T>(&ch, &values, first_group, n, &layout_);
    }

    /**
     * @brief One group of starts.size() parameters, each seeded with its own external start value. Backs
     * the vector-of-starts add* overloads: it adds the group via addGroupImpl (which seeds every member to
     * a placeholder) and then overwrites the per-member start values from `starts`. The starts are kept in
     * external user coordinates; setGenome() range-validates + converts them (an out-of-range start on a
     * bounded group throws there), exactly as for a scalar start.
     * @tparam T The channel's value type.
     * @param ch The channel to append to.
     * @param values The channel's start-value array to append to.
     * @param starts Per-element start values; the group size is starts.size().
     * @param min The lower end of the interval (bound if folding, init perimeter otherwise).
     * @param max The upper end of the interval.
     * @param fold Whether the group folds into [min, max) (bounded) or roams freely (unbounded).
     * @return A handle to the single new group.
     */
    template <typename T>
    ParamHandle<T> addGroupedWithStarts(
        ChannelLayout<T> &ch,
        std::vector<T> &values,
        const std::vector<T> &starts,
        T min,
        T max,
        bool fold
    ) {
        const std::size_t base = values.size();
        ParamHandle<T> handle = addGroupImpl(ch, values, starts.size(), min, min, max, fold);
        for(std::size_t k = 0; k < starts.size(); ++k) {
            values[base + k] = starts[k];
        }
        return handle;
    }

    /***************************************************************************/
    /**
     * @brief Appends one group of `len` values to a channel, extending all per-value vectors and registering
     * the group. `init` seeds the start value of every member; the single interval [min, max] is the
     * parameter's natural scale (and, when fold is set, its hard ceiling). A bare unbounded scalar passes
     * the conservative [0, 1] perimeter, while an unbounded collection passes its caller-supplied [min, max].
     * @tparam T The channel's value type.
     * @param ch The channel to append the group to.
     * @param values The channel's start-value array to append to.
     * @param len The number of values in the new group.
     * @param init The start value seeded into every member of the group.
     * @param min The lower end of the parameter's interval [min, max] (the bound if folding, else the init perimeter).
     * @param max The upper end of the parameter's interval [min, max].
     * @param fold Whether the group folds into [min, max) (a bounded parameter) or roams freely (unbounded).
     * @return A handle to the single new group.
     */
    template <typename T>
    ParamHandle<T> addGroupImpl(
        ChannelLayout<T> &ch,
        std::vector<T> &values,
        std::size_t len,
        T init,
        T min,
        T max,
        bool fold
    ) {
        const auto start = static_cast<std::uint32_t>(ch.size());

        for(std::size_t k = 0; k < len; ++k) {
            // [min, max] is the hard bound when folding (also the default init perimeter). For an
            // unbounded parameter it is only the init perimeter / mutation scale. The init perimeter
            // defaults to [min, max] and may be narrowed afterwards via the handle's perimeter().
            ch.lower.push_back(min);
            ch.upper.push_back(max);
            ch.init_lower.push_back(min);
            ch.init_upper.push_back(max);
            ch.fold.push_back(fold ? std::uint8_t{1} : std::uint8_t{0});
            ch.active.push_back(1);
            values.push_back(init);
        }

        GroupStructure<T> g;
        g.start = start;
        g.len = static_cast<std::uint32_t>(len);
        g.active = true;

        const std::size_t gi = ch.groups.size();
        ch.groups.push_back(g);
        return ParamHandle<T>(&ch, &values, gi, 1, &layout_);
    }

    /***************************************************************************/
    // The layout under construction and the matching start-value arrays.
    GGenomeLayout layout_;
    std::vector<double> dv_;
    std::vector<float> fv_;
    std::vector<std::int32_t> iv_;
    std::vector<bool> bv_bool_;
};

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
