#include "romm3ds/rom_match.hpp"

#include "romm3ds/storage.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace romm3ds {

namespace {

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string trimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string stripExtension(const std::string& name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos) return name;
    // Only strip plausible ROM/archive extensions (2..5 alnum chars) so titles like "v1.1" aren't truncated
    size_t extLen = name.size() - dot - 1;
    if (extLen >= 2 && extLen <= 5) {
        bool allAlnum = true;
        for (size_t i = dot + 1; i < name.size(); ++i) {
            if (!std::isalnum(static_cast<unsigned char>(name[i]))) {
                allAlnum = false;
                break;
            }
        }
        if (allAlnum) {
            std::string ext = toLowerAscii(name.substr(dot + 1));
            if (ext == "nds" || ext == "dsi" || ext == "srl" || ext == "zip" || ext == "7z" ||
                ext == "rar" || ext == "cia" || ext == "3ds" || ext == "cci" || ext == "cxi" ||
                ext == "gba" || ext == "gb" || ext == "gbc" || ext == "nes" || ext == "sfc" ||
                ext == "smc" || ext == "z64" || ext == "n64" || ext == "v64" || ext == "bin" ||
                ext == "iso" || ext == "chd" || ext == "cue" || ext == "wua" || ext == "rvz") {
                return name.substr(0, dot);
            }
        }
    }
    return name;
}

