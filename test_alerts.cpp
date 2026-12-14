// Tests for alerts.cpp.
//
// Build and run:  g++ -std=c++17 -o test_alerts test_alerts.cpp && ./test_alerts
//
// The program source is included directly (with its main() switched off) so
// the tests can call the parsing and rule functions without a build system.

#define ALERTS_NO_MAIN
#include "alerts.cpp"

#include <cstdio>

// ---------------------------------------------------------------------------
// Minimal test harness
// ---------------------------------------------------------------------------

static int g_failed = 0, g_checks = 0;
static const char* g_test = "";

std::string join(const std::vector<std::string>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + ("\"" + v[i] + "\"");
    return s + "]";
}

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failed;                                                                \
            std::printf("FAIL %s (line %d): %s\n", g_test, __LINE__, #cond);           \
        }                                                                              \
    } while (0)

#define CHECK_EQ(actual, expected)                                                     \
    do {                                                                               \
        ++g_checks;                                                                    \
        auto a_ = (actual);                                                            \
        decltype(a_) e_ = expected;                                                    \
        if (!(a_ == e_)) {                                                             \
            ++g_failed;                                                                \
            std::printf("FAIL %s (line %d)\n  got:      %s\n  expected: %s\n", g_test, \
                        __LINE__, join(a_).c_str(), join(e_).c_str());                 \
        }                                                                              \
    } while (0)

// Expects parse_rules / parse_telemetry to throw InputError whose message contains `part`.
#define CHECK_THROWS(expr, part)                                                       \
    do {                                                                               \
        ++g_checks;                                                                    \
        std::string msg_;                                                              \
        try {                                                                          \
            expr;                                                                      \
        } catch (const InputError& e) {                                                \
            msg_ = e.what();                                                           \
        }                                                                              \
        if (msg_.find(part) == std::string::npos) {                                    \
            ++g_failed;                                                                \
            std::printf("FAIL %s (line %d): expected error containing '%s', got '%s'\n", \
                        g_test, __LINE__, part, msg_.c_str());                         \
        }                                                                              \
    } while (0)

#define TEST(name) static void name()
#define RUN(name) (g_test = #name, name())

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

const std::string HEADER = "date,endpoint,p95_ms,error_rate\n";

// CSV rows for consecutive days starting 2026-09-01. An empty string in
// `p95` means "no row for that day" (a gap). error_rate is 0 unless given.
std::string rows(const std::string& endpoint, const std::vector<std::string>& p95,
                 const std::vector<std::string>& err = {}) {
    std::string out;
    i64 start = *parse_date("2026-09-01");
    for (size_t i = 0; i < p95.size(); ++i) {
        if (p95[i].empty()) continue;
        out += format_date(start + (i64)i) + "," + endpoint + "," + p95[i] + "," +
               (i < err.size() ? err[i] : "0") + "\n";
    }
    return out;
}

// Same, but the values are error rates and p95 is a constant 100.
std::string err_rows(const std::string& endpoint, const std::vector<std::string>& err) {
    return rows(endpoint, std::vector<std::string>(err.size(), "100"), err);
}

std::vector<std::string> g_warnings;

// Runs the rules over the telemetry and returns "YYYY-MM-DD id" for each alert.
std::vector<std::string> fired(const std::string& csv, const std::string& rules_json) {
    g_warnings.clear();
    Telemetry t = parse_telemetry(csv, [](const std::string& w) { g_warnings.push_back(w); });
    std::vector<Rule> rules = parse_rules(rules_json);
    std::vector<std::string> out;
    for (const Alert& a : find_alerts(t, rules)) out.push_back(format_date(a.day) + " " + a.rule->id);
    return out;
}

using V = std::vector<std::string>;

const std::string SLA = R"([{"id":"1","endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":2,"cooldown_days":3}])";
const std::string SPIKE = R"([{"id":"2","endpoint":"/a","type":"pct_spike","window_days":5,"increase_pct":25,"min_baseline_ms":200}])";
const std::string BURN = R"([{"id":"3","endpoint":"/a","type":"error_budget_burn","window_days":3,"max_avg_error_rate":0.1}])";
const std::string VOL = R"([{"id":"4","endpoint":"/a","type":"p95_volatility","window_days":4,"max_range_ms":120}])";

std::string sla(int consecutive, int cooldown) {
    return R"([{"id":"1","endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":)" +
           std::to_string(consecutive) + R"(,"cooldown_days":)" + std::to_string(cooldown) + "}]";
}

// ---------------------------------------------------------------------------
// The example from the brief, end to end, including the exact output text
// ---------------------------------------------------------------------------

