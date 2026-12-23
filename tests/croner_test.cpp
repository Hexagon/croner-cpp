// Unit tests. Many expected values are shared with the test suites of the other Croner
// implementations.
#include <croner/croner.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "test_main.hpp"

using croner::Cron;
using croner::CronError;
using croner::CronOptions;
using croner::DateRef;
using croner::Job;
using croner::JobOptions;
using croner::Ticker;
using croner::TickerOptions;
using croner::TimePoint;
using namespace std::chrono_literals;

namespace {

std::vector<std::string> iso(const std::vector<croner::TimePoint>& runs) {
  std::vector<std::string> out;
  for (const auto& r : runs) out.push_back(croner::to_iso_string(r));
  return out;
}

std::string iso(const std::optional<croner::TimePoint>& run) {
  return run ? croner::to_iso_string(*run) : "null";
}

CronOptions tz(const std::string& zone) {
  CronOptions o;
  o.zone = croner::locate_zone(zone);
  return o;
}

using Strings = std::vector<std::string>;

TimePoint at(const char* iso) { return *Cron::once(iso).once_at(); }

}  // namespace

// --- Patterns -------------------------------------------------------------------------------

TEST("five part pattern, every 15 minutes") {
  Cron job("*/15 * * * *", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_runs(3, "2024-01-01T00:07:00Z")),
           (Strings{"2024-01-01T00:15:00.000Z", "2024-01-01T00:30:00.000Z",
                    "2024-01-01T00:45:00.000Z"}));
}

TEST("six part pattern with seconds") {
  Cron job("*/20 * * * * *", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_runs(3, "2024-01-01T00:00:00Z")),
           (Strings{"2024-01-01T00:00:20.000Z", "2024-01-01T00:00:40.000Z",
                    "2024-01-01T00:01:00.000Z"}));
}

TEST("nicknames") {
  CHECK_EQ(Cron("@daily").pattern(), std::string("0 0 * * *"));
  CHECK_EQ(Cron("@HOURLY").pattern(), std::string("0 * * * *"));
  Cron job("@weekly", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_run("2024-01-01T00:00:00Z")), std::string("2024-01-07T00:00:00.000Z"));
  CHECK_THROWS(Cron("@reboot"));
}

TEST("last day of month") {
  Cron job("0 0 L * *", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_runs(3, "2024-01-15T00:00:00Z")),
           (Strings{"2024-01-31T00:00:00.000Z", "2024-02-29T00:00:00.000Z",
                    "2024-03-31T00:00:00.000Z"}));
}

TEST("last weekday of month") {
  Cron job("0 0 LW * *", tz("Etc/UTC"));
  // 2024-03-31 is a Sunday, 2024-08-31 a Saturday
  CHECK_EQ(iso(job.next_run("2024-03-01T00:00:00Z")), std::string("2024-03-29T00:00:00.000Z"));
  CHECK_EQ(iso(job.next_run("2024-08-01T00:00:00Z")), std::string("2024-08-30T00:00:00.000Z"));
}

TEST("nearest weekday") {
  Cron job("0 0 15W * *", tz("Etc/UTC"));
  // 2024-06-15 is a Saturday, 2024-09-15 a Sunday
  CHECK_EQ(iso(job.next_run("2024-06-01T00:00:00Z")), std::string("2024-06-14T00:00:00.000Z"));
  CHECK_EQ(iso(job.next_run("2024-09-01T00:00:00Z")), std::string("2024-09-16T00:00:00.000Z"));
  // 1W on a Saturday moves forward to Monday the 3rd
  Cron first("0 0 1W * *", tz("Etc/UTC"));
  CHECK_EQ(iso(first.next_run("2024-05-31T00:00:00Z")), std::string("2024-06-03T00:00:00.000Z"));
}

TEST("nth weekday and last weekday of month") {
  Cron second_friday("0 0 * * FRI#2", tz("Etc/UTC"));
  CHECK_EQ(iso(second_friday.next_runs(2, "2024-01-01T00:00:00Z")),
           (Strings{"2024-01-12T00:00:00.000Z", "2024-02-09T00:00:00.000Z"}));
  Cron last_friday("0 0 * * 5L", tz("Etc/UTC"));
  CHECK_EQ(iso(last_friday.next_runs(2, "2024-01-01T00:00:00Z")),
           (Strings{"2024-01-26T00:00:00.000Z", "2024-02-23T00:00:00.000Z"}));
}

TEST("day-of-month and day-of-week are ORed by default, ANDed with + or dom_and_dow") {
  Cron or_job("0 0 13 * FRI", tz("Etc/UTC"));
  CHECK_EQ(iso(or_job.next_runs(2, "2024-09-01T00:00:00Z")),
           (Strings{"2024-09-06T00:00:00.000Z", "2024-09-13T00:00:00.000Z"}));
  Cron and_job("0 0 13 * +FRI", tz("Etc/UTC"));
  CHECK_EQ(iso(and_job.next_run("2024-01-01T00:00:00Z")), std::string("2024-09-13T00:00:00.000Z"));
  CronOptions o = tz("Etc/UTC");
  o.dom_and_dow = true;
  Cron and_option("0 0 13 * FRI", o);
  CHECK_EQ(iso(and_option.next_run("2024-01-01T00:00:00Z")),
           std::string("2024-09-13T00:00:00.000Z"));
}

TEST("names, ranges and Sunday as 7") {
  Cron job("0 0 * JAN-MAR SAT-SUN", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_runs(3, "2024-03-29T00:00:00Z")),
           (Strings{"2024-03-30T00:00:00.000Z", "2024-03-31T00:00:00.000Z",
                    "2025-01-04T00:00:00.000Z"}));
}

TEST("previous run from a time with milliseconds") {
  Cron job("* * * * * *", tz("Etc/UTC"));
  CHECK_EQ(iso(job.previous_run("2044-04-10T13:34:01.556Z")),
           std::string("2044-04-10T13:34:01.000Z"));
}

TEST("interval is kept in real time across a DST gap") {
  // 2034-10-01 02:00-02:30 does not exist in Australia/Lord_Howe (15:30Z)
  CronOptions o = tz("Australia/Lord_Howe");
  o.interval = std::chrono::seconds(2429);
  // The reference counts as a previous run. 15:30Z would be only 19 minutes after 15:11Z.
  CHECK_EQ(iso(Cron("0 * * * * *", o).next_runs(3, "2034-09-30T14:30:00Z")),
           (Strings{"2034-09-30T15:11:00.000Z", "2034-09-30T15:52:00.000Z",
                    "2034-09-30T16:33:00.000Z"}));
}

TEST("previous runs keep the interval across a DST gap") {
  // 2052-10-06 02:00-02:30 does not exist in Australia/Lord_Howe (15:30Z)
  CronOptions o = tz("Australia/Lord_Howe");
  o.interval = std::chrono::seconds(6069);
  CHECK_EQ(iso(Cron("0 * * * * *", o).previous_runs(3, "2052-10-05T18:00:00Z")),
           (Strings{"2052-10-05T16:18:00.000Z", "2052-10-05T14:36:00.000Z",
                    "2052-10-05T12:54:00.000Z"}));
}

