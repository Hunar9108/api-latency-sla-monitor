#!/usr/bin/env bash
# Mutation check for macOS/Linux: plants one known bug at a time into a copy of
# alerts.cpp and confirms the test suite fails for each.
set -euo pipefail

python3 - <<'PY'
import pathlib, re, subprocess, sys

src = pathlib.Path("alerts.cpp").read_text()
tests = pathlib.Path("test_alerts.cpp").read_text().replace('#include "alerts.cpp"', '#include "mutant.cpp"')
pathlib.Path("mutant_test.cpp").write_text(tests)

mutants = [
    ("sla uses >= instead of >", "run[i].p95 > max_ms", "run[i].p95 >= max_ms"),
    ("sla fires every breach day", "if (streak == need &&", "if (streak >= need &&"),
    ("cooldown off by one", "d - *last_fired >= cooldown", "d - *last_fired > cooldown"),
    ("spike uses > instead of >=", "now_true = lhs >= rhs;", "now_true = lhs > rhs;"),
    ("spike baseline includes today",
     "            if (i >= (size_t)n) {\n"
     "                bool now_true = false;\n"
     "                // mean >= min_base  <=>  total >= min_base * n\n"
     "                if (total >= (i128)min_base * n) {\n"
     "                    if (total == 0) {\n"
     "                        now_true = run[i].p95 > 0;\n"
     "                    } else {\n"
     "                        // today >= mean * (1 + pct/100)  <=>  today * n * 100 >= total * (100 + pct)\n"
     "                        i128 lhs = (i128)run[i].p95 * n * (100 * SCALE);\n"
     "                        i128 rhs = total * ((i128)100 * SCALE + pct);\n"
     "                        now_true = lhs >= rhs;\n"
     "                    }\n"
     "                }\n"
     "                if (now_true && !was_true) fired.push_back(start + (i64)i);\n"
     "                was_true = now_true;\n"
     "                total -= run[i - (size_t)n].p95;\n"
     "            }\n"
     "            total += run[i].p95;",
     "            total += run[i].p95;\n"
     "            if (i + 1 >= (size_t)n) {\n"
     "                bool now_true = false;\n"
     "                if (total >= (i128)min_base * n) {\n"
     "                    if (total == 0) {\n"
     "                        now_true = run[i].p95 > 0;\n"
     "                    } else {\n"
     "                        i128 lhs = (i128)run[i].p95 * n * (100 * SCALE);\n"
     "                        i128 rhs = total * ((i128)100 * SCALE + pct);\n"
     "                        now_true = lhs >= rhs;\n"
     "                    }\n"
     "                }\n"
     "                if (now_true && !was_true) fired.push_back(start + (i64)i);\n"
     "                was_true = now_true;\n"
     "                total -= run[i + 1 - (size_t)n].p95;\n"
     "            }"),
    ("spike min baseline strict", "if (total >= (i128)min_base * n)", "if (total > (i128)min_base * n)"),
    ("spike zero baseline fires 0", "now_true = run[i].p95 > 0;", "now_true = true;"),
    ("burn uses >= instead of >", "bool now_true = total > (i128)max_avg * n;", "bool now_true = total >= (i128)max_avg * n;"),
    ("volatility uses >=", "bool now_true = hi - lo > max_range;", "bool now_true = hi - lo >= max_range;"),
    ("windows ignore gaps", "if (!run.empty() && kv.first != start + (i64)run.size()) {", "if (false) {"),
    ("level trigger, not first day", "if (now_true && !was_true)", "if (now_true)"),
    ("duplicate keeps last row", "if (series.count(*day)) {", "if (false) {"),
    ("extra csv columns accepted", "if (rec.fields.size() > header.size()) {", "if (false) {"),
    ("ids sorted as text", "return id_less(a.rule->id, b.rule->id);", "return a.rule->id < b.rule->id;"),
]

failed = False
try:
    for name, old, new in mutants:
        if old not in src:
            print(f"{name:<32} -> PATTERN NOT FOUND")
            failed = True
            continue
        pathlib.Path("mutant.cpp").write_text(src.replace(old, new))
        comp = subprocess.run(["g++", "-std=c++17", "-o", "mutant_test", "mutant_test.cpp"],
                              capture_output=True, text=True)
        if comp.returncode != 0:
            print(f"{name:<32} -> COMPILE ERROR")
            failed = True
            continue
        run = subprocess.run(["./mutant_test"], capture_output=True, text=True)
        last = run.stdout.strip().splitlines()[-1] if run.stdout.strip() else ""
        survived = bool(re.search(r", 0 failed$", last))
        verdict = "SURVIVED (test gap!)" if survived else "caught"
        if survived:
            failed = True
        print(f"{name:<32} -> {verdict:<22} {last}")
finally:
    for p in ("mutant.cpp", "mutant_test.cpp", "mutant_test"):
        pathlib.Path(p).unlink(missing_ok=True)

sys.exit(1 if failed else 0)
PY
