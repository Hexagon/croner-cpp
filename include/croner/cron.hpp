// Croner for C++ - MIT License - Hexagon <github.com/Hexagon>
//
// croner::Cron, an immutable schedule: a cron pattern or a single date, in a time zone.

#ifndef CRONER_CRON_HPP
#define CRONER_CRON_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "date.hpp"
#include "error.hpp"
#include "pattern.hpp"
#include "timezone.hpp"

namespace croner {

using Clock = std::chrono::system_clock;
/// Instants returned by Croner, millisecond precision
using TimePoint = std::chrono::time_point<Clock, std::chrono::milliseconds>;

/// A date passed to Croner: a system_clock time point, or an ISO 8601 string such as
/// "2025-01-01", "2025-01-01T12:00:00", "2025-01-01T12:00:00.500Z" or
/// "2025-01-01T12:00:00+02:00". A string without "Z" or a UTC offset is a wall clock time in the
/// time zone of the schedule.
class DateRef {
 public:
  template <class Duration>
  DateRef(std::chrono::time_point<Clock, Duration> tp)  // NOLINT(google-explicit-constructor)
      : value_(std::chrono::floor<std::chrono::milliseconds>(tp).time_since_epoch().count()) {}
  DateRef(std::string iso) : value_(std::move(iso)) {}         // NOLINT
  DateRef(const char* iso) : value_(std::string(iso)) {}       // NOLINT
  DateRef(std::string_view iso) : value_(std::string(iso)) {}  // NOLINT

 private:
  friend class Cron;
  std::variant<detail::Millis, std::string> value_;
};

/// Options for a schedule. All are optional.
struct CronOptions {
  /// Time zone, e.g. croner::locate_zone("Europe/Stockholm") or
  /// croner::fixed_offset_zone(std::chrono::minutes(330)). Default: the system local time zone.
  TimeZonePtr zone;
  /// Which pattern lengths to accept
  Mode mode = Mode::Auto;
  /// Day-of-month AND day-of-week must match (default is OR, as in Vixie cron)
  bool dom_and_dow = false;
  /// Quartz weekday numbering, 1 = Sunday ... 7 = Saturday
  bool alternative_weekdays = false;
  /// Allow non-standard stepping like "/10" and "5/5"
  bool sloppy_ranges = false;
  /// Which jobs are fixed-time jobs in DST handling
  FixedTimeRule fixed_time_rule = FixedTimeRule::SingleValue;
  /// Shift every run by a number of calendar days, keeping its wall clock time
  int day_offset = 0;
  /// First allowed run, inclusive (with an interval: the first match from here on is the first
  /// run, and the interval is counted from it)
  std::optional<DateRef> start_at;
  /// Runs must be before this, exclusive
  std::optional<DateRef> stop_at;
  /// Minimum time between runs, in whole seconds
  std::chrono::seconds interval{0};
};

/// ISO 8601 representation in UTC, e.g. "2025-01-01T00:00:00.000Z"
[[nodiscard]] inline std::string to_iso_string(TimePoint tp) {
  return detail::to_iso_string(tp.time_since_epoch().count());
}

class RunRange;
class Job;

/// A schedule: a cron pattern, or a single date, in a time zone.
///
/// Immutable and cheap to copy (copies share the parsed pattern). All member functions are
/// const and safe to call from several threads at once.
///
///     croner::Cron cron("0 30 9 * * MON-FRI");
///     auto next = cron.next_run();
class Cron {
 public:
  /// @throws CronError if the pattern or an option is invalid
  explicit Cron(std::string_view pattern, CronOptions options = {}) {
    auto d = make_data(std::move(options));
    detail::PatternOptions po;
    po.mode = d->options.mode;
    po.alternative_weekdays = d->options.alternative_weekdays;
    po.sloppy_ranges = d->options.sloppy_ranges;
    po.fixed_time_rule = d->options.fixed_time_rule;
    d->pattern.emplace(pattern, po);
    d->search.has_nearest_weekdays = d->pattern->nearest_weekdays.any();
    d_ = std::move(d);
  }