TEST("SUN-SUN is Sunday only") {
  Cron job("0 0 * * SUN-SUN", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_runs(2, "2024-01-01T00:00:00Z")),
           (Strings{"2024-01-07T00:00:00.000Z", "2024-01-14T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 * * sun-sun#2", tz("Etc/UTC")).next_run("2024-01-01T00:00:00Z")),
           std::string("2024-01-14T00:00:00.000Z"));
}

TEST("names and L must stand alone") {
  CHECK_THROWS(Cron("0 0 * jan1 *"));
  CHECK_THROWS(Cron("0 0 * * 1mon"));
  CHECK_THROWS(Cron("0 0 * * */mon"));
  CHECK_THROWS(Cron("0 0 * * monday"));
  CHECK_THROWS(Cron("0 0 * * L"));
  CHECK_THROWS(Cron("0 0 1L * *"));
  CHECK_THROWS(Cron("0 0 LW5 * *"));
  CHECK_THROWS(Cron("0 0 5LW * *"));
  CHECK_EQ(iso(Cron("0 0 L,1 * *", tz("Etc/UTC")).next_runs(2, "2024-01-15T00:00:00Z")),
           (Strings{"2024-01-31T00:00:00.000Z", "2024-02-01T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 * * friL", tz("Etc/UTC")).next_run("2024-01-01T00:00:00Z")),
           std::string("2024-01-26T00:00:00.000Z"));
}

TEST("question mark is a wildcard") {
  Cron job("0 0 12 ? * MON", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_run("2024-01-01T12:00:00Z")), std::string("2024-01-08T12:00:00.000Z"));
}

TEST("year field") {
  Cron job("0 0 0 1 1 * 2030-2031", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_runs(3, "2024-01-01T00:00:00Z")),
           (Strings{"2030-01-01T00:00:00.000Z", "2031-01-01T00:00:00.000Z"}));
  CHECK_EQ(iso(job.previous_runs(3, "2035-01-01T00:00:00Z")),
           (Strings{"2031-01-01T00:00:00.000Z", "2030-01-01T00:00:00.000Z"}));
}

TEST("alternative weekdays (Quartz)") {
  CronOptions o = tz("Etc/UTC");
  o.alternative_weekdays = true;
  Cron job("0 0 0 * * 2", o);  // 2 = Monday
  CHECK_EQ(iso(job.next_run("2024-01-01T00:00:00Z")), std::string("2024-01-08T00:00:00.000Z"));
}

TEST("days that don't exist in a month don't skip the start of the next month") {
  // Must not try February 31, roll over to March 3 and skip March 1
  CHECK_EQ(iso(Cron("0 0 1,31 * *", tz("Etc/UTC")).next_runs(3, "2025-02-02T00:00:00Z")),
           (Strings{"2025-03-01T00:00:00.000Z", "2025-03-31T00:00:00.000Z",
                    "2025-04-01T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 */10 * *", tz("Etc/UTC")).next_runs(2, "2025-02-22T00:00:00Z")),
           (Strings{"2025-03-01T00:00:00.000Z", "2025-03-11T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 30 * *", tz("Etc/UTC")).next_run("2024-01-31T00:00:00Z")),
           std::string("2024-03-30T00:00:00.000Z"));
}

TEST("@weekly with alternative weekdays is Sunday") {
  CronOptions o = tz("Etc/UTC");
  o.alternative_weekdays = true;
  Cron job("@weekly", o);
  CHECK_EQ(iso(job.next_run("2025-10-01T00:00:00Z")), std::string("2025-10-05T00:00:00.000Z"));
}

TEST("year steps start from year 0, so */2 is even years (OCPS 1.4 4.3.2)") {
  Cron job("0 0 0 1 1 * */2", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_runs(2, "2025-06-01T00:00:00Z")),
           (Strings{"2026-01-01T00:00:00.000Z", "2028-01-01T00:00:00.000Z"}));
  Cron range("0 0 0 1 1 * 1970-2199/2", tz("Etc/UTC"));
  CHECK(range.match("2026-01-01T00:00:00Z"));
  CHECK(!range.match("2025-01-01T00:00:00Z"));
}

TEST("impossible patterns have no runs") {
  Cron job("0 0 30 2 *", tz("Etc/UTC"));
  CHECK(!job.next_run("2024-01-01T00:00:00Z"));
  CHECK(job.previous_runs(1, "2024-01-01T00:00:00Z").empty());
}

TEST("invalid patterns throw") {
  CHECK_THROWS(Cron("* * * *"));
  CHECK_THROWS(Cron("* * * * * * * *"));
  CHECK_THROWS(Cron("60 * * * * *"));
  CHECK_THROWS(Cron("* 24 * * *"));
  CHECK_THROWS(Cron("* * 32 * *"));
  CHECK_THROWS(Cron("* * * 13 *"));
  CHECK_THROWS(Cron("* * * * 8"));
  CHECK_THROWS(Cron("5-1 * * * *"));
  CHECK_THROWS(Cron("*/0 * * * *"));
  CHECK_THROWS(Cron("0/10 * * * *"));  // numeric prefix needs sloppy_ranges
  CHECK_THROWS(Cron("* * * * MON#6"));
  CHECK_THROWS(Cron("* * 1#1 * *"));
  CHECK_THROWS(Cron("* * * * +"));
  CHECK_THROWS(Cron("a * * * *"));
  CHECK_THROWS(Cron("0 0 0 1 1 * 0"));
  CHECK_THROWS(Cron("* * * * FRI#"));
  CHECK_THROWS(Cron("* * * * 5#2#3"));
  CronOptions sloppy;
  sloppy.sloppy_ranges = true;
  Cron ok("0/10 * * * *", sloppy);
  CronOptions five;
  five.mode = croner::Mode::FivePart;
  CHECK_THROWS(Cron("* * * * * *", five));
}

TEST("errors tell what was invalid") {
  try {
    Cron("* * * * 9");
    CHECK(false);
  } catch (const CronError& e) {
    CHECK(e.kind() == CronError::Kind::Pattern);
    CHECK_EQ(std::string(e.what()),
             std::string("invalid cron pattern '* * * * 9': day of week 9 is out of range"));
  }
  try {
    (void)Cron("* * * * *", tz("Etc/UTC")).next_run("2025-13-01");
    CHECK(false);
  } catch (const CronError& e) {
    CHECK(e.kind() == CronError::Kind::Date);
  }
  try {
    (void)croner::locate_zone("Europe/Nowhere");
    CHECK(false);
  } catch (const CronError& e) {
    CHECK(e.kind() == CronError::Kind::TimeZone);
  }
  try {
    CronOptions o;
    o.interval = -1s;
    Cron("* * * * *", o);
    CHECK(false);
  } catch (const CronError& e) {
    CHECK(e.kind() == CronError::Kind::Option);
  }
}

TEST("searches without a year field reach past the year 3000") {
  Cron job("0 0 1 1 *", tz("Etc/UTC"));
  CHECK_EQ(iso(job.next_run("2999-06-01T00:00:00Z")), std::string("3000-01-01T00:00:00.000Z"));
  CHECK(!job.next_run("9999-06-01T00:00:00Z"));
}

