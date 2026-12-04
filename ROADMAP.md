# Roadmap to 1.0

Updated 2026-12-03. Release and packaging steps are in [PUBLISHING.md](PUBLISHING.md), changes
in [CHANGELOG.md](CHANGELOG.md).

## Principles

- **C++ first.** Follow the C++ standard library and common C++ practice (value types, RAII,
  `std::chrono`, `std::optional`, `[[nodiscard]]`, `croner::detail` for internals), not the
  shape of the JavaScript or Rust APIs. Port behaviour, not interfaces.
- **Same schedules as croner.js.** croner.js is the reference for which times a pattern matches.
  The differential test compares every release with the pinned croner.js and croner-rust
  versions. Divergences are deliberate and listed in the README.
- **Header-only, C++17, no dependencies.**

## Status

0.1 and 0.2 are released: the parser, search, time zone support and the split into `Cron` (an
immutable schedule) and `Job` (runs a function) are done. See the 0.2 review in the git history
of this file for the reasoning behind the API.

## 0.3: upstream sync (croner.js 11.0.1, croner-rust 5.0.1) — done

Ported where croner.js and croner-rust agree, or where croner.js changed:

- [x] `SUN-SUN` is Sunday only (it matched every day).
- [x] Month and weekday names must stand alone: `jan1`, `1mon` and `*/mon` are rejected.
- [x] `L` in day of month must stand alone (`1L` rejected), `LW` can not be in a list.
- [x] Numbers are strict: `0*`, `15*15` and `5-*` are rejected instead of read as a prefix.
- [x] A bare `L` in day of week has a clear error message.
- [x] `CronOptions::fixed_time_rule` (`croner::FixedTimeRule::SingleValue` / `NoWildcard`),
      a scoped enum rather than strings.
- [x] Differential test pinned to croner.js 11.0.1 and croner-rust 5.0.1 (from crates.io),
      with the new option, and without the workarounds for croner.js bugs fixed in 11.0.1.

Found by the differential test and fixed:

- [x] `previous_run()` from a time with milliseconds skipped the current second.
- [x] With an `interval`, runs across a DST gap could be closer than the interval in real time.

Not ported, on purpose:

- Quartz-style wrapping day-of-week ranges (`SAT-SUN` with `alternative_weekdays`, croner-rust
  5.0.1). croner.js still rejects them. Port when croner.js does.
- croner-rust runs a fixed-time job at the end of a DST gap that ends on the next day (Samoa,
  2011-12-30). croner.js and this library skip it ("on the same day"). Raise upstream so the
  implementations agree, then follow croner.js.
- `no_std`, `jiff`, `describe()`: Rust specific, or out of scope for a scheduling library.

## 0.3: scheduling the C++ way — done

C++ cron libraries usually only evaluate schedules (croncpp, ccronexpr), or let the caller drive
them (libcron's `tick()`). Few start threads of their own, and none should impose global state.
So `Cron` stays the core, the thread-free path is first class, and `Job` is a convenience.

- [x] `croner::Ticker`: a value type that the caller drives with `tick(now)`. Works with any
      loop, timer or event loop, and takes the time as a parameter, so it doubles as the clock
      injection for tests.
- [x] `JobOptions::executor` to run jobs on a thread pool, an asio strand or an event loop.
      Thread-per-run stays the default.
- [x] Worker threads no longer pile up until the next run: they are detached, and `join()`
      waits for the runs, including runs queued in an executor.
- [x] `croner/cron.hpp` can be used alone, without the threading code.
- Dropped: one timer thread shared by all jobs. It would be a global scheduler, which is
  what `Ticker` and `executor` let users build on their own terms.

## 1.0: stable API

- [ ] API review: freeze names and signatures, decide on `noexcept`, mark every remaining
      internal under `detail`, and check that `CronError::Kind` covers every error.
- [ ] Reference documentation (Doxygen from the existing comments, published with the
      release), and a C++ page on croner.56k.guru.
- [ ] Single-header release asset (`croner.hpp`), generated and tested in CI.
- [ ] CI: add C++23, MSVC with C++17, and `clang-tidy`.
- [ ] Packaging: vcpkg and Conan Center, see [PUBLISHING.md](PUBLISHING.md).
- [ ] From 1.0 on: semver, breaking changes only in a new major version.
