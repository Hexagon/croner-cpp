// Differential test: random patterns, options, time zones and reference dates are evaluated by
// the JavaScript implementation and by this library (driver.cpp), and the results compared.
//
// Usage (from this directory, after building the driver with CMake):
//   npm install
//   npx tsx fuzz.ts ../../build/croner_differential_driver [cases] [seed]
//
// Compares with the croner version in package.json. Set CRONER_JS to the path of a croner.ts or
// croner.js file (e.g. a checkout of hexagon/croner) to test against another version.
import { spawnSync } from "node:child_process";
import { pathToFileURL } from "node:url";
import * as path from "node:path";

const jsPath = process.env.CRONER_JS;
const { Cron } = jsPath
  ? await import(pathToFileURL(path.resolve(jsPath)).href)
  : await import("croner");

const driver = process.argv[2];
const cases = Number(process.argv[3] ?? 5000);
let seed = Number(process.argv[4] ?? 1);
if (!driver) {
  console.error("usage: fuzz.ts <driver> [cases] [seed]");
  process.exit(2);
}

// Deterministic PRNG (mulberry32)
function rand(): number {
  seed |= 0;
  seed = (seed + 0x6d2b79f5) | 0;
  let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
  t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}
const int = (lo: number, hi: number) => lo + Math.floor(rand() * (hi - lo + 1));
const pick = <T>(a: T[]): T => a[Math.floor(rand() * a.length)];
const chance = (p: number) => rand() < p;

function numField(lo: number, hi: number, names?: string[]): string {
  const v = () => (names && chance(0.3) ? names[int(lo, hi) - lo] ?? String(int(lo, hi)) : String(int(lo, hi)));
  const one = (): string => {
    switch (int(0, 6)) {
      case 0: return "*";
      case 1: return `*/${int(1, Math.min(hi, 15))}`;
      case 2: {
        const a = int(lo, hi), b = int(a, hi);
        return `${a}-${b}`;
      }
      case 3: {
        const a = int(lo, hi), b = int(a, hi);
        return `${a}-${b}/${int(1, 7)}`;
      }
      default: return v();
    }
  };
  if (chance(0.2)) return [one(), one(), one()].join(",");
  return one();
}

function dayField(): string {
  const r = rand();
  if (r < 0.35) return "*";
  if (r < 0.4) return "L";
  if (r < 0.45) return "LW";
  if (r < 0.52) return `${int(1, 31)}W`;
  if (r < 0.55) return "?";
  if (r < 0.58) return `L,${int(1, 28)}`;
  return numField(1, 31);
}

const dayNames = ["SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"];
function dowField(alt: boolean): string {
  const r = rand();
  const lo = alt ? 1 : 0, hi = alt ? 7 : 6;
  if (r < 0.4) return "*";
  if (r < 0.5) return `${pick(dayNames)}#${int(1, 5)}`;
  if (r < 0.55) return `${int(lo, hi)}L`;
  if (r < 0.6) return `+${numField(lo, hi)}`;
  if (r < 0.65) return "MON-FRI";
  if (r < 0.68) return "FRI-SUN";
  if (r < 0.7) return "?";
  return numField(lo, alt ? 7 : 7);
}

// Random edits, so that invalid patterns are compared too
function mutate(p: string): string {
  const chars = "0123456789*/,-#LWl?+ abcFRIMONjan";
  const a = p.split("");
  for (let k = int(1, 3); k > 0; k--) {
    const at = int(0, a.length);
    switch (int(0, 2)) {
      case 0: a.splice(at, 0, chars[int(0, chars.length - 1)]); break;
      case 1: a.splice(at, 1); break;
      default: a[at] = chars[int(0, chars.length - 1)];
    }
  }
  return a.join("");
}

function pattern(alt: boolean): string {
  if (chance(0.15)) return mutate(validPattern(alt));
  return validPattern(alt);
}

function validPattern(alt: boolean): string {
  if (chance(0.03)) return pick(["@yearly", "@monthly", "@weekly", "@daily", "@hourly"]);
  const fixed = chance(0.35);
  const sec = fixed ? String(int(0, 59)) : (chance(0.5) ? "0" : numField(0, 59));
  const min = fixed ? String(int(0, 59)) : numField(0, 59);
  const hour = fixed ? String(chance(0.5) ? int(1, 3) : int(0, 23)) : numField(0, 23);
  const month = chance(0.6) ? "*" : numField(1, 12, ["JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"]);
  const parts = [min, hour, dayField(), month, dowField(alt)];
  const n = pick([5, 6, 6, 7]);
  if (n >= 6) parts.unshift(sec);
  if (n === 7) parts.push(chance(0.5) ? "*" : `${int(1995, 2040)}-${int(2040, 2070)}`);
  return parts.join(" ");
}

