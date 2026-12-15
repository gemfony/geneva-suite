// Input of test_convention_checks.py for CheckNamingConventions.py enumerators: an enumerator that
// repeats the name of its type is reported, every other one is clean.
#pragma once

enum class Shade { LIGHT, DARK };

enum class [[nodiscard]] Tint { TINT_RED, GREEN };

enum class Mode : int { MODE_ON = 1, OFF };

enum struct Flag { FLAG_SET };

enum class [[nodiscard]] Clean { ALPHA, BETA };

enum Unscoped { UNSCOPED_A };
