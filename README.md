# API Latency SLA Monitor (C++)

## How to run

Needs **g++ or clang++** with C++17 (the code uses `__int128`, so MSVC `cl` will not work). No libraries.
On Windows: `winget install BrechtSanders.WinLibs.POSIX.UCRT`, then open a new terminal.

```
g++ -std=c++17 -O2 -Wall -Wextra -Wshadow -Werror -o alerts alerts.cpp && ./alerts sample/telemetry.csv sample/rules.json
g++ -std=c++17 -Wall -Wextra -Wshadow -Werror -o test_alerts test_alerts.cpp && ./test_alerts
```

Alerts go to stdout; warnings about skipped rows go to stderr. Exit 0 = OK, 2 = bad rules file,
missing CSV column or unreadable file. Tested with g++ 16.2.0 (MinGW-w64, Windows).

## Decisions where the brief is ambiguous

- **Missing day** (no row, or its row was rejected) is unknown: it breaks an `sla_breach` streak, and
  any window containing it is incomplete, so windowed rules are undefined that day.
- **Bad row**: if any field is invalid (bad/impossible date, non-numeric, negative latency,
  `error_rate` outside 0..1, e.g. `1.2` which is probably a percent) the whole row is skipped with a
  warning. Duplicate (endpoint, date): first row kept, warning printed.
- **"Fires on the first day"**: windowed rules fire when the condition turns true after a day it was
  false or undefined; they do not repeat while it stays true, and can fire again after it clears.
- **Cooldown** counts from the last alert that actually fired. A breach starting inside the cooldown
  is suppressed and does not fire later in that streak ("already in breach the prior day").
- **Exact numbers**: values are fixed-point integers (1e-9 units) and comparisons avoid division.
  With `double`, three days of error rate 0.1 against a 0.1 limit sum to 0.30000000000000004 and fire.
- Endpoints match exactly; numeric rule ids sort as numbers (2 before 10).

## How I verified it

- `test_alerts.cpp`: 60 tests (95 checks). Brief example with exact output text; every rule at its
  boundary (equal vs just over); full-window requirement; gaps; fire-once and re-fire; cooldown;
  month/year/leap-day; tie order by id; out-of-order, duplicate and malformed rows; BOM, CRLF,
  quoting (including escaped and unclosed quotes), reordered/extra/duplicate columns; empty files;
  invalid rules (including duplicate keys and negative ids); exit codes and warnings.
- `mutation_check.ps1` / `mutation_check.sh` plant 14 typical bugs (`>` vs `>=`, baseline including
  today, off-by-one cooldown, ignoring gaps, ...) one at a time; the test suite fails for all 14.
- Ran the binary by hand on a messy CSV (N/A, 2026-09-31, error_rate 1.2, blank row) and bad rules.

## How I used the assistant (Kiro, Claude)

Prompts in brief: (1) pasted the whole brief, "complete all test cases"; (2) "change the language to
C++"; (3) "install a compiler, finish the README, do all".

What it got wrong, and what I changed:
1. **Shipped C++ it had never compiled.** No compiler was installed when it rewrote the code. It said
   so, but the code was unverified. I installed g++ and only then built, tested and trusted it.
2. **Wrong arithmetic in a test comment.** `spike_baseline_excludes_today` said a wrongly inclusive
   mean would be 208.3 (threshold 260.4); it is 211 (threshold 263.75). Corrected the comment.
3. **A useless verification step.** Its first "baseline includes today" mutant changed only the
   window check, not the sum, so the program crashed instead of producing a realistic wrong answer.
   I rewrote the mutant to change both lines.
4. **Invented sample data.** The brief shows only 4 rows; rows after them in `sample/telemetry.csv`
   were made up by the assistant so the brief's output is reproduced. They are not Wissen's data.
5. **Decided ambiguities silently** (the rules above). I reviewed each one and wrote them down here.