const zones = [
  "", "Etc/UTC", "Europe/Stockholm", "America/New_York", "Australia/Lord_Howe",
  "Pacific/Chatham", "America/Santiago", "Asia/Kolkata", "Europe/London", "America/Sao_Paulo",
  "Asia/Tehran", "Africa/Casablanca", "America/St_Johns", "Pacific/Apia", "Europe/Dublin",
];

function isoDate(y0: number, y1: number): string {
  const ms = Date.UTC(y0, 0, 1) + Math.floor(rand() * (Date.UTC(y1, 0, 1) - Date.UTC(y0, 0, 1)));
  const d = new Date(ms);
  // Sometimes land exactly on DST-prone hours
  if (chance(0.3)) d.setUTCMinutes(0, 0, 0);
  if (chance(0.3)) d.setUTCMilliseconds(0);
  const iso = d.toISOString();
  return chance(0.5) ? iso : iso.slice(0, 19); // local (zone) time or exact instant
}

type Case = string[];
const list: Case[] = [];
for (let i = 0; i < cases; i++) {
  const alt = chance(0.1);
  const tz = pick(zones);
  const utcOffset = tz === "" && chance(0.2) ? String(int(-12, 14) * 60 + pick([0, 0, 30, 45])) : "";
  const interval = chance(0.1) ? String(int(2, 7200)) : "0";
  const startAt = chance(0.15) ? isoDate(2000, 2040) : "";
  const stopAt = chance(0.15) ? isoDate(2010, 2060) : "";
  const mode = chance(0.1) ? pick(["auto", "5-part", "6-part", "7-part", "5-or-6-parts", "6-or-7-parts"]) : "auto";
  list.push([
    pattern(alt), tz, utcOffset, chance(0.2) ? "1" : "0", alt ? "1" : "0", chance(0.05) ? "1" : "0",
    interval, startAt, stopAt, chance(0.1) ? String(int(-3, 3)) : "0", mode,
    isoDate(1995, 2055), chance(0.7) ? "n" : "p", String(int(1, 8)), chance(0.05) ? String(int(0, 5)) : "",
    chance(0.2) ? "no-wildcard" : "single-value",
  ]);
}

function runJs(c: Case): string {
  const [pat, tz, off, dad, alt, sloppy, interval, startAt, stopAt, dayOffset, mode, ref, dir, n, maxRuns, ftr] = c;
  try {
    // deno-lint-ignore no-explicit-any
    const o: any = {
      domAndDow: dad === "1", alternativeWeekdays: alt === "1", sloppyRanges: sloppy === "1",
      interval: Number(interval), dayOffset: Number(dayOffset), mode, fixedTimeRule: ftr,
    };
    if (tz) o.timezone = tz;
    if (off) o.utcOffset = Number(off);
    if (startAt) o.startAt = startAt;
    if (stopAt) o.stopAt = stopAt;
    if (maxRuns) o.maxRuns = Number(maxRuns);
    const job = new Cron(pat, o);
    const runs: Date[] = dir === "p" ? job.previousRuns(Number(n), ref) : job.nextRuns(Number(n), ref);
    return runs.length ? runs.map((d) => d.toISOString()).join(",") : "-";
  } catch {
    return "ERR";
  }
}

const input = list.map((c) => c.join("\t")).join("\n") + "\n";
const res = spawnSync(driver, [], { input, maxBuffer: 1 << 30, env: { ...process.env } });
if (res.status !== 0) {
  console.error("driver failed", res.stderr?.toString());
  process.exit(2);
}
const cpp = res.stdout.toString().trimEnd().split("\n");
// Known divergence: JavaScript's Date.UTC() reads years 0-99 as 1900-1999, so croner.js finds no
// runs in years 1-99 (allowed in the year field by OCPS). Croner for C++ handles them.
const earlyYears = (runs: string) =>
  runs !== "-" && runs !== "ERR" && runs.split(",").every((r) => /^00\d\d-/.test(r));