TEST("mode 5-part forces seconds to 0") {
  CronOptions o = tz("Etc/UTC");
  o.mode = croner::Mode::FivePart;
  Cron job("* * * * *", o);
  CHECK_EQ(iso(job.next_run("2024-01-01T00:00:10Z")), std::string("2024-01-01T00:01:00.000Z"));
}

TEST("match") {
  Cron job("0 30 * * * *", tz("Etc/UTC"));
  CHECK(job.match("2024-01-01T10:30:00Z"));
  CHECK(job.match("2024-01-01T10:30:00.500Z"));
  CHECK(!job.match("2024-01-01T10:31:00Z"));
  Cron last("0 0 L * *", tz("Etc/UTC"));
  CHECK(last.match("2024-02-29T00:00:00Z"));
  CHECK(!last.match("2024-02-28T00:00:00Z"));
}

TEST("previous runs") {
  Cron job("0 0 12 * * *", tz("Etc/UTC"));
  CHECK_EQ(iso(job.previous_runs(3, "2024-01-10T12:00:00Z")),
           (Strings{"2024-01-09T12:00:00.000Z", "2024-01-08T12:00:00.000Z",
                    "2024-01-07T12:00:00.000Z"}));
}

// --- Options --------------------------------------------------------------------------------

TEST("start_at is inclusive, stop_at exclusive") {
  CronOptions o = tz("Etc/UTC");
  o.start_at = DateRef("2024-01-01T00:02:00Z");
  o.stop_at = DateRef("2024-01-01T00:05:00Z");
  Cron job("* * * * *", o);
  CHECK_EQ(iso(job.next_runs(10, "2024-01-01T00:00:00Z")),
           (Strings{"2024-01-01T00:02:00.000Z", "2024-01-01T00:03:00.000Z",
                    "2024-01-01T00:04:00.000Z"}));
}

TEST("start_at strings are read in the time zone of the job") {
  CronOptions o = tz("Europe/Stockholm");
  o.start_at = DateRef("2024-06-01T10:00:00");
  Cron job("0 * * * *", o);
  CHECK_EQ(iso(job.next_run("2024-01-01T00:00:00Z")), std::string("2024-06-01T08:00:00.000Z"));
}

TEST("interval") {
  CronOptions o = tz("Etc/UTC");
  o.interval = 90s;
  Cron job("* * * * * *", o);
  CHECK_EQ(iso(job.next_runs(3, "2024-01-01T00:00:00Z")),
           (Strings{"2024-01-01T00:01:30.000Z", "2024-01-01T00:03:00.000Z",
                    "2024-01-01T00:04:30.000Z"}));
}

TEST("previous_runs with interval and start_at count from start_at") {
  // The runs are at 01:00, 03:00, 05:00 and 07:00, not two hours back from the reference
  // (croner.js #550)
  CronOptions o = tz("Etc/UTC");
  o.interval = 7200s;
  o.start_at = DateRef("2026-01-01T01:00:00Z");
  Cron job("0 * * * *", o);
  const Strings expected{"2026-01-01T07:00:00.000Z", "2026-01-01T05:00:00.000Z",
                         "2026-01-01T03:00:00.000Z"};
  CHECK_EQ(iso(job.previous_runs(3, "2026-01-01T08:30:00Z")), expected);
  CHECK_EQ(iso(job.previous_runs(3, "2026-01-01T07:30:00Z")), expected);
  CHECK_EQ(iso(job.previous_run("2026-01-01T07:00:00.500Z")),
           std::string("2026-01-01T07:00:00.000Z"));
  CHECK_EQ(iso(job.previous_run("2026-01-01T07:00:00Z")), std::string("2026-01-01T05:00:00.000Z"));
  CHECK_EQ(iso(job.previous_runs(5, "2026-01-01T04:00:00Z")),
           (Strings{"2026-01-01T03:00:00.000Z", "2026-01-01T01:00:00.000Z"}));
  CHECK(job.previous_runs(3, "2026-01-01T01:00:00Z").empty());
  CHECK(job.previous_runs(0, "2026-01-01T08:30:00Z").empty());
  o.stop_at = DateRef("2026-01-01T05:00:00Z");
  CHECK_EQ(iso(Cron("0 * * * *", o).previous_runs(3, "2026-01-01T08:30:00Z")),
           (Strings{"2026-01-01T03:00:00.000Z", "2026-01-01T01:00:00.000Z"}));
}

TEST("previous_runs with interval are the runs enumerated from start_at") {
  // Across DST changes, and after next_run() has cached a later run
  const struct {
    const char* pattern;
    std::chrono::seconds interval;
    const char* zone;
  } cases[] = {{"*/5 * * * *", 420s, "Europe/Stockholm"},
               {"0 0 */2 * * *", 10801s, "America/New_York"},
               {"30 9-17 * * 1-5", 5400s, "Australia/Lord_Howe"},
               {"0 0 1,15 * *", 90000s, "Etc/UTC"}};
  for (const auto& c : cases) {
    CronOptions o = tz(c.zone);
    o.interval = c.interval;
    o.start_at = DateRef("2026-02-20T00:00:00Z");
    Strings all;
    for (const auto& run : iso(Cron(c.pattern, o).next_runs(100000, "2026-02-19T23:59:59Z"))) {
      if (run < "2026-04-20T00:00:00.000Z") all.insert(all.begin(), run);
    }
    Cron job(c.pattern, o);
    CHECK(job.next_run("2026-04-20T00:00:00Z").has_value());
    CHECK_EQ(iso(job.previous_runs(25, "2026-04-20T00:00:00Z")),
             Strings(all.begin(), all.begin() + std::min<std::ptrdiff_t>(
                                                    25, static_cast<std::ptrdiff_t>(all.size()))));
    CHECK_EQ(iso(Cron(c.pattern, o).previous_runs(all.size() + 5, "2026-04-20T00:00:00Z")), all);
  }
}

TEST("fixed UTC offset") {
  CronOptions o;
  o.zone = croner::fixed_offset_zone(330min);  // +05:30
  Cron job("0 0 9 * * *", o);
  CHECK_EQ(iso(job.next_run("2024-01-01T00:00:00Z")), std::string("2024-01-01T03:30:00.000Z"));
  CHECK_EQ(o.zone->name(), std::string("UTC+05:30"));
  CHECK_THROWS(croner::fixed_offset_zone(24h));
  CHECK_THROWS(croner::fixed_offset_zone(-24h));
}

TEST("day_offset shifts runs") {
  CronOptions o = tz("Etc/UTC");
  o.day_offset = -1;
  Cron job("0 0 12 1 * *", o);  // the day before the 1st
  CHECK_EQ(iso(job.next_run("2024-01-15T00:00:00Z")), std::string("2024-01-31T12:00:00.000Z"));
}

// --- Fixes from croner.js 11.1 and 11.2 -------------------------------------------------------

