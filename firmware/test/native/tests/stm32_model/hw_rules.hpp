#pragma once
// The hardware rules of order and waiting that the STM32 register models hold
// a driver to (simulation/D-37). A model calls breach() when an access breaks
// one; the test's fixture fails the case if any is left when it ends.
#include <string>
#include <utility>
#include <vector>

#include "doctest.h"

namespace hw_rules {

struct Rule {
    const char *id;
    const char *section; ///< of ST's manual
    const char *text;
    bool on = true; ///< off: a breach is noted, but fails nothing (simulation/D-73)
};

struct Breach {
    const Rule *rule;
    std::string what;
};

inline std::vector<Breach> breaches;

inline void breach(const Rule &rule, std::string what) { breaches.push_back({&rule, std::move(what)}); }

/// Whether `rule` was broken since the last call; its breaches leave the list.
inline bool take(const Rule &rule)
{
    return std::erase_if(breaches, [&](const Breach &b) { return b.rule == &rule; }) != 0U;
}

/// Fails the running case for every breach of a rule that is on.
inline void expectNone()
{
    for (const Breach &b : breaches) {
        if (b.rule->on) {
            const std::string message = std::string("hardware rule ") + b.rule->id + " (" + b.rule->section +
                                        "): " + b.rule->text + " Here: " + b.what;
            FAIL_CHECK(message);
        }
    }
    breaches.clear();
}

} // namespace hw_rules