// Known divergence: before 1900 the time zone databases differ. ICU, which Node.js ships, links
// zones like Europe/Stockholm to another zone (Europe/Berlin, local mean time +00:53:28), while the
// system zoneinfo keeps their own local mean time (+01:12:12). Runs from 1900 on must still match,
// also in a list that reaches back before 1900.
const pre1900 = (run: string) => /^(0\d\d\d|1[0-8]\d\d)-/.test(run);
const before1900 = (runs: string) => runs !== "-" && runs !== "ERR" && runs.split(",").every(pre1900);
const differOnlyBefore1900 = (js: string, cpp: string) => {
  if (js === "-" || js === "ERR" || cpp === "-" || cpp === "ERR") return false;
  const a = js.split(","), b = cpp.split(",");
  return a.length === b.length && a.every((run, i) => run === b[i] || (pre1900(run) && pre1900(b[i])));
};
// Known divergence (croner.js bug): croner.js reads a reference without Z or an offset through
// the host's time zone, so a wall clock time that the host skips (a DST gap in the host's zone,
// not the job's) moves. E.g. with TZ=Europe/Stockholm, "2000-03-26T02:29:10" in
// America/Santiago.
const inHostGap = (ref: string) => {
  const m = /^(\d{4})-(\d\d)-(\d\d)[T ](\d\d):(\d\d)/.exec(ref);
  if (!m || /(Z|[+-]\d\d:?\d\d)$/.test(ref)) return false;
  const d = new Date(+m[1], +m[2] - 1, +m[3], +m[4], +m[5]);
  return d.getHours() !== +m[4] || d.getMinutes() !== +m[5];
};
// Known divergence (croner.js bug, Hexagon/croner#515): with sloppyRanges, croner.js accepts a step
// whose start is outside the field (60/5, 8/2) and leaves it out, and never runs 7/n in day of
// week. Croner for C++ rejects such a start (OCPS 1.0) and reads 7/n as Sunday.
// Only the items that cause it count: a start outside its field where C++ throws, or 7/n in day of
// week where croner.js finds no runs. A year step past 9999 is the same case.
const sloppyStart = (c: string[], js: string, cpp: string) => {
  if (c[5] !== "1") return false;
  const fields = c[0].trim().split(/\s+/);
  if (fields.length < 5 || fields.length > 7) return false;
  const kinds = ["sec", "min", "hour", "dom", "month", "dow", "year"].slice(fields.length === 5 ? 1 : 0);
  const range: Record<string, [number, number]> = {
    sec: [0, 59], min: [0, 59], hour: [0, 23], dom: [1, 31], month: [1, 12], dow: [0, 7], year: [1, 9999],
  };
  let outside = false, sunday = false;
  fields.forEach((field, f) => {
    const kind = kinds[f];
    for (const item of field.split(",")) {
      const m = /^\+?(\d+|\*)?\/(\d+)/.exec(item);
      if (!m) continue;
      if (kind === "year" && +m[2] > 9999) outside = true;
      if (m[1] === undefined || m[1] === "*") continue;
      const n = +m[1];
      if (n < range[kind][0] || n > range[kind][1]) outside = true;
      else if (kind === "dow" && n === 7 && c[4] !== "1") sunday = true;
    }
  });
  return (outside && cpp === "ERR") || (sunday && js === "-");
};
// Known divergence (fixed in croner.js by Hexagon/croner#534, not in all versions): with interval
// and startAt, nextRuns() from a date counted the interval from that date instead of from the last
// run on the startAt grid. Only counted when the croner.js under test still has the bug.
const jsLacks534 = (() => {
  const job = new Cron("0 * * * *", { interval: 7200, startAt: "2026-06-01T01:00:00Z", timezone: "Etc/UTC" });
  return job.nextRun(new Date("2026-06-01T02:00:00Z"))?.toISOString() !== "2026-06-01T03:00:00.000Z";
})();
const startAtGrid = (c: string[]) => jsLacks534 && c[6] !== "0" && c[7] !== "" && c[12] === "n";
let failures = 0, errors = 0, empty = 0, known = 0;
for (let i = 0; i < list.length; i++) {
  const js = runJs(list[i]);
  if (js === "ERR") errors++;
  if (js === "-") empty++;
  if (
    js !== cpp[i] &&
    ((js === "-" && earlyYears(cpp[i])) || (before1900(js) && before1900(cpp[i])) || differOnlyBefore1900(js, cpp[i]) ||
      inHostGap(list[i][11]) || sloppyStart(list[i], js, cpp[i]) || startAtGrid(list[i]))
  ) {
    known++;
  } else if (js !== cpp[i]) {
    failures++;
    if (failures <= 20) {
      console.log(`MISMATCH #${i}: ${JSON.stringify(list[i])}\n  js : ${js}\n  cpp: ${cpp[i]}`);
    }
  }
}
console.log(
  `${list.length} cases, ${failures} mismatches (${errors} invalid, ${empty} without runs, ` +
    `${known} known divergences)`,
);

