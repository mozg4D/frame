#pragma once

#include "mcp_json.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace frame::mcp {

struct RegisterReport {
    std::vector<std::string> updated;
    std::vector<std::string> unchanged;
    std::vector<std::string> skipped;
    std::vector<std::string> errors;
};

namespace detail {

inline std::filesystem::path getUserHomeDir() {
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE"); up && *up) {
        return std::filesystem::path(up);
    }
#endif
    if (const char* h = std::getenv("HOME"); h && *h) {
        return std::filesystem::path(h);
    }
    return {};
}

inline bool readTextFile(const std::filesystem::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

inline bool writeTextFileAtomic(const std::filesystem::path& p, std::string_view content) {
    std::error_code ec;
    const auto tmp = std::filesystem::path(p.wstring() + L".frame_tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f.is_open()) return false;
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!f.good()) return false;
    }
    if (std::filesystem::exists(p, ec)) {
        const auto bak = std::filesystem::path(p.wstring() + L".frame.bak");
        std::filesystem::copy_file(p, bak, std::filesystem::copy_options::overwrite_existing, ec);
    }
    std::filesystem::rename(tmp, p, ec);
    if (ec) {
        std::filesystem::copy_file(tmp, p, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp, ec);
        return !ec;
    }
    return true;
}

inline void registerJsonMcpClient(const std::string& label,
                                  const std::filesystem::path& cfgPath,
                                  const std::string& hubExeUtf8,
                                  RegisterReport& rep) {
    std::error_code ec;
    const auto parent = cfgPath.parent_path();
    if (!std::filesystem::exists(parent, ec)) {
        rep.skipped.push_back(label + " (not installed)");
        return;
    }

    Json root = Json::makeObject();
    if (std::filesystem::exists(cfgPath, ec)) {
        std::string raw;
        if (!readTextFile(cfgPath, raw)) {
            rep.errors.push_back(label + ": failed reading " + cfgPath.string());
            return;
        }
        if (!raw.empty() && !parseJson(raw, root)) {
            rep.errors.push_back(label + ": invalid JSON in " + cfgPath.string());
            return;
        }
        if (!root.isObject()) {
            rep.errors.push_back(label + ": root is not JSON object");
            return;
        }
    }

    Json* servers = root.findKeyMut("mcpServers");
    if (!servers || !servers->isObject()) {
        root.set("mcpServers", Json::makeObject());
        servers = root.findKeyMut("mcpServers");
    }

    if (const Json* existing = servers->findKey("frame"); existing && existing->isObject()) {
        if (existing->getString("command") == hubExeUtf8) {
            rep.unchanged.push_back(label);
            return;
        }
    }

    Json entry = Json::makeObject();
    entry.set("command", Json::makeString(hubExeUtf8));
    entry.set("args", Json::makeArray());
    servers->set("frame", std::move(entry));

    const std::string serialized = dumpJson(root, 2) + "\n";
    if (!writeTextFileAtomic(cfgPath, serialized)) {
        rep.errors.push_back(label + ": failed writing " + cfgPath.string());
        return;
    }
    rep.updated.push_back(label + " (" + cfgPath.string() + ")");
}

inline std::string tomlEscapeBasic(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    return out;
}

inline void registerCodexToml(const std::filesystem::path& cfgPath,
                              const std::string& hubExeUtf8,
                              RegisterReport& rep) {
    std::error_code ec;
    const auto parent = cfgPath.parent_path();
    if (!std::filesystem::exists(parent, ec)) {
        rep.skipped.push_back("Codex (not installed)");
        return;
    }

    std::string raw;
    if (std::filesystem::exists(cfgPath, ec)) {
        if (!readTextFile(cfgPath, raw)) {
            rep.errors.push_back("Codex: failed reading " + cfgPath.string());
            return;
        }
    }

    const std::string header = "[mcp_servers.frame]";
    const std::string cmdLine = "command = \"" + tomlEscapeBasic(hubExeUtf8) + "\"";
    const std::string block = header + "\n" + cmdLine + "\nargs = []\n";

    const std::size_t pos = raw.find(header);
    if (pos != std::string::npos) {
        // Find end of this TOML table (next '[' at start of line or EOF)
        std::size_t end = raw.find("\n[", pos + header.size());
        if (end == std::string::npos) end = raw.size();
        else end += 1; // keep leading newline before next header

        const std::string_view existingBlock = std::string_view(raw).substr(pos, end - pos);
        if (existingBlock.find(cmdLine) != std::string_view::npos) {
            rep.unchanged.push_back("Codex");
            return;
        }
        std::string updated = raw.substr(0, pos) + block;
        if (end < raw.size()) {
            updated += "\n";
            updated += raw.substr(end);
        }
        if (!writeTextFileAtomic(cfgPath, updated)) {
            rep.errors.push_back("Codex: failed writing " + cfgPath.string());
            return;
        }
        rep.updated.push_back("Codex (" + cfgPath.string() + ")");
        return;
    }

    std::string updated = raw;
    if (!updated.empty() && updated.back() != '\n') updated.push_back('\n');
    if (!updated.empty()) updated.push_back('\n');
    updated += block;

    if (!writeTextFileAtomic(cfgPath, updated)) {
        rep.errors.push_back("Codex: failed writing " + cfgPath.string());
        return;
    }
    rep.updated.push_back("Codex (" + cfgPath.string() + ")");
}

} // namespace detail

// Registers `frame-hub.exe` into installed AI clients without disturbing existing servers.
inline RegisterReport installMcpConfigs(const std::string& hubExeUtf8) {
    RegisterReport rep;
    const auto home = detail::getUserHomeDir();
    if (home.empty()) {
        rep.errors.push_back("USERPROFILE/HOME not set");
        return rep;
    }

    // 1. Antigravity (~/.gemini/config/mcp_config.json)
    detail::registerJsonMcpClient("Antigravity", home / ".gemini" / "config" / "mcp_config.json", hubExeUtf8, rep);

    // 2. Claude Code (~/.claude.json) - only if ~/.claude directory or ~/.claude.json exists
    std::error_code ec;
    const auto claudeJson = home / ".claude.json";
    if (std::filesystem::exists(claudeJson, ec) || std::filesystem::exists(home / ".claude", ec)) {
        detail::registerJsonMcpClient("Claude Code", claudeJson, hubExeUtf8, rep);
    } else {
        rep.skipped.push_back("Claude Code (not installed)");
    }

    // 3. Cursor (~/.cursor/mcp.json)
    detail::registerJsonMcpClient("Cursor", home / ".cursor" / "mcp.json", hubExeUtf8, rep);

    // 4. Codex (~/.codex/config.toml)
    detail::registerCodexToml(home / ".codex" / "config.toml", hubExeUtf8, rep);

    return rep;
}

} // namespace frame::mcp
