// Croner for C++ - MIT License - Hexagon <github.com/Hexagon>
//
// Parse and evaluate cron expressions, and run functions on a schedule.
// Header-only, C++17, no dependencies. https://github.com/Hexagon/croner-cpp
//
//   croner::Cron  An immutable, copyable schedule: a pattern (or a single date), a time zone and
//                 options. Finds next and previous runs, and matches dates.
//   croner::Ticker Tells when a Cron schedule is due, for your own loop. No threads.
//   croner::Job   Runs a function on a Cron schedule, on background threads.
//
// Include croner/cron.hpp (and croner/ticker.hpp) alone to use Croner without threads.

#ifndef CRONER_CRONER_HPP
#define CRONER_CRONER_HPP

#include "cron.hpp"
#include "date.hpp"
#include "error.hpp"
#include "job.hpp"
#include "pattern.hpp"
#include "ticker.hpp"
#include "timezone.hpp"
#include "version.hpp"

#endif  // CRONER_CRONER_HPP
