// API Latency SLA Monitor
//
// Build:  g++ -std=c++17 -O2 -o alerts alerts.cpp
// Run:    ./alerts telemetry.csv rules.json
//
// Reads daily per-endpoint telemetry (CSV) and SLA rules (JSON) and prints the
// alerts that fired, ordered by date then rule id. Bad telemetry rows are
// skipped with a warning on stderr. A bad rules file, a telemetry header
// without the required columns, or an unreadable file stops the program with
// exit code 2.
//
// Numbers are stored as fixed-point integers (units of 1e-9) and every rule
// comparison is rearranged so that it needs no division. Thresholds are
// therefore compared exactly. Example: three days of error_rate 0.1 against a
// 0.1 limit has a mean of exactly 0.1, which is not "above" the limit. With
// double the sum is 0.30000000000000004 and the rule would fire by mistake.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifndef __SIZEOF_INT128__
#error "This program needs a compiler with __int128 (GCC or Clang)."
#endif

using i64 = long long;
using i128 = __int128;

constexpr i64 SCALE = 1000000000LL;          // 1.0 is stored as 1'000'000'000
constexpr i64 MAX_P95 = 1000000000LL * SCALE; // 1e9 ms; larger values are treated as garbage
constexpr i64 MAX_DAYS = 10000;               // upper limit for any day-count parameter

struct InputError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using Warn = std::function<void(const std::string&)>;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Parses a decimal number ("310", "0.015", "-2.5", "3.1e2") into units of 1e-9,
// rounding half up beyond 9 decimal places. Returns nullopt for anything else
// ("", "abc", "12ms", "NaN", "inf", "1.2.3") or a value too large for int64.
std::optional<i64> parse_fixed(const std::string& s) {
    size_t i = 0, n = s.size();
    bool neg = false;
    if (i < n && (s[i] == '+' || s[i] == '-')) {
        neg = s[i] == '-';
        ++i;
    }
    i128 digits = 0;   // significant digits, without the decimal point
    int sig = 0;       // how many significant digits are in `digits`
    int frac = 0;      // digits after the decimal point that are in `digits` (or are leading zeros)
    int dropped = 0;   // integer-part digits beyond 30 significant digits, not stored
    bool any = false, dot = false;
    for (; i < n; ++i) {
        char c = s[i];
        if (is_digit(c)) {
            any = true;
            if (sig >= 30) {  // beyond any useful precision: drop, keep the magnitude
                if (!dot) ++dropped;
                continue;
            }
            if (dot) ++frac;
            if (digits == 0 && c == '0') continue;  // leading zero
            digits = digits * 10 + (c - '0');
            ++sig;
        } else if (c == '.' && !dot) {
            dot = true;
        } else {
            break;
        }
    }
    if (!any) return std::nullopt;
    int exp = 0;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        bool eneg = false;
        if (i < n && (s[i] == '+' || s[i] == '-')) {
            eneg = s[i] == '-';
            ++i;
        }
        if (i >= n) return std::nullopt;
        for (; i < n; ++i) {
            if (!is_digit(s[i]) || exp > 100000) return std::nullopt;
            exp = exp * 10 + (s[i] - '0');
        }
        if (eneg) exp = -exp;
    }
    if (i != n) return std::nullopt;

    const i128 limit = std::numeric_limits<i64>::max();
    int p = exp - frac + dropped + 9;  // value = digits * 10^p in units of 1e-9
    i128 v = digits;
    if (v != 0 && p >= 0) {
        for (int k = 0; k < p; ++k) {
            v *= 10;
            if (v > limit) return std::nullopt;
        }
    } else if (p < 0) {
        int q = -p;
        if (q > 38) {
            v = 0;  // digits < 10^30, so the value is below 1e-9 / 2
        } else {
            i128 pw = 1;
            for (int k = 0; k < q; ++k) pw *= 10;
            v = (v + pw / 2) / pw;
        }
    }
    if (v > limit) return std::nullopt;
    i64 r = (i64)v;
    return neg ? -r : r;
}

