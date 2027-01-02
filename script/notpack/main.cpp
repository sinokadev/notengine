#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <knot/archive.h>
#include <knot/vfs.h>

#include "scene_asset_path.h"

namespace {

namespace fs = std::filesystem;

void printUsage() {
    std::cout << "Usage:\n"
              << "  notpack pack --root <dir> --out <file.notpak> [--prefix <subpath>] [--exclude <glob>...] "
                 "[--manifest <json>] [--strict-case]\n"
              << "  notpack verify <file.notpak>\n"
              << "  notpack list <file.notpak>\n"
              << "  notpack extract <file.notpak> --out <dir>\n";
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool matchGlob(std::string_view pattern, std::string_view text) {
    std::size_t pi = 0;
    std::size_t ti = 0;
    std::size_t starIdx = std::string_view::npos;
    std::size_t matchIdx = 0;

    while (ti < text.size()) {
        if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pattern.size() && pattern[pi] == '*') {
            starIdx = pi++;
            matchIdx = ti;
        } else if (starIdx != std::string_view::npos) {
            pi = starIdx + 1;
            ti = ++matchIdx;
        } else {
            return false;
        }
    }
    while (pi < pattern.size() && pattern[pi] == '*') {
        ++pi;
    }
    return pi == pattern.size();
}

bool isExcluded(std::string_view relPath, const std::vector<std::string>& patterns) {
    const std::string_view filename = [&]() {
        const auto pos = relPath.rfind('/');
        return pos == std::string_view::npos ? relPath : relPath.substr(pos + 1);
    }();

    for (const auto& pat : patterns) {
        if (matchGlob(pat, relPath) || matchGlob(pat, filename)) {
            return true;
        }
        if (pat == ".git/**" && (relPath == ".git" || relPath.starts_with(".git/"))) {
            return true;
        }
    }
    return false;
}

knot::Result<std::vector<std::string>> parseManifestPaths(const fs::path& manifestPath) {
    std::ifstream in(manifestPath);
    if (!in.is_open()) {
        return std::unexpected(
            knot::make_error(knot::ErrorCode::NotFound, "Failed to open manifest: " + manifestPath.string()));
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> paths;

    // Minimal JSON string-array extractor: expects ["path1", "path2", ...] or {"files": ["..."]}.
    std::size_t pos = content.find('[');
    if (pos == std::string::npos) {
        return std::unexpected(
            knot::make_error(knot::ErrorCode::ParseFailed, "Manifest does not contain a JSON array"));
    }
    const std::size_t end = content.find(']', pos);
    if (end == std::string::npos) {
        return std::unexpected(knot::make_error(knot::ErrorCode::ParseFailed, "Unterminated JSON array in manifest"));
    }

    ++pos;
    while (pos < end) {
        const std::size_t q1 = content.find('"', pos);
        if (q1 == std::string::npos || q1 >= end) {
            break;
        }
        const std::size_t q2 = content.find('"', q1 + 1);
        if (q2 == std::string::npos || q2 >= end) {
            return std::unexpected(
                knot::make_error(knot::ErrorCode::ParseFailed, "Unterminated string in manifest"));
        }
        paths.push_back(content.substr(q1 + 1, q2 - q1 - 1));
        pos = q2 + 1;
    }
    return paths;
}

int cmdPack(int argc, char** argv) {
    fs::path rootDir;
    fs::path outPath;
    fs::path manifestPath;
    std::string prefix;
    bool strictCase = false;
    std::vector<std::string> excludes = {".git/**", "*.tmp", ".DS_Store", "Thumbs.db"};

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--root" && i + 1 < argc) {
            rootDir = argv[++i];
        } else if (arg == "--out" && i + 1 < argc) {
            outPath = argv[++i];
        } else if (arg == "--prefix" && i + 1 < argc) {
            prefix = argv[++i];
        } else if (arg == "--exclude" && i + 1 < argc) {
            excludes.emplace_back(argv[++i]);
        } else if (arg == "--manifest" && i + 1 < argc) {
            manifestPath = argv[++i];
        } else if (arg == "--strict-case") {
            strictCase = true;
        } else {
            std::cerr << "[ERROR] Unknown or incomplete argument: " << arg << '\n';
            return 1;
        }
    }

