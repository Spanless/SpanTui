#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spantui::sccache_launcher {

enum class BaseDirKind { Source, Binary };

struct BaseDirEntry {
    BaseDirKind kind = BaseDirKind::Source;
    std::string path;
};

inline bool isAsciiAlpha(char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline char toAsciiLower(char ch)
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

inline bool charsEqual(char lhs, char rhs, bool caseInsensitive)
{
    if (caseInsensitive) {
        return toAsciiLower(lhs) == toAsciiLower(rhs);
    }
    return lhs == rhs;
}

inline bool stringsEqual(std::string_view lhs, std::string_view rhs, bool caseInsensitive)
{
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        if (!charsEqual(lhs[i], rhs[i], caseInsensitive)) {
            return false;
        }
    }
    return true;
}

inline std::string normalizeForwardPath(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char ch = (raw[i] == '\\') ? '/' : raw[i];
        if (ch == '/' && !out.empty() && out.back() == '/') {
            // Preserve a leading UNC double-slash (//server/share), collapse all others.
            if (out.size() == 1 && i == 1) {
                out.push_back(ch);
            }
            continue;
        }
        out.push_back(ch);
    }
    while (out.size() > 1 && out.back() == '/') {
        if (out.size() == 3 && isAsciiAlpha(out[0]) && out[1] == ':') {
            break;
        }
        out.pop_back();
    }
    return out;
}

// Lexically collapses '.' and '..' segments on absolute paths (POSIX '/',
// Windows drive '[A-Za-z]:/', or UNC '//server/share/'). Relative paths are
// returned normalized without altering leading '..'.
inline std::string collapseLexicalPath(std::string_view raw)
{
    const std::string norm = normalizeForwardPath(raw);
    std::string_view root;
    std::size_t restStart = 0;

    if (norm.size() >= 3 && isAsciiAlpha(norm[0]) && norm[1] == ':' && norm[2] == '/') {
        root = std::string_view(norm).substr(0, 3);
        restStart = 3;
    } else if (norm.size() >= 2 && norm[0] == '/' && norm[1] == '/') {
        const std::size_t serverEnd = norm.find('/', 2);
        if (serverEnd == std::string::npos) {
            return norm;
        }
        const std::size_t shareEnd = norm.find('/', serverEnd + 1);
        if (shareEnd == std::string::npos) {
            return norm;
        }
        root = std::string_view(norm).substr(0, shareEnd + 1);
        restStart = shareEnd + 1;
    } else if (!norm.empty() && norm[0] == '/') {
        root = std::string_view(norm).substr(0, 1);
        restStart = 1;
    } else {
        return norm;
    }

    std::vector<std::string_view> segments;
    std::size_t pos = restStart;
    while (pos < norm.size()) {
        std::size_t slash = norm.find('/', pos);
        if (slash == std::string::npos) {
            slash = norm.size();
        }
        const std::string_view seg = std::string_view(norm).substr(pos, slash - pos);
        pos = (slash < norm.size()) ? slash + 1 : norm.size();

        if (seg.empty() || seg == ".") {
            continue;
        }
        if (seg == "..") {
            if (!segments.empty()) {
                segments.pop_back();
            }
            continue;
        }
        segments.push_back(seg);
    }

    std::string out;
    out.reserve(norm.size());
    out.append(root);
    for (std::size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) {
            out.push_back('/');
        }
        out.append(segments[i]);
    }
    return out;
}