TEST("stepped ranges must end inside the field (OCPS 1.0 Out-of-Range Values)") {
  CHECK_THROWS(Cron("1-60/10 * * * *"));
  CHECK_THROWS(Cron("0 1-24/2 * * *"));
  CHECK_THROWS(Cron("0 0 * * 0-8/3"));
  CHECK_THROWS(Cron("50-99/55 * * * *"));
  CHECK_THROWS(Cron("0 0 25-40/20 * *"));
  CHECK_THROWS(Cron("0 0 * 1-13/5 *"));
  CHECK_THROWS(Cron("0 0 0 1 1 * 9999-10005/10"));
  // Sunday as 7 in standard mode is in the field
  CHECK_EQ(iso(Cron("0 0 * * 5-7/2", tz("Etc/UTC")).next_runs(2, "2025-01-01T00:00:00Z")),
           (Strings{"2025-01-03T00:00:00.000Z", "2025-01-05T00:00:00.000Z"}));
}

TEST("sloppy steps must start inside the field, 7/n is Sunday") {
  CronOptions o = tz("Etc/UTC");
  o.sloppy_ranges = true;
  for (const char* p : {"60/5 * * * * *", "0 24/2 * * *", "0 0 32/5 * *", "0 0 1 13/2 *",
                        "0 0 * * 8/2", "0 0 0 1 1 * 0/2", "0 0 0 1 1 * 10000/2"}) {
    CHECK_THROWS(Cron(p, o));
  }
  CHECK_EQ(iso(Cron("0 0 * * 7/2", o).next_runs(2, "2025-01-01T00:00:00Z")),
           (Strings{"2025-01-05T00:00:00.000Z", "2025-01-12T00:00:00.000Z"}));
  // A year step past the last year matches no year
  CHECK_THROWS(Cron("0 0 0 1 1 * */10000"));
  CHECK_EQ(iso(Cron("0 0 0 1 1 * */9999", tz("Etc/UTC")).next_run("2025-01-01T00:00:00Z")),
           std::string("9999-01-01T00:00:00.000Z"));
}

TEST("alternative weekday ranges ending on Sunday wrap around the week") {
  CronOptions o = tz("Etc/UTC");
  o.alternative_weekdays = true;
  CHECK_EQ(iso(Cron("0 0 * * SAT-SUN", o).next_runs(3, "2025-01-01T00:00:00Z")),
           (Strings{"2025-01-04T00:00:00.000Z", "2025-01-05T00:00:00.000Z",
                    "2025-01-11T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 * * FRI-MON", o).next_runs(4, "2025-01-01T00:00:00Z")),
           (Strings{"2025-01-03T00:00:00.000Z", "2025-01-04T00:00:00.000Z",
                    "2025-01-05T00:00:00.000Z", "2025-01-06T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 * * SAT-SUN/2", o).next_runs(2, "2025-01-01T00:00:00Z")),
           (Strings{"2025-01-04T00:00:00.000Z", "2025-01-11T00:00:00.000Z"}));
  // 7 is Saturday and 8 is out of range
  CHECK_EQ(iso(Cron("0 0 * * 7", o).next_run("2025-01-01T00:00:00Z")),
           std::string("2025-01-04T00:00:00.000Z"));
  CHECK_THROWS(Cron("0 0 * * 8", o));
  // Standard mode does not wrap
  CHECK_THROWS(Cron("0 0 * * 6-1", tz("Etc/UTC")));
}

TEST("a day field whose first list item is * is unrestricted (OCPS 1.0 6.1)") {
  CHECK_EQ(iso(Cron("0 12 *,1 * MON", tz("Etc/UTC")).next_runs(2, "2026-11-30T13:00:00Z")),
           (Strings{"2026-12-07T12:00:00.000Z", "2026-12-14T12:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 12 1 * *,MON", tz("Etc/UTC")).next_runs(2, "2026-11-30T13:00:00Z")),
           (Strings{"2026-12-01T12:00:00.000Z", "2027-01-01T12:00:00.000Z"}));
  // A * later in the list leaves the field restricted, and it matches every day
  CHECK_EQ(iso(Cron("0 12 1,* * MON", tz("Etc/UTC")).next_runs(2, "2026-11-30T13:00:00Z")),
           (Strings{"2026-12-01T12:00:00.000Z", "2026-12-02T12:00:00.000Z"}));
}

TEST("L and LW in a day of month list") {
  CHECK_EQ(iso(Cron("0 0 L,LW * *", tz("Etc/UTC")).next_runs(3, "2027-01-01T00:00:00Z")),
           (Strings{"2027-01-29T00:00:00.000Z", "2027-01-31T00:00:00.000Z",
                    "2027-02-26T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 1W,15W,LW * *", tz("Etc/UTC")).next_runs(3, "2026-11-30T00:00:00Z")),
           (Strings{"2026-12-01T00:00:00.000Z", "2026-12-15T00:00:00.000Z",
                    "2026-12-31T00:00:00.000Z"}));
}

TEST("previous runs find W and LW days after the other days of month") {
  CHECK_EQ(iso(Cron("0 0 5,15W * *", tz("Etc/UTC")).previous_runs(3, "2025-02-01T00:00:00Z")),
           (Strings{"2025-01-15T00:00:00.000Z", "2025-01-05T00:00:00.000Z",
                    "2024-12-16T00:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 5,LW * *", tz("Etc/UTC")).previous_runs(3, "2025-02-01T00:00:00Z")),
           (Strings{"2025-01-31T00:00:00.000Z", "2025-01-05T00:00:00.000Z",
                    "2024-12-31T00:00:00.000Z"}));
}

TEST("day_offset moves runs by calendar days, at the same wall clock time across DST") {
  CronOptions o = tz("Europe/Stockholm");
  o.day_offset = -1;
  // Before, runs moved 24 hours: 23:00 on 29 March and no run on 30 March
  CHECK_EQ(iso(Cron("0 0 * * *", o).next_runs(4, "2025-03-27T12:00:00Z")),
           (Strings{"2025-03-27T23:00:00.000Z", "2025-03-28T23:00:00.000Z",
                    "2025-03-29T23:00:00.000Z", "2025-03-30T22:00:00.000Z"}));
  CHECK_EQ(iso(Cron("0 0 * * *", o).previous_runs(2, "2025-03-31T12:00:00Z")),
           (Strings{"2025-03-30T22:00:00.000Z", "2025-03-29T23:00:00.000Z"}));
  // A single run moves the same way
  CronOptions s = tz("Europe/Stockholm");
  s.day_offset = 1;
  CHECK_EQ(iso(Cron::once("2025-03-29T12:00:00", s).once_at()),
           std::string("2025-03-29T11:00:00.000Z"));
  CHECK_EQ(iso(Cron::once("2025-03-29T12:00:00", s).next_run("2025-03-01T00:00:00Z")),
           std::string("2025-03-30T10:00:00.000Z"));
}

TEST("interval with start_at in the future runs at the first match") {
  CronOptions o = tz("Etc/UTC");
  o.interval = 3600s;
  o.start_at = DateRef("2099-12-12T10:30:00Z");
  const Cron job("0 0 12 * * *", o);
  CHECK_EQ(iso(job.next_run()), std::string("2099-12-12T12:00:00.000Z"));
  CHECK_EQ(iso(job.next_runs(2)),
           (Strings{"2099-12-12T12:00:00.000Z", "2099-12-13T12:00:00.000Z"}));
}