// Dates are handled as day numbers (days since 1970-01-01) so that "the next
// day" is just +1, across month ends, year ends and leap days.
// Algorithms from Howard Hinnant, "chrono-Compatible Low-Level Date Algorithms".
i64 days_from_civil(i64 y, unsigned m, unsigned d) {
    y -= m <= 2;
    const i64 era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (i64)doe - 719468;
}

std::string format_date(i64 z) {
    z += 719468;
    const i64 era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    const i64 y = (i64)yoe + era * 400 + (m <= 2);
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04lld-%02u-%02u", y, m, d);
    return buf;
}

// Strict YYYY-MM-DD with a real calendar date (rejects 2026-02-30, 2026-9-1).
std::optional<i64> parse_date(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return std::nullopt;
    for (int k : {0, 1, 2, 3, 5, 6, 8, 9})
        if (!is_digit(s[k])) return std::nullopt;
    int y = std::stoi(s.substr(0, 4)), m = std::stoi(s.substr(5, 2)), d = std::stoi(s.substr(8, 2));
    static const int month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (y < 1 || m < 1 || m > 12 || d < 1) return std::nullopt;
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    int dim = month_days[m - 1] + (m == 2 && leap ? 1 : 0);
    if (d > dim) return std::nullopt;
    return days_from_civil(y, (unsigned)m, (unsigned)d);
}

std::string read_file(const std::string& path, const std::string& what) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw InputError("cannot read " + what + " file: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void strip_bom(std::string& text) {
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);  // Excel-style UTF-8 BOM
}

// ---------------------------------------------------------------------------
// Telemetry (CSV)
// ---------------------------------------------------------------------------

struct Row {
    i64 p95;  // fixed-point ms
    i64 err;  // fixed-point fraction 0..1
};
using Series = std::map<i64, Row>;              // day number -> row, kept sorted by date
using Telemetry = std::map<std::string, Series>;  // endpoint -> series

struct CsvRecord {
    int line;  // line number where the record starts
    std::vector<std::string> fields;
    bool unclosed_quote = false;
};

// RFC 4180 style: quoted fields, "" inside quotes, LF / CRLF / CR line ends.
std::vector<CsvRecord> parse_csv(const std::string& text) {
    std::vector<CsvRecord> out;
    std::vector<std::string> fields;
    std::string field;
    bool in_quotes = false;
    int line = 1, start_line = 1;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (in_quotes) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    field += '"';
                    ++i;
                } else {
                    in_quotes = false;
                }
            } else {
                if (c == '\n') ++line;
                field += c;
            }
        } else if (c == '"' && trim(field).empty()) {
            field.clear();
            in_quotes = true;
        } else if (c == ',') {
            fields.push_back(field);
            field.clear();
        } else if (c == '\n' || c == '\r') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            fields.push_back(field);
            field.clear();
            out.push_back({start_line, fields, false});
            fields.clear();
            start_line = ++line;
        } else {
            field += c;
        }
    }
    if (!field.empty() || !fields.empty() || in_quotes) {
        fields.push_back(field);
        out.push_back({start_line, fields, in_quotes});
    }
    return out;
}

bool is_blank(const std::vector<std::string>& fields) {
    for (const auto& f : fields)
        if (!trim(f).empty()) return false;
    return true;
}

const char* const REQUIRED_COLUMNS[] = {"date", "endpoint", "p95_ms", "error_rate"};