  /// A schedule with a single run, at `at`
  /// @throws CronError if the date or an option is invalid
  [[nodiscard]] static Cron once(const DateRef& at, CronOptions options = {}) {
    Cron c;
    auto d = make_data(std::move(options));
    d->once = to_cron_date(*d, at).get_time();
    c.d_ = std::move(d);
    return c;
  }

  /// The next run after `after` (default now). With an interval, `after` counts as a previous
  /// run, unless start_at is set: then the runs are on the grid counted from start_at, and the
  /// interval counts from the last of them at or before `after`.
  [[nodiscard]] std::optional<TimePoint> next_run(
      const std::optional<DateRef>& after = std::nullopt) const {
    const auto reference = ref_ms(after);
    return to_time_point(
        next_target(reference, now_ms(), std::nullopt, false, reference.has_value()));
  }

  /// The next n runs after `after` (default now)
  [[nodiscard]] std::vector<TimePoint> next_runs(
      std::size_t n, const std::optional<DateRef>& after = std::nullopt) const {
    return enumerate_runs(n, ref_ms(after), 1);
  }

  /// The last run before `before` (default now)
  [[nodiscard]] std::optional<TimePoint> previous_run(
      const std::optional<DateRef>& before = std::nullopt) const {
    const auto runs = previous_runs(1, before);
    if (runs.empty()) return std::nullopt;
    return runs.front();
  }

  /// The last n runs before `before` (default now), most recent first. With an interval and
  /// start_at, the runs are counted from start_at, as the scheduler does.
  [[nodiscard]] std::vector<TimePoint> previous_runs(
      std::size_t n, const std::optional<DateRef>& before = std::nullopt) const {
    const auto reference = ref_ms(before);
    if (d_->start_at && d_->search.interval && !d_->once) {
      return previous_interval_runs(n, reference ? *reference : now_ms(), *d_->start_at);
    }
    return enumerate_runs(n, reference, -1);
  }

  /// Time from `after` (default now) until the next run
  [[nodiscard]] std::optional<std::chrono::milliseconds> time_to_next(
      const std::optional<DateRef>& after = std::nullopt) const {
    const detail::Millis now = now_ms();
    const auto reference = ref_ms(after);
    const auto next = next_target(reference, now, std::nullopt, false, reference.has_value());
    if (!next) return std::nullopt;
    return std::chrono::milliseconds{*next - (reference ? *reference : now)};
  }

  /// Whether a date is a run of this schedule, at second precision
  [[nodiscard]] bool match(const DateRef& date) const {
    detail::CronDate check = to_cron_date(*d_, date);
    check.ms = 0;
    if (d_->once) {
      return check.get_time() == detail::floor_div(*d_->once, 1000) * 1000;
    }
    return check.match(*d_->pattern, d_->search);
  }

  /// Upcoming runs after `after` (default now), for use with range-for. Infinite for most
  /// patterns, so break out of the loop.
  [[nodiscard]] RunRange runs(const std::optional<DateRef>& after = std::nullopt) const;

  /// The pattern, with nicknames such as "@daily" expanded. Empty for a single-run schedule.
  [[nodiscard]] const std::string& pattern() const {
    static const std::string empty;
    return d_->pattern ? d_->pattern->pattern : empty;
  }

  /// The run of a single-run schedule, nullopt for patterns
  [[nodiscard]] std::optional<TimePoint> once_at() const { return to_time_point(d_->once); }

  [[nodiscard]] const CronOptions& options() const noexcept { return d_->options; }
  [[nodiscard]] const TimeZonePtr& zone() const noexcept { return d_->tz; }

 private:
  friend class RunRange;
  friend class Job;
  friend class Ticker;
  using Millis = detail::Millis;
  using CronDate = detail::CronDate;

