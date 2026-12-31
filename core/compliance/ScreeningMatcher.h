#pragma once

#include <string>
#include <vector>

namespace magmapay::compliance {

// Pure sanctions/PEP name matching (FR-16.2). Kept free of DB/Drogon types
// so it is unit-testable and reusable by every screening call site.

struct ScreeningEntry {
    std::string id;
    std::string source;      // OFAC|UN|EU|LOCAL|TEST|PEP... (PEP* = flagged, not blocked)
    std::string entryType;   // individual|entity
    std::string name;
    std::vector<std::string> aliases;
    bool active = true;
};

struct ScreeningMatch {
    bool matched = false;
    int scoreBps = 0;             // 0..10000 similarity of the best candidate
    std::string entryId;
    std::string source;
    std::string matchedName;      // entry name or alias that matched
    std::string kind;             // "sanctions" | "pep" (when matched)
};

// Uppercase, punctuation -> space, collapse whitespace, trim.
std::string normalizeScreeningName(const std::string& raw);

// Similarity in basis points (10000 = identical) between two already
// normalized names: exact / token-containment / token-overlap /
// Levenshtein ratio, best of those signals.
int nameSimilarityBps(const std::string& aNorm, const std::string& bNorm);

// Best match of `candidateRaw` against the active entries (>= 8500 bps).
ScreeningMatch screenCandidate(const std::vector<ScreeningEntry>& entries,
                               const std::string& candidateRaw);

bool isPepSource(const std::string& source);

}  // namespace magmapay::compliance
