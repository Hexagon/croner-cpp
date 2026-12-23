// Croner for C++ - MIT License - Hexagon <github.com/Hexagon>
//
// croner::Job runs a function on a Cron schedule, on background threads.

#ifndef CRONER_JOB_HPP
#define CRONER_JOB_HPP

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "cron.hpp"
#include "error.hpp"

namespace croner {

class Job;

/// Options for a job. All are optional.
struct JobOptions {
  /// Number of scheduled runs before the job stops. Unlimited if not set.
  std::optional<std::int64_t> max_runs;
  /// Create the job paused
  bool paused = false;
  /// Skip a run while the previous one is still running
  bool protect = false;
  /// Called when a run is skipped by protect. Setting it implies protect.
  std::function<void(Job&)> on_protect;
  /// Called with exceptions thrown by the job function. Without it, an exception thrown on a
  /// worker thread calls std::terminate, like in any std::thread. Use an empty handler to
  /// ignore exceptions.
  std::function<void(std::exception_ptr, Job&)> on_error;
  /// Let a single-run schedule dated in the past run immediately
  bool allow_past = false;
  /// Where runs execute. Called with each run as a task, on the job's timer thread; it must
  /// run the task (on any thread, now or later) or destroy it. A destroyed task counts as a
  /// finished run. Use it to run jobs on a thread pool, an asio strand or an event loop.
  /// Default: a new thread per run. An exception thrown by the executor goes to on_error
  /// (without it, std::terminate is called).
  std::function<void(std::function<void()>)> executor;
};

/// Runs a function on a schedule.
///
/// A job has one timer thread. Each run starts a new thread, or goes to `executor`, so a slow
/// job function does not delay the schedule; runs may overlap unless `protect` is set. For
/// scheduling without threads, see croner::Ticker. The job function is called as `f()` or
/// `f(Job&)`; the Job& refers to this job, and can be used to stop or pause it.
///
/// A Job is a move-only handle. Destroying it (or assigning to it) stops the job and waits for
/// running job functions to finish, except one that destroys the job from inside itself. With
/// an executor, it also waits for runs the executor has not started yet.
///
///     croner::Job job(croner::Cron("*/5 * * * * *"), [] { std::puts("tick"); });
class Job {
 public:
  using Function = std::function<void(Job&)>;

  /// Starts scheduling right away, unless options.paused is set.
  /// @throws CronError if the options are invalid
  template <class F>
  Job(Cron cron, F&& fn, JobOptions options = {})
      : s_(std::make_shared<State>(std::move(cron), std::move(options),
                                   make_function(std::forward<F>(fn)))) {
    if (s_->options.on_protect) s_->options.protect = true;
    s_->runs_left = s_->options.max_runs;
    s_->paused = s_->options.paused;
    start(s_);
  }

  Job(Job&& other) noexcept : s_(std::move(other.s_)), owning_(other.owning_) {}

  Job& operator=(Job&& other) noexcept {
    if (this != &other) {
      release();
      s_ = std::move(other.s_);
      owning_ = other.owning_;
    }
    return *this;
  }

  Job(const Job&) = delete;
  Job& operator=(const Job&) = delete;

  ~Job() { release(); }

  /// Pause the job. Runs that are due while paused are skipped.
  void pause() {
    std::lock_guard<std::mutex> lock(s_->mtx);
    s_->paused = true;
  }

  void resume() {
    std::lock_guard<std::mutex> lock(s_->mtx);
    s_->paused = false;
  }

  /// Stop the job permanently. A running job function finishes.
  void stop() {
    {
      std::lock_guard<std::mutex> lock(s_->mtx);
      s_->kill = true;
    }
    s_->cv.notify_all();
  }

  /// Block until the job has no more runs (or is stopped) and running job functions have
  /// finished. When called from a job function, that function is not waited for.
  void join() { join_threads(*s_); }

  /// Run the job function now, on the calling thread. Exceptions propagate unless on_error is
  /// set. Doesn't count towards max_runs.
  void trigger() {
    const detail::Millis now = Cron::now_ms();
    bool reschedule = false;
    {
      std::lock_guard<std::mutex> lock(s_->mtx);
      begin_run(*s_, now);
      // The interval counts from this run too, so move a waiting run that would come too early
      reschedule = s_->cron.options().interval.count() > 0 && s_->scheduler.joinable();
      if (reschedule) s_->reschedule = true;
    }
    if (reschedule) s_->cv.notify_all();
    run_job(Run(s_, now));
  }

  /// Scheduled, not paused or stopped, and has a next run
  [[nodiscard]] bool is_running() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return !s_->paused && next_target(*s_, s_->current_run, Cron::now_ms()).has_value();
  }