Telemetry parse_telemetry(std::string text, const Warn& warn) {
    strip_bom(text);
    std::vector<CsvRecord> records = parse_csv(text);
    Telemetry data;
    size_t r = 0;
    while (r < records.size() && is_blank(records[r].fields)) ++r;
    if (r == records.size()) return data;  // empty file: nothing to report

    // Header: columns are found by name (any order, any case, extra columns ignored).
    if (records[r].unclosed_quote) throw InputError("telemetry header has an unclosed quote");
    std::vector<std::string> header;
    for (const auto& h : records[r].fields) header.push_back(lower(trim(h)));
    std::map<std::string, size_t> col;
    std::string missing;
    for (const char* name : REQUIRED_COLUMNS) {
        size_t count = (size_t)std::count(header.begin(), header.end(), name);
        if (count == 0)
            missing += (missing.empty() ? "" : ", ") + std::string(name);
        else if (count > 1)
            throw InputError(std::string("telemetry header has duplicate column: ") + name);
        else
            col[name] = (size_t)(std::find(header.begin(), header.end(), name) - header.begin());
    }
    if (!missing.empty()) throw InputError("telemetry header is missing column(s): " + missing);
    size_t needed = 0;
    for (const auto& kv : col) needed = std::max(needed, kv.second + 1);

    for (++r; r < records.size(); ++r) {
        const CsvRecord& rec = records[r];
        if (is_blank(rec.fields) && !rec.unclosed_quote) continue;
        const std::string where = "line " + std::to_string(rec.line) + ": ";
        if (rec.unclosed_quote) {
            warn(where + "unclosed quote, skipped");
            continue;
        }
        if (rec.fields.size() < needed) {
            warn(where + "too few columns, skipped");
            continue;
        }
        if (rec.fields.size() > header.size()) {
            warn(where + "too many columns, skipped");
            continue;
        }
        const std::string date_s = trim(rec.fields[col.at("date")]);
        const std::string endpoint = trim(rec.fields[col.at("endpoint")]);
        const std::string p95_s = trim(rec.fields[col.at("p95_ms")]);
        const std::string err_s = trim(rec.fields[col.at("error_rate")]);

        std::optional<i64> day = parse_date(date_s);
        if (!day) {
            warn(where + "bad date '" + date_s + "', skipped");
            continue;
        }
        if (endpoint.empty()) {
            warn(where + "empty endpoint, skipped");
            continue;
        }
        std::optional<i64> p95 = parse_fixed(p95_s);
        if (!p95 || *p95 < 0 || *p95 > MAX_P95) {
            warn(where + "bad p95_ms '" + p95_s + "', skipped");
            continue;
        }
        std::optional<i64> err = parse_fixed(err_s);
        if (!err || *err < 0 || *err > SCALE) {
            warn(where + "bad error_rate '" + err_s + "' (expected a fraction 0..1), skipped");
            continue;
        }
        Series& series = data[endpoint];
        if (series.count(*day)) {
            warn(where + "duplicate row for " + endpoint + " on " + date_s + ", kept the first one");
            continue;
        }
        series[*day] = Row{*p95, *err};
    }
    return data;
}

// ---------------------------------------------------------------------------
// Rules (JSON). A minimal parser so the program needs no libraries.
// ---------------------------------------------------------------------------

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    std::string text;  // the string value, or the number exactly as written
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;

    const Json* get(const std::string& key) const {  // a repeated key: the last one wins
        const Json* found = nullptr;
        for (const auto& m : members)
            if (m.first == key) found = &m.second;
        return found;
    }
};

