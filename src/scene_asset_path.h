#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace knot {

inline std::optional<std::filesystem::path> resolveContained(
    const std::string& raw,
    const std::filesystem::path& base,
    const std::filesystem::path& root,
    bool requireRegularFile = true) {
    namespace fs = std::filesystem;

    if (raw.empty() || raw.find('\0') != std::string::npos) {
        return std::nullopt;
    }

    fs::path p(raw);
    if (p.is_absolute() || p.has_root_name()) {
        return std::nullopt;
    }

    std::error_code ec;
    const fs::path rootC = fs::weakly_canonical(root, ec);
    if (ec || rootC.empty()) {
        return std::nullopt;
    }

    const fs::path full = fs::weakly_canonical(base / p, ec);
    if (ec || full.empty()) {
        return std::nullopt;
    }

    const fs::path rel = full.lexically_relative(rootC);
    if (rel.empty() || *rel.begin() == "..") {
        return std::nullopt;
    }

    if (requireRegularFile) {
        if (!fs::is_regular_file(full, ec) || ec) {
            return std::nullopt;
        }
    }

    return full;
}

inline std::string resolveSceneAssetPath(std::string path, const std::filesystem::path& sceneDirectory, const std::string& sourceRoot) {
    if (path.empty() || path.find('\0') != std::string::npos) {
        return {};
    }

    const std::filesystem::path rootPath(sourceRoot);

    for (const std::string& token : {std::string("{sourceRoot}"), std::string("{assetRoot}")}) {
        if (path.rfind(token, 0) == 0) {
            std::string rest = path.substr(token.length());
            while (!rest.empty() && (rest.front() == '/' || rest.front() == '\\')) {
                rest.erase(rest.begin());
            }
            const auto resolved = resolveContained(rest, rootPath, rootPath);
            return resolved ? resolved->string() : std::string{};
        }
        if (path.find(token) != std::string::npos) {
            return {};
        }
    }

    const auto resolved = resolveContained(path, sceneDirectory, rootPath);
    return resolved ? resolved->string() : std::string{};
}

} // namespace knot