    if (rootDir.empty() || outPath.empty()) {
        std::cerr << "[ERROR] pack requires --root <dir> and --out <file.notpak>\n";
        return 1;
    }

    std::vector<std::pair<std::string, fs::path>> files;
    std::error_code ec;

    if (!manifestPath.empty()) {
        const auto listed = parseManifestPaths(manifestPath);
        if (!listed) {
            std::cerr << "[ERROR] " << listed.error().message << '\n';
            return 1;
        }
        for (const auto& entry : *listed) {
            const auto norm = knot::Vfs::normalizePath(entry);
            if (!norm || *norm == "/") {
                std::cerr << "[ERROR] Invalid manifest entry path: " << entry << '\n';
                return 1;
            }
            const std::string rel = norm->substr(1);
            const auto contained = knot::resolveContained(rel, rootDir, rootDir, true);
            if (!contained) {
                std::cerr << "[ERROR] Manifest entry missing or escapes root: " << entry << '\n';
                return 1;
            }
            files.emplace_back(rel, *contained);
        }
    } else {
        if (!fs::is_directory(rootDir, ec) || ec) {
            std::cerr << "[ERROR] Root directory not found: " << rootDir << '\n';
            return 1;
        }
        for (fs::recursive_directory_iterator it(rootDir, ec); it != fs::recursive_directory_iterator();
             it.increment(ec)) {
            if (ec) {
                std::cerr << "[ERROR] Error traversing directory: " << ec.message() << '\n';
                return 1;
            }
            if (it->is_symlink(ec) || !it->is_regular_file(ec)) {
                continue;
            }
            const fs::path relFs = fs::relative(it->path(), rootDir, ec);
            if (ec) {
                continue;
            }
            const std::string rel = relFs.generic_string();
            if (isExcluded(rel, excludes)) {
                continue;
            }
            files.emplace_back(rel, it->path());
        }
    }

    knot::ArchiveWriter writer;
    std::unordered_map<std::string, std::string> lowerMap;

    for (const auto& [rel, fullPath] : files) {
        std::string archiveRel = prefix.empty() ? rel : (prefix + "/" + rel);
        const auto norm = knot::Vfs::normalizePath(archiveRel);
        if (!norm || *norm == "/") {
            std::cerr << "[ERROR] Invalid archive entry path: " << archiveRel << '\n';
            return 1;
        }
        archiveRel = norm->substr(1);

        const std::string lower = toLowerAscii(archiveRel);
        if (const auto it = lowerMap.find(lower); it != lowerMap.end() && it->second != archiveRel) {
            if (strictCase) {
                std::cerr << "[ERROR] Case-insensitive path collision: '" << it->second << "' vs '" << archiveRel
                          << "'\n";
                return 1;
            }
            std::cerr << "[WARN] Case-insensitive path collision: '" << it->second << "' vs '" << archiveRel
                      << "'\n";
        } else {
            lowerMap.emplace(lower, archiveRel);
        }

        if (const auto res = writer.addFile(archiveRel, fullPath); !res) {
            std::cerr << "[ERROR] " << res.error().message << '\n';
            return 1;
        }
    }

    if (const auto res = writer.writeToFile(outPath); !res) {
        std::cerr << "[ERROR] " << res.error().message << '\n';
        return 1;
    }

    std::cout << "Packed " << writer.entryCount() << " entries into " << outPath.string() << '\n';
    return 0;
}

