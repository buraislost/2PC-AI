#pragma once

#include <filesystem>
#include <string>

#include "ConfigTypes.h"

namespace config {

// Sensible starting point when no config file exists yet. All aim features
// start disabled; the monitor resolution is taken from the primary display.
RemoteConfig DefaultConfig();

// A new profile with every feature disabled.
Profile DefaultProfile();
// Turns a built-in model choice from older configs into the matching custom model file and
// class roles, and keeps head / body ids in step with the role lists. LoadConfigFile calls it.
void NormalizeModel(Model& model);
// <exe dir>\config.json
std::filesystem::path DefaultConfigPath();

// Reads a JSON config. Missing fields keep their DefaultConfig() values, so
// older files keep loading after new fields are added. Returns false (and
// fills `error`) when the file is missing or malformed.
bool LoadConfigFile(const std::filesystem::path& path, RemoteConfig& out, std::string& error);

// Writes the config as indented JSON (via a temp file + rename, so a crash
// never leaves a half-written file). Returns false and fills `error` on failure.
bool SaveConfigFile(const std::filesystem::path& path, const RemoteConfig& cfg, std::string& error);

} // namespace config
