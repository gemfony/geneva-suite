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

/**
 * @file GSphereTestIndividual.hpp
 *
 * @brief The sphere individual of the tests of the algorithms that need no adaption configuration,
 * and the check of a best sphere individual that the algorithm tests share.
 */

#pragma once

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string_view>
#include <vector>

#include "common/GTemplateClassName.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"
#include "geneva/genome/GGenomeT.hpp"

namespace Gem::Geneva::Tests {

/******************************************************************************/
/**
 * A flat-genome sphere individual: N_DIM constrained doubles in [-5, 5), started at 3.0 (so the
 * initial fitness is N_DIM * 9). Authored entirely through the builder and without an adaption
 * configuration, for the algorithms that need none (ACOR, GSA, SPSO). fitness = sum of squares
 * (optimum: the origin, f = 0).
 */
template <std::size_t N_DIM>
class FlatSphere : public Genome::GGenomeT<FlatSphere<N_DIM>> {
public:
    using genome_only = void; ///< A flat leaf: no members of its own beyond the genome
    static constexpr std::string_view class_name =
        Gem::Common::templateClassName<"FlatSphere", N_DIM>();

    FlatSphere() {
        Genome::GGenomeBuilder b;
        b.addDoubles(N_DIM, Genome::Bounds{-5., 5.}).init(3.0);
        this->setGenome(b.build());
    }
    FlatSphere(const FlatSphere &) = default;

protected:
    std::vector<double> evaluate() override {
        double s = 0.;
        for(double const x : this->template parameterValues<double>()) {
            s += x * x;
        }
        return {s};
    }
};

/******************************************************************************/
/**
 * @brief The sphere value of the best individual of a run, checking that every parameter kept to
 * the bounds [-5, 5) of the tests' sphere individuals
 *
 * @param best The best individual
 * @return The sum of the squares of its doubles
 */
template <typename individual_type>
double bestSphere(const individual_type &best) {
    double s = 0.;
    for(double const x : best.template parameterValues<double>()) {
        s += x * x;
        CHECK(x >= -5.0);
        CHECK(x < 5.0);
    }
    return s;
}

/******************************************************************************/

} /* namespace Gem::Geneva::Tests */