void append_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += (char)cp;
    } else if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    Json parse() {
        skip_ws();
        Json v = value();
        skip_ws();
        if (pos_ != s_.size()) fail("unexpected trailing characters");
        return v;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;
    int depth_ = 0;

    [[noreturn]] void fail(const std::string& msg) {
        throw InputError("rules file is not valid JSON: " + msg + " at offset " + std::to_string(pos_));
    }
    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    void skip_ws() {
        while (pos_ < s_.size() && std::strchr(" \t\r\n", s_[pos_]) && s_[pos_] != '\0') ++pos_;
    }
    bool consume(char c) {
        if (peek() == c && pos_ < s_.size()) {
            ++pos_;
            return true;
        }
        return false;
    }
    bool literal(const char* word) {
        size_t n = std::strlen(word);
        if (s_.compare(pos_, n, word) == 0) {
            pos_ += n;
            return true;
        }
        return false;
    }

    Json value() {
        if (pos_ >= s_.size()) fail("unexpected end of input");
        char c = s_[pos_];
        if (c == '{') return object();
        if (c == '[') return array();
        if (c == '"') {
            Json j;
            j.type = Json::String;
            j.text = string();
            return j;
        }
        if (c == '-' || is_digit(c)) return number();
        Json j;
        if (literal("true") || literal("false")) {
            j.type = Json::Bool;
            return j;
        }
        if (literal("null")) return j;
        fail("unexpected character");
    }

    Json object() {
        if (++depth_ > 100) fail("nesting too deep");
        ++pos_;  // '{'
        Json j;
        j.type = Json::Object;
        skip_ws();
        if (!consume('}')) {
            for (;;) {
                skip_ws();
                if (peek() != '"' || pos_ >= s_.size()) fail("expected a string key");
                std::string key = string();
                skip_ws();
                if (!consume(':')) fail("expected ':'");
                skip_ws();
                Json v = value();
                j.members.emplace_back(key, std::move(v));
                skip_ws();
                if (consume(',')) continue;
                if (consume('}')) break;
                fail("expected ',' or '}'");
            }
        }
        --depth_;
        return j;
    }

    Json array() {
        if (++depth_ > 100) fail("nesting too deep");
        ++pos_;  // '['
        Json j;
        j.type = Json::Array;
        skip_ws();
        if (!consume(']')) {
            for (;;) {
                skip_ws();
                j.items.push_back(value());
                skip_ws();
                if (consume(',')) continue;
                if (consume(']')) break;
                fail("expected ',' or ']'");
            }
        }
        --depth_;
        return j;
    }

    unsigned hex4() {
        if (pos_ + 4 > s_.size()) fail("bad \\u escape");
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else fail("bad \\u escape");
        }
        return v;
    }

    std::string string() {
        ++pos_;  // opening quote
        std::string out;
        for (;;) {
            if (pos_ >= s_.size()) fail("unterminated string");
            char c = s_[pos_++];
            if (c == '"') return out;
            if ((unsigned char)c < 0x20) fail("control character in string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size()) fail("unterminated string");
            char e = s_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = hex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (!(literal("\\u"))) fail("bad surrogate pair");
                        unsigned lo = hex4();
                        if (lo < 0xDC00 || lo > 0xDFFF) fail("bad surrogate pair");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        fail("bad surrogate pair");
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: fail("bad escape");
            }
        }
    }

    Json number() {  // JSON grammar: -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?
        size_t start = pos_;
        consume('-');
        if (peek() == '0') ++pos_;
        else if (is_digit(peek())) while (is_digit(peek())) ++pos_;
        else fail("bad number");
        if (peek() == '.') {
            ++pos_;
            if (!is_digit(peek())) fail("bad number");
            while (is_digit(peek())) ++pos_;
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            if (!is_digit(peek())) fail("bad number");
            while (is_digit(peek())) ++pos_;
        }
        Json j;
        j.type = Json::Number;
        j.text = s_.substr(start, pos_ - start);
        return j;
    }
};

struct Rule {
    std::string id, endpoint, type;
    std::map<std::string, i64> num;          // parameter -> fixed-point value
    std::map<std::string, std::string> raw;  // parameter -> number as written (for output)

    i64 val(const std::string& k) const { return num.at(k); }
    i64 days(const std::string& k) const { return num.at(k) / SCALE; }
};

struct ParamSpec {
    const char* name;
    bool whole;  // a day count: whole number in [min, max]
    i64 min;     // day counts only
    i64 max;     // day counts: in days; other params: in plain units, 0 = no limit
};