TEST("interval with start_at in the past does not skip the next run") {
  CronOptions o = tz("Etc/UTC");
  o.interval = 3600s;
  o.start_at = DateRef("2026-12-03T21:58:56Z");
  // The search without a reference counts the runs since start_at up to now
  Ticker t(Cron("0 0 0 * * *", o), {}, at("2026-12-03T23:58:00Z"));
  CHECK_EQ(iso(t.next_run()), std::string("2026-12-04T00:00:00.000Z"));
  // The runs since start_at are counted from the first match, not from start_at
  o.interval = 7200s;
  o.start_at = DateRef("2026-12-03T10:30:00Z");
  Ticker u(Cron("0 0 * * * *", o), {}, at("2026-12-03T10:45:00Z"));
  CHECK_EQ(iso(u.next_run()), std::string("2026-12-03T11:00:00.000Z"));
  Ticker v(Cron("0 0 * * * *", o), {}, at("2026-12-03T11:30:00Z"));
  CHECK_EQ(iso(v.next_run()), std::string("2026-12-03T13:00:00.000Z"));
}

TEST("next runs from a date after start_at stay on the start_at grid") {
  // croner #527, #534: the job runs at 01:00, 03:00, 05:00 and so on Stockholm time, so searching
  // from 02:00 gives 03:00, not 02:00 plus the interval
  CronOptions o = tz("Europe/Stockholm");
  o.interval = 7200s;
  o.start_at = DateRef("2026-06-01T01:00:00");
  const Cron job("0 * * * *", o);
  CHECK_EQ(iso(job.next_runs(3, DateRef("2026-06-01T00:00:00Z"))),
           (Strings{"2026-06-01T01:00:00.000Z", "2026-06-01T03:00:00.000Z",
                    "2026-06-01T05:00:00.000Z"}));
  CHECK_EQ(iso(job.next_run(DateRef("2026-06-01T00:00:00Z"))),
           std::string("2026-06-01T01:00:00.000Z"));
  CHECK_EQ(job.time_to_next(DateRef("2026-06-01T00:00:00Z"))->count(), 3600000);
  auto runs = job.runs(DateRef("2026-06-01T00:00:00Z"));
  CHECK_EQ(iso(runs.next()), std::string("2026-06-01T01:00:00.000Z"));
  CHECK_EQ(iso(runs.next()), std::string("2026-06-01T03:00:00.000Z"));
  // Searching from before start_at gives the same grid
  CHECK_EQ(iso(job.next_runs(3, DateRef("2026-05-31T20:00:00Z"))),
           (Strings{"2026-05-31T23:00:00.000Z", "2026-06-01T01:00:00.000Z",
                    "2026-06-01T03:00:00.000Z"}));
}

TEST("job next_run counts the interval from the last run") {
  // croner #542: without start_at, the next run is an interval after the last run, as the
  // scheduler runs it, not an interval after now
  CronOptions o;
  o.interval = 5s;
  JobOptions jo;
  jo.paused = true;
  Job job(Cron("* * * * * *", o), [] {}, jo);
  job.trigger();
  const auto last = job.current_run();
  const auto first = job.next_run();
  CHECK(first.has_value() && *first - *last > 4s && *first - *last <= 5s);
  std::this_thread::sleep_for(1200ms);
  CHECK_EQ(iso(job.next_run()), iso(first));
}

TEST("the interval counts from a manual trigger") {
  // croner #551: a run by trigger() moves a waiting run that would come less than the interval
  // after it, also when that run is less than the 30 second cap away
  CronOptions o;
  o.interval = 3s;
  std::mutex mtx;
  std::vector<croner::Clock::time_point> runs;
  const auto count = [&] {
    std::lock_guard<std::mutex> lock(mtx);
    return runs.size();
  };
  Job job(Cron("* * * * * *", o), [&] {
    std::lock_guard<std::mutex> lock(mtx);
    runs.push_back(croner::Clock::now());
  });
  for (int i = 0; i < 300 && count() < 1; ++i) std::this_thread::sleep_for(10ms);
  // Just after the second, so the run counted from the first run would be about 1.9 s away,
  // and the one counted from the manual run about 2.9 s (the interval counts in whole seconds)
  std::this_thread::sleep_for(1100ms);
  job.trigger();
  const auto next = job.next_run();
  for (int i = 0; i < 600 && count() < 3; ++i) std::this_thread::sleep_for(10ms);
  job.stop();
  job.join();
  std::lock_guard<std::mutex> lock(mtx);
  CHECK_EQ(runs.size(), std::size_t{3});
  if (runs.size() == 3) {
    CHECK(runs[2] - runs[1] >= 2500ms);
    CHECK(next.has_value() && *next - runs[1] > 2s && *next - runs[1] <= 3s);
  }
}

TEST("a single run before start_at is not a previous run") {
  CronOptions o = tz("Etc/UTC");
  o.start_at = DateRef("2025-01-02T00:00:00Z");
  const Cron before = Cron::once("2025-01-01T12:00:00Z", o);
  CHECK_EQ(iso(before.next_run("2024-12-01T00:00:00Z")), std::string("null"));
  CHECK(before.previous_runs(3, "2025-01-05T00:00:00Z").empty());
  CHECK_EQ(iso(Cron::once("2025-01-03T12:00:00Z", o).previous_runs(3, "2025-01-05T00:00:00Z")),
           (Strings{"2025-01-03T12:00:00.000Z"}));
}

TEST("a single run in the same second as start_at is returned only once") {
  CronOptions o = tz("Etc/UTC");
  o.start_at = DateRef("2026-06-10T12:00:00.300Z");
  for (const char* date : {"2026-06-10T12:00:00.300Z", "2026-06-10T12:00:00.700Z"}) {
    const Cron once = Cron::once(date, o);
    const TimePoint run = at(date);
    const TimePoint before = run - 1ms;
    const TimePoint after = run + 1ms;
    CHECK_EQ(once.time_to_next(before)->count(), std::int64_t(1));
    CHECK(!once.next_run(run));
    CHECK(!once.time_to_next(after));
    CHECK_EQ(iso(once.next_runs(3, before)), (Strings{date}));
    CHECK_EQ(iso(once.previous_runs(3, after)), (Strings{date}));
    auto range = once.runs(before);
    auto it = range.begin();
    CHECK(it != range.end());
    CHECK_EQ(croner::to_iso_string(*it), std::string(date));
    ++it;
    CHECK(it == range.end());
  }
}

TEST("a single run in the same second as stop_at runs only before stop_at") {
  const char* reference = "2026-06-10T00:00:00Z";
  const char* after = "2026-06-11T00:00:00Z";
  CronOptions utc = tz("Etc/UTC");
  CronOptions plus1;
  plus1.zone = croner::fixed_offset_zone(std::chrono::minutes(60));
  for (CronOptions o : {utc, plus1}) {
    for (const DateRef& stop :
         {DateRef("2026-06-10T12:00:00.300Z"), DateRef(at("2026-06-10T12:00:00.300Z"))}) {
      o.stop_at = stop;
      const Cron before = Cron::once("2026-06-10T12:00:00.299Z", o);
      CHECK_EQ(iso(before.next_run(reference)), std::string("2026-06-10T12:00:00.299Z"));
      CHECK_EQ(before.previous_runs(1, after).size(), std::size_t(1));
      for (const char* date : {"2026-06-10T12:00:00.300Z", "2026-06-10T12:00:00.700Z"}) {
        const Cron stopped = Cron::once(date, o);
        CHECK(!stopped.next_run(reference));
        CHECK(stopped.previous_runs(1, after).empty());
        CHECK(stopped.next_runs(3, reference).empty());
      }
    }
  }
}

