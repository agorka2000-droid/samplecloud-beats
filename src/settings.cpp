#include "settings.h"

#include <samplecloud/library.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>

namespace scbeats
{

using nlohmann::json;

namespace
{
std::filesystem::path SettingsFile() { return samplecloud::LocalLibrary::DefaultRoot().parent_path() / "Beats" / "settings.json"; }

json ReadAll()
{
    std::ifstream in(SettingsFile(), std::ios::binary);
    if (!in) return json::object();
    json j = json::parse(in, nullptr, false);
    return j.is_object() ? j : json::object();
}

std::mutex g_mutex;
std::optional<McpSettings> g_mcp;
bool g_mcpFromEnv = false;
} // namespace

json ReadSetting(const char* key)
{
    const json j = ReadAll();
    const auto it = j.find(key);
    return it == j.end() ? json(nullptr) : *it;
}

bool SaveSetting(const char* key, const json& value)
{
    std::error_code ec;
    const auto file = SettingsFile();
    std::filesystem::create_directories(file.parent_path(), ec);
    json j = ReadAll();
    j[key] = value;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << j.dump(2);
    out.flush();
#ifndef _WIN32
    // it may hold the MCP token: for this user only
    std::filesystem::permissions(file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, ec);
#endif
    return bool(out);
}

McpSettings GetMcpSettings()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_mcp) return *g_mcp;
    McpSettings s;
    const char* port = std::getenv("SCBEATS_MCP_PORT");
    const char* token = std::getenv("SCBEATS_MCP_TOKEN");
    if (port && std::atoi(port) > 0 && std::atoi(port) < 65536 && token && std::strlen(token) >= 16)
    {
        g_mcpFromEnv = true;
        s.enabled = true;
        s.port = std::atoi(port);
        s.token = token;
    }
    else if (const json j = ReadSetting("mcp"); j.is_object())
    {
        if (const auto e = j.find("enabled"); e != j.end() && e->is_boolean()) s.enabled = e->get<bool>();
        if (const auto p = j.find("port"); p != j.end() && p->is_number_integer() && p->get<int>() > 0 && p->get<int>() < 65536) s.port = p->get<int>();
        if (const auto t = j.find("token"); t != j.end() && t->is_string()) s.token = t->get<std::string>();
    }
    g_mcp = s;
    return s;
}

bool SetMcpSettings(const McpSettings& s)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_mcp = s;
    if (g_mcpFromEnv) return true;
    return SaveSetting("mcp", json{{"enabled", s.enabled}, {"port", s.port}, {"token", s.token}});
}

} // namespace scbeats
