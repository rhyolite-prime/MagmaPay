#include "ReturnsCalc.h"
#include "../auth/Crypto.h"
#include <algorithm>
#include <cstdio>

namespace magmapay::compliance {
namespace {

void writeCanonical(const Json::Value& v, std::string& out) {
    switch (v.type()) {
        case Json::nullValue:
            out += "null";
            return;
        case Json::booleanValue:
            out += v.asBool() ? "true" : "false";
            return;
        case Json::intValue:
            out += std::to_string(v.asInt64());
            return;
        case Json::uintValue:
            out += std::to_string(v.asUInt64());
            return;
        case Json::realValue: {
            // Preserve integral doubles exactly ("5.0" -> "5") to avoid
            // float formatting drift between writers/readers.
            const double d = v.asDouble();
            const int64_t asInt = static_cast<int64_t>(d);
            if (static_cast<double>(asInt) == d) {
                out += std::to_string(asInt);
            } else {
                char buf[40];
                std::snprintf(buf, sizeof(buf), "%.10g", d);
                out += buf;
            }
            return;
        }
        case Json::stringValue: {
            Json::Value s(v.asString());
            Json::StreamWriterBuilder builder;
            builder["indentation"] = "";
            out += Json::writeString(builder, s);
            return;
        }
        case Json::arrayValue: {
            out += "[";
            bool first = true;
            for (const auto& el : v) {
                if (!first) out += ",";
                first = false;
                writeCanonical(el, out);
            }
            out += "]";
            return;
        }
        case Json::objectValue: {
            std::vector<std::string> keys = v.getMemberNames();
            std::sort(keys.begin(), keys.end());
            out += "{";
            bool first = true;
            for (const auto& k : keys) {
                if (!first) out += ",";
                first = false;
                Json::Value ks(k);
                Json::StreamWriterBuilder builder;
                builder["indentation"] = "";
                out += Json::writeString(builder, ks);
                out += ":";
                writeCanonical(v[k], out);
            }
            out += "}";
            return;
        }
        default:
            out += "null";
            return;
    }
}

}  // namespace

int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);           // [0,399]
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;  // [0,365]
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;           // [0,146096]
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void civilFromDays(int64_t z, int64_t& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);  // [0,146096]
    const unsigned yoe =
        (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;     // [0,399]
    y = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);  // [0,365]
    const unsigned mp = (5 * doy + 2) / 153;                       // [0,11]
    d = doy - (153 * mp + 2) / 5 + 1;                              // [1,31]
    m = mp + (mp < 10 ? 3 : -9);                                   // [1,12]
    y += m <= 2;
}

bool parseIsoDate(const std::string& text, int64_t& daysOut) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
    try {
        const int64_t y = std::stoll(text.substr(0, 4));
        const unsigned m = static_cast<unsigned>(std::stoul(text.substr(5, 2)));
        const unsigned d = static_cast<unsigned>(std::stoul(text.substr(8, 2)));
        if (m < 1 || m > 12 || d < 1 || d > 31) return false;
        daysOut = daysFromCivil(y, m, d);
        return true;
    } catch (...) {
        return false;
    }
}

std::string isoDateFromDays(int64_t days) {
    int64_t y = 0;
    unsigned m = 0, d = 0;
    civilFromDays(days, y, m, d);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02u",
                  static_cast<long long>(y), m, d);
    return buf;
}

int weekdayFromDays(int64_t days) {
    // 1970-01-01 was a Thursday (= 4 with Sunday=0).
    int64_t w = (days + 4) % 7;
    if (w < 0) w += 7;
    return static_cast<int>(w);
}

int daysInMonth(int64_t y, unsigned m) {
    static const int kDays[] = {31, 28, 31, 30, 31, 30,
                                31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 31;
    if (m != 2) return kDays[m - 1];
    const bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    return leap ? 29 : 28;
}

std::string dueDateFor(const std::string& cadence, const Json::Value& dueRule,
                       const std::string& periodStart,
                       const std::string& periodEnd) {
    (void)cadence;  // cadence selects period shape; the rule carries the offset
    (void)periodStart;
    int64_t endDays = 0;
    if (!parseIsoDate(periodEnd, endDays)) return periodEnd;

    int64_t due = endDays;
    bool hasRule = false;

    if (dueRule.isObject() && dueRule.isMember("day_of_month") &&
        dueRule["day_of_month"].isIntegral()) {
        hasRule = true;
        int64_t y = 0;
        unsigned m = 0, d = 0;
        civilFromDays(endDays, y, m, d);
        // First day of the month after the period-end month.
        int64_t ny = y;
        unsigned nm = m + 1;
        if (nm > 12) {
            nm = 1;
            ++ny;
        }
        int64_t want =
            static_cast<int64_t>(dueRule["day_of_month"].asInt());
        if (want < 1) want = 1;
        const int dim = daysInMonth(ny, nm);
        if (want > dim) want = dim;
        due = daysFromCivil(ny, nm, static_cast<unsigned>(want));
    } else if (dueRule.isObject() &&
               dueRule.isMember("days_after_period_end") &&
               dueRule["days_after_period_end"].isIntegral()) {
        hasRule = true;
        due = endDays + dueRule["days_after_period_end"].asInt64();
    }

    if (!hasRule) due = endDays + 1;

    if (dueRule.isObject() && dueRule.isMember("weekday") &&
        dueRule["weekday"].isIntegral()) {
        const int want = static_cast<int>(dueRule["weekday"].asInt());
        if (want >= 0 && want <= 6) {
            const int cur = weekdayFromDays(due);
            const int delta = (want - cur + 7) % 7;
            due += delta;
        }
    }
    return isoDateFromDays(due);
}

std::string canonicalJson(const Json::Value& value) {
    std::string out;
    writeCanonical(value, out);
    return out;
}

std::string snapshotChecksum(const Json::Value& snapshot) {
    return crypto::sha256Hex(canonicalJson(snapshot));
}

}  // namespace magmapay::compliance