TEST("invalid time zone throws") {
  CHECK_THROWS(croner::locate_zone("Europe/Nowhere"));
  CHECK_THROWS(croner::locate_zone("../../etc/passwd"));
}

TEST("custom time zone implementation") {
  struct Plus2 : croner::TimeZone {
    std::int32_t utc_offset(std::int64_t) const override { return 7200; }
    std::string name() const override { return "plus2"; }
  };
  CronOptions o;
  o.zone = std::make_shared<Plus2>();
  Cron job("0 0 12 * * *", o);
  CHECK_EQ(iso(job.next_run("2024-01-01T00:00:00Z")), std::string("2024-01-01T10:00:00.000Z"));
}

TEST("copies share the schedule") {
  const Cron a("0 0 12 * * *", tz("Etc/UTC"));
  const Cron b = a;
  CHECK(&a.pattern() == &b.pattern());
  CHECK_EQ(iso(b.next_run("2024-01-01T00:00:00Z")), std::string("2024-01-01T12:00:00.000Z"));
  std::vector<Cron> crons(3, a);
  CHECK_EQ(crons.size(), std::size_t(3));
}

// --- Single runs ---------------------------------------------------------------------------

TEST("single run from an ISO string") {
  const Cron once = Cron::once("2099-01-01T00:00:00Z");
  CHECK(once.pattern().empty());
  CHECK_EQ(iso(once.once_at()), std::string("2099-01-01T00:00:00.000Z"));
  CHECK_EQ(iso(once.next_run()), std::string("2099-01-01T00:00:00.000Z"));
  CHECK(once.match("2099-01-01T00:00:00Z"));
  CHECK(!once.next_run("2099-01-01T00:00:00Z"));
  CHECK(!Cron("* * * * *").once_at());
  // A date is not a pattern
  CHECK_THROWS(Cron("2099-01-01T00:00:00Z"));
}

TEST("single run in the past has no next run") {
  CHECK(!Cron::once("2000-01-01T00:00:00Z").next_run());
}

TEST("single run from a time point") {
  const auto at = croner::Clock::now() + std::chrono::hours(1);
  CHECK(Cron::once(at).next_run().has_value());
}

TEST("fixed_time_rule") {
  // 2024-10-27 02:00-03:00 occurs twice in Europe/Stockholm
  CronOptions o = tz("Europe/Stockholm");
  const auto from = "2024-10-26T20:00:00Z";
  CHECK_EQ(iso(Cron("0 1,2 * * *", o).next_runs(3, from)),
           (Strings{"2024-10-26T23:00:00.000Z", "2024-10-27T00:00:00.000Z",
                    "2024-10-27T01:00:00.000Z"}));
  o.fixed_time_rule = croner::FixedTimeRule::NoWildcard;
  CHECK_EQ(iso(Cron("0 1,2 * * *", o).next_runs(3, from)),
           (Strings{"2024-10-26T23:00:00.000Z", "2024-10-27T00:00:00.000Z",
                    "2024-10-28T00:00:00.000Z"}));
  // Steps are interval jobs with either rule
  CHECK_EQ(iso(Cron("0 0-3/2 * * *", o).next_runs(3, from)),
           (Strings{"2024-10-26T22:00:00.000Z", "2024-10-27T00:00:00.000Z",
                    "2024-10-27T01:00:00.000Z"}));
  // Times in a gap that meet at its end run once
  CHECK_EQ(iso(Cron("0 0,30 2 * * *", o).next_runs(2, "2024-03-30T20:00:00Z")),
           (Strings{"2024-03-31T01:00:00.000Z", "2024-04-01T00:00:00.000Z"}));
}

// --- DST, shared with croner-rust -------------------------------------------------------------

TEST("fixed-time job runs once in a repeated hour, an interval job twice") {
  const char* from = "2025-11-02T04:00:00Z";  // America/New_York, 1 AM repeats from 06:00Z
  CHECK_EQ(iso(Cron("0 30 1 * * *", tz("America/New_York")).next_runs(2, from)),
           (Strings{"2025-11-02T05:30:00.000Z", "2025-11-03T06:30:00.000Z"}));
  CHECK_EQ(iso(Cron("0 30 1,2 * * *", tz("America/New_York")).next_runs(3, from)),
           (Strings{"2025-11-02T05:30:00.000Z", "2025-11-02T06:30:00.000Z",
                    "2025-11-02T07:30:00.000Z"}));
}

TEST("fixed-time job in a DST gap runs when the gap ends") {
  // 2025-03-30 02:30 does not exist in Europe/Stockholm
  CHECK_EQ(iso(Cron("0 30 2 * * *", tz("Europe/Stockholm")).next_runs(3, "2025-03-29T00:00:00")),
           (Strings{"2025-03-29T01:30:00.000Z", "2025-03-30T01:00:00.000Z",
                    "2025-03-31T00:30:00.000Z"}));
  // An interval job skips the gap
  CHECK_EQ(iso(Cron("0 30 * * * *", tz("Europe/Stockholm")).next_runs(2, "2025-03-30T00:45:00Z")),
           (Strings{"2025-03-30T01:30:00.000Z", "2025-03-30T02:30:00.000Z"}));
}

TEST("a match in a later overlap takes its own real order") {
  Cron job("*/30 2 26-27 10 *", tz("Europe/Paris"));
  CHECK_EQ(iso(job.next_run("2024-10-27T01:45:00Z")), std::string("2025-10-26T00:00:00.000Z"));
}

TEST("iterating minutes through an overlap covers every instant once") {
  for (const char* zone : {"Europe/Paris", "Australia/Lord_Howe", "Pacific/Chatham"}) {
    Cron job("* * * * *", tz(zone));
    const auto forward = job.next_runs(200, "2024-04-06T13:00:00Z");
    for (std::size_t i = 1; i < forward.size(); ++i) {
      CHECK_EQ((forward[i] - forward[i - 1]).count(), 60000);
    }
    auto backward = job.previous_runs(199, DateRef(forward[199]));
    std::reverse(backward.begin(), backward.end());
    CHECK_EQ(iso(backward),
             iso(std::vector<croner::TimePoint>(forward.begin(), forward.begin() + 199)));
  }
}

// --- Iterator ------------------------------------------------------------------------------

TEST("runs with range-for") {
  CronOptions o = tz("Etc/UTC");
  o.stop_at = DateRef("2024-01-01T00:03:00Z");
  Cron job("* * * * *", o);
  Strings runs;
  for (auto t : job.runs("2024-01-01T00:00:00Z")) runs.push_back(croner::to_iso_string(t));
  CHECK_EQ(runs, (Strings{"2024-01-01T00:01:00.000Z", "2024-01-01T00:02:00.000Z"}));
}