  struct Data {
    CronOptions options;
    TimeZonePtr tz;
    detail::SearchOptions search;
    std::optional<detail::CronPattern> pattern;
    std::optional<Millis> once;
    std::optional<Millis> start_at;
    std::optional<Millis> stop_at;
    Millis start_at_rounding_ms = 0;
    Millis stop_at_rounding_ms = 0;
    // The last run found between start_at and now with an interval, see calculate_previous_run.
    // A cache only: the runs since start_at are the same on every call.
    mutable std::mutex last_interval_run_mtx;
    mutable std::optional<Millis> last_interval_run;
  };
  std::shared_ptr<const Data> d_;

  Cron() = default;

  static std::shared_ptr<Data> make_data(CronOptions options) {
    auto d = std::make_shared<Data>();
    d->options = std::move(options);
    const CronOptions& o = d->options;
    if (o.interval.count() < 0) {
      throw CronError(CronError::Kind::Option, "interval must not be negative");
    }
    d->tz = o.zone ? o.zone : local_zone();
    d->search.dom_and_dow = o.dom_and_dow;
    d->search.interval = static_cast<std::int64_t>(o.interval.count());

    // Runs are on whole seconds, so a time between two seconds counts as the next second
    const auto to_whole_second = [](Millis ms) {
      return detail::floor_mod(ms, 1000) != 0 ? detail::floor_div(ms, 1000) * 1000 + 1000 : ms;
    };
    if (o.start_at) {
      const Millis raw = to_cron_date(*d, *o.start_at).get_time();
      d->start_at = to_whole_second(raw);
      d->start_at_rounding_ms = *d->start_at - raw;
    }
    if (o.stop_at) {
      const Millis raw = to_cron_date(*d, *o.stop_at).get_time();
      d->stop_at = to_whole_second(raw);
      d->stop_at_rounding_ms = *d->stop_at - raw;
    }
    return d;
  }

  static Millis now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
        .count();
  }

  static std::optional<TimePoint> to_time_point(const std::optional<Millis>& ms) {
    if (!ms) return std::nullopt;
    return TimePoint{std::chrono::milliseconds{*ms}};
  }

  static CronDate to_cron_date(const Data& d, const DateRef& ref) {
    if (const auto* ms = std::get_if<Millis>(&ref.value_)) return CronDate(*ms, d.tz);
    return CronDate(std::string_view(std::get<std::string>(ref.value_)), d.tz);
  }

  std::optional<Millis> ref_ms(const std::optional<DateRef>& ref) const {
    if (!ref) return std::nullopt;
    if (const auto* ms = std::get_if<Millis>(&ref->value_)) return *ms;
    return to_cron_date(*d_, *ref).get_time();
  }

  /// A date moved `days` calendar days, at the same wall clock time
  static CronDate shift_days(const CronDate& date, int days) {
    CronDate shifted = date;
    if (days == 0) return shifted;
    const auto moved = detail::civil_from_days(
        detail::days_from_civil(date.year, date.month + 1, date.day) + days);
    shifted.year = static_cast<int>(moved.year);
    shifted.month = moved.month - 1;
    shifted.day = moved.day;
    return shifted;
  }

  /// The wall clock time the pattern is matched against, for an instant the job could run at:
  /// the wall clock time of the instant, moved back day_offset calendar days
  CronDate pattern_date(Millis ms) const {
    return shift_days(CronDate(ms, d_->tz), -d_->options.day_offset);
  }

  /// When a single-run schedule runs: its date moved day_offset calendar days, at the same wall
  /// clock time. If that time doesn't exist (spring forward) it runs at the end of the gap, and
  /// if it occurs twice (fall back) at the first occurrence.
  std::optional<Millis> once_run() const {
    if (!d_->once || d_->options.day_offset == 0) return d_->once;
    const CronDate run = shift_days(CronDate(*d_->once, d_->tz), d_->options.day_offset);
    const auto& tz = *d_->tz;
    if (tz.is_fixed()) return run.get_time();
    detail::DateTime local;
    local.year = run.year;
    local.month = run.month + 1;
    local.day = run.day;
    local.hour = run.hour;
    local.minute = run.minute;
    local.second = run.second;
    const auto r = detail::resolve_local(local, tz);
    const Millis at =
        r.kind == detail::LocalResolution::Single || r.kind == detail::LocalResolution::Ambiguous
            ? r.a
            : detail::find_offset_change(r.a, r.b, tz);
    return at + run.ms;
  }