const std::string SAMPLE_CSV =
    "date,endpoint,p95_ms,error_rate\n"
    "2026-09-09,/v1/orders,170,0.010\n"  // deliberately out of order
    "2026-09-01,/v1/payments,180,0.004\n"
    "2026-09-01,/v1/orders,240,0.012\n"
    "2026-09-02,/v1/payments,310,0.006\n"
    "2026-09-02,/v1/orders,240,0.011\n"
    "2026-09-03,/v1/payments,325,0.008\n"
    "2026-09-03,/v1/orders,240,0.010\n"
    "2026-09-04,/v1/payments,330,0.020\n"
    "2026-09-04,/v1/orders,240,0.012\n"
    "2026-09-05,/v1/payments,290,0.022\n"
    "2026-09-05,/v1/orders,240,0.009\n"
    "2026-09-06,/v1/payments,280,0.024\n"
    "2026-09-06,/v1/orders,300,0.013\n"
    "2026-09-07,/v1/payments,270,0.025\n"
    "2026-09-07,/v1/orders,260,0.011\n"
    "2026-09-08,/v1/payments,260,0.020\n"
    "2026-09-08,/v1/orders,250,0.010\n"
    "2026-09-09,/v1/payments,250,0.020\n";

const std::string SAMPLE_RULES = R"([
  {"id": "1", "endpoint": "/v1/payments", "type": "sla_breach", "max_ms": 300, "consecutive_days": 2, "cooldown_days": 3},
  {"id": "2", "endpoint": "/v1/orders", "type": "pct_spike", "window_days": 5, "increase_pct": 25, "min_baseline_ms": 200},
  {"id": "3", "endpoint": "/v1/payments", "type": "error_budget_burn", "window_days": 7, "max_avg_error_rate": 0.015},
  {"id": "4", "endpoint": "/v1/orders", "type": "p95_volatility", "window_days": 4, "max_range_ms": 120}
])";

TEST(brief_example_exact_output) {
    Telemetry t = parse_telemetry(SAMPLE_CSV, [](const std::string&) {});
    std::vector<Rule> rules = parse_rules(SAMPLE_RULES);
    CHECK_EQ(format_alerts(find_alerts(t, rules)),
             (V{"2026-09-03  1  /v1/payments  sla_breach > 300ms (2d)",
                "2026-09-06  2  /v1/orders    pct_spike >= 25% (5d)",
                "2026-09-07  3  /v1/payments  error_budget_burn > 0.015 (7d)",
                "2026-09-09  4  /v1/orders    p95_volatility > 120ms (4d)"}));
}

// ---------------------------------------------------------------------------
// sla_breach  (max 300, 2 consecutive days, cooldown 3 unless stated)
// ---------------------------------------------------------------------------

TEST(sla_exactly_max_is_not_a_breach) {  // the rule says p95 > max, not >=
    CHECK_EQ(fired(HEADER + rows("/a", {"300", "300", "300"}), SLA), V{});
}

TEST(sla_fires_on_the_day_the_streak_reaches_length) {
    CHECK_EQ(fired(HEADER + rows("/a", {"100", "310", "310"}), SLA), V{"2026-09-03 1"});
}

TEST(sla_single_breach_day_is_not_enough) {
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "100", "310", "100"}), SLA), V{});
}

TEST(sla_ongoing_breach_fires_once) {  // "not already in breach the prior day"
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "310", "310", "310", "310", "310", "310"}), SLA),
             V{"2026-09-02 1"});
}

TEST(sla_new_breach_after_recovery_fires_when_cooldown_elapsed) {
    // fires 09-02; recovers 09-03; new streak reaches 2 on 09-05, 3 days later (>= 3).
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "310", "100", "310", "310"}), SLA),
             (V{"2026-09-02 1", "2026-09-05 1"}));
}

TEST(sla_cooldown_suppresses_and_the_suppressed_breach_does_not_fire_later) {
    // Cooldown 4: the 09-05 streak is only 3 days after the last alert, so it is
    // suppressed. On 09-06 and 09-07 that breach is "already in breach the prior
    // day", so it never fires, even after the cooldown has passed.
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "310", "100", "310", "310", "310", "310"}), sla(2, 4)),
             V{"2026-09-02 1"});
}

TEST(sla_suppressed_alert_does_not_restart_the_cooldown) {
    // Cooldown 4, consecutive 1. Fires 09-01. 09-03 is suppressed (2 days).
    // 09-05 is 4 days after the last *fired* alert, so it fires.
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "100", "310", "100", "310"}), sla(1, 4)),
             (V{"2026-09-01 1", "2026-09-05 1"}));
}

