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
#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

// Geneva headers go here
#include "common/GChecks.hpp"
#include "geneva/GOptimizationEnums.hpp"
#include "geneva/genome/GGenomeLayout.hpp"

namespace Gem::Geneva::Genome {

class GGenome;
class GGenomeBuilder;

/******************************************************************************/
/**
 * The product of GGenomeBuilder::build(): the start values of the parameters plus a handle to the
 * shared, immutable layout. A flat individual is set up by handing this to GGenome::setGenome().
 * The layout is shared (std::shared_ptr<const>) -- a factory builds it once and every produced
 * individual binds to the same instance, so per-individual cost is only the copy of the values.
 * Only the builder writes it; a default-constructed one is the empty genome.
 */
class GGenomeData {
    friend class GGenomeBuilder;
    friend class GGenome;
    // A test gives it a layout the builder refuses, to check that setGenome() refuses it as well
    friend struct GGenomeDataTestAccess;

public:
    /** @brief The start values of the double parameters @return They */
    [[nodiscard]] const std::vector<double> &doubles() const noexcept {
        return doubles_;
    }
    /** @brief The start values of the float parameters @return They */
    [[nodiscard]] const std::vector<float> &floats() const noexcept {
        return floats_;
    }
    /** @brief The start values of the int32 parameters @return They */
    [[nodiscard]] const std::vector<std::int32_t> &int32s() const noexcept {
        return int32s_;
    }
    /** @brief The start values of the bool parameters @return A copy of them */
    [[nodiscard]] std::vector<bool> bools() const {
        return {bools_.begin(), bools_.end()};
    }
    /** @brief The shared layout (empty for the empty genome) @return It */
    [[nodiscard]] const std::shared_ptr<const GGenomeLayout> &layout() const noexcept {
        return layout_;
    }

private:
    std::vector<double> doubles_;      ///< the double start values
    std::vector<float> floats_;        ///< the float start values
    std::vector<std::int32_t> int32s_; ///< the int32 start values
    std::vector<std::uint8_t> bools_;  ///< the bool start values (1/0, as GGenome stores them)
    std::shared_ptr<const GGenomeLayout> layout_; ///< the shared structural descriptor
};

/******************************************************************************/
/**
 * The types of a parameter that has a range: double, float and std::int32_t. A bool parameter has none,
 * so there is no Genome::Bounds and no Genome::Unbounded for it.
 */
template <typename T>
concept RangedParameter =
    std::same_as<T, double> || std::same_as<T, float> || std::same_as<T, std::int32_t>;

/******************************************************************************/
/**
 * The type of the count of an add call: an integer, but not a bool or a character type, which are
 * integers too -- addDoubles(true, ...) would add one parameter, addDoubles('a', ...) 97.
 */
template <typename T>
concept ParameterCount =
    std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> &&
    !std::same_as<T, signed char> && !std::same_as<T, unsigned char> && !std::same_as<T, wchar_t> &&
    !std::same_as<T, char8_t> && !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

/******************************************************************************/
/**
 * The range of bounded parameters, as the argument of GGenomeBuilder's add calls:
 *
 *     builder.addDoubles(2, Genome::Bounds{-5., 5.});
 *
 * A double or float parameter stays in the half-open range [lower, upper): an algorithm's step beyond it
 * is folded back, and a value assigned from outside the range is refused. An int32 parameter stays in the
 * closed range [lower, upper], so both numbers are values it takes. Equal numbers fix the parameter at
 * that value. Without a start value (GParameterHandleT::init()) a parameter starts in the middle of its init
 * range -- the range itself, unless GParameterHandleT::initRange() narrows it; randomInit() draws it inside the
 * init range.
 *
 * The two numbers have the type of the parameter -- doubles for addDoubles(), floats for addFloats()
 * (`Genome::Bounds{-5.f, 5.f}`), ints for addInt32s() (`Genome::Bounds{0, 9}`). Numbers of another type
 * do not compile, and neither do bounds for a bool.
 *
 * @tparam T The type of the parameters: double, float or std::int32_t (deduced from the two numbers)
 */
template <RangedParameter T>
struct Bounds {
    T lower; ///< the lower end of the range, a value the parameter takes
    T upper; ///< the upper end: excluded for double and float, included for int32