// Rule type -> required parameters.
const std::map<std::string, std::vector<ParamSpec>> RULE_PARAMS = {
    {"sla_breach",
     {{"max_ms", false, 0, 0}, {"consecutive_days", true, 1, MAX_DAYS}, {"cooldown_days", true, 0, MAX_DAYS}}},
    {"pct_spike",
     {{"window_days", true, 1, MAX_DAYS}, {"increase_pct", false, 0, 1000000}, {"min_baseline_ms", false, 0, 0}}},
    {"error_budget_burn", {{"window_days", true, 1, MAX_DAYS}, {"max_avg_error_rate", false, 0, 0}}},
    {"p95_volatility", {{"window_days", true, 1, MAX_DAYS}, {"max_range_ms", false, 0, 0}}},
};

std::vector<Rule> parse_rules(std::string text) {
    strip_bom(text);
    Json root = JsonParser(text).parse();
    if (root.type != Json::Array) throw InputError("rules file must contain a JSON array of rules");

    std::vector<Rule> rules;
    std::set<std::string> ids;
    for (size_t n = 0; n < root.items.size(); ++n) {
        const Json& j = root.items[n];
        std::string where = "rule #" + std::to_string(n + 1);
        if (j.type != Json::Object) throw InputError(where + ": must be a JSON object");
        std::set<std::string> keys;
        for (const auto& m : j.members)
            if (!keys.insert(m.first).second) throw InputError(where + ": duplicate key '" + m.first + "'");
        Rule rule;

        const Json* id = j.get("id");
        if (id && id->type == Json::String && !trim(id->text).empty())
            rule.id = trim(id->text);
        else if (id && id->type == Json::Number && !id->text.empty() && id->text[0] != '-' &&
                 id->text.find_first_of(".eE") == std::string::npos)
            rule.id = id->text;
        else
            throw InputError(where + ": 'id' must be a non-empty string or non-negative integer");
        where = "rule id " + rule.id;
        if (!ids.insert(rule.id).second) throw InputError(where + ": duplicate rule id");

        const Json* ep = j.get("endpoint");
        if (!ep || ep->type != Json::String || trim(ep->text).empty())
            throw InputError(where + ": 'endpoint' must be a non-empty string");
        rule.endpoint = trim(ep->text);

        const Json* type = j.get("type");
        auto spec = (type && type->type == Json::String) ? RULE_PARAMS.find(type->text) : RULE_PARAMS.end();
        if (spec == RULE_PARAMS.end()) {
            std::string names;
            for (const auto& kv : RULE_PARAMS) names += (names.empty() ? "" : ", ") + kv.first;
            std::string got = (type && type->type == Json::String) ? "'" + type->text + "'" : "(missing)";
            throw InputError(where + ": unknown type " + got + " (expected one of " + names + ")");
        }
        rule.type = spec->first;

        for (const ParamSpec& p : spec->second) {
            const std::string pn = std::string("'") + p.name + "'";
            const Json* v = j.get(p.name);
            if (!v || v->type != Json::Number) throw InputError(where + ": " + pn + " must be a number");
            std::optional<i64> x = parse_fixed(v->text);
            if (!x) throw InputError(where + ": " + pn + " is out of range");
            if (p.whole) {
                if (*x % SCALE != 0) throw InputError(where + ": " + pn + " must be a whole number");
                i64 d = *x / SCALE;
                if (d < p.min) throw InputError(where + ": " + pn + " must be >= " + std::to_string(p.min));
                if (d > p.max) throw InputError(where + ": " + pn + " must be <= " + std::to_string(p.max));
            } else {
                if (*x < 0) throw InputError(where + ": " + pn + " must not be negative");
                if (p.max && *x > p.max * SCALE)
                    throw InputError(where + ": " + pn + " must be <= " + std::to_string(p.max));
            }
            rule.num[p.name] = *x;
            rule.raw[p.name] = v->text;
        }
        rules.push_back(rule);
    }
    return rules;
}

// ---------------------------------------------------------------------------
// Rule evaluation. Each evaluator takes one endpoint's series and returns the
// days on which the rule fired.
//
// We walk every calendar day from the endpoint's first to its last day of
// data. A day with no row (or a skipped bad row) is unknown: it breaks a
// breach streak, and any window that contains it is incomplete, so a windowed
// rule is undefined (does not fire) on that day.
// ---------------------------------------------------------------------------