TEST(sla_consecutive_one_cooldown_zero) {
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "310", "100", "310"}), sla(1, 0)),
             (V{"2026-09-01 1", "2026-09-04 1"}));
}

TEST(sla_missing_day_breaks_the_streak) {
    // 09-02 has no row: we cannot claim two consecutive days of breach.
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "", "310", "100"}), SLA), V{});
}

TEST(sla_streak_across_month_and_year_end) {
    std::string csv = HEADER + "2026-12-31,/a,310,0\n2027-01-01,/a,310,0\n" +
                      "2028-02-28,/a,100,0\n2028-02-29,/a,310,0\n2028-03-01,/a,310,0\n";
    CHECK_EQ(fired(csv, SLA), (V{"2027-01-01 1", "2028-03-01 1"}));
}

// ---------------------------------------------------------------------------
// pct_spike  (window 5, +25%, baseline >= 200)
// ---------------------------------------------------------------------------

TEST(spike_exactly_increase_pct_fires) {  // >= 25%: 250 vs mean 200
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "200", "200", "200", "250"}), SPIKE),
             V{"2026-09-06 2"});
}

TEST(spike_just_below_increase_pct_does_not_fire) {
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "200", "200", "200", "249.99"}), SPIKE), V{});
}

TEST(spike_baseline_excludes_today) {
    // Baseline 09-01..09-05 has mean 200, and 255 >= 250, so it fires. If today
    // were wrongly included (09-02..09-06), the mean would be 211 and the
    // threshold 263.75, so it would not fire.
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "200", "200", "200", "255"}), SPIKE),
             V{"2026-09-06 2"});
}

TEST(spike_baseline_below_minimum_is_ignored) {
    CHECK_EQ(fired(HEADER + rows("/a", {"150", "150", "150", "150", "150", "400"}), SPIKE), V{});
}

TEST(spike_baseline_exactly_minimum_counts) {  // mean >= min_baseline_ms
    CHECK_EQ(fired(HEADER + rows("/a", {"190", "210", "200", "200", "200", "250"}), SPIKE),
             V{"2026-09-06 2"});
}

TEST(spike_needs_a_full_baseline_window) {
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "200", "200", "400"}), SPIKE), V{});
}

TEST(spike_gap_in_baseline_means_undefined) {
    // 09-03 missing: baselines for 09-06, 09-07, 09-08 all contain the gap.
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "", "200", "200", "400", "400", "400"}), SPIKE), V{});
}

TEST(spike_continuing_spike_fires_once) {
    // 09-07: baseline mean 220, 300 >= 275 is still true -> no new alert.
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "200", "200", "200", "300", "300"}), SPIKE),
             V{"2026-09-06 2"});
}

TEST(spike_fires_again_after_condition_clears) {
    // 09-07 is 200 (not a spike), 09-08 is 400 vs mean 220 -> new alert.
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "200", "200", "200", "300", "200", "400"}), SPIKE),
             (V{"2026-09-06 2", "2026-09-08 2"}));
}

TEST(spike_fractional_percent_compared_exactly) {
    std::string rule =
        R"([{"id":"2","endpoint":"/a","type":"pct_spike","window_days":2,"increase_pct":12.5,"min_baseline_ms":0}])";
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "225"}), rule), V{"2026-09-03 2"});
    CHECK_EQ(fired(HEADER + rows("/a", {"200", "200", "224.999"}), rule), V{});
}

// ---------------------------------------------------------------------------
// error_budget_burn  (window 3, mean > 0.1)
// ---------------------------------------------------------------------------

TEST(burn_mean_exactly_at_limit_does_not_fire) {
    // With double, 0.1 + 0.1 + 0.1 = 0.30000000000000004 > 0.3 and this would fire.
    CHECK_EQ(fired(HEADER + err_rows("/a", {"0.1", "0.1", "0.1"}), BURN), V{});
}

TEST(burn_mean_above_limit_fires_on_first_full_window) {
    CHECK_EQ(fired(HEADER + err_rows("/a", {"0.1", "0.1", "0.11"}), BURN), V{"2026-09-03 3"});
}

TEST(burn_needs_a_full_window) {
    CHECK_EQ(fired(HEADER + err_rows("/a", {"0.5", "0.5"}), BURN), V{});
}

TEST(burn_window_includes_today) {
    // Only today is high: (0 + 0 + 0.31) / 3 > 0.1 -> fires only if today is counted.
    CHECK_EQ(fired(HEADER + err_rows("/a", {"0", "0", "0.31"}), BURN), V{"2026-09-03 3"});
}

