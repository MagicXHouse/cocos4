#pragma once

#include <cstdlib>
#include <iostream>

// Keep checks and their side effects in release builds.
#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::cerr << __FILE__ << ':' << __LINE__ << " FAIL " #condition \
                      << '\n';                                              \
            std::exit(EXIT_FAILURE);                                        \
        }                                                                   \
    } while (false)