    /** @brief Equal ends are equal bounds. */
    bool operator==(const Bounds &) const = default;
};

/******************************************************************************/
/**
 * Says that parameters have no bounds, as the argument of GGenomeBuilder's add calls:
 *
 *     builder.addDoubles(8, Genome::Unbounded{.init_range = {-1., 1.}});
 *
 * The parameters may take any value. The range only says where randomInit() draws their start (double
 * and float: from [lo, hi), int32: from [lo, hi]) and how wide a step of an adaptor is: its sigma is a
 * fraction of hi - lo. Without a start value (GParameterHandleT::init()) a parameter starts in the middle of it.
 * The numbers have the type of the parameter, as for Genome::Bounds.
 *
 * @tparam T The type of the parameters: double, float or std::int32_t (deduced from the two numbers)
 */
template <RangedParameter T>
struct Unbounded {
    /**
     * The range of the random start, lower end first. A built-in array on purpose: from it the compiler
     * deduces T in `{.init_range = {lo, hi}}`, which it cannot do from std::array or a nested struct.
     */
    T init_range[2];
};

/******************************************************************************/
/**
 * What an add call for parameters of type T takes as their range: Genome::Bounds or Genome::Unbounded,
 * with numbers of exactly the type T.
 */
template <typename spec_type, typename T>
concept ParameterSpec = std::same_as<spec_type, Bounds<T>> || std::same_as<spec_type, Unbounded<T>>;

/******************************************************************************/
/**
 * A fluent handle to the parameters just added to a GGenomeBuilder. It lets the user tune them (start
 * values, one adaption group per parameter, the range of the random start, fixed parameters, label) without
 * knowing the storage layout; adaptors are set on the OA-owned GAdaptionConfig. The handle is a thin view
 * onto the builder's channel + value array; it must not outlive the builder. Returned by the add calls and
 * meant to be used immediately, e.g.
 *
 *     builder.addDoubles(3, Genome::Bounds{-10., 10.}).init(1.).label("position");
 *
 * Its calls may be chained in any order, between the add call and build(). separateGroups() alone has a
 * condition: it is called before further parameters of the same type are added.
 */
template <typename T>
class GParameterHandleT {
    // Only the builder hands out handles (its add calls)
    friend class GGenomeBuilder;

    /**
     * @brief Constructs a fluent handle onto a freshly added group of a builder channel.
     * @param ch The channel the group lives in (owned by the builder; not owned by the handle).
     * @param values The builder's start-value array for that channel (not owned by the handle).
     * @param given The builder's flags of the start values given with init() (not owned by the handle).
     * @param group_index Index of the group this handle refers to, within the channel's group list.
     * @param owner The layout under construction, which interns the labels.
     */
    GParameterHandleT(
        ChannelLayout<T> *ch,
        std::vector<T> *values,
        std::vector<std::uint8_t> *given,
        std::size_t group_index,
        GGenomeLayout *owner
    )
      : ch_(ch)
      , values_(values)
      , given_(given)
      , gi_(group_index)
      , owner_(owner) {
        /* nothing */
    }

public:
    // NOTE: the builder attaches no adaptors: the genome layout carries only STRUCTURE. Adaptors are
    // authored on the OA-owned GAdaptionConfig via its fluent API (groupDouble(i).gauss(...) /
    // groupInt32(i).int32Gauss(...) / groupBool(i).flip({...}) / forLabel(...)), built from the finished
    // genome. Only the structural tuning (init / separateGroups / initRange / fixed / label) is on the
    // builder handle.

    /**
     * @brief Fixes the parameters of this handle at their start value: no algorithm adapts them, and
     * randomInit() leaves them alone. ActivityMode::FIXED selects them, ActivityMode::ADAPTED the others.
     * @return *this, for fluent chaining.
     */
    GParameterHandleT &fixed() {
        this->forEachGroup([&](GroupStructure<T> &g) {
            g.active = false;
            for(std::uint32_t k = 0; k < g.len; ++k) {
                ch_->active.at(g.start + k) = 0;
            }
        });
        return *this;
    }

