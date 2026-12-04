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
#include <cmath>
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
 * that value. Without a start value (ParamHandle::init()) a parameter starts at `lower`; randomInit()
 * draws it inside the range.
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
};

/******************************************************************************/
/**
 * Says that parameters have no bounds, as the argument of GGenomeBuilder's add calls:
 *
 *     builder.addDoubles(8, Genome::Unbounded{.init_range = {-1., 1.}});
 *
 * The parameters may take any value. The range only says where randomInit() draws their start (double
 * and float: from [lo, hi), int32: from [lo, hi]) and how wide a step of an adaptor is: its sigma is a
 * fraction of hi - lo. Without a start value (ParamHandle::init()) a parameter starts at the lower end.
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
 * values, one adaption group per parameter, the range of the random start, adaption mode, label) without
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
class ParamHandle {
public:
    using adfp = adaption_fp_t<T>;

    /**
     * @brief Constructs a fluent handle onto a freshly added group (or run of groups) of a builder channel.
     * @param ch The channel the group(s) live in (owned by the builder; not owned by the handle).
     * @param values The builder's start-value array for that channel (not owned by the handle).
     * @param group_index Index of the first group this handle refers to, within the channel's group list.
     * @param group_count Number of consecutive groups this handle spans (1 after an add call; one per
     * parameter after separateGroups()).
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
    // authored on the OA-owned GAdaptionConfig via its fluent API (groupDouble(i).gauss(...) /
    // groupInt32(i).intGauss(...) / groupBool(i).flip({.adaption_probability = ...}) / forLabel(...)), built from the finished
    // genome. Only the structural tuning (init / separateGroups / perimeter / adaptionMode / label) is
    // on the builder handle.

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
     * bounded parameter a value outside its range is refused when the genome is set.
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
     * @brief Narrows the region from which randomInit() draws the parameters of this handle: a start
     * near a known region, inside bounds that stay wide.
     *
     * For bounded parameters only. A parameter without bounds says the range of its random start in
     * `Genome::Unbounded{.init_range = {lo, hi}}`; for it, and for a bool, the call throws.
     *
     * @param lo The lower end of the region; not below the lower bound.
     * @param hi The upper end of the region; not below lo and not above the upper bound.
     * @return *this, for fluent chaining.
     */
    ParamHandle &perimeter(T lo, T hi) {
        Gem::Common::checkThat(
            not(hi < lo),
            "ParamHandle::perimeter(): the region [",
            lo,
            ", ",
            hi,
            "] is inverted (the lower end comes first)"
        );
        this->forEachGroup([&](GroupStructure<T> const &g) {
            for(std::uint32_t k = g.start; k < g.start + g.len; ++k) {
                Gem::Common::checkThat(
                    ch_->fold.at(k) != 0,
                    "ParamHandle::perimeter() narrows the random start of a bounded parameter; a "
                    "parameter",
                    " without bounds says that range in Genome::Unbounded{.init_range = {lo, hi}}"
                );
                Gem::Common::checkThat(
                    not(lo < ch_->lower.at(k)) && not(ch_->upper.at(k) < hi),
                    "ParamHandle::perimeter(): the region [",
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
 *     builder.addDoubles(2, Genome::Bounds{-5., 5.}).init(4.);           // two doubles in [-5, 5), both 4
 *     builder.addDoubles(8, Genome::Unbounded{.init_range = {-1., 1.}}); // eight doubles without bounds
 *     builder.addInt32s(3, Genome::Bounds{0, 9}).separateGroups();       // three ints in [0, 9], a group each
 *     builder.addBools(4);                                               // four switches
 *     builder.addFloat(Genome::Bounds{0.f, 1.f});                        // a single float in [0, 1)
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
     * @param n The number of parameters, at least 1. An integer (not a bool or a character): a floating-point number does not compile,
     * so a start value cannot be taken for a count.
     * @param spec `Genome::Bounds{lower, upper}` for parameters in [lower, upper), or
     * `Genome::Unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are doubles.
     * @return A handle to the new parameters, for init(), separateGroups(), label() and adaptionMode().
     */
    ParamHandle<double> addDoubles(ParameterCount auto n, const ParameterSpec<double> auto &spec) {
        return this->add<double>(n, spec);
    }
    /**
     * @brief Adds one double parameter.
     * @param spec `Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`, as for
     * addDoubles().
     * @return A handle to the new parameter.
     */
    ParamHandle<double> addDouble(const ParameterSpec<double> auto &spec) {
        return this->add<double>(1, spec);
    }

    /**
     * @brief Adds n float parameters that share one adaption group.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @param spec `Genome::Bounds{lower, upper}` for parameters in [lower, upper), or
     * `Genome::Unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are floats
     * (`Genome::Bounds{-5.f, 5.f}`).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and adaptionMode().
     */
    ParamHandle<float> addFloats(ParameterCount auto n, const ParameterSpec<float> auto &spec) {
        return this->add<float>(n, spec);
    }
    /**
     * @brief Adds one float parameter.
     * @param spec `Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`, as for
     * addFloats().
     * @return A handle to the new parameter.
     */
    ParamHandle<float> addFloat(const ParameterSpec<float> auto &spec) {
        return this->add<float>(1, spec);
    }

    /**
     * @brief Adds n int32 parameters that share one adaption group.
     * @param n The number of parameters, at least 1 (an integer, as for addDoubles()).
     * @param spec `Genome::Bounds{lower, upper}` for parameters in the closed range [lower, upper], or
     * `Genome::Unbounded{.init_range = {lo, hi}}` for parameters without bounds; the numbers are ints
     * (`Genome::Bounds{0, 9}`).
     * @return A handle to the new parameters, for init(), separateGroups(), label() and adaptionMode().
     */
    ParamHandle<std::int32_t>
    addInt32s(ParameterCount auto n, const ParameterSpec<std::int32_t> auto &spec) {
        return this->add<std::int32_t>(n, spec);
    }
    /**
     * @brief Adds one int32 parameter.
     * @param spec `Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`, as for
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
    ParamHandle<bool> addBools(ParameterCount auto n) {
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
    ParamHandle<T> add(ParameterCount auto n, const Bounds<T> &spec) {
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
    ParamHandle<T> add(ParameterCount auto n, const Unbounded<T> &spec) {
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
     * extending its per-value arrays; every parameter starts at `lower`.
     * @tparam T The type of the parameters (double, float, std::int32_t or bool).
     * @param n The number of parameters; 0 or a negative number throws.
     * @param lower The lower end of the range; a range with lower > upper throws, and so does a
     * floating-point range whose ends or width are not finite.
     * @param upper The upper end of the range.
     * @param fold Whether the parameters fold into the range (bounded) or roam freely (unbounded).
     * @return A handle to the new group.
     */
    template <typename T>
    ParamHandle<T> add(ParameterCount auto n, T lower, T upper, bool fold) {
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

        GroupStructure<T> group;
        group.start = static_cast<std::uint32_t>(ch.size());
        group.len = static_cast<std::uint32_t>(n);
        for(std::uint32_t k = 0; k < group.len; ++k) {
            // [lower, upper] is the hard bound when folding. For a parameter without bounds it is only
            // the range of the random start and the scale of an adaptor's step. The region of the random
            // start is the whole range, until the handle's perimeter() narrows it for a bounded parameter.
            ch.lower.push_back(lower);
            ch.upper.push_back(upper);
            ch.init_lower.push_back(lower);
            ch.init_upper.push_back(upper);
            ch.fold.push_back(fold ? std::uint8_t{1} : std::uint8_t{0});
            ch.active.push_back(1);
            values.push_back(lower);
        }
        ch.groups.push_back(group);
        return ParamHandle<T>(&ch, &values, ch.groups.size() - 1, 1, &layout_);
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