TEST(burn_fires_only_on_the_crossing_day) {
    CHECK_EQ(fired(HEADER + err_rows("/a", {"0.2", "0.2", "0.2", "0.2", "0.2"}), BURN), V{"2026-09-03 3"});
}

TEST(burn_fires_again_after_dropping_back) {
    std::string rule =
        R"([{"id":"3","endpoint":"/a","type":"error_budget_burn","window_days":1,"max_avg_error_rate":0.1}])";
    CHECK_EQ(fired(HEADER + err_rows("/a", {"0.2", "0.05", "0.2"}), rule), (V{"2026-09-01 3", "2026-09-03 3"}));
}

TEST(burn_gap_makes_window_undefined_and_rearms) {
    // 09-04 missing. Window for 09-05..09-06 contains the gap; 09-07 is full again
    // and above the limit, which counts as a new crossing.
    CHECK_EQ(fired(HEADER + rows("/a", {"1", "1", "1", "", "1", "1", "1"}, {"0.2", "0.2", "0.2", "", "0.2", "0.2", "0.2"}),
                   BURN),
             (V{"2026-09-03 3", "2026-09-07 3"}));
}

// ---------------------------------------------------------------------------
// p95_volatility  (window 4, range > 120)
// ---------------------------------------------------------------------------

TEST(volatility_range_exactly_max_does_not_fire) {
    CHECK_EQ(fired(HEADER + rows("/a", {"100", "220", "100", "100"}), VOL), V{});
}

TEST(volatility_range_above_max_fires) {
    CHECK_EQ(fired(HEADER + rows("/a", {"100", "221", "100", "100"}), VOL), V{"2026-09-04 4"});
}

TEST(volatility_needs_a_full_window) {
    CHECK_EQ(fired(HEADER + rows("/a", {"100", "300", "100"}), VOL), V{});
}

TEST(volatility_fires_once_while_spike_is_in_window) {
    // The 300 stays in the window until 09-05; on 09-06 the range drops to 0.
    CHECK_EQ(fired(HEADER + rows("/a", {"100", "300", "100", "100", "100", "100"}), VOL), V{"2026-09-04 4"});
}

// ---------------------------------------------------------------------------
// Several rules and endpoints
// ---------------------------------------------------------------------------

TEST(same_day_alerts_sorted_by_numeric_rule_id) {
    std::string rules = R"([
      {"id":"10","endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":1,"cooldown_days":0},
      {"id":"2","endpoint":"/a","type":"sla_breach","max_ms":200,"consecutive_days":1,"cooldown_days":0},
      {"id":"b","endpoint":"/a","type":"sla_breach","max_ms":100,"consecutive_days":1,"cooldown_days":0}
    ])";
    CHECK_EQ(fired(HEADER + rows("/a", {"310"}), rules), (V{"2026-09-01 2", "2026-09-01 10", "2026-09-01 b"}));
}

TEST(rules_only_see_their_own_endpoint) {
    std::string csv = HEADER + rows("/b", {"999", "999"}) + rows("/a", {"100", "100"});
    CHECK_EQ(fired(csv, SLA), V{});
}

TEST(endpoint_match_is_exact) {
    std::string csv = HEADER + rows("/a/", {"999", "999"}) + rows("/A", {"999", "999"});
    CHECK_EQ(fired(csv, SLA), V{});
}

TEST(rule_for_endpoint_without_data_produces_nothing) {
    CHECK_EQ(fired(HEADER + rows("/b", {"999", "999"}), SLA), V{});
}

TEST(integer_rule_id_is_accepted) {
    std::string rule = R"([{"id":7,"endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":1,"cooldown_days":0}])";
    CHECK_EQ(fired(HEADER + rows("/a", {"310"}), rule), V{"2026-09-01 7"});
}

TEST(rule_order_in_file_does_not_matter) {
    std::string reversed = R"([
  {"id": "4", "endpoint": "/v1/orders", "type": "p95_volatility", "window_days": 4, "max_range_ms": 120},
  {"id": "3", "endpoint": "/v1/payments", "type": "error_budget_burn", "window_days": 7, "max_avg_error_rate": 0.015},
  {"id": "2", "endpoint": "/v1/orders", "type": "pct_spike", "window_days": 5, "increase_pct": 25, "min_baseline_ms": 200},
  {"id": "1", "endpoint": "/v1/payments", "type": "sla_breach", "max_ms": 300, "consecutive_days": 2, "cooldown_days": 3}
])";
    CHECK_EQ(fired(SAMPLE_CSV, reversed), (V{"2026-09-03 1", "2026-09-06 2", "2026-09-07 3", "2026-09-09 4"}));
}