// Optionally also compare with croner-rust (rust/ in this directory), for the cases it supports:
// no interval, startAt, stopAt, dayOffset, maxRuns, utcOffset or mode, and a named time zone.
let rustFailures = 0;
const rustDriver = process.env.RUST_DRIVER;
if (rustDriver) {
  const eligible: number[] = [];
  for (let i = 0; i < list.length; i++) {
    const [, tz, off, , , , interval, startAt, stopAt, dayOffset, mode, , , , maxRuns] = list[i];
    if (
      tz !== "" && off === "" && interval === "0" && !startAt && !stopAt && dayOffset === "0" &&
      mode === "auto" && maxRuns === ""
    ) eligible.push(i);
  }
  const rin = eligible.map((i) => list[i].join("\t")).join("\n") + "\n";
  const rres = spawnSync(rustDriver, [], { input: rin, maxBuffer: 1 << 30 });
  if (rres.status !== 0) {
    console.error("rust driver failed", rres.stderr?.toString());
    process.exit(2);
  }
  const rust = rres.stdout.toString().trimEnd().split("\n");
  // Expected differences between croner-rust and Croner for C++ (which follows croner.js):
  // - croner-rust's parser is stricter: it rejects e.g. "*" inside lists ("*,5"), which croner.js
  //   accepts. It accepts a few that croner.js rejects (an empty list item,
  //   steps larger than the field).
  // - Africa/Casablanca: chrono-tz bundles an older tzdata than the system database.
  // - Year steps: croner-rust starts "*/n" at year 1, croner.js and Croner for C++ at year 0, so
  //   "*/2" is even years as OCPS 1.4 section 4.3.2 requires.
  // - croner-rust stops early in some cases, e.g. searching backwards over the day Samoa skipped
  //   (Pacific/Apia, 2011-12-30). Its runs are then a prefix of the C++ runs.
  // - After 2100, chrono-tz and the system database can disagree (Pacific/Chatham).
  // - Searching backwards from a reference with milliseconds, croner-rust skips the reference's
  //   own second, which croner.js and Croner for C++ count as before the reference.
  const counts = {
    compared: 0, same: 0, rustRejects: 0, rustAccepts: 0, tzdata: 0, yearStep: 0, rustStops: 0,
    rustSkipsSecond: 0,
  };
  const skipsSecond = (c: Case, r: string, k: string) => {
    const ref = c[11];
    if (c[12] !== "p" || !/\.\d*[1-9]\d*Z?$/.test(ref) || k === "ERR" || k === "-") return false;
    const runs = k.split(",");
    if (ref.endsWith("Z") && runs[0].slice(0, 19) !== ref.slice(0, 19)) return false;
    const rest = runs.slice(1).join(",");
    return r === "-" ? rest === "" : r.startsWith(rest);
  };
  const after2100 = (runs: string) => runs.split(",").some((r) => /^(21\d\d|2[2-9]\d\d)-/.test(r));
  for (let k = 0; k < eligible.length; k++) {
    const i = eligible[k];
    if (rust[k] === "SKIP") continue;
    counts.compared++;
    const yearField = list[i][0].trim().split(/\s+/)[6] ?? "";
    if (rust[k] === cpp[i]) counts.same++;
    else if (rust[k] === "ERR") counts.rustRejects++;
    else if (cpp[i] === "ERR") counts.rustAccepts++;
    else if (list[i][1] === "Africa/Casablanca") counts.tzdata++;
    else if (/(^|,)\*\/\d/.test(yearField)) counts.yearStep++;
    else if (before1900(rust[k]) && before1900(cpp[i])) counts.tzdata++;
    else if (skipsSecond(list[i], rust[k], cpp[i])) counts.rustSkipsSecond++;
    else if (cpp[i].startsWith(rust[k] + ",") || rust[k] === "-") counts.rustStops++;
    else if (after2100(rust[k]) && after2100(cpp[i])) {
      // Only a difference in runs after 2100 is a tzdata difference
      const r = rust[k].split(","), c = cpp[i].split(",");
      const first = r.findIndex((v, n) => v !== c[n]);
      if (/^(21\d\d|2[2-9]\d\d)-/.test(r[first] ?? "")) counts.tzdata++;
      else rustFailures++;
    }
    else {
      rustFailures++;
      if (rustFailures <= 20) {
        console.log(`RUST MISMATCH #${i}: ${JSON.stringify(list[i])}\n  rust: ${rust[k]}\n  cpp : ${cpp[i]}`);
      }
    }
  }
  console.log(
    `croner-rust: ${counts.compared} cases compared, ${counts.same} same, ${rustFailures} mismatches ` +
      `(expected: ${counts.rustRejects} only rust rejects, ${counts.rustAccepts} only rust accepts, ` +
      `${counts.tzdata} tzdata, ${counts.yearStep} year steps, ${counts.rustStops} rust stops early, ` +
      `${counts.rustSkipsSecond} rust skips the reference second)`,
  );
}

process.exit(failures || rustFailures ? 1 : 0);