using Days = std::vector<i64>;

// Calls `fn(start_day, run)` for each maximal run of consecutive calendar days
// in `s`. A missing day ends the current run, breaking any streak or window.
template <typename Fn>
void for_each_run(const Series& s, Fn&& fn) {
    std::vector<Row> run;
    i64 start = 0;
    for (const auto& kv : s) {
        if (!run.empty() && kv.first != start + (i64)run.size()) {
            fn(start, run);
            run.clear();
        }
        if (run.empty()) start = kv.first;
        run.push_back(kv.second);
    }
    if (!run.empty()) fn(start, run);
}

Days eval_sla_breach(const Series& s, const Rule& r) {
    Days fired;
    const i64 max_ms = r.val("max_ms"), need = r.days("consecutive_days"), cooldown = r.days("cooldown_days");
    std::optional<i64> last_fired;
    for_each_run(s, [&](i64 start, const std::vector<Row>& run) {
        i64 streak = 0;
        for (size_t i = 0; i < run.size(); ++i) {
            i64 d = start + (i64)i;
            streak = (run[i].p95 > max_ms) ? streak + 1 : 0;
            // Only the day the streak first reaches `need` can fire, so a breach
            // that was already going on the day before never fires again.
            if (streak == need && (!last_fired || d - *last_fired >= cooldown)) {
                fired.push_back(d);
                last_fired = d;
            }
        }
    });
    return fired;
}

Days eval_pct_spike(const Series& s, const Rule& r) {
    const i64 n = r.days("window_days"), pct = r.val("increase_pct"), min_base = r.val("min_baseline_ms");
    Days fired;
    for_each_run(s, [&](i64 start, const std::vector<Row>& run) {
        i128 total = 0;  // sum of the trailing `n` baseline days, excluding today
        bool was_true = false;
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
    });
    return fired;
}

Days eval_error_budget_burn(const Series& s, const Rule& r) {
    const i64 n = r.days("window_days"), max_avg = r.val("max_avg_error_rate");
    Days fired;
    for_each_run(s, [&](i64 start, const std::vector<Row>& run) {
        i128 total = 0;
        bool was_true = false;
        for (size_t i = 0; i < run.size(); ++i) {
            total += run[i].err;
            if (i + 1 >= (size_t)n) {
                bool now_true = total > (i128)max_avg * n;  // mean > max  <=>  total > max * n
                if (now_true && !was_true) fired.push_back(start + (i64)i);
                was_true = now_true;
                total -= run[i + 1 - (size_t)n].err;
            }
        }
    });
    return fired;
}

Days eval_p95_volatility(const Series& s, const Rule& r) {
    const i64 n = r.days("window_days"), max_range = r.val("max_range_ms");
    Days fired;
    for_each_run(s, [&](i64 start, const std::vector<Row>& run) {
        std::deque<size_t> min_dq, max_dq;
        bool was_true = false;
        for (size_t i = 0; i < run.size(); ++i) {
            i64 p = run[i].p95;
            while (!min_dq.empty() && run[min_dq.back()].p95 >= p) min_dq.pop_back();
            min_dq.push_back(i);
            while (!max_dq.empty() && run[max_dq.back()].p95 <= p) max_dq.pop_back();
            max_dq.push_back(i);
            if (i + 1 >= (size_t)n) {
                size_t win_start = i + 1 - (size_t)n;
                if (min_dq.front() < win_start) min_dq.pop_front();
                if (max_dq.front() < win_start) max_dq.pop_front();
                i64 lo = run[min_dq.front()].p95;
                i64 hi = run[max_dq.front()].p95;
                bool now_true = hi - lo > max_range;
                if (now_true && !was_true) fired.push_back(start + (i64)i);
                was_true = now_true;
            }
        }
    });
    return fired;
}