std::vector<std::string> tokenizeNormalizedTitle(const std::string& raw) {
    std::string clean = stripRomParenTags(raw);
    std::vector<std::string> tokens;
    std::string cur;
    auto flush = [&]() {
        if (!cur.empty()) {
            tokens.push_back(std::move(cur));
            cur.clear();
        }
    };
    for (size_t i = 0; i < clean.size(); ++i) {
        unsigned char uc = static_cast<unsigned char>(clean[i]);
        if (uc >= 'A' && uc <= 'Z') {
            cur.push_back(static_cast<char>(uc - 'A' + 'a'));
        } else if ((uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9')) {
            cur.push_back(static_cast<char>(uc));
        } else if (uc == '\'') {
            // Join contractions ("why'd" -> "whyd")
        } else if (uc == 0xC3 && i + 1 < clean.size()) {
            // Normalize UTF-8 Latin-1 accented letters ("Pokémon" -> "pokemon", "Café" -> "cafe", etc.)
            unsigned char b2 = static_cast<unsigned char>(clean[i + 1]);
            char mapped = 0;
            if ((b2 >= 0x80 && b2 <= 0x85) || (b2 >= 0xA0 && b2 <= 0xA5)) mapped = 'a';
            else if (b2 == 0x87 || b2 == 0xA7) mapped = 'c';
            else if ((b2 >= 0x88 && b2 <= 0x8B) || (b2 >= 0xA8 && b2 <= 0xAB)) mapped = 'e';
            else if ((b2 >= 0x8C && b2 <= 0x8F) || (b2 >= 0xAC && b2 <= 0xAF)) mapped = 'i';
            else if (b2 == 0x91 || b2 == 0xB1) mapped = 'n';
            else if ((b2 >= 0x92 && b2 <= 0x96) || b2 == 0x98 || (b2 >= 0xB2 && b2 <= 0xB6) || b2 == 0xB8) mapped = 'o';
            else if ((b2 >= 0x99 && b2 <= 0x9C) || (b2 >= 0xB9 && b2 <= 0xBC)) mapped = 'u';
            else if (b2 == 0x9D || b2 == 0xBD || b2 == 0xBF) mapped = 'y';
            if (mapped != 0) {
                cur.push_back(mapped);
                ++i;
            } else {
                flush();
                ++i;
            }
        } else if (uc == 0xE2 && i + 2 < clean.size() &&
                   static_cast<unsigned char>(clean[i + 1]) == 0x80 &&
                   (static_cast<unsigned char>(clean[i + 2]) == 0x98 ||
                    static_cast<unsigned char>(clean[i + 2]) == 0x99)) {
            // UTF-8 curly apostrophes (‘ / ’) -> join contractions just like ASCII '\''
            i += 2;
        } else {
            flush();
        }
    }
    flush();
    return tokens;
}

std::string joinTokens(const std::vector<std::string>& toks) {
    std::string s;
    for (const auto& t : toks) s += t;
    return s;
}

void classifyTagToken(const std::string& rawTok, RomFileTags& out) {
    std::string tok = trimAscii(toLowerAscii(rawTok));
    if (tok.empty()) return;

    // 1. Revision / Version tags: "rev 1", "rev1", "rev a", "v1.1", "ver 1.1", "version 2"
    if (tok.rfind("rev", 0) == 0) {
        std::string rest = trimAscii(tok.substr(3));
        if (!rest.empty() && (rest[0] == '.' || rest[0] == '-' || rest[0] == '_')) {
            rest = trimAscii(rest.substr(1));
        }
        if (!rest.empty()) {
            bool allAlnum = true;
            for (char c : rest) {
                if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.') { allAlnum = false; break; }
            }
            if (allAlnum) {
                if (rest != "0") out.revision = "rev" + rest;
                return;
            }
        }
    }
    if ((tok.size() >= 2 && tok[0] == 'v' && std::isdigit(static_cast<unsigned char>(tok[1]))) ||
        tok.rfind("ver ", 0) == 0 || tok.rfind("ver.", 0) == 0 || tok.rfind("version ", 0) == 0) {
        size_t pos = 1;
        if (tok.rfind("version ", 0) == 0) pos = 8;
        else if (tok.rfind("ver ", 0) == 0 || tok.rfind("ver.", 0) == 0) pos = 4;
        std::string rest = trimAscii(tok.substr(pos));
        if (!rest.empty() && std::isdigit(static_cast<unsigned char>(rest[0]))) {
            if (rest != "1.0" && rest != "1.00" && rest != "0") {
                out.revision = "v" + rest;
            }
            return;
        }
    }

    // 2. Variant / non-retail tags (Demo, Kiosk, Beta, Proto, Sample, Trial, Debug, Virtual Console, Hack...)
    auto addVariantIfFound = [&](const char* needle, const char* canonical) {
        if (tok == needle || tok.find(needle) != std::string::npos) {
            out.variants.insert(canonical);
        }
    };
    addVariantIfFound("kiosk", "kiosk");
    addVariantIfFound("demo", "demo");
    addVariantIfFound("beta", "beta");
    addVariantIfFound("proto", "proto");
    addVariantIfFound("sample", "sample");
    addVariantIfFound("trial", "trial");
    addVariantIfFound("taikenban", "demo");
    addVariantIfFound("debug", "debug");
    addVariantIfFound("preview", "preview");
    addVariantIfFound("promo", "promo");
    addVariantIfFound("not for resale", "nfr");
    if (tok == "nfr") out.variants.insert("nfr");
    addVariantIfFound("virtual console", "vc");
    addVariantIfFound("download play", "download_play");
    addVariantIfFound("distribution", "distribution");
    addVariantIfFound("competition", "competition");
    addVariantIfFound("prerelease", "prerelease");
    addVariantIfFound("pre-release", "prerelease");
    addVariantIfFound("aftermarket", "aftermarket");
    addVariantIfFound("unlicensed", "unlicensed");
    addVariantIfFound("homebrew", "homebrew");
    if (tok == "hack" || tok.find(" hack") != std::string::npos || tok.find("hack ") != std::string::npos) {
        out.variants.insert("hack");
    }
    if (tok == "alpha" || tok == "e3" || tok.find("e3 ") == 0) {
        out.variants.insert("proto");
    }

    // 3. Region tags (No-Intro & GoodTools conventions)
    if (tok == "usa" || tok == "u" || tok == "us") out.regions.insert("usa");
    else if (tok == "europe" || tok == "eur" || tok == "e" || tok == "eu") out.regions.insert("europe");
    else if (tok == "japan" || tok == "jpn" || tok == "j" || tok == "jp") out.regions.insert("japan");
    else if (tok == "world" || tok == "w") out.regions.insert("world");
    else if (tok == "korea" || tok == "kor" || tok == "k") out.regions.insert("korea");
    else if (tok == "australia" || tok == "aus" || tok == "a") out.regions.insert("australia");
    else if (tok == "france" || tok == "f") out.regions.insert("france");
    else if (tok == "germany" || tok == "g") out.regions.insert("germany");
    else if (tok == "spain" || tok == "s") out.regions.insert("spain");
    else if (tok == "italy" || tok == "i") out.regions.insert("italy");
    else if (tok == "china" || tok == "ch") out.regions.insert("china");
    else if (tok == "taiwan" || tok == "tw") out.regions.insert("taiwan");
    else if (tok == "brazil" || tok == "br") out.regions.insert("brazil");
    else if (tok == "canada" || tok == "ca") out.regions.insert("canada");
    else if (tok == "uk" || tok == "united kingdom") out.regions.insert("uk");
    else if (tok == "netherlands" || tok == "nl") out.regions.insert("netherlands");
    else if (tok == "sweden" || tok == "sw") out.regions.insert("sweden");
    else if (tok == "asia") out.regions.insert("asia");
}

bool regionsOverlap(const std::set<std::string>& a, const std::set<std::string>& b) {
    if (a.count("world") || b.count("world")) return true;
    for (const auto& r : a) {
        if (b.count(r)) return true;
    }
    return false;
}

} // namespace

