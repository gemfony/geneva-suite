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
 * @file
 * @brief The tests of eigenSystem(): the eigenvalues and eigenvectors of matrices made from known ones, of
 * widely different sizes and of size 0 and 1, and the refusal of what is no symmetric matrix.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <random>
#include <vector>

#include "common/GEigenSystem.hpp"

using Catch::Matchers::ContainsSubstring;
using Gem::Common::eigenSystem;

namespace {
using Matrix = std::vector<std::vector<double>>;

/** @brief The scalar product of two vectors @param a One @param b The other @return It */
double dot(std::vector<double> const &a, std::vector<double> const &b) {
    double sum = 0.;
    for(std::size_t k = 0; k < a.size(); ++k) {
        sum += a[k] * b[k];
    }
    return sum;
}

/** @brief Vectors of length 1, orthogonal to each other, in random directions @param n Their number */
Matrix randomAxes(std::size_t n) {
    std::mt19937_64 engine(std::random_device{}());
    std::normal_distribution<double> normal;
    Matrix axes(n, std::vector<double>(n));
    for(std::size_t i = 0; i < n; ++i) {
        for(double &x : axes[i]) {
            x = normal(engine);
        }
        for(int pass = 0; pass < 2; ++pass) { // the second one takes out the rounding of the first
            for(std::size_t j = 0; j < i; ++j) {
                double const along = dot(axes[i], axes[j]);
                for(std::size_t k = 0; k < n; ++k) {
                    axes[i][k] -= along * axes[j][k];
                }
            }
        }
        double const length = std::sqrt(dot(axes[i], axes[i]));
        for(double &x : axes[i]) {
            x /= length;
        }
    }
    return axes;
}

/** @brief The matrix with given eigenvalues and eigenvectors @param values They @param axes They */
Matrix matrixOf(std::vector<double> const &values, Matrix const &axes) {
    std::size_t const n = values.size();
    Matrix m(n, std::vector<double>(n, 0.));
    for(std::size_t i = 0; i < n; ++i) {
        for(std::size_t j = 0; j <= i; ++j) {
            for(std::size_t a = 0; a < n; ++a) {
                m[i][j] += values[a] * axes[a][i] * axes[a][j];
            }
            m[j][i] = m[i][j];
        }
    }
    return m;
}
} // namespace

/******************************************************************************/

TEST_CASE("eigenSystem finds the eigenvalues and axes a matrix was made from", "[eigen]") {
    // Guards also against rounding that makes the rotated matrix unsymmetric: it then never counts as
    // diagonal, and every matrix of more than a few rows takes all sweeps
    for(std::size_t const n : {2, 10, 40}) {
        for(double const condition : {1e2, 1e6}) {
            CAPTURE(n, condition);
            std::vector<double> values;
            for(std::size_t a = 0; a < n; ++a) {
                values.push_back(
                    std::pow(condition, static_cast<double>(a) / static_cast<double>(n - 1))
                );
            }
            auto const axes = randomAxes(n);
            auto const found = eigenSystem(matrixOf(values, axes));
            REQUIRE(found.values.size() == n);
            for(std::size_t a = 0; a < n; ++a) {
                CAPTURE(a);
                // The entries of the matrix carry the rounding of its largest eigenvalue
                CHECK(std::abs(found.values[a] - values[a]) < 1e-14 * condition * 10.);
                CHECK(std::abs(std::abs(dot(found.vectors[a], axes[a])) - 1.) < 1e-6);
                for(std::size_t b = 0; b < n; ++b) {
                    double const expected = a == b ? 1. : 0.;
                    CHECK(std::abs(dot(found.vectors[a], found.vectors[b]) - expected) < 1e-13);
                }
            }
        }
    }
}

TEST_CASE("eigenSystem finds small eigenvalues beside a very large one", "[eigen]") {
    // The small block has the eigenvalues 1 and 3. Guards against its rotation being left out because its
    // entries are nothing beside the large one
    auto const found = eigenSystem({{2., 1., 0.}, {1., 2., 0.}, {0., 0., 1e30}});
    CHECK(std::abs(found.values[0] - 1.) < 1e-14);
    CHECK(std::abs(found.values[1] - 3.) < 1e-14);
    CHECK(found.values[2] == 1e30);
}

TEST_CASE("eigenSystem takes negative and zero eigenvalues and small sizes", "[eigen]") {
    CHECK(eigenSystem({{0., 1.}, {1., 0.}}).values == std::vector<double>{-1., 1.});
    auto const singular = eigenSystem({{1., 1.}, {1., 1.}}).values;
    CHECK(std::abs(singular[0]) < 1e-15);
    CHECK(std::abs(singular[1] - 2.) < 1e-15);
    CHECK(eigenSystem({{0., 0.}, {0., 0.}}).values == std::vector<double>{0., 0.});
    auto const one = eigenSystem({{-4.}});
    CHECK(one.values == std::vector<double>{-4.});
    CHECK(one.vectors == Matrix{{1.}});
    CHECK(eigenSystem({}).values.empty());
}

TEST_CASE("eigenSystem reads the entries on and above the diagonal", "[eigen]") {
    // A matrix whose halves differ by rounding is taken: the entries below are those above
    CHECK(
        eigenSystem({{2., 1.}, {1. + 1e-15, 2.}}).values == eigenSystem({{2., 1.}, {1., 2.}}).values
    );
}

TEST_CASE("eigenSystem refuses what is no square matrix of finite numbers", "[eigen]") {
    double const nan = std::numeric_limits<double>::quiet_NaN();
    double const inf = std::numeric_limits<double>::infinity();
    CHECK_THROWS_WITH(eigenSystem({{1., 2.}}), ContainsSubstring("not square"));
    CHECK_THROWS_WITH(eigenSystem({{1., nan}, {nan, 1.}}), ContainsSubstring("column 1"));
    CHECK_THROWS_WITH(eigenSystem({{1., 0.}, {0., inf}}), ContainsSubstring("row 1"));
}