    /**
     * @brief Sets a fixed start value for every parameter of this handle's group(s).
     * @param v The start value to write into every member of every spanned group.
     * @return *this, for fluent chaining.
     */
    GParameterHandleT &init(T v) {
        this->forEachGroup([&](GroupStructure<T> &g) {
            for(std::uint32_t k = 0; k < g.len; ++k) {
                values_->at(g.start + k) = v;
                given_->at(g.start + k) = 1;
            }
        });
        return *this;
    }

    /**
     * @brief Sets one start value per parameter of this handle, in the order of the parameters.
     * @param starts The start values; as many as the handle has parameters, or the call throws. For a
     * bounded parameter a value outside its range is refused when the genome is set.
     * @return *this, for fluent chaining.
     */
    GParameterHandleT &init(const std::vector<T> &starts) {
        Gem::Common::checkThat(
            starts.size() == this->parameterCount(),
            "GParameterHandleT::init(): ",
            starts.size(),
            " start value(s) were given for ",
            this->parameterCount(),
            " parameter(s)"
        );
        std::size_t pos = 0;
        this->forEachGroup([&](GroupStructure<T> &g) {
            for(std::uint32_t k = 0; k < g.len; ++k) {
                values_->at(g.start + k) = starts[pos++];
                given_->at(g.start + k) = 1;
            }
        });
        return *this;
    }

