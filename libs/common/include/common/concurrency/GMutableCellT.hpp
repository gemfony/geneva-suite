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
#include <mutex>
#include <utility>

namespace Gem::Common::Concurrency {

/******************************************************************************/
/**
 * @brief What a GMutableCellT can hold: a copyable handle whose default value is "empty" and that
 * says whether it holds something (a @c std::shared_ptr, a @c std::optional, a @c std::function).
 */
template <typename T>
concept NullableHandle = std::default_initializable<T> and std::copyable<T> and
                         requires(const T &t) { static_cast<bool>(t); };

/******************************************************************************/
/**
 * @brief One mutable, replaceable and clearable slot, read and written by any number of threads.
 *
 * This is the third store shape beside @c GProviderStoreT (a keyed map of named providers) and
 * @c GLoadOnceCellT (one payload filled once, then immutable): a single value that may be set, replaced
 * and cleared at any time, such as the one live object of a process (a user such as courtier's
 * consumer registry, or Geneva's fault injector). All four operations take the cell's one mutex, so
 * concurrent callers see the slot either before or after another caller's operation, never in between.
 *
 * @c get() hands out a copy of the held handle, so a reader keeps what it read alive (for a
 * @c std::shared_ptr) even when another thread replaces or clears the slot meanwhile. @c getOrSet()
 * fills an empty slot from a factory; concurrent callers on an empty slot are serialised, so the
 * factory runs once and all of them receive the same value. The factory runs under the lock: it is
 * meant to be short (build one object), and it must not use the same cell, which would deadlock.
 *
 * @c set() and @c clear() release the previous value after the lock is dropped, so a destructor that
 * takes time (a consumer that joins its threads) does not hold up the other callers.
 *
 * The cell is non-copyable and non-movable (it owns a mutex).
 *
 * @tparam T The held handle; empty when default-constructed (see NullableHandle)
 */
template <NullableHandle T>
class GMutableCellT { // NOLINT(cppcoreguidelines-special-member-functions)
public:
    /***************************************************************************/
    /** @brief The default constructor: an empty cell. */
    GMutableCellT() = default;
    /** @brief The destructor. */
    ~GMutableCellT() = default;

    /** @brief The cell owns a mutex and is therefore non-copyable. */
    GMutableCellT(const GMutableCellT &) = delete;
    /** @brief The cell owns a mutex and is therefore non-copy-assignable. */
    GMutableCellT &operator=(const GMutableCellT &) = delete;

    /***************************************************************************/
    /** @brief @return A copy of the held value, or an empty @c T if the cell is empty */
    [[nodiscard]] T get() const {
        const std::scoped_lock lock(mutex_);
        return value_;
    }

    /***************************************************************************/
    /**
     * @brief Stores @p value, replacing what the cell held before (released after the lock).
     * @param value The new value
     */
    void set(T value) {
        {
            const std::scoped_lock lock(mutex_);
            std::swap(value_, value);
        }
        // value now holds the previous content, released here, outside the lock
    }

    /***************************************************************************/
    /**
     * @brief Returns the held value; an empty cell is first filled with what @p factory returns.
     *
     * Only one caller at a time runs the factory, under the cell's lock, so concurrent callers on an
     * empty cell end with one value. A factory that throws, or returns an empty value, leaves the cell
     * empty, and the next call runs a factory again.
     *
     * @tparam factory_type A callable returning something a @c T can be assigned from
     * @param factory Builds the value when the cell is empty
     * @return A copy of the held value (the one found, or the one just built)
     */
    template <typename factory_type>
    T getOrSet(factory_type &&factory) {
        const std::scoped_lock lock(mutex_);
        if(not static_cast<bool>(value_)) {
            value_ = std::forward<factory_type>(factory)();
        }
        return value_;
    }

    /***************************************************************************/
    /** @brief Empties the cell; the held value is released after the lock. */
    void clear() {
        this->set(T{});
    }

private:
    /***************************************************************************/
    // Data

    mutable std::mutex mutex_; ///< Guards value_ in all four operations
    T value_{};                ///< The held value; empty until set
};

/******************************************************************************/

} /* namespace Gem::Common::Concurrency */