TEST("run range peek and next, and outliving the schedule") {
  auto it = Cron("0 0 * * *", tz("Etc/UTC")).runs("2024-01-01T00:00:00Z");
  CHECK_EQ(iso(it.peek()), std::string("2024-01-02T00:00:00.000Z"));
  CHECK_EQ(iso(it.next()), std::string("2024-01-02T00:00:00.000Z"));
  CHECK_EQ(iso(it.next()), std::string("2024-01-03T00:00:00.000Z"));
}

TEST("previous_run and time_to_next") {
  Cron job("0 0 12 * * *", tz("Etc/UTC"));
  CHECK_EQ(iso(job.previous_run("2024-01-10T13:00:00Z")), std::string("2024-01-10T12:00:00.000Z"));
  CHECK_EQ(job.time_to_next("2024-01-10T11:00:00Z")->count(), std::int64_t(3600000));
}

// --- Time zones -----------------------------------------------------------------------------

TEST("POSIX TZ rules") {
  using croner::detail::PosixParser;
  const auto ny = PosixParser("EST5EDT,M3.2.0,M11.1.0").parse();
  CHECK(ny.has_value());
  // 2030-07-01T12:00:00Z and 2030-01-01T12:00:00Z
  CHECK_EQ(ny->offset_at(1909137600), -4 * 3600);
  CHECK_EQ(ny->offset_at(1893499200), -5 * 3600);
  const auto syd = PosixParser("AEST-10AEDT,M10.1.0,M4.1.0/3").parse();
  CHECK_EQ(syd->offset_at(1909137600), 10 * 3600);
  CHECK_EQ(syd->offset_at(1893499200), 11 * 3600);
  const auto tehran = PosixParser("<+0330>-3:30").parse();
  CHECK_EQ(tehran->offset_at(0), 3 * 3600 + 1800);
  CHECK(!PosixParser("garbage").parse());
}

TEST("zoneinfo zones follow the POSIX footer far into the future") {
  const auto z = croner::locate_zone("Europe/Stockholm");
  CHECK_EQ(z->utc_offset(4118313600), 7200);  // 2100-07-01
  CHECK_EQ(z->utc_offset(4102488000), 3600);  // 2100-01-01
}

// --- Jobs ----------------------------------------------------------------------------------

TEST("job runs max_runs times, then stops") {
  std::atomic<int> runs{0};
  JobOptions o;
  o.max_runs = 2;
  Job job(Cron("* * * * * *"), [&] { ++runs; }, o);
  CHECK(job.is_running());
  CHECK(job.next_run().has_value());
  job.join();
  CHECK_EQ(runs.load(), 2);
  CHECK_EQ(*job.runs_left(), std::int64_t(0));
  CHECK(!job.is_running());
  CHECK(!job.next_run());
  CHECK(job.previous_run().has_value());
}

TEST("job can stop itself") {
  std::atomic<int> runs{0};
  Job job(Cron("* * * * * *"), [&](Job& self) {
    ++runs;
    self.stop();
  });
  job.join();
  CHECK_EQ(runs.load(), 1);
  CHECK(job.is_stopped());
}

TEST("job can be moved, and kept in a container") {
  std::atomic<int> runs{0};
  std::vector<Job> jobs;
  JobOptions o;
  o.max_runs = 1;
  Job job(Cron("* * * * * *"), [&] { ++runs; }, o);
  jobs.push_back(std::move(job));
  jobs.emplace_back(Cron("* * * * * *"), [&] { ++runs; }, o);
  for (auto& j : jobs) j.join();
  CHECK_EQ(runs.load(), 2);
}

TEST("job can be destroyed from its own function") {
  std::atomic<bool> done{false};
  std::unique_ptr<Job> job;
  JobOptions o;
  o.paused = true;  // resumed once `job` is assigned, so the job function sees it
  job = std::make_unique<Job>(
      Cron("* * * * * *"),
      [&] {
        job.reset();
        done = true;
      },
      o);
  job->resume();
  for (int i = 0; i < 40 && !done; ++i) std::this_thread::sleep_for(100ms);
  CHECK(done.load());
  CHECK(!job);
}

TEST("paused job does not run until resumed") {
  std::atomic<int> runs{0};
  JobOptions o;
  o.paused = true;
  o.max_runs = 1;
  Job job(Cron("* * * * * *"), [&] { ++runs; }, o);
  CHECK(job.is_paused());
  std::this_thread::sleep_for(1500ms);
  CHECK_EQ(runs.load(), 0);
  job.resume();
  job.join();
  CHECK_EQ(runs.load(), 1);
}

TEST("protect skips runs while busy and calls on_protect") {
  std::atomic<int> runs{0}, blocked{0};
  JobOptions o;
  o.on_protect = [&](Job&) { ++blocked; };
  Job job(
      Cron("* * * * * *"),
      [&] {
        ++runs;
        std::this_thread::sleep_for(2300ms);
      },
      o);
  std::this_thread::sleep_for(3200ms);
  job.stop();
  job.join();
  CHECK_EQ(runs.load(), 1);
  CHECK(blocked.load() >= 1);
}

TEST("is_busy and protect count overlapping runs") {
  // Runs overlap with trigger(). The job is busy until the longer run has ended too.
  std::atomic<bool> release{false};
  std::atomic<int> calls{0};
  JobOptions o;
  o.paused = true;
  o.protect = true;
  Job job(
      Cron("* * * * * *"),
      [&] {
        if (++calls == 1)
          while (!release) std::this_thread::sleep_for(5ms);
      },
      o);
  std::thread long_run([&] { job.trigger(); });
  while (calls.load() < 1) std::this_thread::sleep_for(1ms);
  job.trigger();  // a short run, which ends first
  CHECK(job.is_busy());
  release = true;
  long_run.join();
  CHECK(!job.is_busy());
}

TEST("errors are passed to on_error") {
  std::atomic<int> errors{0};
  JobOptions o;
  o.max_runs = 1;
  o.on_error = [&](std::exception_ptr e, Job&) {
    try {
      std::rethrow_exception(e);
    } catch (const std::runtime_error& err) {
      if (std::string(err.what()) == "boom") ++errors;
    }
  };
  Job job(Cron("* * * * * *"), [] { throw std::runtime_error("boom"); }, o);
  job.join();
  CHECK_EQ(errors.load(), 1);
  CHECK(!job.is_busy());
}

TEST("trigger runs on the calling thread and propagates exceptions") {
  int runs = 0;
  Job job(Cron("0 0 1 1 *"), [&] { ++runs; });
  job.trigger();
  CHECK_EQ(runs, 1);
  CHECK(job.current_run().has_value());
  Job failing(Cron("0 0 1 1 *"), [] { throw std::logic_error("x"); });
  bool thrown = false;
  try {
    failing.trigger();
  } catch (const std::logic_error&) {
    thrown = true;
  }
  CHECK(thrown);
  CHECK(!failing.is_busy());
}

TEST("single-run job fires once") {
  std::atomic<int> runs{0};
  Job job(Cron::once(croner::Clock::now() + 1200ms), [&] { ++runs; });
  job.join();
  CHECK_EQ(runs.load(), 1);
}