TEST(no_rules_no_output) {
    CHECK_EQ(fired(SAMPLE_CSV, "[]"), V{});
}

// ---------------------------------------------------------------------------
// Messy telemetry
// ---------------------------------------------------------------------------

TEST(row_order_does_not_matter) {
    std::string csv = HEADER + "2026-09-03,/a,310,0\n2026-09-01,/a,100,0\n2026-09-02,/a,310,0\n";
    CHECK_EQ(fired(csv, SLA), V{"2026-09-03 1"});
}

TEST(duplicate_day_keeps_first_row_and_warns) {
    std::string csv = HEADER + "2026-09-01,/a,310,0\n2026-09-01,/a,100,0\n2026-09-02,/a,310,0\n";
    CHECK_EQ(fired(csv, SLA), V{"2026-09-02 1"});
    CHECK(g_warnings.size() == 1 && g_warnings[0].find("duplicate") != std::string::npos);
}

TEST(bad_rows_are_skipped_with_a_warning_each) {
    std::string csv = HEADER +
                      "2026-09-01,/a,310,0\n"
                      "2026-13-01,/a,310,0\n"     // month 13
                      "2026-02-30,/a,310,0\n"     // no such day
                      "09/02/2026,/a,310,0\n"     // wrong date format
                      "2026-09-02,/a,abc,0\n"     // not a number
                      "2026-09-02,/a,-5,0\n"      // negative latency
                      "2026-09-02,/a,NaN,0\n"     // NaN
                      "2026-09-02,/a,310ms,0\n"   // unit suffix
                      "2026-09-02,/a,,0\n"        // empty
                      "2026-09-02,/a,310,1.5\n"   // error_rate above 1 (percent?)
                      "2026-09-02,/a,310,-0.1\n"  // negative rate
                      "2026-09-02,,310,0\n"       // empty endpoint
                      "2026-09-02,/a\n";          // too few columns
    // Every 09-02 row was bad, so 09-02 is a gap and there is no 2-day streak.
    CHECK_EQ(fired(csv, SLA), V{});
    CHECK(g_warnings.size() == 12);
}

TEST(skipped_row_does_not_block_a_valid_row_for_same_day) {
    std::string csv = HEADER + "2026-09-01,/a,310,0\n2026-09-02,/a,oops,0\n2026-09-02,/a,320,0\n";
    CHECK_EQ(fired(csv, SLA), V{"2026-09-02 1"});
}

TEST(bom_crlf_case_whitespace_reordered_and_extra_columns) {
    std::string csv =
        "\xEF\xBB\xBF" "Endpoint , ERROR_RATE,region,Date,P95_MS\r\n"
        " /a , 0 ,eu, 2026-09-01 , 310 \r\n"
        "\"/a\",0,eu,2026-09-02,\"320\"\r\n"
        "\r\n";
    CHECK_EQ(fired(csv, SLA), V{"2026-09-02 1"});
    CHECK(g_warnings.empty());
}

TEST(quoted_endpoint_with_comma) {
    std::string rule =
        R"([{"id":"1","endpoint":"/a,b","type":"sla_breach","max_ms":300,"consecutive_days":1,"cooldown_days":0}])";
    CHECK_EQ(fired(HEADER + "2026-09-01,\"/a,b\",310,0\n", rule), V{"2026-09-01 1"});
}

TEST(number_formats) {
    std::string csv = HEADER + "2026-09-01,/a,3.1e2,0\n2026-09-02,/a,+310.0,0.0\n";
    CHECK_EQ(fired(csv, SLA), V{"2026-09-02 1"});
}

TEST(empty_and_header_only_files_produce_nothing) {
    CHECK_EQ(fired("", SLA), V{});
    CHECK_EQ(fired(HEADER, SLA), V{});
    CHECK_EQ(fired("\n\n", SLA), V{});
}

TEST(missing_column_is_an_error) {
    CHECK_THROWS(parse_telemetry("date,endpoint,p95_ms\n2026-09-01,/a,1\n", [](const std::string&) {}),
                 "missing column(s): error_rate");
}

TEST(sparse_endpoint_far_apart_dates) {
    // Two rows a year apart: no streak, no full windows, no crash.
    std::string csv = HEADER + "2025-01-01,/a,999,1\n2026-01-01,/a,999,1\n";
    std::string all = R"([
      {"id":"1","endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":2,"cooldown_days":0},
      {"id":"2","endpoint":"/a","type":"pct_spike","window_days":1,"increase_pct":0,"min_baseline_ms":0},
      {"id":"3","endpoint":"/a","type":"error_budget_burn","window_days":2,"max_avg_error_rate":0.1},
      {"id":"4","endpoint":"/a","type":"p95_volatility","window_days":2,"max_range_ms":0}
    ])";
    CHECK_EQ(fired(csv, all), V{});
}