  /// Whether a single run is before start_at. The single run is an exact instant, so it is
  /// compared with start_at as given, before it was rounded up to a whole second.
  bool is_before_start_at(Millis once) const {
    return d_->start_at && once < *d_->start_at - d_->start_at_rounding_ms;
  }

  /// Whether a single run is at or after stop_at, compared with stop_at as given, before it was
  /// rounded up to a whole second.
  bool is_at_or_after_stop_at(Millis once) const {
    return d_->stop_at && once >= *d_->stop_at - d_->stop_at_rounding_ms;
  }

  /// The next run after `reference`, or after `now` if there is no reference.
  /// `last_run` is the last run of a job using this schedule, and `allow_past` lets a single run
  /// in the past be returned (both for Job). The reference, start_at and stop_at are compared
  /// with the time the job runs, day_offset included. `from_start` says that `reference` is a
  /// start date given by the caller, not a previous run.
  std::optional<Millis> next_target(const std::optional<Millis>& reference, Millis now,
                                    const std::optional<Millis>& last_run, bool allow_past,
                                    bool from_start = false) const {
    return next_(reference, now, last_run, allow_past, from_start);
  }

  std::optional<Millis> previous_target(const std::optional<Millis>& reference, Millis now) const {
    return previous_(reference ? *reference : now);
  }

  std::vector<TimePoint> enumerate_runs(std::size_t n, std::optional<Millis> current,
                                        int direction) const {
    std::vector<TimePoint> out;
    const Millis now = now_ms();
    // Only the given start date is a start date, the runs after it are previous runs
    bool from_start = current.has_value();
    while (n-- > 0) {
      const auto run = direction == 1 ? next_target(current, now, std::nullopt, false, from_start)
                                      : previous_target(current, now);
      if (!run) break;
      out.push_back(*to_time_point(run));
      current = run;
      from_start = false;
    }
    return out;
  }

  std::optional<Millis> next_(std::optional<Millis> previous_run, Millis now,
                              const std::optional<Millis>& last_run, bool allow_past,
                              bool from_start) const {
    const auto& start_at = d_->start_at;
    const auto& stop_at = d_->stop_at;
    const bool is_enumerating = previous_run.has_value();
    bool has_previous_run = previous_run.has_value() || last_run.has_value();

    // With start_at and an interval, and no previous run: when the last run should have been.
    // With start_at in the future there is none, and the first run is the first match from
    // start_at on, not delayed by the interval.
    if (!previous_run && start_at && d_->search.interval) {
      previous_run = calculate_previous_run(*start_at, now);
      has_previous_run = previous_run.has_value();
    } else if (from_start && previous_run && start_at && d_->search.interval && !d_->once) {
      // A start date is not a run: with start_at, the runs sit on the grid counted from
      // start_at, so count the interval from the last of them at or before the start date, as
      // the scheduler does
      if (*previous_run >= *start_at) {
        if (const auto run = calculate_previous_run(*start_at, *previous_run)) {
          previous_run = run;
          has_previous_run = true;
        } else {
          // The first run is still ahead, so the interval does not delay it
          has_previous_run = false;
        }
      }
    } else if (!previous_run && d_->search.interval && last_run && !d_->once) {
      // Without a start date, the interval counts from the last run, as the scheduler does. If
      // the run after it has passed, as when paused, the scheduler counts from now instead.
      if (*last_run <= now) {
        const auto from_last_run = find_occurrence(*last_run, 1, true);
        if (from_last_run && from_last_run->get_time() > now) previous_run = last_run;
      }
    }

    // Search from the exact reference instant
    Millis reference_ms = previous_run ? *previous_run : now;

    // Never search from before start_at. A run before start_at does not count, so the interval
    // does not delay the first run. Only pattern searches need the rounded start_at: a single run
    // can be earlier in that same second, so moving the reference back would return it again.
    if (start_at && !d_->once && reference_ms < *start_at) {
      reference_ms = *start_at - 1000;
      has_previous_run = false;
    }

    std::optional<Millis> next_run;
    if (const auto once = once_run()) {
      const Millis past_ms = reference_ms - *once;
      if (is_before_start_at(*once) || is_at_or_after_stop_at(*once) ||
          (last_run && *once <= *last_run) ||
          (is_enumerating ? past_ms >= 0 : (past_ms > 1000 && !allow_past))) {
        return std::nullopt;
      }
      next_run = *once;
    } else if (const auto found = find_occurrence(reference_ms, 1, has_previous_run)) {
      next_run = found->get_time();
    }

    if (!next_run || (stop_at && *next_run >= *stop_at)) return std::nullopt;
    return next_run;
  }

