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

// The accessors best(), worst() and at() of a priority queue hand out its items read-only, also when
// it holds them through pointers: a changed item would change the evaluation the order rests on, so
// writing through best() does not compile. itemOf() reaches the item behind a handle as well as an
// item itself, so the mistake is the same whatever best() returns.

#include <memory>

#include "common/GCommonInterfaceT.hpp"
#include "common/GFixedSizePriorityQueueT.hpp"

class GItem : public Gem::Common::GCommonInterfaceT<GItem> {
public:
    [[nodiscard]] double value() const {
        return value_;
    }
    void setValue(double value) {
        value_ = value;
    }

protected:
    void load_(GItem const *cp) override {
        value_ = cp->value_;
    }
    void compare_(
        GItem const & /* cp */,
        Gem::Common::Expectation const & /* e */,
        double const & /* limit */
    ) const override { /* nothing */
    }

private:
    [[nodiscard]] GItem *clone_() const override {
        return new GItem(*this); // NOLINT(cppcoreguidelines-owning-memory)
    }

    double value_{0.0};
};

/** @brief The item behind a stored handle, as a pointer holder stores it */
template <typename stored_type>
decltype(auto) itemOf(stored_type const &stored) {
    if constexpr(requires { *stored; }) {
        return *stored;
    }
    else {
        return stored;
    }
}

double use(Gem::Common::GUniquePtrFixedSizePriorityQueueT<GItem> const &q) {
#ifdef GEM_COMPILE_FAIL_CONTROL
    return itemOf(q.best()).value();
#else
    itemOf(q.best()).setValue(1.0);
    return 0.0;
#endif
}

int main() {
    return 0;
}