TEST(spike_zero_baseline_does_not_fire_on_zero_and_fires_on_positive) {
    std::string rule =
        R"([{"id":"2","endpoint":"/a","type":"pct_spike","window_days":2,"increase_pct":25,"min_baseline_ms":0}])";
    CHECK_EQ(fired(HEADER + rows("/a", {"0", "0", "0"}), rule), V{});
    CHECK_EQ(fired(HEADER + rows("/a", {"0", "0", "0.001"}), rule), V{"2026-09-03 2"});
}

TEST(volatility_sliding_overlap_fires_once_and_rearms_after_gap) {
    // Days 1..4: [100,250,100,100] -> range 150 > 120, fires on 09-04.
    // Day 5: 300 enters as 250 leaves, range [100,100,300] = 200 > 120 -> stays true, no re-fire.
    // Day 6: gap resets window -> 09-07..09-10 [100,260,100,100] fires again on 09-10.
    CHECK_EQ(fired(HEADER + rows("/a", {"100", "250", "100", "100", "300", "", "100", "260", "100", "100"}), VOL),
             (V{"2026-09-04 4", "2026-09-10 4"}));
}

TEST(csv_escaped_quotes_unclosed_quote_and_extra_columns) {
    std::string rule =
        R"([{"id":"1","endpoint":"/v1/\"q\"","type":"sla_breach","max_ms":300,"consecutive_days":1,"cooldown_days":0}])";
    std::string csv = HEADER +
                      "2026-09-01,\"/v1/\"\"q\"\"\",310,0\n"
                      "2026-09-02,/v1/\"q\",310,0,extra_col\n"  // too many columns -> skipped
                      "2026-09-03,\"/v1/unclosed,310,0\n";      // unclosed quote -> skipped
    CHECK_EQ(fired(csv, rule), V{"2026-09-01 1"});
    CHECK(g_warnings.size() == 2 &&
          g_warnings[0].find("too many columns") != std::string::npos &&
          g_warnings[1].find("unclosed quote") != std::string::npos);
}

TEST(header_duplicate_column_is_an_error) {
    CHECK_THROWS(parse_telemetry("date,endpoint,p95_ms,error_rate,p95_ms\n2026-09-01,/a,1,0,2\n",
                                 [](const std::string&) {}),
                 "duplicate column: p95_ms");
}

TEST(leap_day_non_leap_years_rejected) {
    std::string csv = HEADER + "2026-02-29,/a,310,0\n1900-02-29,/a,310,0\n2000-02-29,/a,310,0\n";
    std::string rule = R"([{"id":"1","endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":1,"cooldown_days":0}])";
    CHECK_EQ(fired(csv, rule), V{"2000-02-29 1"});
    CHECK(g_warnings.size() == 2);
}

TEST(sparse_extreme_date_span_and_large_window_are_fast) {
    std::string csv = HEADER + "0001-01-01,/a,999,1\n9999-12-31,/a,999,1\n";
    std::string rule = R"([
      {"id":"1","endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":2,"cooldown_days":0},
      {"id":"2","endpoint":"/a","type":"pct_spike","window_days":5000,"increase_pct":25,"min_baseline_ms":200},
      {"id":"3","endpoint":"/a","type":"error_budget_burn","window_days":5000,"max_avg_error_rate":0.1},
      {"id":"4","endpoint":"/a","type":"p95_volatility","window_days":5000,"max_range_ms":120}
    ])";
    CHECK_EQ(fired(csv, rule), V{});
}

// ---------------------------------------------------------------------------
// Bad rules files: the program refuses to guess
// ---------------------------------------------------------------------------

std::string one_rule(const std::string& body) { return "[{" + body + "}]"; }
const std::string BASE = R"("id":"1","endpoint":"/a","type":"sla_breach",)";