  std::optional<Millis> previous_(Millis reference_ms) const {
    if (d_->stop_at && reference_ms > *d_->stop_at) reference_ms = *d_->stop_at;

    // A single run before start_at never runs, see next_
    if (const auto once = once_run()) {
      if (!is_before_start_at(*once) && !is_at_or_after_stop_at(*once) && *once < reference_ms) {
        return once;
      }
      return std::nullopt;
    }

    const auto previous = find_occurrence(reference_ms, -1, false);
    if (!previous || (d_->start_at && previous->get_time() < *d_->start_at)) return std::nullopt;
    return previous->get_time();
  }

  /// The run after (direction 1) or before (-1) reference_ms, found by walking the pattern's
  /// wall clock times from start. Searches both passes of a repeated local time when the
  /// reference is on one of them.
  /// With day_offset, the walk is over the wall clock times the pattern is matched against, see
  /// pattern_date and run_at_.
  std::optional<CronDate> find_occurrence(Millis reference_ms, int direction,
                                          bool has_previous_run) const {
    // With an interval, a run after a previous run (or any run before the reference) is at
    // least an interval away in real time, also across a DST gap or overlap
    const std::int64_t interval = d_->search.interval;
    if (interval > 1 && (direction == -1 || has_previous_run)) {
      reference_ms += (interval - 1) * 1000 * direction;
      const CronDate shifted(reference_ms, d_->tz);
      if (shifted.year < 1 || shifted.year > detail::MAX_YEAR) return std::nullopt;
      has_previous_run = false;
    }
    const auto& tz = *d_->tz;
    const auto found =
        walk(pattern_date(reference_ms), reference_ms, direction, has_previous_run, false);
    // A fixed-time job never runs on the later pass, and a fixed UTC offset has no DST
    if ((d_->pattern->is_fixed_time && direction == 1) || tz.is_fixed()) return found;
    if (detail::fold_of(reference_ms, tz) !=
        (direction == 1 ? detail::Fold::Earlier : detail::Fold::Later)) {
      return found;
    }
    // The other pass starts when the clock goes back, and ends just before it
    const Millis ms = detail::floor_div(reference_ms, 1000) * 1000;
    const Millis edge = direction == 1
                            ? detail::find_offset_change(ms, ms + detail::MS_PER_DAY, tz)
                            : detail::find_offset_change(ms - detail::MS_PER_DAY, ms, tz) - 1000;
    // A match before the edge beats anything on the other pass
    if (found && (edge - found->get_time()) * direction > 0) return found;
    const auto other = walk(pattern_date(edge), edge - direction, direction, false, true);
    if (!found || !other) return found ? found : other;
    return (found->get_time() - other->get_time()) * direction > 0 ? other : found;
  }

  std::optional<CronDate> walk(const CronDate& start, Millis reference_ms, int direction,
                               bool has_previous_run, bool inclusive) const {
    const auto& pattern = *d_->pattern;
    const auto step = [&](CronDate& d, bool has_previous) {
      return direction == 1 ? d.increment(pattern, d_->search, has_previous)
                            : d.decrement(pattern, d_->search, has_previous);
    };
    CronDate candidate = start;
    bool ok = true;
    if (!inclusive || !candidate.match(pattern, d_->search)) {
      ok = step(candidate, has_previous_run);
    }
    while (ok) {
      if (const auto run_at = run_at_(candidate, reference_ms, direction)) {
        return CronDate(*run_at, d_->tz);
      }
      ok = step(candidate, false);
    }
    return std::nullopt;
  }

