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

#include "common/GEigenSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <utility>
#include <vector>

#include "common/GChecks.hpp"

namespace Gem::Common {

/******************************************************************************/
namespace {

using Matrix = std::vector<std::vector<double>>;

/// The sweeps over all entries at most; about twenty are enough for a few hundred rows
constexpr std::size_t MAX_SWEEPS = 100;

/**
 * @brief Whether each entry beside the diagonal is small beside its own two diagonal entries. Measured
 * against the whole matrix, the rotations of small eigenvalues beside a very large one would be left out
 * @param m The symmetric matrix @return Whether its diagonal holds the eigenvalues
 */
bool isDiagonal(Matrix const &m) {
    for(std::size_t i = 0; i < m.size(); ++i) {
        for(std::size_t j = i + 1; j < m.size(); ++j) {
            if(std::abs(m[i][j]) >
               1e-15 * std::sqrt(std::abs(m[i][i])) * std::sqrt(std::abs(m[j][j]))) {
                return false;
            }
        }
    }
    return true;
}

/**
 * @brief Zeroes the entry (p, q) of a symmetric matrix by a rotation of its rows and columns p and q. Every
 * new entry is written to both of its places, so that the matrix stays symmetric to the last digit: a
 * difference between the two would never be rotated away
 * @param m The matrix @param vectors The product of the rotations so far, by rows @param p A row
 * @param q A later one
 */
void rotate(Matrix &m, Matrix &vectors, std::size_t p, std::size_t q) {
    const double mpq = m[p][q];
    // tan(2 phi) = 2 m_pq / (m_qq - m_pp), of its two solutions the smaller angle
    const double theta = (m[q][q] - m[p][p]) / (2. * mpq);
    const double t = std::copysign(1., theta) / (std::abs(theta) + std::hypot(theta, 1.));
    const double c = 1. / std::sqrt((t * t) + 1.);
    const double s = t * c;
    const auto turn = [c, s](double &a, double &b) {
        const double old = a;
        a = (c * old) - (s * b);
        b = (s * old) + (c * b);
    };
    m[p][p] -= t * mpq;
    m[q][q] += t * mpq;
    m[p][q] = 0.;
    m[q][p] = 0.;
    for(std::size_t k = 0; k < m.size(); ++k) {
        if(k != p && k != q) {
            turn(m[p][k], m[q][k]);
            m[k][p] = m[p][k];
            m[k][q] = m[q][k];
        }
        turn(vectors[p][k], vectors[q][k]);
    }
}

} // namespace

/******************************************************************************/
/**
 * The eigenvalues and eigenvectors of a symmetric matrix by the cyclic Jacobi method: rotations zero the
 * entries beside the diagonal one by one until they vanish, and the product of the rotations holds the
 * eigenvectors.
 *
 * @param m The symmetric matrix (taken by value: it is rotated in place). The entries on and above the
 * diagonal are read, so that the two halves may differ by the rounding of what computed them
 * @return The eigenvalues, ascending, with their eigenvectors
 * @throws GException if the matrix is not square or has an entry that is not finite, or if its
 * eigenvalues are not found
 */
EigenSystem eigenSystem(std::vector<std::vector<double>> m) {
    const std::size_t n = m.size();
    for(auto const &row : m) {
        checkThat(row.size() == n, "The matrix is not square: ", n, " rows, one of ", row.size());
    }
    Matrix vectors(n, std::vector<double>(n, 0.));
    for(std::size_t i = 0; i < n; ++i) {
        vectors[i][i] = 1.;
        for(std::size_t j = i; j < n; ++j) {
            checkThat(
                std::isfinite(m[i][j]),
                "The entry in row ",
                i,
                " and column ",
                j,
                " of the matrix is ",
                m[i][j]
            );
            m[j][i] = m[i][j];
        }
    }

    std::size_t sweep = 0;
    for(; sweep < MAX_SWEEPS && not isDiagonal(m); ++sweep) {
        for(std::size_t p = 0; p < n; ++p) {
            for(std::size_t q = p + 1; q < n; ++q) {
                if(m[p][q] != 0.) {
                    rotate(m, vectors, p, q);
                }
            }
        }
    }
    checkThat(
        sweep < MAX_SWEEPS,
        "The eigenvalues of a matrix of ",
        n,
        " rows were not found in ",
        MAX_SWEEPS,
        " sweeps"
    );

    std::vector<std::size_t> order(n);
    std::ranges::iota(order, std::size_t{0});
    std::ranges::sort(order, {}, [&m](std::size_t a) { return m[a][a]; });
    EigenSystem e;
    for(const std::size_t a : order) {
        e.values.push_back(m[a][a]);
        e.vectors.push_back(std::move(vectors[a]));
    }
    return e;
}

/******************************************************************************/

} /* namespace Gem::Common */