inline std::string escapeDepfilePath(std::string_view path)
{
    std::string out;
    out.reserve(path.size());
    for (char ch : path) {
        if (ch == ' ' || ch == '#') {
            out.push_back('\\');
            out.push_back(ch);
        } else if (ch == '$') {
            out.push_back('$');
            out.push_back('$');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

inline std::vector<BaseDirEntry> parseBaseDirsFile(std::string_view text)
{
    std::vector<BaseDirEntry> entries;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t lineEnd = text.find('\n', pos);
        if (lineEnd == std::string_view::npos) {
            lineEnd = text.size();
        }
        std::string_view line = text.substr(pos, lineEnd - pos);
        pos = (lineEnd < text.size()) ? lineEnd + 1 : text.size();

        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        if (line.size() < 3 || line[1] != ' ') {
            continue;
        }
        BaseDirKind kind = BaseDirKind::Source;
        if (line[0] == 'S') {
            kind = BaseDirKind::Source;
        } else if (line[0] == 'B') {
            kind = BaseDirKind::Binary;
        } else {
            continue;
        }
        std::string_view rawPath = line.substr(2);
        while (!rawPath.empty() && (rawPath.front() == ' ' || rawPath.front() == '\t')) {
            rawPath.remove_prefix(1);
        }
        if (rawPath.empty()) {
            continue;
        }
        std::string normalized = collapseLexicalPath(rawPath);
        if (normalized.empty()) {
            continue;
        }
        const bool duplicate = std::any_of(entries.begin(), entries.end(), [&](const BaseDirEntry &existing) {
            return existing.kind == kind && existing.path == normalized;
        });
        if (!duplicate) {
            entries.push_back(BaseDirEntry{kind, std::move(normalized)});
        }
    }
    return entries;
}

namespace detail {

inline bool isDepWhitespace(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

inline bool isAbsoluteRawPath(std::string_view path)
{
    if (!path.empty() && path[0] == '/') {
        return true;
    }
    return path.size() >= 3 && isAsciiAlpha(path[0]) && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}

inline bool startsWithDirPrefix(std::string_view path, std::string_view dir, bool caseInsensitive)
{
    if (dir.empty() || path.size() <= dir.size()) {
        return false;
    }
    if (path[dir.size()] != '/') {
        return false;
    }
    return stringsEqual(path.substr(0, dir.size()), dir, caseInsensitive);
}

inline bool endsWithSuffix(std::string_view text, std::string_view suffix, bool caseInsensitive)
{
    if (suffix.empty() || text.size() <= suffix.size()) {
        return false;
    }
    return stringsEqual(text.substr(text.size() - suffix.size()), suffix, caseInsensitive);
}

inline std::optional<std::string> extractFirstPrerequisite(std::string_view depContent)
{
    // Locate the first rule separator ':' (skipping Windows drive letters like C:\ or C:/).
    std::size_t colon = std::string_view::npos;
    for (std::size_t i = 0; i < depContent.size(); ++i) {
        const char ch = depContent[i];
        if (ch == '\\' && i + 1 < depContent.size() && depContent[i + 1] == ' ') {
            ++i;
            continue;
        }
        if (ch == ':') {
            const bool isDriveColon = i >= 1 && isAsciiAlpha(depContent[i - 1])
                && (i == 1 || isDepWhitespace(depContent[i - 2])) && i + 1 < depContent.size()
                && (depContent[i + 1] == '/' || depContent[i + 1] == '\\');
            if (!isDriveColon) {
                colon = i;
                break;
            }
        }
    }
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }

    std::size_t pos = colon + 1;
    while (pos < depContent.size()) {
        if (isDepWhitespace(depContent[pos])) {
            ++pos;
            continue;
        }
        if (depContent[pos] == '\\' && pos + 1 < depContent.size()) {
            if (depContent[pos + 1] == '\n') {
                pos += 2;
                continue;
            }
            if (depContent[pos + 1] == '\r' && pos + 2 < depContent.size() && depContent[pos + 2] == '\n') {
                pos += 3;
                continue;
            }
        }
        break;
    }
    if (pos >= depContent.size()) {
        return std::nullopt;
    }

    std::string token;
    while (pos < depContent.size()) {
        const char ch = depContent[pos];
        if (ch == '\\' && pos + 1 < depContent.size()) {
            const char next = depContent[pos + 1];
            if (next == ' ' || next == '#') {
                token.push_back(next);
                pos += 2;
                continue;
            }
            if (next == '\n' || next == '\r') {
                break;
            }
        }
        if (ch == '$' && pos + 1 < depContent.size() && depContent[pos + 1] == '$') {
            token.push_back('$');
            pos += 2;
            continue;
        }
        if (isDepWhitespace(ch)) {
            break;
        }
        token.push_back(ch);
        ++pos;
    }
    if (token.empty()) {
        return std::nullopt;
    }
    return collapseLexicalPath(token);
}

} // namespace detail

inline std::optional<BaseDirEntry> deduceOriginFromDepfile(std::string_view depContent, std::string_view inputFile,
                                                           std::string_view sourceDir, std::string_view binaryDir,
                                                           bool caseInsensitive = false)
{
    if (inputFile.empty()) {
        return std::nullopt;
    }
    const std::string normInput = collapseLexicalPath(inputFile);
    const std::string normSource = collapseLexicalPath(sourceDir);
    const std::string normBinary = collapseLexicalPath(binaryDir);

    // Check the longer directory first so a binary tree nested inside the source
    // tree (e.g. <root>/target/build) is classified as Binary rather than Source.
    std::optional<BaseDirKind> kind;
    std::string_view currentDir;
    const bool binaryLonger = normBinary.size() >= normSource.size();
    if (binaryLonger) {
        if (detail::startsWithDirPrefix(normInput, normBinary, caseInsensitive)) {
            kind = BaseDirKind::Binary;
            currentDir = normBinary;
        } else if (detail::startsWithDirPrefix(normInput, normSource, caseInsensitive)) {
            kind = BaseDirKind::Source;
            currentDir = normSource;
        }
    } else {
        if (detail::startsWithDirPrefix(normInput, normSource, caseInsensitive)) {
            kind = BaseDirKind::Source;
            currentDir = normSource;
        } else if (detail::startsWithDirPrefix(normInput, normBinary, caseInsensitive)) {
            kind = BaseDirKind::Binary;
            currentDir = normBinary;
        }
    }
    if (!kind.has_value()) {
        return std::nullopt;
    }

    const std::string_view relSuffix = std::string_view(normInput).substr(currentDir.size());
    const std::optional<std::string> firstPrereq = detail::extractFirstPrerequisite(depContent);
    if (!firstPrereq.has_value()) {
        return std::nullopt;
    }
    if (!detail::endsWithSuffix(*firstPrereq, relSuffix, caseInsensitive)) {
        return std::nullopt;
    }
    const std::string origin =
        collapseLexicalPath(std::string_view(*firstPrereq).substr(0, firstPrereq->size() - relSuffix.size()));
    if (origin.empty() || stringsEqual(origin, currentDir, caseInsensitive)) {
        return std::nullopt;
    }
    return BaseDirEntry{*kind, origin};
}

inline bool rewriteDepfileContent(std::string_view depContent, std::string_view sourceDir, std::string_view binaryDir,
                                  std::string_view inputFile, const std::vector<BaseDirEntry> &entries,
                                  bool caseInsensitive, std::string *out)
{
    const std::string normSource = collapseLexicalPath(sourceDir);
    const std::string normBinary = collapseLexicalPath(binaryDir);

    struct Candidate {
        std::string prefix;
        std::string target;
    };

    std::vector<Candidate> candidates;
    candidates.reserve(entries.size() + 1);

    auto addCandidate = [&](const BaseDirEntry &entry) {
        const std::string normPrefix = collapseLexicalPath(entry.path);
        if (normPrefix.empty()) {
            return;
        }
        const std::string &target = (entry.kind == BaseDirKind::Source) ? normSource : normBinary;
        if (target.empty() || stringsEqual(normPrefix, target, caseInsensitive)) {
            return;
        }
        const bool alreadyPresent = std::any_of(candidates.begin(), candidates.end(), [&](const Candidate &c) {
            return stringsEqual(c.prefix, normPrefix, caseInsensitive);
        });
        if (!alreadyPresent) {
            candidates.push_back(Candidate{normPrefix, target});
        }
    };

    for (const BaseDirEntry &entry : entries) {
        addCandidate(entry);
    }
    if (const std::optional<BaseDirEntry> deduced =
            deduceOriginFromDepfile(depContent, inputFile, normSource, normBinary, caseInsensitive)) {
        addCandidate(*deduced);
    }

    if (candidates.empty()) {
        return false;
    }

    // Longest prefix first so nested build trees (<root>/target/build or <build>/release)
    // rewrite before their enclosing source/build roots.
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate &lhs, const Candidate &rhs) { return lhs.prefix.size() > rhs.prefix.size(); });

    std::string rewritten;
    rewritten.reserve(depContent.size() + 64);
    bool changed = false;

    std::size_t pos = 0;
    while (pos < depContent.size()) {
        const char ch = depContent[pos];
        if (detail::isDepWhitespace(ch) || ch == ':') {
            rewritten.push_back(ch);
            ++pos;
            continue;
        }
        if (ch == '\\' && pos + 1 < depContent.size() && (depContent[pos + 1] == '\n' || depContent[pos + 1] == '\r')) {
            rewritten.push_back(ch);
            ++pos;
            continue;
        }

        const std::size_t tokenStart = pos;
        std::string unescaped;
        while (pos < depContent.size()) {
            const char cur = depContent[pos];
            if (detail::isDepWhitespace(cur)) {
                break;
            }
            if (cur == '\\' && pos + 1 < depContent.size()) {
                const char next = depContent[pos + 1];
                if (next == ' ' || next == '#') {
                    unescaped.push_back(next);
                    pos += 2;
                    continue;
                }
                if (next == '\n' || next == '\r') {
                    break;
                }
            }
            if (cur == '$' && pos + 1 < depContent.size() && depContent[pos + 1] == '$') {
                unescaped.push_back('$');
                pos += 2;
                continue;
            }
            if (cur == ':') {
                const bool isDriveColon = (pos == tokenStart + 1) && isAsciiAlpha(depContent[tokenStart])
                    && pos + 1 < depContent.size() && (depContent[pos + 1] == '/' || depContent[pos + 1] == '\\');
                if (!isDriveColon) {
                    break;
                }
            }
            unescaped.push_back(cur);
            ++pos;
        }

        bool matched = false;
        if (detail::isAbsoluteRawPath(unescaped)) {
            const std::string collapsed = collapseLexicalPath(unescaped);
            for (const Candidate &cand : candidates) {
                if (detail::startsWithDirPrefix(collapsed, cand.prefix, caseInsensitive)) {
                    std::string replaced = cand.target;
                    replaced.append(std::string_view(collapsed).substr(cand.prefix.size()));
                    rewritten.append(escapeDepfilePath(replaced));
                    changed = true;
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            rewritten.append(depContent.substr(tokenStart, pos - tokenStart));
        }
    }

    if (!changed) {
        return false;
    }
    if (out != nullptr) {
        *out = std::move(rewritten);
    }
    return true;
}

// Formats a single argument according to the Win32 CRT CommandLineToArgvW
// quoting rules so CreateProcessW delivers the exact argv token.
inline std::wstring quoteWindowsArg(std::wstring_view arg)
{
    if (arg.empty()) {
        return L"\"\"";
    }
    const bool needsQuotes = arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
    if (!needsQuotes) {
        return std::wstring(arg);
    }

    std::wstring out;
    out.reserve(arg.size() + 4);
    out.push_back(L'"');

    for (std::size_t i = 0; i < arg.size();) {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++backslashes;
            ++i;
        }
        if (i == arg.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(arg[i]);
        }
        ++i;
    }

    out.push_back(L'"');
    return out;
}

} // namespace spantui::sccache_launcher