  /// When a matching wall clock time runs, if it is ahead of the reference. With day_offset, the
  /// job runs at the same wall clock time day_offset calendar days later, and the DST rules apply
  /// on that day.
  std::optional<Millis> run_at_(const CronDate& match, Millis reference_ms, int direction) const {
    const CronDate candidate = shift_days(match, d_->options.day_offset);
    const auto& tz = *d_->tz;
    const auto is_ahead = [&](Millis d) { return (d - reference_ms) * direction > 0; };
    if (tz.is_fixed()) {
      const Millis d = candidate.get_time();
      if (is_ahead(d)) return d;
      return std::nullopt;
    }
    detail::DateTime local;
    local.year = candidate.year;
    local.month = candidate.month + 1;
    local.day = candidate.day;
    local.hour = candidate.hour;
    local.minute = candidate.minute;
    local.second = candidate.second;
    const auto r = detail::resolve_local(local, tz);
    const bool fixed_time = d_->pattern->is_fixed_time;
    if (r.kind == detail::LocalResolution::Single) {
      if (is_ahead(r.a)) return r.a;
      return std::nullopt;
    }
    if (r.kind == detail::LocalResolution::Ambiguous) {
      if (fixed_time) {
        if (is_ahead(r.a)) return r.a;
        return std::nullopt;
      }
      const Millis first = direction == 1 ? r.a : r.b;
      const Millis second = direction == 1 ? r.b : r.a;
      if (is_ahead(first)) return first;
      if (is_ahead(second)) return second;
      return std::nullopt;
    }
    // In a DST gap: fixed-time jobs run when the gap ends, on the same day
    if (!fixed_time) return std::nullopt;
    const Millis gap_end = detail::find_offset_change(r.a, r.b, tz);
    const detail::DateTime gl = detail::to_tz(gap_end, tz);
    const bool same_day = gl.year == local.year && gl.month == local.month && gl.day == local.day;
    if (same_day && is_ahead(gap_end)) return gap_end;
    return std::nullopt;
  }

  /// The last n runs before `end_ms` with start_at and an interval, most recent first. Which
  /// times those are depends on the runs before them, so walk forward from start_at, as the
  /// scheduler does, rather than back from `end_ms` (as croner JS #550). The walk starts from the
  /// last run at or before end_ms - n * interval, and further back if that gives fewer than n runs.
  std::vector<TimePoint> previous_interval_runs(std::size_t n, Millis end_ms,
                                                Millis start_at) const {
    std::vector<TimePoint> out;
    if (n == 0) return out;
    if (d_->stop_at && end_ms > *d_->stop_at) end_ms = *d_->stop_at;
    const auto first_date = find_occurrence(start_at - 1000, 1, false);
    if (!first_date || first_date->get_time() >= end_ms) return out;
    const Millis first = first_date->get_time();
    // Runs are at least one interval apart, so n runs take at least this long
    Millis span = d_->search.interval * 1000;
    span = n > static_cast<std::size_t>((end_ms - first) / span) ? end_ms - first
                                                                 : span * static_cast<Millis>(n);
    while (true) {
      std::optional<Millis> run;
      if (end_ms - first > span) run = calculate_previous_run(start_at, end_ms - span);
      if (!run) run = first;
      std::deque<Millis> runs;
      while (run && *run < end_ms) {
        runs.push_back(*run);
        if (runs.size() > n) runs.pop_front();
        const auto next = find_occurrence(*run, 1, true);
        run = next ? std::optional<Millis>(next->get_time()) : std::nullopt;
      }
      if (runs.size() == n || runs.front() == first || span >= end_ms - first) {
        for (auto it = runs.rbegin(); it != runs.rend(); ++it) out.push_back(*to_time_point(*it));
        return out;
      }
      span = span > (end_ms - first) / 2 ? end_ms - first : span * 2;
    }
  }