    /**
     * @brief Gives every parameter of this handle an adaption group of its own (default: the parameters of
     * one add call share one group, so an adaptor has one step width for all of them).
     *
     * A label and fixed() given before stay on every new group; start values are not touched.
     * The call changes the number of groups of its channel. It is therefore made before further
     * parameters of the same type are added, and throws otherwise.
     *
     * @return *this, for fluent chaining; the handle then spans one group per parameter.
     */
    GParameterHandleT &separateGroups() {
        Gem::Common::checkThat(
            gi_ + count_ == ch_->groups.size(),
            "GParameterHandleT::separateGroups() came after further parameters of the same type "
            "were ",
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
     * @brief Narrows the init range of the parameters of this handle -- the region from which
     * randomInit() draws them and in whose middle they start without init(): a start near a known
     * region, inside bounds that stay wide.
     *
     * For bounded parameters only. A parameter without bounds says its init range in
     * `Genome::Unbounded{.init_range = {lo, hi}}`; for it, and for a bool, the call throws.
     *
     * @param lo The lower end of the init range; not below the lower bound.
     * @param hi The upper end of the init range; not below lo and not above the upper bound.
     * @return *this, for fluent chaining.
     */
    GParameterHandleT &initRange(T lo, T hi) {
        Gem::Common::checkThat(
            not(hi < lo),
            "GParameterHandleT::initRange(): the range [",
            lo,
            ", ",
            hi,
            "] is inverted (the lower end comes first)"
        );
        this->forEachGroup([&](GroupStructure<T> const &g) {
            for(std::uint32_t k = g.start; k < g.start + g.len; ++k) {
                Gem::Common::checkThat(
                    ch_->fold.at(k) != 0,
                    "GParameterHandleT::initRange() narrows the init range of a bounded parameter; "
                    "a "
                    "parameter",
                    " without bounds says it in Genome::Unbounded{.init_range = {lo, hi}}"
                );
                Gem::Common::checkThat(
                    not(lo < ch_->lower.at(k)) && not(ch_->upper.at(k) < hi),
                    "GParameterHandleT::initRange(): the range [",
                    lo,
                    ", ",
                    hi,
                    "] is not inside the bounds [",
                    ch_->lower.at(k),
                    ", ",
                    ch_->upper.at(k),
                    "] of the parameter"
                );
            }
        });
        this->forEachGroup([&](GroupStructure<T> const &g) {
            for(std::uint32_t k = g.start; k < g.start + g.len; ++k) {
                ch_->init_lower.at(k) = lo;
                ch_->init_upper.at(k) = hi;
            }
        });
        return *this;
    }

    /**
     * @brief Stamps an interned label onto every group this handle spans. The label string is
     * deduplicated into the shared layout's label table; many handles may share one label (one-to-many).
     * The OA-owned adaption config can then address these groups by name (forLabel) rather than by index.
     * @param name The label string to intern and stamp onto every spanned group.
     * @return *this, for fluent chaining.
     */
    GParameterHandleT &label(const std::string &name) {
        const std::int32_t id = owner_->internLabel(name);
        this->forEachGroup([&](GroupStructure<T> &g) { g.label_id = id; });
        return *this;
    }

private:
    /**
     * @brief Applies fn to every group this handle spans (one, or one per parameter after separateGroups()).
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

    ChannelLayout<T> *ch_;             ///< the channel this group lives in (owned by the builder)
    std::vector<T> *values_;           ///< the builder's start-value array for this channel
    std::vector<std::uint8_t> *given_; ///< per value: 1 if init() gave its start value
    std::size_t gi_;                   ///< the index of the first group within the channel
    std::size_t count_ =
        1; ///< number of consecutive groups this handle spans (more after separateGroups())
    GGenomeLayout *owner_; ///< the layout under construction (it interns the labels)
};

/******************************************************************************/
/**
 * The imperative authoring API for a flat genome: the user declares the parameters once and calls build()
 * to obtain a GGenomeData (value arrays + shared layout).
 *
 * Every type has the same calls, and each says what its numbers are:
 *
 *     builder.addDoubles(2, Genome::Bounds{-5., 5.}).init(4.);           // two doubles in [-5, 5), both 4
 *     builder.addDoubles(8, Genome::Unbounded{.init_range = {-1., 1.}}); // eight doubles without bounds
 *     builder.addInt32s(3, Genome::Bounds{0, 9}).separateGroups();       // three ints in [0, 9], a group each
 *     builder.addBools(4);                                               // four switches
 *     builder.addFloat(Genome::Bounds{0.f, 1.f});                        // a single float in [0, 1)
 *
 * addDoubles(), addFloats(), addInt32s() and addBools() add n parameters that share one adaption group;
 * addDouble(), addFloat(), addInt32() and addBool() add one. The handle they return gives start values
 * (init()), an adaption group per parameter (separateGroups()), a label and fixed().
 */
class GGenomeBuilder {
public:
    /***************************************************************************/
    // The add calls: a count, and the range by its name

    /**
     * @brief Adds n double parameters that share one adaption group.
     * @param n The number of parameters, at least 1. An integer (not a bool or a character): a floating-point number does not compile,
     * so a start value cannot be taken for a count.
     * @param spec `Genome::Bounds{lower, upper}` for parameters in [lower, upper), or
     * `Genome::Unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are doubles.
     * @return A handle to the new parameters, for init(), separateGroups(), label() and fixed().
     */
    GParameterHandleT<double>
    addDoubles(ParameterCount auto n, const ParameterSpec<double> auto &spec) {
        return this->add<double>(n, spec);
    }
    /**
     * @brief Adds one double parameter.
     * @param spec `Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`, as for
     * addDoubles().
     * @return A handle to the new parameter.
     */
    GParameterHandleT<double> addDouble(const ParameterSpec<double> auto &spec) {
        return this->add<double>(1, spec);
    }

    /**
     * @brief Adds n float parameters that share one adaption group.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @param spec `Genome::Bounds{lower, upper}` for parameters in [lower, upper), or
     * `Genome::Unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are floats
     * (`Genome::Bounds{-5.f, 5.f}`).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and fixed().
     */
    GParameterHandleT<float>
    addFloats(ParameterCount auto n, const ParameterSpec<float> auto &spec) {
        return this->add<float>(n, spec);
    }
    /**
     * @brief Adds one float parameter.
     * @param spec `Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`, as for
     * addFloats().
     * @return A handle to the new parameter.
     */
    GParameterHandleT<float> addFloat(const ParameterSpec<float> auto &spec) {
        return this->add<float>(1, spec);
    }

    /**
     * @brief Adds n int32 parameters that share one adaption group.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @param spec `Genome::Bounds{lower, upper}` for parameters in the closed range [lower, upper], or
     * `Genome::Unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are ints
     * (`Genome::Bounds{0, 9}`).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and fixed().
     */
    GParameterHandleT<std::int32_t>
    addInt32s(ParameterCount auto n, const ParameterSpec<std::int32_t> auto &spec) {
        return this->add<std::int32_t>(n, spec);
    }
    /**
     * @brief Adds one int32 parameter.
     * @param spec `Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`, as for
     * addInt32s().
     * @return A handle to the new parameter.
     */
    GParameterHandleT<std::int32_t> addInt32(const ParameterSpec<std::int32_t> auto &spec) {
        return this->add<std::int32_t>(1, spec);
    }

    /**
     * @brief Adds n bool parameters that share one adaption group; they start as false.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and fixed().
     */
    GParameterHandleT<bool> addBools(ParameterCount auto n) {
        return this->add<bool>(n, false, true, /*fold=*/false);
    }
    /**
     * @brief Adds one bool parameter; it starts as false.
     * @return A handle to the new parameter.
     */
    GParameterHandleT<bool> addBool() {
        return this->add<bool>(1, false, true, /*fold=*/false);
    }

    /***************************************************************************/
    /**
     * @brief Produces the value arrays + an interned, shared adaption layout.
     * @return A GGenomeData carrying copies of the four channels' start-value arrays plus a
     * std::shared_ptr<const GGenomeLayout> to the freshly interned structural descriptor.
     */
    [[nodiscard]] GGenomeData build() const {
        GGenomeData g;
        g.doubles_ = startValues(layout_.d, dv_, given_[0]);
        g.floats_ = startValues(layout_.f, fv_, given_[1]);
        g.int32s_ = startValues(layout_.i, iv_, given_[2]);
        g.bools_.reserve(bv_bool_.size());
        for(bool const v : bv_bool_) {
            g.bools_.push_back(v ? static_cast<std::uint8_t>(1) : static_cast<std::uint8_t>(0));
        }
        g.layout_ = std::make_shared<const GGenomeLayout>(layout_);
        return g;
    }

    /**
     * @brief Produces the shared layout only (for factories that bind value arrays separately).
     * @return A std::shared_ptr<const GGenomeLayout> to a freshly interned copy of the built structure.
     */
    [[nodiscard]] std::shared_ptr<const GGenomeLayout> buildLayout() const {
        return std::make_shared<const GGenomeLayout>(layout_);
    }

private:
    /***************************************************************************/
    /**
     * @brief The start values of a channel: the value init() gave, or else the middle of the init range.
     * @tparam T The type of the parameters (double, float or std::int32_t).
     * @param ch The channel. @param values The values init() gave. @param given Which values it gave.
     * @return The start values, one per parameter
     */
    template <typename T>
    static std::vector<T> startValues(
        ChannelLayout<T> const &ch,
        std::vector<T> values,
        std::vector<std::uint8_t> const &given
    ) {
        for(std::size_t k = 0; k < values.size(); ++k) {
            if(given[k] != 0) {
                continue;
            }
            const T lo = ch.init_lower[k];
            const T hi = ch.init_upper[k];
            values[k] = std::midpoint(lo, hi); // without overflow; an int32 rounds towards lo
            if constexpr(std::floating_point<T>) {
                if(not(values[k] < hi) && lo < hi) [[unlikely]] {
                    values[k] = lo; // two neighbouring numbers: hi is outside the half-open range
                }
            }
        }
        return values;
    }

    /**
     * @brief The index of the channel of T in given_.
     * @tparam T The type of the parameters. @return 0 double, 1 float, 2 int32, 3 bool
     */
    template <typename T>
    static constexpr std::size_t channelIndex() {
        if constexpr(std::is_same_v<T, double>) {
            return 0;
        }
        else if constexpr(std::is_same_v<T, float>) {
            return 1;
        }
        else if constexpr(std::is_same_v<T, std::int32_t>) {
            return 2;
        }
        else {
            return 3;
        }
    }

    /**
     * @brief The one template under the add calls: n bounded parameters of type T in one group.
     * @tparam T The type of the parameters (double, float or std::int32_t).
     * @param n The number of parameters, at least 1.
     * @param spec The bounds of the parameters.
     * @return A handle to the new group.
     */
    template <typename T>
    GParameterHandleT<T> add(ParameterCount auto n, const Bounds<T> &spec) {
        return this->add<T>(n, spec.lower, spec.upper, /*fold=*/true);
    }

    /**
     * @brief The one template under the add calls: n parameters of type T without bounds in one group.
     * @tparam T The type of the parameters (double, float or std::int32_t).
     * @param n The number of parameters, at least 1.
     * @param spec The range of the random start of the parameters; a width of 0 throws.
     * @return A handle to the new group.
     */
    template <typename T>
    GParameterHandleT<T> add(ParameterCount auto n, const Unbounded<T> &spec) {
        Gem::Common::checkThat(
            not(spec.init_range[0] == spec.init_range[1]),
            "GGenomeBuilder: the range {",
            spec.init_range[0],
            ", ",
            spec.init_range[1],
            "} of the random start of Genome::Unbounded has the width 0. The step of an adaptor is "
            "a fraction of this width, so the parameters would never move; give a range of "
            "non-zero width (Genome::Bounds{v, v} fixes a parameter at v)"
        );
        return this->add<T>(n, spec.init_range[0], spec.init_range[1], /*fold=*/false);
    }

    /**
     * @brief Checks the count and the range and appends one group of n parameters to the channel of T,
     * extending its per-value arrays; without init() a parameter starts in the middle of its init range
     * (build()), a bool as false.
     * @tparam T The type of the parameters (double, float, std::int32_t or bool).
     * @param n The number of parameters; 0 or a negative number throws.
     * @param lower The lower end of the range; a range with lower > upper throws, and so does a
     * floating-point range whose ends or width are not finite.
     * @param upper The upper end of the range.
     * @param fold Whether the parameters fold into the range (bounded) or roam freely (unbounded).
     * @return A handle to the new group.
     */
    template <typename T>
    GParameterHandleT<T> add(ParameterCount auto n, T lower, T upper, bool fold) {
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
        if constexpr(std::floating_point<T>) {
            Gem::Common::checkThat(
                std::isfinite(lower) and std::isfinite(upper) and std::isfinite(upper - lower),
                "GGenomeBuilder: the range [",
                lower,
                ", ",
                upper,
                "] of an add call is not finite, or its width is not. For parameters that may take "
                "any value write Genome::Unbounded{.init_range = {lo, hi}}, with a finite range "
                "{lo, hi} of the random start"
            );
        }
        // The channel of T and its start values: the member of each row that has the type asked for
        auto &ch =
            std::get<ChannelLayout<T> &>(std::tie(layout_.d, layout_.f, layout_.i, layout_.b));
        auto &values = std::get<std::vector<T> &>(std::tie(dv_, fv_, iv_, bv_bool_));
        auto &given = given_.at(channelIndex<T>());

        GroupStructure<T> group;
        group.start = static_cast<std::uint32_t>(ch.size());
        group.len = static_cast<std::uint32_t>(n);
        for(std::uint32_t k = 0; k < group.len; ++k) {
            // [lower, upper] is the hard bound when folding. For a parameter without bounds it is only
            // the range of the random start and the scale of an adaptor's step. The region of the random
            // start is the whole range, until the handle's initRange() narrows it for a bounded parameter.
            ch.lower.push_back(lower);
            ch.upper.push_back(upper);
            ch.init_lower.push_back(lower);
            ch.init_upper.push_back(upper);
            ch.fold.push_back(fold ? std::uint8_t{1} : std::uint8_t{0});
            ch.active.push_back(1);
            values.push_back(lower);
            given.push_back(0);
        }
        ch.groups.push_back(group);
        return GParameterHandleT<T>(&ch, &values, &given, ch.groups.size() - 1, &layout_);
    }

    /***************************************************************************/
    // The layout under construction and the matching start-value arrays.
    GGenomeLayout layout_;
    std::vector<double> dv_;
    std::vector<float> fv_;
    std::vector<std::int32_t> iv_;
    std::vector<bool> bv_bool_;
    /** Per channel (double, float, int32, bool) and value: 1 if init() gave its start value */
    std::array<std::vector<std::uint8_t>, 4> given_;
};

/******************************************************************************/

} /* namespace Gem::Geneva::Genome */