int cmdVerify(const fs::path& archivePath) {
    auto backend = knot::ArchiveBackend::open(archivePath);
    if (!backend) {
        std::cerr << "[ERROR] " << backend.error().message << '\n';
        return 1;
    }
    if (const auto res = (*backend)->verifyAllPayloads(); !res) {
        std::cerr << "[ERROR] " << res.error().message << '\n';
        return 1;
    }
    std::cout << "OK: " << (*backend)->entries().size() << " entries verified in " << archivePath.string() << '\n';
    return 0;
}

int cmdList(const fs::path& archivePath) {
    auto backend = knot::ArchiveBackend::open(archivePath);
    if (!backend) {
        std::cerr << "[ERROR] " << backend.error().message << '\n';
        return 1;
    }
    for (const auto& entry : (*backend)->entries()) {
        std::cout << std::setw(10) << entry.uncompressedSize << "  0x" << std::hex << std::setw(8) << std::setfill('0')
                  << entry.crc32 << std::dec << std::setfill(' ') << "  @" << std::setw(10) << entry.dataOffset << "  "
                  << entry.path << '\n';
    }
    return 0;
}

int cmdExtract(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "[ERROR] extract requires <file.notpak> --out <dir>\n";
        return 1;
    }
    const fs::path archivePath = argv[2];
    fs::path outDir;
    for (int i = 3; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--out" && i + 1 < argc) {
            outDir = argv[++i];
        } else {
            std::cerr << "[ERROR] Unknown or incomplete argument: " << arg << '\n';
            return 1;
        }
    }
    if (outDir.empty()) {
        std::cerr << "[ERROR] extract requires --out <dir>\n";
        return 1;
    }

    auto backend = knot::ArchiveBackend::open(archivePath);
    if (!backend) {
        std::cerr << "[ERROR] " << backend.error().message << '\n';
        return 1;
    }

    std::error_code ec;
    fs::create_directories(outDir, ec);
    if (ec) {
        std::cerr << "[ERROR] Failed to create output directory: " << outDir << '\n';
        return 1;
    }

    // Pre-validate every entry path before writing any file (Zip Slip defense).
    std::vector<std::pair<std::string, fs::path>> targets;
    targets.reserve((*backend)->entries().size());
    for (const auto& entry : (*backend)->entries()) {
        const auto norm = knot::Vfs::normalizePath(entry.path);
        if (!norm || *norm == "/") {
            std::cerr << "[ERROR] ParseFailed: invalid archive entry path: " << entry.path << '\n';
            return 1;
        }
        const std::string rel = norm->substr(1);
        const auto contained = knot::resolveContained(rel, outDir, outDir, false);
        if (!contained) {
            std::cerr << "[ERROR] ParseFailed: archive entry escapes output directory: " << entry.path << '\n';
            return 1;
        }
        targets.emplace_back(entry.path, *contained);
    }

    for (const auto& [entryPath, targetPath] : targets) {
        auto data = (*backend)->readBytes(entryPath);
        if (!data) {
            std::cerr << "[ERROR] " << data.error().message << '\n';
            return 1;
        }
        fs::create_directories(targetPath.parent_path(), ec);
        if (ec) {
            std::cerr << "[ERROR] Failed creating directory for: " << targetPath << '\n';
            return 1;
        }
        std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            std::cerr << "[ERROR] Failed opening output file: " << targetPath << '\n';
            return 1;
        }
        if (!data->empty()) {
            out.write(reinterpret_cast<const char*>(data->data()), static_cast<std::streamsize>(data->size()));
        }
        if (!out) {
            std::cerr << "[ERROR] Failed writing output file: " << targetPath << '\n';
            return 1;
        }
    }

    std::cout << "Extracted " << targets.size() << " entries to " << outDir.string() << '\n';
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    const std::string_view cmd = argv[1];
    if (cmd == "pack") {
        return cmdPack(argc, argv);
    }
    if (cmd == "verify" && argc >= 3) {
        return cmdVerify(argv[2]);
    }
    if (cmd == "list" && argc >= 3) {
        return cmdList(argv[2]);
    }
    if (cmd == "extract") {
        return cmdExtract(argc, argv);
    }

    printUsage();
    return 1;
}