const std::map<std::string, Days (*)(const Series&, const Rule&)> EVALUATORS = {
    {"sla_breach", eval_sla_breach},
    {"pct_spike", eval_pct_spike},
    {"error_budget_burn", eval_error_budget_burn},
    {"p95_volatility", eval_p95_volatility},
};

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------

struct Alert {
    i64 day;
    const Rule* rule;
};

// Numeric ids sort as numbers ("2" before "10"); other ids sort as text, after them.
bool id_less(const std::string& a, const std::string& b) {
    auto numeric = [](const std::string& s) {
        return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
    };
    bool na = numeric(a), nb = numeric(b);
    if (na != nb) return na;
    if (na) {
        std::string sa = a.substr(std::min(a.find_first_not_of('0'), a.size()));
        std::string sb = b.substr(std::min(b.find_first_not_of('0'), b.size()));
        if (sa.size() != sb.size()) return sa.size() < sb.size();
        if (sa != sb) return sa < sb;
    }
    return a < b;
}

std::vector<Alert> find_alerts(const Telemetry& telemetry, const std::vector<Rule>& rules) {
    static const Series no_data;
    std::vector<Alert> alerts;
    for (const Rule& r : rules) {
        auto it = telemetry.find(r.endpoint);
        const Series& s = it == telemetry.end() ? no_data : it->second;
        for (i64 d : EVALUATORS.at(r.type)(s, r)) alerts.push_back({d, &r});
    }
    std::sort(alerts.begin(), alerts.end(), [](const Alert& a, const Alert& b) {
        if (a.day != b.day) return a.day < b.day;
        return id_less(a.rule->id, b.rule->id);
    });
    return alerts;
}

std::string describe(const Rule& r) {
    if (r.type == "sla_breach")
        return "sla_breach > " + r.raw.at("max_ms") + "ms (" + std::to_string(r.days("consecutive_days")) + "d)";
    std::string window = " (" + std::to_string(r.days("window_days")) + "d)";
    if (r.type == "pct_spike") return "pct_spike >= " + r.raw.at("increase_pct") + "%" + window;
    if (r.type == "error_budget_burn") return "error_budget_burn > " + r.raw.at("max_avg_error_rate") + window;
    return "p95_volatility > " + r.raw.at("max_range_ms") + "ms" + window;
}

std::vector<std::string> format_alerts(const std::vector<Alert>& alerts) {
    size_t id_w = 0, ep_w = 0;
    for (const Alert& a : alerts) {
        id_w = std::max(id_w, a.rule->id.size());
        ep_w = std::max(ep_w, a.rule->endpoint.size());
    }
    auto pad = [](const std::string& s, size_t w) { return s + std::string(w - s.size(), ' '); };
    std::vector<std::string> lines;
    for (const Alert& a : alerts)
        lines.push_back(format_date(a.day) + "  " + pad(a.rule->id, id_w) + "  " + pad(a.rule->endpoint, ep_w) +
                        "  " + describe(*a.rule));
    return lines;
}

int run(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    if (args.size() != 2) {
        err << "usage: alerts telemetry.csv rules.json\n";
        return 2;
    }
    Warn warn = [&](const std::string& msg) { err << "warning: " << msg << "\n"; };
    try {
        std::vector<Rule> rules = parse_rules(read_file(args[1], "rules"));
        Telemetry telemetry = parse_telemetry(read_file(args[0], "telemetry"), warn);
        for (const Rule& r : rules)
            if (!telemetry.count(r.endpoint))
                warn("rule id " + r.id + ": no telemetry for endpoint '" + r.endpoint + "'");
        for (const std::string& line : format_alerts(find_alerts(telemetry, rules))) out << line << "\n";
    } catch (const InputError& e) {
        err << "error: " << e.what() << "\n";
        return 2;
    }
    return 0;
}

#ifndef ALERTS_NO_MAIN
int main(int argc, char** argv) {
    return run(std::vector<std::string>(argv + 1, argv + argc), std::cout, std::cerr);
}
#endif
