#include "PlatformConfig.h"
#include <drogon/drogon.h>
#include <exception>

namespace magmapay::compliance {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

}  // namespace

drogon::Task<int64_t> configInt64(const drogon::orm::DbClientPtr& db,
                                  const std::string& key, int64_t fallback) {
    if (!db) co_return fallback;
    try {
        auto rows = co_await db->execSqlCoro(
            "SELECT value_text FROM platform_config WHERE key = $1", key);
        if (rows.empty()) co_return fallback;
        const std::string text = fieldStr(rows[0]["value_text"]);
        if (text.empty()) co_return fallback;
        co_return std::stoll(text);
    } catch (...) {
        co_return fallback;
    }
}

drogon::Task<std::string> configText(const drogon::orm::DbClientPtr& db,
                                     const std::string& key,
                                     const std::string& fallback) {
    if (!db) co_return fallback;
    try {
        auto rows = co_await db->execSqlCoro(
            "SELECT value_text FROM platform_config WHERE key = $1", key);
        if (rows.empty()) co_return fallback;
        const std::string text = fieldStr(rows[0]["value_text"]);
        co_return text.empty() ? fallback : text;
    } catch (...) {
        co_return fallback;
    }
}

drogon::Task<void> setConfig(const drogon::orm::DbClientPtr& db,
                             const std::string& key, const std::string& value,
                             const std::string& updatedBySubjectId) {
    if (!db) co_return;
    co_await db->execSqlCoro(
        "INSERT INTO platform_config (key, value_text, updated_by)"
        " VALUES ($1, $2, CASE WHEN $3 = '' THEN NULL ELSE $3::uuid END)"
        " ON CONFLICT (key) DO UPDATE SET value_text = EXCLUDED.value_text,"
        " updated_by = EXCLUDED.updated_by, updated_at = now()",
        key, value, updatedBySubjectId);
}

}  // namespace magmapay::compliance
