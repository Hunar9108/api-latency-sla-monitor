# Mutation check: plants one known bug at a time into a copy of alerts.cpp and
# confirms the test suite fails for each. A mutant that "survives" (0 failed)
# means a gap in the tests.
# Run:  powershell -ExecutionPolicy Bypass -File mutation_check.ps1
$ErrorActionPreference = 'Continue'
$src = Get-Content alerts.cpp -Raw
$tests = (Get-Content test_alerts.cpp -Raw).Replace('#include "alerts.cpp"', '#include "mutant.cpp"')
$mutants = [ordered]@{
    'sla uses >= instead of >'      = @('run[i].p95 > max_ms', 'run[i].p95 >= max_ms')
    'sla fires every breach day'    = @('if (streak == need &&', 'if (streak >= need &&')
    'cooldown off by one'           = @('d - *last_fired >= cooldown', 'd - *last_fired > cooldown')
    'spike uses > instead of >='    = @('now_true = lhs >= rhs;', 'now_true = lhs > rhs;')
    'spike baseline includes today' = @(@'
        for (size_t i = 0; i < run.size(); ++i) {
            if (i >= (size_t)n) {
                bool now_true = false;
                // mean >= min_base  <=>  total >= min_base * n
                if (total >= (i128)min_base * n) {
                    if (total == 0) {
                        now_true = run[i].p95 > 0;
                    } else {
                        // today >= mean * (1 + pct/100)  <=>  today * n * 100 >= total * (100 + pct)
                        i128 lhs = (i128)run[i].p95 * n * (100 * SCALE);
                        i128 rhs = total * ((i128)100 * SCALE + pct);
                        now_true = lhs >= rhs;
                    }
                }
                if (now_true && !was_true) fired.push_back(start + (i64)i);
                was_true = now_true;
                total -= run[i - (size_t)n].p95;
            }
            total += run[i].p95;
        }
'@, @'
        for (size_t i = 0; i < run.size(); ++i) {
            total += run[i].p95;
            if (i + 1 >= (size_t)n) {
                bool now_true = false;
                if (total >= (i128)min_base * n) {
                    if (total == 0) {
                        now_true = run[i].p95 > 0;
                    } else {
                        i128 lhs = (i128)run[i].p95 * n * (100 * SCALE);
                        i128 rhs = total * ((i128)100 * SCALE + pct);
                        now_true = lhs >= rhs;
                    }
                }
                if (now_true && !was_true) fired.push_back(start + (i64)i);
                was_true = now_true;
                total -= run[i + 1 - (size_t)n].p95;
            }
        }
'@)
    'spike min baseline strict'     = @('if (total >= (i128)min_base * n)', 'if (total > (i128)min_base * n)')
    'spike zero baseline fires 0'   = @('now_true = run[i].p95 > 0;', 'now_true = true;')
    'burn uses >= instead of >'     = @('bool now_true = total > (i128)max_avg * n;', 'bool now_true = total >= (i128)max_avg * n;')
    'volatility uses >='            = @('bool now_true = hi - lo > max_range;', 'bool now_true = hi - lo >= max_range;')
    'windows ignore gaps'           = @('if (!run.empty() && kv.first != start + (i64)run.size()) {', 'if (false) {')
    'level trigger, not first day'  = @('if (now_true && !was_true)', 'if (now_true)')
    'duplicate keeps last row'      = @('if (series.count(*day)) {', 'if (false) {')
    'extra csv columns accepted'    = @('if (rec.fields.size() > header.size()) {', 'if (false) {')
    'ids sorted as text'            = @('return id_less(a.rule->id, b.rule->id);', 'return a.rule->id < b.rule->id;')
}
Set-Content mutant_test.cpp $tests -NoNewline
foreach ($name in $mutants.Keys) {
    $from, $to = $mutants[$name]
    $from = $from.TrimEnd("`r", "`n")
    $to = $to.TrimEnd("`r", "`n")
    if (-not $src.Contains($from)) { "{0,-32} -> PATTERN NOT FOUND" -f $name; continue }
    Set-Content mutant.cpp $src.Replace($from, $to) -NoNewline
    g++ -std=c++17 -o mutant_test.exe mutant_test.cpp 2>$null
    $result = & .\mutant_test.exe | Select-Object -Last 1
    $verdict = if ($result -match ', 0 failed') { 'SURVIVED (test gap!)' } else { 'caught' }
    "{0,-32} -> {1,-22} {2}" -f $name, $verdict, $result
}
Remove-Item mutant.cpp, mutant_test.cpp, mutant_test.exe -ErrorAction SilentlyContinue