TEST("single-run job in the past runs only with allow_past") {
  std::atomic<int> runs{0};
  Job skipped(Cron::once("2000-01-01T00:00:00Z"), [&] { ++runs; });
  skipped.join();
  CHECK_EQ(runs.load(), 0);
  JobOptions o;
  o.allow_past = true;
  Job allowed(Cron::once("2000-01-01T00:00:00Z"), [&] { ++runs; }, o);
  allowed.join();
  CHECK_EQ(runs.load(), 1);
}

// --- Ticker ----------------------------------------------------------------------------------

TEST("ticker is due once per run, with an injected clock") {
  Ticker t(Cron("*/10 * * * * *", tz("Etc/UTC")), {}, at("2024-01-01T00:00:01Z"));
  CHECK_EQ(iso(t.next_run()), std::string("2024-01-01T00:00:10.000Z"));
  CHECK(!t.tick(at("2024-01-01T00:00:09.999Z")));
  CHECK(t.tick(at("2024-01-01T00:00:10.020Z")));
  CHECK(!t.tick(at("2024-01-01T00:00:10.500Z")));
  CHECK_EQ(iso(t.previous_run()), std::string("2024-01-01T00:00:10.020Z"));
  // Missed runs count as one
  CHECK(t.tick(at("2024-01-01T00:00:45Z")));
  CHECK_EQ(iso(t.next_run()), std::string("2024-01-01T00:00:50.000Z"));
}

TEST("ticker max_runs, pause and stop") {
  TickerOptions o;
  o.max_runs = 2;
  Ticker t(Cron("* * * * * *", tz("Etc/UTC")), o, at("2024-01-01T00:00:00Z"));
  t.pause();
  CHECK(!t.tick(at("2024-01-01T00:00:01Z")));
  CHECK_EQ(*t.runs_left(), std::int64_t(2));
  t.resume();
  CHECK(t.tick(at("2024-01-01T00:00:02Z")));
  CHECK(t.tick(at("2024-01-01T00:00:03Z")));
  CHECK(!t.next_run());
  CHECK(!t.tick(at("2024-01-01T00:00:04Z")));

  Ticker u(Cron("* * * * * *"));
  u.stop();
  CHECK(u.is_stopped());
  CHECK(!u.next_run());
}

TEST("ticker keeps the interval and single runs") {
  CronOptions co = tz("Etc/UTC");
  co.interval = std::chrono::seconds(30);
  Ticker t(Cron("* * * * * *", co), {}, at("2024-01-01T00:00:00Z"));
  CHECK(t.tick(at("2024-01-01T00:00:01Z")));
  CHECK_EQ(iso(t.next_run()), std::string("2024-01-01T00:00:31.000Z"));

  Ticker past(Cron::once("2000-01-01T00:00:00Z"), {}, at("2024-01-01T00:00:00Z"));
  CHECK(!past.next_run());
  TickerOptions o;
  o.allow_past = true;
  Ticker allowed(Cron::once("2000-01-01T00:00:00Z"), o, at("2024-01-01T00:00:00Z"));
  CHECK(allowed.tick(at("2024-01-01T00:00:00Z")));
  CHECK(!allowed.next_run());
}

TEST("ticker does not make up a run skipped while paused") {
  // The run counted from the previous run has passed when the ticker is resumed
  Ticker t(Cron("0 * * * * *", tz("Etc/UTC")), {}, at("2025-01-01T00:00:00Z"));
  CHECK(t.tick(at("2025-01-01T00:01:00Z")));
  t.pause();
  CHECK(!t.tick(at("2025-01-01T00:02:00Z")));
  t.resume();
  CHECK(!t.tick(at("2025-01-01T00:02:05Z")));
  CHECK_EQ(iso(t.next_run()), std::string("2025-01-01T00:03:00.000Z"));
  CHECK(t.tick(at("2025-01-01T00:03:00Z")));

  // With an interval, the next run is counted from the skipped one
  CronOptions o = tz("Etc/UTC");
  o.interval = 45s;
  Ticker u(Cron("0,45 * * * * *", o), {}, at("2025-01-01T00:00:00Z"));
  CHECK(u.tick(at("2025-01-01T00:00:45Z")));
  u.pause();
  CHECK(!u.tick(at("2025-01-01T00:01:45Z")));
  u.resume();
  CHECK(!u.tick(at("2025-01-01T00:02:15Z")));
  CHECK_EQ(iso(u.next_run()), std::string("2025-01-01T00:02:45.000Z"));
}

TEST("ticker searches again when the clock goes back") {
  Ticker t(Cron("0 * * * * *", tz("Etc/UTC")), {}, at("2024-01-01T10:00:30Z"));
  CHECK(t.tick(at("2024-01-01T10:01:00Z")));
  CHECK(!t.tick(at("2024-01-01T09:00:30Z")));
  CHECK_EQ(iso(t.next_run()), std::string("2024-01-01T09:01:00.000Z"));
}

// --- Executor --------------------------------------------------------------------------------

TEST("executor runs jobs on a queue, and join waits for queued runs") {
  std::mutex m;
  std::deque<std::function<void()>> queue;
  std::atomic<int> runs{0};
  JobOptions o;
  o.max_runs = 2;
  o.executor = [&](std::function<void()> task) {
    std::lock_guard<std::mutex> lock(m);
    queue.push_back(std::move(task));
  };
  Job job(Cron("* * * * * *"), [&] { ++runs; }, o);
  std::thread loop([&] {
    while (runs.load() < 2) {
      std::function<void()> task;
      {
        std::lock_guard<std::mutex> lock(m);
        if (!queue.empty()) {
          task = std::move(queue.front());
          queue.pop_front();
        }
      }
      if (task) task();
      std::this_thread::sleep_for(10ms);
    }
  });
  job.join();
  CHECK_EQ(runs.load(), 2);
  loop.join();
}

TEST("a dropped task finishes its run") {
  std::atomic<int> runs{0};
  JobOptions o;
  o.max_runs = 1;
  o.protect = true;
  o.executor = [](std::function<void()>) {};
  Job job(Cron("* * * * * *"), [&] { ++runs; }, o);
  job.join();
  CHECK_EQ(runs.load(), 0);
  CHECK(!job.is_busy());
  CHECK(!job.previous_run());
}

TEST("executor errors go to on_error") {
  std::atomic<int> errors{0};
  JobOptions o;
  o.max_runs = 1;
  o.executor = [](std::function<void()>) { throw std::runtime_error("pool closed"); };
  o.on_error = [&](std::exception_ptr, Job&) { ++errors; };
  Job job(Cron("* * * * * *"), [] {}, o);
  job.join();
  CHECK_EQ(errors.load(), 1);
  CHECK(!job.is_busy());
}

TEST("inline executor, and a job destroyed from its own function") {
  std::atomic<int> runs{0};
  JobOptions o;
  o.executor = [](std::function<void()> task) { task(); };
  o.paused = true;  // until self is set
  std::unique_ptr<Job> self;
  std::atomic<bool> done{false};
  self = std::make_unique<Job>(
      Cron("* * * * * *"),
      [&] {
        ++runs;
        self.reset();
        done = true;
      },
      o);
  self->resume();
  for (int i = 0; i < 40 && !done; ++i) std::this_thread::sleep_for(100ms);
  CHECK(done.load());
  CHECK_EQ(runs.load(), 1);
}

int main(int argc, char** argv) { return croner_test::run_all(argc, argv); }