  [[nodiscard]] bool is_paused() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return s_->paused;
  }

  [[nodiscard]] bool is_stopped() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return s_->kill;
  }

  /// A job function is running
  [[nodiscard]] bool is_busy() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return s_->running > 0;
  }

  /// Remaining scheduled runs, nullopt if unlimited
  [[nodiscard]] std::optional<std::int64_t> runs_left() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return s_->runs_left;
  }

  /// When the job will run next, nullopt if it won't
  [[nodiscard]] std::optional<TimePoint> next_run() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return Cron::to_time_point(next_target(*s_, std::nullopt, Cron::now_ms()));
  }

  /// Start of the current (or last started) run
  [[nodiscard]] std::optional<TimePoint> current_run() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return Cron::to_time_point(s_->current_run);
  }

  /// Start of the last finished run
  [[nodiscard]] std::optional<TimePoint> previous_run() const {
    std::lock_guard<std::mutex> lock(s_->mtx);
    return Cron::to_time_point(s_->previous_run);
  }

  [[nodiscard]] const Cron& cron() const noexcept { return s_->cron; }
  [[nodiscard]] const JobOptions& options() const noexcept { return s_->options; }

 private:
  using Millis = detail::Millis;

  // Shared by the handle and the threads, so the handle can move and a job function can
  // outlive it
  struct State {
    State(Cron c, JobOptions o, Function f)
        : cron(std::move(c)), options(std::move(o)), fn(std::move(f)) {}

    const Cron cron;
    JobOptions options;
    const Function fn;

    std::mutex mtx;  // guards everything below, except the workers
    std::condition_variable cv;
    bool kill = false;
    bool paused = false;
    bool reschedule = false;  // a run by trigger() moved the next run
    std::optional<Millis> previous_run;
    std::optional<Millis> current_run;
    std::optional<std::int64_t> runs_left;
    std::thread scheduler;
    std::size_t running = 0;  // runs started and not finished, including queued ones
    std::condition_variable idle;
  };

  /// A run that has been started. Destroying it finishes the run, whether the job function was
  /// called or the executor dropped it.
  class Run {
   public:
    Run(std::shared_ptr<State> s, Millis initiation) : s_(std::move(s)), initiation_(initiation) {}
    Run(Run&& other) noexcept
        : s_(std::move(other.s_)), initiation_(other.initiation_), called_(other.called_) {}
    Run& operator=(Run&&) = delete;
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;
    ~Run() {
      if (!s_) return;
      {
        std::lock_guard<std::mutex> lock(s_->mtx);
        if (called_) s_->previous_run = initiation_;
        --s_->running;
      }
      s_->idle.notify_all();
    }
    const std::shared_ptr<State>& state() const noexcept { return s_; }
    void set_called() noexcept { called_ = true; }

   private:
    std::shared_ptr<State> s_;
    Millis initiation_;
    bool called_ = false;
  };

  /// The jobs whose functions the current thread is running, innermost last
  static std::vector<const State*>& active_jobs() {
    static thread_local std::vector<const State*> active;
    return active;
  }

  /// Longest sleep between checks, so that clock changes are noticed
  static constexpr Millis MAX_DELAY_MS = 30000;

  std::shared_ptr<State> s_;
  bool owning_ = true;

  // A non-owning handle, passed to job functions and handlers
  Job(std::shared_ptr<State> s, bool owning) : s_(std::move(s)), owning_(owning) {}

  template <class F>
  static Function make_function(F&& fn) {
    using Fn = std::decay_t<F>;
    if constexpr (std::is_invocable_v<Fn&, Job&>) {
      return Function(std::forward<F>(fn));
    } else {
      static_assert(std::is_invocable_v<Fn&>, "a job function is called as f() or f(Job&)");
      return [f = Fn(std::forward<F>(fn))](Job&) mutable { f(); };
    }
  }

  void release() {
    if (s_ && owning_) {
      stop();
      join();
    }
    s_.reset();
  }

  static std::optional<Millis> next_target(const State& s, const std::optional<Millis>& reference,
                                           Millis now) {
    if (s.kill || (s.runs_left && *s.runs_left <= 0)) return std::nullopt;
    return s.cron.next_target(reference, now, s.current_run, s.options.allow_past);
  }

  /// When to check next: (deadline, wait ms). The timer wakes up after the wait, which is at
  /// most MAX_DELAY_MS, and runs the job if the deadline has passed. `pending` is the deadline
  /// of a timer that woke up without running the job.
  static std::optional<std::pair<Millis, Millis>> compute_schedule(
      const State& s, Millis current_time, const std::optional<Millis>& pending = std::nullopt) {
    // The run counted from the previous run. If the clock has stepped backward (current run >
    // now), search from now instead, so that target and wait agree.
    std::optional<Millis> previous = s.current_run;
    if (previous && *previous > current_time) previous.reset();
    std::optional<Millis> target = next_target(s, previous, current_time);

    // After a skipped run, keep its replacement across capped waits. Counting the interval
    // again from each wakeup would keep pushing the replacement into the future.
    if (target && *target <= current_time && pending && *pending > current_time) target = pending;

    // Without start_at, wait for the target while it is ahead: with an interval, the next run
    // counted from now moves forward on each early wakeup, so a wait capped at MAX_DELAY_MS would
    // never reach a target further away. With start_at, the next run is on the start_at grid,
    // which a late run does not move. A target that has passed, as when paused or blocked, waits
    // for the next run from now.
    const std::optional<Millis> next =
        target && !s.cron.options().start_at && *target > current_time
            ? target
            : next_target(s, std::nullopt, current_time);
    if (!target || !next) return std::nullopt;

    Millis wait = *next - current_time;
    if (wait > MAX_DELAY_MS) wait = MAX_DELAY_MS;
    if (wait < 0) wait = s.paused ? 1000 : 0;
    // A capped wakeup must respect both the next match and the minimum interval since the last
    // run, which can end later if a start_at job ran late. Comparing with a target that has
    // passed would run the job off-pattern.
    return std::make_pair((std::max)(*target, *next), wait);
  }

  static void start(const std::shared_ptr<State>& s) {
    std::lock_guard<std::mutex> lock(s->mtx);
    const auto plan = compute_schedule(*s, Cron::now_ms());
    if (!plan) return;
    s->scheduler = std::thread(run_scheduler, s, plan->first, plan->second);
  }

  static void run_scheduler(std::shared_ptr<State> s, Millis target, Millis wait_ms) {
    std::unique_lock<std::mutex> lock(s->mtx);
    for (;;) {
      const auto deadline = Clock::now() + std::chrono::milliseconds(wait_ms);
      s->cv.wait_until(lock, deadline, [&] { return s->kill || s->reschedule; });
      if (s->kill) break;
      if (s->reschedule) {
        s->reschedule = false;
        const auto plan = compute_schedule(*s, Cron::now_ms());
        if (!plan) break;
        target = plan->first;
        wait_ms = plan->second;
        continue;
      }

      const Millis now = Cron::now_ms();
      const bool should_run = !s->paused && now >= target;
      // Runs can overlap without protect, or with trigger(): the job is busy until all have ended
      const bool is_blocked = s->running > 0 && s->options.protect;
      if (should_run && !is_blocked) {
        if (s->runs_left) --*s->runs_left;
        begin_run(*s, now);
        lock.unlock();
        dispatch(s, now);
        lock.lock();
        if (s->kill) break;
      } else if (should_run && is_blocked && s->options.on_protect) {
        const auto handler = s->options.on_protect;
        lock.unlock();
        try {
          Job self(s, false);
          handler(self);
        } catch (...) {
        }
        lock.lock();
        if (s->kill) break;
      }

      const auto plan = compute_schedule(*s, should_run ? Cron::now_ms() : now, target);
      if (!plan) break;
      target = plan->first;
      wait_ms = plan->second;
    }
  }

  static void begin_run(State& s, Millis now) {
    s.current_run = now;
    ++s.running;
  }

  /// Hand a started run to the executor, or to a new thread
  static void dispatch(const std::shared_ptr<State>& s, Millis now) {
    // std::function needs a copyable task, so the run is shared by the copies
    auto run = std::make_shared<Run>(s, now);
    try {
      if (s->options.executor) {
        s->options.executor([run]() mutable {
          if (run) run_job(std::move(*run));
          run.reset();
        });
      } else {
        // Detached: join() waits for the run, not for the thread
        std::thread([run]() mutable {
          run_job(std::move(*run));
          run.reset();
        }).detach();
      }
    } catch (...) {
      run.reset();
      if (!s->options.on_error) throw;
      try {
        Job self(s, false);
        s->options.on_error(std::current_exception(), self);
      } catch (...) {
      }
    }
  }

  static void run_job(Run run) {
    const std::shared_ptr<State>& s = run.state();
    if (!s) return;
    run.set_called();
    active_jobs().push_back(s.get());
    struct Pop {
      ~Pop() { active_jobs().pop_back(); }
    } pop;

    // Each run gets its own copy of the function, so runs that overlap don't share its state
    Function fn = s->fn;
    Job self(s, false);
    if (s->options.on_error) {
      try {
        fn(self);
      } catch (...) {
        try {
          s->options.on_error(std::current_exception(), self);
        } catch (...) {
          // Exceptions from the error handler are ignored
        }
      }
    } else {
      fn(self);
    }
  }

  static void join_threads(State& s) {
    std::thread scheduler;
    {
      std::lock_guard<std::mutex> lock(s.mtx);
      scheduler = std::move(s.scheduler);
    }
    if (scheduler.joinable()) {
      if (scheduler.get_id() == std::this_thread::get_id()) {
        scheduler.detach();  // called from a handler on the timer thread
      } else {
        scheduler.join();
      }
    }
    // Wait for the runs, except those this thread is in
    const auto& active = active_jobs();
    const auto own = static_cast<std::size_t>(std::count(active.begin(), active.end(), &s));
    std::unique_lock<std::mutex> lock(s.mtx);
    s.idle.wait(lock, [&] { return s.running <= own; });
  }
};

}  // namespace croner

#endif  // CRONER_JOB_HPP