std::string stripRomParenTags(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    int depthP = 0, depthB = 0;
    for (char c : raw) {
        if (c == '(') { ++depthP; continue; }
        if (c == ')' && depthP > 0) { --depthP; continue; }
        if (c == '[') { ++depthB; continue; }
        if (c == ']' && depthB > 0) { --depthB; continue; }
        if (depthP == 0 && depthB == 0) out.push_back(c);
    }
    return out;
}

RomFileTags extractRomFileTags(const std::string& raw) {
    RomFileTags tags;
    std::string cur;
    int depthP = 0, depthB = 0;

    auto flushGroup = [&]() {
        if (cur.empty()) return;
        tags.hasAnyTags = true;
        // Split comma-separated tokens inside a single group, e.g. "(USA, Europe)"
        size_t start = 0;
        while (start <= cur.size()) {
            size_t comma = cur.find(',', start);
            std::string part = (comma == std::string::npos) ? cur.substr(start) : cur.substr(start, comma - start);
            classifyTagToken(part, tags);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        cur.clear();
    };

    for (char c : raw) {
        if (c == '(') {
            if (depthP == 0 && depthB == 0) cur.clear();
            else cur.push_back(c);
            ++depthP;
        } else if (c == ')' && depthP > 0) {
            --depthP;
            if (depthP == 0 && depthB == 0) flushGroup();
            else cur.push_back(c);
        } else if (c == '[') {
            if (depthP == 0 && depthB == 0) cur.clear();
            else cur.push_back(c);
            ++depthB;
        } else if (c == ']' && depthB > 0) {
            --depthB;
            if (depthP == 0 && depthB == 0) flushGroup();
            else cur.push_back(c);
        } else if (depthP > 0 || depthB > 0) {
            cur.push_back(c);
        }
    }
    return tags;
}

static bool isDistinctiveEditionOrNumberToken(const std::string& tok) {
    if (tok.empty()) return false;
    bool allDigits = true;
    for (unsigned char c : tok) {
        if (!std::isdigit(c)) { allDigits = false; break; }
    }
    if (allDigits) return true;
    // Roman numerals & sequel/paired-edition distinguishers that separate distinct games/saves
    return tok == "ii" || tok == "iii" || tok == "iv" || tok == "vi" || tok == "vii" ||
           tok == "viii" || tok == "ix" || tok == "xi" || tok == "xii" ||
           tok == "dx" || tok == "ultra" || tok == "plus" || tok == "2d" || tok == "3d" ||
           tok == "hd" || tok == "ex" || tok == "x" || tok == "y" ||
           tok == "apocalypse" || tok == "ultimate" || tok == "deluxe" ||
           tok == "overclocked" || tok == "reloaded" || tok == "remastered" || tok == "definitive" ||
           tok == "red" || tok == "blue" || tok == "yellow" || tok == "green" ||
           tok == "gold" || tok == "silver" || tok == "crystal" ||
           tok == "ruby" || tok == "sapphire" || tok == "emerald" ||
           tok == "diamond" || tok == "pearl" || tok == "platinum" ||
           tok == "black" || tok == "white" || tok == "sun" || tok == "moon" ||
           tok == "omega" || tok == "alpha" || tok == "heartgold" || tok == "soulsilver" ||
           tok == "birthright" || tok == "conquest" || tok == "revelation" ||
           tok == "time" || tok == "darkness" || tok == "sky" ||
           tok == "pegasus" || tok == "leo" || tok == "dragon" ||
           tok == "ninja" || tok == "saurian" || tok == "joker" ||
           tok == "demo" || tok == "trial" || tok == "kiosk" ||
           tok == "beta" || tok == "proto" || tok == "sample";
}

float scoreRomTitleSimilarity(const std::string& titleA, const std::string& titleB) {
    if (titleA.empty() || titleB.empty()) return 0.0f;
    auto tA = tokenizeNormalizedTitle(titleA);
    auto tB = tokenizeNormalizedTitle(titleB);
    if (tA.empty() || tB.empty()) return 0.0f;

    std::string jA = joinTokens(tA);
    std::string jB = joinTokens(tB);
    if (jA == jB) return 1.0f;

    // Reject sequel / paired-edition mismatches ("Pokemon Black" vs "Pokemon Black 2",
    // "Explorers of Time" vs "Explorers of Darkness", "Devil Survivor" vs "Devil Survivor Overclocked", etc.)
    std::set<std::string> sigA, sigB;
    for (const auto& t : tA) if (isDistinctiveEditionOrNumberToken(t)) sigA.insert(t);
    for (const auto& t : tB) if (isDistinctiveEditionOrNumberToken(t)) sigB.insert(t);
    if (sigA != sigB) return 0.0f;

    // Deduplicate tokens before computing overlap so repeated words cannot inflate scores > 1.0
    std::set<std::string> setA(tA.begin(), tA.end());
    std::set<std::string> setB(tB.begin(), tB.end());
    if (setA == setB) return 0.98f;

    size_t matches = 0;
    for (const auto& a : setA) {
        if (setB.count(a) > 0) ++matches;
    }
    size_t minSz = std::min(setA.size(), setB.size());
    size_t maxSz = std::max(setA.size(), setB.size());
    if (matches == 0) return 0.0f;
    float jaccard = static_cast<float>(matches) / static_cast<float>(maxSz);

    // Ordered token-subsequence match (only after sequel/edition parity passed!):
    // handles leading/middle omissions like "The Legend of Zelda" vs "Legend of Zelda",
    // "Pokemon Black 2" vs "Pokemon - Black Version 2", and shortened SMDH titles,
    // while strictly rejecting 1-word substitutions (paired editions!).
    const auto& shorter = (tA.size() <= tB.size()) ? tA : tB;
    const auto& longer  = (tA.size() <= tB.size()) ? tB : tA;
    bool isOrderedSubseq = (shorter.size() >= 2 && shorter.size() < longer.size());
    if (isOrderedSubseq) {
        size_t si = 0;
        for (const auto& lt : longer) {
            if (si < shorter.size() && lt == shorter[si]) ++si;
        }
        isOrderedSubseq = (si == shorter.size());
    }
    if (isOrderedSubseq && matches == minSz && jaccard >= 0.65f) {
        return 0.88f + 0.08f * jaccard;
    }
    return 0.0f;
}

float scoreNdsRomMatch(
    const std::string& romTitle,
    const std::string& romFsName,
    const std::string& localFileStem,
    const std::string& localHeaderTitle
) {
    if (localFileStem.empty()) return 0.0f;

    std::string wantStem = stripExtension(romFsName);
    std::string lowWantStem = toLowerAscii(wantStem);
    std::string lowSanitizedStem = toLowerAscii(StorageManager::sanitizeFileName(wantStem));
    std::string lowLocalStem = toLowerAscii(localFileStem);

    // Tier 1: Exact filename stem match (case-insensitive or sanitized)
    if (!lowWantStem.empty() &&
        (lowLocalStem == lowWantStem || (!lowSanitizedStem.empty() && lowLocalStem == lowSanitizedStem))) {
        return 2.00f;
    }

    // Extract variant/region/revision tags from both sides
    RomFileTags romTags = extractRomFileTags(wantStem.empty() ? romTitle : wantStem);
    // Also pick up variant words in romTitle if fsName was empty (e.g. "Game (Demo)")
    if (wantStem.empty()) {
        // already parsed romTitle
    } else if (romTags.variants.empty()) {
        RomFileTags titleTags = extractRomFileTags(romTitle);
        romTags.variants.insert(titleTags.variants.begin(), titleTags.variants.end());
    }
    RomFileTags localTags = extractRomFileTags(localFileStem);

    // Hard Rule A: Never match across Demo / Kiosk / Beta / Proto / Sample / Trial / Hack / VC boundaries!
    if (romTags.variants != localTags.variants) {
        return 0.0f;
    }

    // Hard Rule B: If both sides specify regions, they must overlap (or include World)
    bool regionMatched = false;
    if (!romTags.regions.empty() && !localTags.regions.empty()) {
        if (!regionsOverlap(romTags.regions, localTags.regions)) {
            return 0.0f;
        }
        regionMatched = true;
    }

    // Hard Rule C: Revision compatibility
    bool revisionMatched = false;
    if (!romTags.revision.empty() && !localTags.revision.empty()) {
        if (romTags.revision != localTags.revision) {
            return 0.0f;
        }
        revisionMatched = true;
    } else if (romTags.revision != localTags.revision) {
        // One side has an explicit revision (e.g. Rev 1) and the other does not.
        // If BOTH sides carry No-Intro region tags (e.g. "(USA) (Rev 1)" vs "(USA)"),
        // treat them as distinct releases so Rev 0 never hijacks Rev 1 (or vice versa)!
        if (!romTags.regions.empty() && !localTags.regions.empty()) {
            return 0.0f;
        }
    }

    float s1 = scoreRomTitleSimilarity(romTitle, localFileStem);
    float s2 = wantStem.empty() ? 0.0f : scoreRomTitleSimilarity(wantStem, localFileStem);
    float s3 = localHeaderTitle.size() >= 4 ? scoreRomTitleSimilarity(romTitle, localHeaderTitle) : 0.0f;
    float sim = std::max(s1, std::max(s2, s3));
    if (sim < 0.80f) return 0.0f;

    float bonus = 0.0f;
    if (regionMatched) bonus += 0.08f;
    if (revisionMatched) bonus += 0.15f;
    else if (romTags.revision.empty() && localTags.revision.empty()) bonus += 0.05f;

    return sim + bonus;
}

bool are3dsVariantTagsCompatible(
    const std::string& romTitle,
    const std::string& romFsName,
    const std::string& smdhShortTitle,
    const std::string& smdhLongTitle
) {
    // Unstripped whole-word demo/special check (preserves parenthesized "(Demo)" in SMDH AND
    // catches unparenthesized "Demo"/"Trial"/"Kiosk" in RomM names while never false-matching "Trials"/"Demon"!)
    auto hasSpecialWholeWord = [](const std::string& text) -> bool {
        std::string cur;
        auto checkCur = [&]() -> bool {
            if (cur.empty()) return false;
            bool match = (cur == "demo" || cur == "trial" || cur == "preview" ||
                          cur == "kiosk" || cur == "taikenban" || cur == "beta" ||
                          cur == "proto" || cur == "prototype" || cur == "sample");
            cur.clear();
            return match;
        };
        for (unsigned char uc : text) {
            if (uc >= 'A' && uc <= 'Z') cur.push_back(static_cast<char>(uc - 'A' + 'a'));
            else if ((uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9')) cur.push_back(static_cast<char>(uc));
            else if (checkCur()) return true;
        }
        return checkCur();
    };

    std::string wantStem = stripExtension(romFsName);
    RomFileTags romTags = extractRomFileTags(wantStem.empty() ? romTitle : wantStem);
    if (!wantStem.empty()) {
        RomFileTags tTags = extractRomFileTags(romTitle);
        romTags.variants.insert(tTags.variants.begin(), tTags.variants.end());
    }
    RomFileTags smdhTags = extractRomFileTags(smdhShortTitle + " " + smdhLongTitle);

    bool romIsSpecial = !romTags.variants.empty() ||
                        hasSpecialWholeWord(romTitle) ||
                        hasSpecialWholeWord(wantStem);
    bool smdhIsDemo   = !smdhTags.variants.empty() ||
                        hasSpecialWholeWord(smdhShortTitle) ||
                        hasSpecialWholeWord(smdhLongTitle);

    if (romIsSpecial && !smdhIsDemo) return false;
    if (smdhIsDemo && !romIsSpecial) return false;
    return true;
}

float regionBonusFor3dsProductCode(
    const std::string& romFsName,
    const std::string& productCode
) {
    if (productCode.size() < 10) return 0.0f;
    char regCode = static_cast<char>(std::toupper(static_cast<unsigned char>(productCode[9])));
    std::string wantRegion;
    if (regCode == 'E') wantRegion = "usa";
    else if (regCode == 'P') wantRegion = "europe";
    else if (regCode == 'J') wantRegion = "japan";
    else if (regCode == 'K') wantRegion = "korea";
    else if (regCode == 'A') wantRegion = "world";
    else return 0.0f;

    RomFileTags tags = extractRomFileTags(stripExtension(romFsName));
    if (tags.regions.empty()) return 0.0f;
    if (tags.regions.count(wantRegion) || tags.regions.count("world") || wantRegion == "world") {
        return 0.10f;
    }
    return -0.10f;
}

} // namespace romm3ds
