#include "ScreeningMatcher.h"
#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

namespace magmapay::compliance {
namespace {

std::vector<std::string> tokensOf(const std::string& normalized) {
    std::vector<std::string> out;
    std::istringstream iss(normalized);
    std::string tok;
    while (iss >> tok) out.push_back(tok);
    return out;
}

// Classic Wagner–Fischer edit distance (names are short; O(n*m) is fine).
int editDistance(const std::string& a, const std::string& b) {
    const std::size_t n = a.size();
    const std::size_t m = b.size();
    std::vector<int> prev(m + 1), cur(m + 1);
    for (std::size_t j = 0; j <= m; ++j) prev[j] = static_cast<int>(j);
    for (std::size_t i = 1; i <= n; ++i) {
        cur[0] = static_cast<int>(i);
        for (std::size_t j = 1; j <= m; ++j) {
            const int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        prev.swap(cur);
    }
    return prev[m];
}

}  // namespace

std::string normalizeScreeningName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    bool lastSpace = true;  // trims leading space
    for (const unsigned char c : raw) {
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::toupper(c)));
            lastSpace = false;
        } else if (!lastSpace) {
            out.push_back(' ');
            lastSpace = true;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

int nameSimilarityBps(const std::string& aNorm, const std::string& bNorm) {
    if (aNorm.empty() || bNorm.empty()) return 0;
    if (aNorm == bNorm) return 10000;

    const std::vector<std::string> aToks = tokensOf(aNorm);
    const std::vector<std::string> bToks = tokensOf(bNorm);
    const std::set<std::string> aSet(aToks.begin(), aToks.end());
    const std::set<std::string> bSet(bToks.begin(), bToks.end());

    // Token containment (handles dropped middle names / suffixes such as
    // "LTD"): every token of the shorter name appears in the longer.
    const bool aSubsetOfB =
        std::all_of(aSet.begin(), aSet.end(),
                    [&](const std::string& t) { return bSet.count(t) > 0; });
    const bool bSubsetOfA =
        std::all_of(bSet.begin(), bSet.end(),
                    [&](const std::string& t) { return aSet.count(t) > 0; });
    int best = (aSubsetOfB || bSubsetOfA) ? 9000 : 0;

    // Jaccard token overlap scaled to bps.
    std::size_t inter = 0;
    for (const auto& t : aSet) {
        if (bSet.count(t)) ++inter;
    }
    const std::size_t uni = aSet.size() + bSet.size() - inter;
    if (uni > 0) {
        const int jaccard =
            static_cast<int>(inter * 10000 / uni);
        best = std::max(best, jaccard);
    }

    // Levenshtein ratio on the full normalized strings (typo tolerance).
    const std::size_t maxLen = std::max(aNorm.size(), bNorm.size());
    if (maxLen > 0) {
        const int dist = editDistance(aNorm, bNorm);
        const int ratio = static_cast<int>(
            (static_cast<double>(maxLen - static_cast<std::size_t>(dist)) /
             static_cast<double>(maxLen)) *
            10000.0);
        best = std::max(best, ratio);
    }
    return std::min(best, 10000);
}

bool isPepSource(const std::string& source) {
    return source.rfind("PEP", 0) == 0;
}

ScreeningMatch screenCandidate(const std::vector<ScreeningEntry>& entries,
                               const std::string& candidateRaw) {
    ScreeningMatch best;
    const std::string candidate = normalizeScreeningName(candidateRaw);
    if (candidate.empty()) return best;
    for (const auto& entry : entries) {
        if (!entry.active) continue;
        std::vector<std::string> names{entry.name};
        names.insert(names.end(), entry.aliases.begin(), entry.aliases.end());
        for (const auto& n : names) {
            const std::string norm = normalizeScreeningName(n);
            const int score = nameSimilarityBps(candidate, norm);
            if (score >= 8500 && score > best.scoreBps) {
                best.matched = true;
                best.scoreBps = score;
                best.entryId = entry.id;
                best.source = entry.source;
                best.matchedName = n;
                best.kind = isPepSource(entry.source) ? "pep" : "sanctions";
            }
        }
    }
    return best;
}

}  // namespace magmapay::compliance
