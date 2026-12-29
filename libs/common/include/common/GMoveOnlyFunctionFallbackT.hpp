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

// Standard headers go here
#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

// Boost headers go here

// Geneva headers go here

/******************************************************************************/
/**
 * @file
 * The move-only function wrapper that GMoveOnlyFunctionT names where the standard library has no
 * std::move_only_function. common/GMoveOnlyFunctionT.hpp includes this header only then; the unit
 * tests include it directly, so that it is tested on every host.
 */

namespace Gem::Common {

/**
 * A move-only, type-erased callable with the call signature @p signature_type, for a standard
 * library without std::move_only_function. Only the two specializations for `R(args...)` and
 * `R(args...) const` exist.
 */
template <typename signature_type>
class GMoveOnlyFunctionFallbackT;

namespace Detail {

/******************************************************************************/
/**
 * The callables a GMoveOnlyFunctionFallbackT holds: those that can be invoked as its signature says
 * and stored by a move, neither the function type itself nor nullptr, which have constructors of
 * their own. The order matters: a concept stops at its first false part, so a type that is no callable
 * is never asked whether it is constructible (which can need this very concept again).
 *
 * @tparam F The type checked, as a forwarding reference deduces it
 * @tparam function_type The GMoveOnlyFunctionFallbackT
 * @tparam IS_CONST Whether its call operator is `const`
 * @tparam R The result of a call
 * @tparam args_type The arguments of a call
 */
template <typename F, typename function_type, bool IS_CONST, typename R, typename... args_type>
concept AcceptedCallable =
    not std::same_as<std::remove_cvref_t<F>, function_type> &&
    not std::same_as<std::remove_cvref_t<F>, std::nullptr_t> &&
    std::is_invocable_r_v<
        R,
        std::conditional_t<IS_CONST, const std::decay_t<F> &, std::decay_t<F> &>,
        args_type...> &&
    std::is_constructible_v<std::decay_t<F>, F>;

/******************************************************************************/
/**
 * The whole of GMoveOnlyFunctionFallbackT, for a call operator that is `const` (@p IS_CONST) or
 * not. It offers the part of std::move_only_function the collection uses: construction from a
 * callable (which may be move-only), the empty state (default, nullptr, a null function pointer),
 * move, swap, assignment of a callable or of nullptr, the call, and the test for emptiness. As
 * for the standard type, a callable is accepted only if it can be invoked as the signature says
 * (as a const lvalue for a `const` signature), and calling an empty object is undefined.
 *
 * The callable is held on the heap behind an interface; the standard type may keep a small one in
 * place, which saves the allocation.
 *
 * @tparam IS_CONST Whether the call operator is `const`
 * @tparam R The result of a call
 * @tparam args_type The arguments of a call
 */
template <bool IS_CONST, typename R, typename... args_type>
class GMoveOnlyFunctionBaseT {
    using function_type = GMoveOnlyFunctionFallbackT<
        std::conditional_t<IS_CONST, R(args_type...) const, R(args_type...)>>;

public:
    /** @brief An empty object */
    GMoveOnlyFunctionBaseT() noexcept = default;

    /** @brief An empty object */
    // NOLINTNEXTLINE(google-explicit-constructor): converts from nullptr like the standard type
    GMoveOnlyFunctionBaseT(std::nullptr_t) noexcept { /* nothing */
    }

    /**
     * @brief Holds @p f; a null function or member pointer gives an empty object
     * @param f The callable
     */
    template <typename F>
        requires AcceptedCallable<F, function_type, IS_CONST, R, args_type...>
    // NOLINTNEXTLINE(google-explicit-constructor): converts from a callable like the standard type
    GMoveOnlyFunctionBaseT(F &&f) {
        using callable_type = std::decay_t<F>;
        if constexpr(std::is_pointer_v<callable_type> or std::is_member_pointer_v<callable_type>) {
            if(f == nullptr) {
                return;
            }
        }
        target_ = std::make_unique<GTargetT<callable_type>>(std::forward<F>(f));
    }

    /** @brief Empties this object */
    // NOLINTNEXTLINE(cppcoreguidelines-c-copy-assignment-signature): returns the class the user names
    function_type &operator=(std::nullptr_t) noexcept {
        target_.reset();
        return self();
    }

    /**
     * @brief Holds @p f instead of the callable held so far
     * @param f The callable
     */
    template <typename F>
        requires AcceptedCallable<F, function_type, IS_CONST, R, args_type...>
    // NOLINTNEXTLINE(cppcoreguidelines-c-copy-assignment-signature): returns the class the user names
    function_type &operator=(F &&f) {
        function_type(std::forward<F>(f)).swap(self());
        return self();
    }

    /** @brief Calls the callable */
    R operator()(args_type... args)
        requires (not IS_CONST)
    {
        return target_->call(std::forward<args_type>(args)...);
    }

    /** @brief Calls the callable as a const lvalue */
    R operator()(args_type... args) const
        requires IS_CONST
    {
        return target_->call(std::forward<args_type>(args)...);
    }

    /** @brief Whether a callable is held */
    explicit operator bool() const noexcept {
        return static_cast<bool>(target_);
    }

    /** @brief Exchanges the callables of this object and @p other */
    void swap(function_type &other) noexcept {
        target_.swap(static_cast<GMoveOnlyFunctionBaseT &>(other).target_);
    }

    /** @brief Exchanges the callables of @p a and @p b */
    friend void swap(function_type &a, function_type &b) noexcept {
        a.swap(b);
    }

    /** @brief Whether @p f is empty */
    friend bool operator==(const function_type &f, std::nullptr_t) noexcept {
        return not f;
    }

private:
    /** The callable behind its type: called with the arguments of the signature */
    class GTargetI {
    public:
        virtual ~GTargetI() = default;
        virtual R call(args_type &&...args) = 0;
    };

    /** Holds a callable of type @p callable_type */
    template <typename callable_type>
    class GTargetT final : public GTargetI {
    public:
        explicit GTargetT(callable_type callable)
          : callable_(std::move(callable)) { /* nothing */
        }

        R call(args_type &&...args) override {
            if constexpr(IS_CONST) {
                return std::invoke_r<R>(std::as_const(callable_), std::forward<args_type>(args)...);
            }
            else {
                return std::invoke_r<R>(callable_, std::forward<args_type>(args)...);
            }
        }

    private:
        callable_type callable_; ///< The callable
    };

    /** @brief This object as the class the user names */
    function_type &self() noexcept {
        return static_cast<function_type &>(*this);
    }

    std::unique_ptr<GTargetI> target_; ///< The callable; empty when none is held
};

/******************************************************************************/

} // namespace Detail

/** The specialization with a call operator that is not `const` */
template <typename R, typename... args_type>
class GMoveOnlyFunctionFallbackT<R(args_type...)> final
  : public Detail::GMoveOnlyFunctionBaseT<false, R, args_type...> {
public:
    using Detail::GMoveOnlyFunctionBaseT<false, R, args_type...>::GMoveOnlyFunctionBaseT;
    using Detail::GMoveOnlyFunctionBaseT<false, R, args_type...>::operator=;
};

/** The specialization with a `const` call operator */
template <typename R, typename... args_type>
class GMoveOnlyFunctionFallbackT<R(args_type...) const> final
  : public Detail::GMoveOnlyFunctionBaseT<true, R, args_type...> {
public:
    using Detail::GMoveOnlyFunctionBaseT<true, R, args_type...>::GMoveOnlyFunctionBaseT;
    using Detail::GMoveOnlyFunctionBaseT<true, R, args_type...>::operator=;
};

/******************************************************************************/

} // namespace Gem::Common
