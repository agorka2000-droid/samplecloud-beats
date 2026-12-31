#pragma once
// The user's settings, the same for every instance and project: Beats/settings.json beside the
// sample.cloud library.

#include <nlohmann/json.hpp>

#include <string>

namespace scbeats
{

/// A top-level value of settings.json; null when it is not there.
nlohmann::json ReadSetting(const char* key);
/// Changes one value and keeps the others. False if the file could not be written.
bool SaveSetting(const char* key, const nlohmann::json& value);

/// The MCP server (mcp/mcp_server.h): AI assistants work with the kit through it.
struct McpSettings
{
    bool enabled = false;
    int port = 8768;   ///< SampleCloud Chameleon has 8767
    std::string token; ///< bearer token clients send; made on the first enable
};
/// Read once per process, then as set here. SCBEATS_MCP_PORT and SCBEATS_MCP_TOKEN (16 characters
/// or more) in the environment, for tests and scripts: on with these, and nothing is saved.
McpSettings GetMcpSettings();
bool SetMcpSettings(const McpSettings& s);

} // namespace scbeats
