# Changelog

## Unreleased

## 0.4.3

Fixes `previous_run()` and `previous_runs()` with `interval` and `start_at` (croner.js 11.2.1-dev).

### Fixed

- With `interval` and `start_at`, `previous_run()` and `previous_runs()` counted the interval back
  from the given date and returned times the job never ran at: with runs at 01:00, 03:00, 05:00 and
  07:00, they gave 06:00, 04:00 and 02:00 from 08:30, and left out 07:00 from 07:30. They now
  return the runs counted from `start_at`, as `next_run()`, `Job` and `Ticker` do (croner.js #550).
  Without `start_at` nothing changes. The differential test now compares with croner.js
  11.2.1-dev.3, which has the fix.

## 0.4.2

Fixes `Job::trigger()` with `interval` (croner.js 11.2.1-dev.3).

### Fixed

- With `interval`, a run started by `Job::trigger()` did not delay a scheduled run that was less
  than 30 seconds away, so the two could be closer than the interval: with a 10 second interval and
  a `trigger()` 7 seconds after a run, the next run came 3 seconds later, while `next_run()` said
  10. The interval now counts from the manual run right away, as it already did for a run further
  away (croner.js #551).

## 0.4.1

Fixes from croner.js 11.2.1-dev: `interval` with and without `start_at`, and single runs in the same second as
`start_at` or `stop_at`.

### Fixed

- With `interval` and `start_at`, `next_run()`, `next_runs()`, `time_to_next()` and `runs()` from a
  given date counted the interval from that date, and could give times the job never runs at: with
  runs at 01:00, 03:00 and 05:00, `next_run()` from 02:00 gave 04:00. They now count from the last
  run on the `start_at` grid at or before the date, as `Job` and `Ticker` do, and give 03:00.
  Without `start_at` nothing changes (croner.js #527, #534). The differential test lists these
  cases as a known divergence while the croner.js it compares with lacks the fix.
- With `interval` and no `start_at`, `Job::next_run()` counted the interval from now instead of from
  the last run, so on a running job it gave a later time than the job runs at: with a 5 second
  interval and a run at 12:00:00, it gave 12:00:07 at 12:00:02 while the job ran at 12:00:05. It now
  counts from the last run, as the scheduler does. Once that run has passed, as when paused, it
  counts from now (croner.js #542).
- A single run in the same second as a fractional `start_at` could be returned repeatedly by
  `next_runs()` and `runs()`: with `start_at` at 12:00:00.300, a run at 12:00:00.700 was listed three
  times by `next_runs(3, ...)`. `next_run()` and `time_to_next()` now also return no run for a date at
  or after it (croner.js #547).
- A single run later in the same second as `stop_at` still ran, although `stop_at` is exclusive: with
  `stop_at` at 12:00:00.300, a run at 12:00:00.700 was returned by `next_run()` and `previous_runs()`
  and ran. A single run is now compared with `stop_at` as given, as it already is with `start_at`
  (croner.js #541).

## 0.4.0

In step with croner.js 11.2.0 (unreleased, `11.2.0-dev.3`). The differential test now compares
with croner.js 11.2.0-dev.3. Some patterns that used to parse are now rejected.

### Changed

- A stepped range must end inside its field, also when the step never reaches the end
  (OCPS 1.0, Out-of-Range Values): `1-60/10 * * * *`, `0 1-24/2 * * *`, `0 0 * * 0-8/3` and
  `50-99/55 * * * *` are rejected. Use the field's maximum (`1-59/10`). Sunday as `7` in
  standard mode is still allowed.
- With `alternative_weekdays`, a day-of-week value of `8` is rejected. It was read as Sunday.
- With `sloppy_ranges`, a step must start inside its field (OCPS 1.0): `60/5`, `0 24/2 * * *`,
  `0 0 * * 8/2` and a year of `0/2` are rejected. They never matched, or skipped year 0. `7/2`
  in day of week is `7-7/2`, Sunday only, as in croner-rust and croner-dotnet; it never ran. A
  wildcard year step past the last year (`*/10000`) is rejected. The differential test lists
  these as a known divergence from croner.js (Hexagon/croner#515) (#14).
- `L` and `LW` can be items of a day-of-month list, as in croner.js and croner-rust:
  `0 0 L,LW * *` and `0 0 1W,15W,LW * *`.
- With `alternative_weekdays`, day-of-week ranges that end on Sunday wrap around the week, as
  in Quartz, croner.js and croner-rust: `SAT-SUN`, `MON-SUN` and `SAT-SUN/2` were rejected
  ("starts after it ends").

### Fixed

- A day field whose first list item is `*` is unrestricted (OCPS 1.0 section 6.1), so
  `0 12 *,1 * MON` runs on Mondays only and `0 12 1 * *,MON` on the 1st only. Both ran every day.
- `day_offset` moved each run by 24-hour steps, so runs were an hour off across a DST change:
  `0 0 * * *` in `Europe/Stockholm` with `day_offset = -1` ran at 23:00 on 29 March 2025 and not
  on 30 March. Runs now move by calendar days, at the same wall clock time, and the DST rules
  apply on the day of the run. Single runs move the same way.
- With an `interval` and a `start_at` in the future, `next_run()` without a reference returned
  `start_at` itself, even when the pattern doesn't match it. The first run is now the first match
  from `start_at` on.
- With an `interval` and a `start_at` in the past, the next run could be skipped:
  `0 0 0 * * *` with a one-hour interval and `start_at` two hours ago gave the midnight after
  next. The runs since `start_at` are now counted from the first match, and the search continues
  from the last run it found instead of walking every run since `start_at` on each call.
- `previous_runs()` listed a single run before `start_at`, although it never runs.
- `previous_runs()` skipped `W` and `LW` days that are later in the month than the other days of
  month in the pattern: `0 0 5,15W * *` went from 5 January to 5 December, without 16 December.
- A `Job` paused, or blocked by `protect`, over a run could run off-pattern 30 seconds later, when
  the next run was more than 30 seconds away. A `Ticker` paused over a run was due again at the
  first tick after `resume()`. As croner.js #513.
- A `Job` with an `interval` longer than 30 seconds ran late, at the first 30-second wakeup after
  its run time: `interval` 31 ran every 60 seconds. As croner.js #510.
- `is_busy()` and `protect` were cleared when one of two overlapping runs ended (`trigger()`
  during a run, or no `protect`), so `protect` let a scheduled run start while the other run
  was still going.

## 0.3.0

In step with croner.js 11.0.1 and croner-rust 5.0.1. Some patterns that used to parse are now
rejected.

### Added

- `croner::Ticker` (`croner/ticker.hpp`): tells your own loop or event loop when a schedule is
  due, without threads. The current time is a parameter, so it is easy to test.
- `JobOptions::executor`, to run jobs on a thread pool, an asio strand or an event loop instead
  of a new thread per run.
- `CronOptions::fixed_time_rule` and `croner::FixedTimeRule`. `NoWildcard` also counts lists and
  ranges without a wildcard or step as fixed-time jobs in DST handling, closer to Vixie cron.

### Changed

- `Job` no longer keeps finished worker threads until the next run: each run's thread is
  detached, and `join()` and the destructor wait for the runs themselves.
- Month and weekday names must stand alone: `jan1`, `1mon` and `*/mon` are rejected.
- `L` in day of month must stand alone (`1L` is rejected), and `LW` can not be in a list.
- Values must be plain numbers: `0*`, `15*15` and `5-*` are rejected.

### Fixed

- `SUN-SUN` matched every day, it is now Sunday only.
- `previous_run()` from a time with milliseconds skipped that time's own second.
- With an `interval`, two runs across a DST gap could be less than the interval apart, both
  for next and previous runs.

## 0.2.0

A new API that separates evaluating a schedule from running a job. This release breaks
compatibility with 0.1.0.

### Changed

- `croner::Cron` is now an immutable, copyable schedule with only `const`, thread-safe member
  functions. It no longer runs functions, owns threads or keeps run state.
- `croner::Job` runs a function on a `Cron`. It is a move-only handle, and its job function is
  called as `f()` or `f(croner::Job&)`. A job function may destroy its own job.
- `croner::Options` is split into `croner::CronOptions` (pattern, time zone and search options)
  and `croner::JobOptions` (`max_runs`, `paused`, `protect`, `on_protect`, `on_error`,
  `allow_past`).
- The time zone is a single `CronOptions::zone` (`croner::TimeZonePtr`), set with
  `croner::locate_zone()`, `croner::fixed_offset_zone()`, `croner::utc_zone()` or your own
  `croner::TimeZone`. The `timezone` and `utc_offset` options are removed.
- `interval` is a `std::chrono::seconds`, and `fixed_offset_zone()` takes a
  `std::chrono::minutes`.
- Single-run schedules are made with `Cron::once(date)`. A string with a `:` is no longer read as
  a date by the `Cron` constructor.
- Renamed: `get_pattern()` to `pattern()`, `get_once()` to `once_at()`, `ms_to_next()` to
  `time_to_next()`, `enumerate()` to `runs()` (returning `croner::RunRange`).
- `pause()` and `resume()` return `void`.
- `CronError` has a `kind()`: `Pattern`, `Date`, `TimeZone` or `Option`. Error messages use the
  C++ names and say what was wrong, e.g. `invalid cron pattern '0 0 * * 9': day of week 9 is out
  of range`.
- Internal types (`CronPattern`, `CronDate`, `PatternOptions`, `SearchOptions`, `Millis`) moved to
  `croner::detail`.
- Searches without a year field continue past the year 3000, up to the year 9999.
- The nth weekday must be a single `#` and a number: `FRI#` and `FRI#2#3` are rejected.

### Added

- `Cron::previous_run()`, `Job::next_run()`, `Job::is_paused()`.
- `error.hpp` and `version.hpp`, `[[nodiscard]]` on queries, `.clang-format`.

### Removed

- The global registry of named jobs: the `name` option and `croner::scheduled_jobs()`. Keep your
  own map of jobs if you need to look them up by name.
- `Options::catch_errors` (use an empty `on_error` to ignore exceptions), `Cron::schedule()`
  (a `Job` starts when it is created), `DateRef::from_unix_ms()`, `RunRange::reset()`.

### Internal

- Pattern fields are bitsets: a parsed pattern is about 1.3 KB without heap allocations, down
  from 10 KB on the heap, and copies of a `Cron` share it.
- A plain `std::mutex` and `std::condition_variable` replace the recursive mutex.
- Each run gets its own copy of the job function.

## 0.1.0

First release.