TEST(rules_validation) {
    CHECK_THROWS(parse_rules("{}"), "JSON array");
    CHECK_THROWS(parse_rules("[{\"id\":\"1\",}]"), "not valid JSON");
    CHECK_THROWS(parse_rules(""), "not valid JSON");
    CHECK_THROWS(parse_rules("[1]"), "must be a JSON object");
    CHECK_THROWS(parse_rules(one_rule(R"("endpoint":"/a","type":"sla_breach")")), "'id'");
    CHECK_THROWS(parse_rules(one_rule(R"("id":"1","type":"sla_breach")")), "'endpoint'");
    CHECK_THROWS(parse_rules(one_rule(R"("id":"1","endpoint":"/a","type":"latency")")), "unknown type 'latency'");
    CHECK_THROWS(parse_rules(one_rule(BASE + R"("max_ms":300,"consecutive_days":2)")), "'cooldown_days' must be a number");
    CHECK_THROWS(parse_rules(one_rule(BASE + R"("max_ms":"300","consecutive_days":2,"cooldown_days":3)")),
                 "'max_ms' must be a number");
    CHECK_THROWS(parse_rules(one_rule(BASE + R"("max_ms":300,"consecutive_days":0,"cooldown_days":3)")),
                 "'consecutive_days' must be >= 1");
    CHECK_THROWS(parse_rules(one_rule(BASE + R"("max_ms":300,"consecutive_days":2.5,"cooldown_days":3)")),
                 "whole number");
    CHECK_THROWS(parse_rules(one_rule(BASE + R"("max_ms":-1,"consecutive_days":2,"cooldown_days":3)")),
                 "must not be negative");
    CHECK_THROWS(parse_rules(one_rule(BASE + R"("max_ms":300,"consecutive_days":2,"cooldown_days":-1)")),
                 "'cooldown_days' must be >= 0");
    CHECK_THROWS(parse_rules(
                     R"([{"id":"1","endpoint":"/a","type":"p95_volatility","window_days":0,"max_range_ms":1}])"),
                 "'window_days' must be >= 1");
    CHECK_THROWS(parse_rules(
                     R"([{"id":"1","endpoint":"/a","type":"p95_volatility","window_days":4,"max_range_ms":1},
                         {"id":"1","endpoint":"/b","type":"p95_volatility","window_days":4,"max_range_ms":1}])"),
                 "duplicate rule id");
    CHECK_THROWS(parse_rules(one_rule(R"("id":-1,"endpoint":"/a","type":"sla_breach","max_ms":300,"consecutive_days":2,"cooldown_days":3)")),
                 "non-negative integer");
    CHECK_THROWS(parse_rules(one_rule(BASE + R"("max_ms":300,"max_ms":400,"consecutive_days":2,"cooldown_days":3)")),
                 "duplicate key 'max_ms'");
}

TEST(rules_accept_whole_number_written_as_decimal_and_bom) {
    std::string r = "\xEF\xBB\xBF" + one_rule(BASE + R"("max_ms":300,"consecutive_days":2.0,"cooldown_days":3)");
    CHECK_EQ(fired(HEADER + rows("/a", {"310", "310"}), r), V{"2026-09-02 1"});
}

// ---------------------------------------------------------------------------
// Number parsing and the command-line entry point
// ---------------------------------------------------------------------------

TEST(parse_fixed_values) {
    CHECK(parse_fixed("0.015") == 15000000LL);
    CHECK(parse_fixed("310") == 310 * SCALE);
    CHECK(parse_fixed("1e-3") == 1000000LL);
    CHECK(parse_fixed("0.0000000005") == 1LL);  // rounds half up at 9 decimals
    CHECK(!parse_fixed("inf") && !parse_fixed("1.2.3") && !parse_fixed("") && !parse_fixed("e5"));
    CHECK(!parse_fixed("99999999999999999999999"));  // too large
}

std::string write_temp(const std::string& name, const std::string& text) {
    std::ofstream(name, std::ios::binary) << text;
    return name;
}

