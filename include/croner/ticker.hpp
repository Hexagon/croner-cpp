// Croner for C++ - MIT License - Hexagon <github.com/Hexagon>
//
// croner::Ticker keeps track of the runs of a Cron schedule without threads: call tick() from
// your own loop, timer or event loop.

#ifndef CRONER_TICKER_HPP
#define CRONER_TICKER_HPP

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

#include "cron.hpp"

namespace croner {

/// Options for a Ticker. All are optional.
struct TickerOptions {
  /// Number of runs before the ticker stops. Unlimited if not set.
  std::optional<std::int64_t> max_runs;
  /// Create the ticker paused
  bool paused = false;
  /// Let a single-run schedule dated in the past run at the first tick
  bool allow_past = false;
};

/// Keeps track of when a schedule is due, without threads or callbacks.
///
/// Call tick() from your own loop, timer or event loop; it returns true once for each run that
/// is due. next_run() says when to call it next. Several runs missed between two ticks count as
/// one. The current time is a parameter, so a Ticker is easy to drive from a test.
///
/// A copyable value type. Like the standard containers, it is not synchronized: use one from
/// one thread at a time.
///
///     croner::Ticker ticker(croner::Cron("*/5 * * * * *"));
///     for (;;) {
///       if (ticker.tick()) do_work();
///       if (auto next = ticker.next_run()) std::this_thread::sleep_until(*next); else break;
///     }
class Ticker {
 public:
  /// Starts counting from `now`
  explicit Ticker(Cron cron, TickerOptions options = {}, TimePoint now = current_time())
      : cron_(std::move(cron)),
        runs_left_(options.max_runs),
        paused_(options.paused),
        allow_past_(options.allow_past) {
    next_ = find_next(to_ms(now));
  }

  /// True if a run is due at `now`. The run is then counted, and next_run() moves on. While
  /// paused, due runs are skipped and false is returned.
  bool tick(TimePoint now = current_time()) {
    const Millis now_ms = to_ms(now);
    if (!next_) return false;
    if (now_ms < *next_) {
      // The clock went back past the last run: search again from now
      if (previous_ && *previous_ > now_ms) next_ = find_next(now_ms);
      return false;
    }
    if (paused_) {
      // The run is skipped. The next one is counted from now: the run counted from the previous
      // run has passed, and would be due at the next tick, off-pattern.
      next_ = find_next(now_ms, true);
      return false;
    }
    if (runs_left_) --*runs_left_;
    previous_ = now_ms;
    next_ = find_next(now_ms);
    return true;
  }

  /// When the next run is due, nullopt if there are no more runs
  [[nodiscard]] std::optional<TimePoint> next_run() const noexcept {
    return Cron::to_time_point(next_);
  }

  /// The time of the last tick that returned true
  [[nodiscard]] std::optional<TimePoint> previous_run() const noexcept {
    return Cron::to_time_point(previous_);
  }

  /// Remaining runs, nullopt if unlimited
  [[nodiscard]] std::optional<std::int64_t> runs_left() const noexcept { return runs_left_; }

  /// Skip due runs until resume()
  void pause() noexcept { paused_ = true; }
  void resume() noexcept { paused_ = false; }
  [[nodiscard]] bool is_paused() const noexcept { return paused_; }

  /// No more runs
  void stop() noexcept {
    stopped_ = true;
    next_.reset();
  }
  [[nodiscard]] bool is_stopped() const noexcept { return stopped_; }

  [[nodiscard]] const Cron& cron() const noexcept { return cron_; }

 private:
  using Millis = detail::Millis;

  static TimePoint current_time() {
    return std::chrono::time_point_cast<std::chrono::milliseconds>(Clock::now());
  }

  static Millis to_ms(TimePoint tp) noexcept { return tp.time_since_epoch().count(); }

  std::optional<Millis> find_next(Millis now, bool from_now = false) const {
    if (stopped_ || (runs_left_ && *runs_left_ <= 0)) return std::nullopt;
    std::optional<Millis> reference = from_now ? std::nullopt : previous_;
    if (reference && *reference > now) reference.reset();
    return cron_.next_target(reference, now, previous_, allow_past_);
  }

  Cron cron_;
  std::optional<Millis> next_;
  std::optional<Millis> previous_;
  std::optional<std::int64_t> runs_left_;
  bool paused_ = false;
  bool stopped_ = false;
  bool allow_past_ = false;
};

}  // namespace croner

#endif  // CRONER_TICKER_HPP