  /// With start_at and an interval and no previous run: the last run there would have been
  /// between start_at and now. nullopt if the first run, the first match from start_at on, is
  /// still ahead.
  std::optional<Millis> calculate_previous_run(Millis start_at, Millis now) const {
    if (start_at > now) return std::nullopt;

    // The runs since start_at are the same on every call, so continue from the last one found
    // instead of walking all of them again. Start over if it is after now, as when the clock
    // went back or a search is from an earlier time.
    std::optional<Millis> previous;
    {
      std::lock_guard<std::mutex> lock(d_->last_interval_run_mtx);
      if (d_->last_interval_run && *d_->last_interval_run <= now) previous = d_->last_interval_run;
    }
    if (!previous) {
      // start_at is not a run unless the pattern matches it, so start from the first match
      const auto first = find_occurrence(start_at - 1000, 1, false);
      if (!first || first->get_time() > now) return std::nullopt;
      previous = first->get_time();
    }

    const Millis interval_ms = d_->search.interval * 1000;
    while (*previous + interval_ms <= now) {
      const auto next = find_occurrence(*previous, 1, true);
      // A run after now has not happened yet, it is the next run
      if (!next || next->get_time() > now) break;
      previous = next->get_time();
    }
    {
      std::lock_guard<std::mutex> lock(d_->last_interval_run_mtx);
      d_->last_interval_run = previous;
    }
    return previous;
  }
};

/// Upcoming runs of a schedule. Usable with range-for:
///
///     for (auto run : cron.runs()) { ... }
///
/// Holds a copy of the schedule, so it may outlive the Cron it came from.
class RunRange {
 public:
  RunRange(Cron cron, const std::optional<DateRef>& after)
      : cron_(std::move(cron)),
        cursor_(cron_.ref_ms(after)),
        now_(Cron::now_ms()),
        cursor_is_start_(cursor_.has_value()) {}

  /// The next run, nullopt when there are no more
  std::optional<TimePoint> next() {
    if (done_) return std::nullopt;
    const auto next_date = cron_.next_target(cursor_, now_, std::nullopt, false, cursor_is_start_);
    if (!next_date) {
      done_ = true;
      return std::nullopt;
    }
    cursor_ = next_date;
    cursor_is_start_ = false;
    return Cron::to_time_point(next_date);
  }

  /// The next run without advancing
  [[nodiscard]] std::optional<TimePoint> peek() const {
    if (done_) return std::nullopt;
    return Cron::to_time_point(
        cron_.next_target(cursor_, now_, std::nullopt, false, cursor_is_start_));
  }

  class iterator {
   public:
    using iterator_category = std::input_iterator_tag;
    using value_type = TimePoint;
    using difference_type = std::ptrdiff_t;
    using pointer = const TimePoint*;
    using reference = const TimePoint&;

    iterator() = default;
    explicit iterator(RunRange* range) : range_(range) { advance(); }
    reference operator*() const { return *value_; }
    pointer operator->() const { return &*value_; }
    iterator& operator++() {
      advance();
      return *this;
    }
    void operator++(int) { advance(); }
    friend bool operator==(const iterator& a, const iterator& b) {
      return a.value_.has_value() == b.value_.has_value() && (!a.value_ || a.range_ == b.range_);
    }
    friend bool operator!=(const iterator& a, const iterator& b) { return !(a == b); }

   private:
    void advance() { value_ = range_ ? range_->next() : std::nullopt; }
    RunRange* range_ = nullptr;
    std::optional<TimePoint> value_;
  };

  iterator begin() { return iterator(this); }
  iterator end() { return iterator(); }

 private:
  Cron cron_;
  std::optional<detail::Millis> cursor_;
  detail::Millis now_;
  bool cursor_is_start_;
  bool done_ = false;
};

inline RunRange Cron::runs(const std::optional<DateRef>& after) const {
  return RunRange(*this, after);
}

}  // namespace croner

#endif  // CRONER_CRON_HPP