TEST(run_end_to_end_and_exit_codes) {
    std::string csv = write_temp("test_tmp_telemetry.csv", SAMPLE_CSV);
    std::string rules = write_temp("test_tmp_rules.json", SAMPLE_RULES);
    std::string bad = write_temp("test_tmp_bad.json", "[{]");

    std::ostringstream out, err;
    CHECK(run({csv, rules}, out, err) == 0);
    CHECK(out.str() ==
          "2026-09-03  1  /v1/payments  sla_breach > 300ms (2d)\n"
          "2026-09-06  2  /v1/orders    pct_spike >= 25% (5d)\n"
          "2026-09-07  3  /v1/payments  error_budget_burn > 0.015 (7d)\n"
          "2026-09-09  4  /v1/orders    p95_volatility > 120ms (4d)\n");
    CHECK(err.str().empty());

    std::ostringstream o2, e2;
    CHECK(run({csv, bad}, o2, e2) == 2 && o2.str().empty() && e2.str().find("error:") == 0);
    std::ostringstream o3, e3;
    CHECK(run({"no_such_file.csv", rules}, o3, e3) == 2 && e3.str().find("cannot read telemetry") != std::string::npos);
    std::ostringstream o4, e4;
    CHECK(run({csv}, o4, e4) == 2 && e4.str().find("usage") != std::string::npos);

    std::string warn_csv = write_temp("test_tmp_warn.csv", HEADER + "2026-09-01,/a,bad,0\n");
    std::string warn_rules = write_temp("test_tmp_warn.json", SLA);
    std::ostringstream o5, e5;
    CHECK(run({warn_csv, warn_rules}, o5, e5) == 0 && o5.str().empty() &&
          e5.str().find("bad p95_ms") != std::string::npos &&
          e5.str().find("no telemetry for endpoint '/a'") != std::string::npos);

    std::remove(csv.c_str());
    std::remove(rules.c_str());
    std::remove(bad.c_str());
    std::remove(warn_csv.c_str());
    std::remove(warn_rules.c_str());
}

int main() {
    RUN(brief_example_exact_output);
    RUN(sla_exactly_max_is_not_a_breach);
    RUN(sla_fires_on_the_day_the_streak_reaches_length);
    RUN(sla_single_breach_day_is_not_enough);
    RUN(sla_ongoing_breach_fires_once);
    RUN(sla_new_breach_after_recovery_fires_when_cooldown_elapsed);
    RUN(sla_cooldown_suppresses_and_the_suppressed_breach_does_not_fire_later);
    RUN(sla_suppressed_alert_does_not_restart_the_cooldown);
    RUN(sla_consecutive_one_cooldown_zero);
    RUN(sla_missing_day_breaks_the_streak);
    RUN(sla_streak_across_month_and_year_end);
    RUN(spike_exactly_increase_pct_fires);
    RUN(spike_just_below_increase_pct_does_not_fire);
    RUN(spike_baseline_excludes_today);
    RUN(spike_baseline_below_minimum_is_ignored);
    RUN(spike_baseline_exactly_minimum_counts);
    RUN(spike_needs_a_full_baseline_window);
    RUN(spike_gap_in_baseline_means_undefined);
    RUN(spike_continuing_spike_fires_once);
    RUN(spike_fires_again_after_condition_clears);
    RUN(spike_fractional_percent_compared_exactly);
    RUN(burn_mean_exactly_at_limit_does_not_fire);
    RUN(burn_mean_above_limit_fires_on_first_full_window);
    RUN(burn_needs_a_full_window);
    RUN(burn_window_includes_today);
    RUN(burn_fires_only_on_the_crossing_day);
    RUN(burn_fires_again_after_dropping_back);
    RUN(burn_gap_makes_window_undefined_and_rearms);
    RUN(volatility_range_exactly_max_does_not_fire);
    RUN(volatility_range_above_max_fires);
    RUN(volatility_needs_a_full_window);
    RUN(volatility_fires_once_while_spike_is_in_window);
    RUN(same_day_alerts_sorted_by_numeric_rule_id);
    RUN(rules_only_see_their_own_endpoint);
    RUN(endpoint_match_is_exact);
    RUN(rule_for_endpoint_without_data_produces_nothing);
    RUN(integer_rule_id_is_accepted);
    RUN(rule_order_in_file_does_not_matter);
    RUN(no_rules_no_output);
    RUN(row_order_does_not_matter);
    RUN(duplicate_day_keeps_first_row_and_warns);
    RUN(bad_rows_are_skipped_with_a_warning_each);
    RUN(skipped_row_does_not_block_a_valid_row_for_same_day);
    RUN(bom_crlf_case_whitespace_reordered_and_extra_columns);
    RUN(quoted_endpoint_with_comma);
    RUN(number_formats);
    RUN(empty_and_header_only_files_produce_nothing);
    RUN(missing_column_is_an_error);
    RUN(sparse_endpoint_far_apart_dates);
    RUN(spike_zero_baseline_does_not_fire_on_zero_and_fires_on_positive);
    RUN(volatility_sliding_overlap_fires_once_and_rearms_after_gap);
    RUN(csv_escaped_quotes_unclosed_quote_and_extra_columns);
    RUN(header_duplicate_column_is_an_error);
    RUN(leap_day_non_leap_years_rejected);
    RUN(sparse_extreme_date_span_and_large_window_are_fast);
    RUN(rules_validation);
    RUN(rules_accept_whole_number_written_as_decimal_and_bom);
    RUN(parse_fixed_values);
    RUN(run_end_to_end_and_exit_codes);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
