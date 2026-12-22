#pragma once
// DICK sort menu core: pure C++ (no game types), so it can be unit-tested outside the game.
// Turns the MCM Helper settings into SkyUI config.txt sort/column lines and syncs the weapon icon variant files.
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace dick
{
	// Flat view of an MCM Helper settings ini: keys are "section/key", lower case.
	struct Ini
	{
		std::map<std::string, std::string> values;

		static Ini Parse(const std::string& a_text);
		void       Overlay(const Ini& a_other);  // a_other wins
		int        GetInt(const std::string& a_key, int a_default) const;
	};

	// Replaces the sort and hidden lines named in a_profiles inside a_base (the shipped config.txt).
	// Lines that are not named are copied unchanged, including line endings. Problems are appended to a_warnings.
	std::string RenderConfig(const std::string& a_base, const nlohmann::json& a_profiles, const Ini& a_settings, std::vector<std::string>* a_warnings);

	// Copies every *.svg from a_variantDir to a_targetDir when the bytes differ. Returns the number of files written.
	int SyncIcons(const std::filesystem::path& a_variantDir, const std::filesystem::path& a_targetDir, std::vector<std::string>* a_warnings);

	// Icon rule sets (1.0.0 beta 28). a_manifest is SKSE/Plugins/DICK/rulesets/sets.json: {"sets":[{"key","files":[{"live","master","kind"}]}]}
	// with paths relative to a_root (the game folder). For every set a_isOn(key) decides: on = the live file holds the master's bytes,
	// off = the live file holds an empty rule list ({"version":1,"rules":[]} for kind "png", {"rules":[]} for "i4"). Files are only
	// overwritten in place (never created or deleted) and only when the bytes differ. a_changed gets one line per switched file.
	// Returns the number of files written.
	int SyncRuleSets(const std::filesystem::path& a_root, const nlohmann::json& a_manifest, const std::function<bool(const std::string&)>& a_isOn,
		std::vector<std::string>* a_changed, std::vector<std::string>* a_warnings);

	std::string BuildI4Rules(const std::string& a_master, const std::function<bool(const std::string&)>& a_isOn, bool* a_ok = nullptr);
	// Wheeler / Orbit Menu icon files: the files of a set that is off are moved from the mods' icons_custom folders into a stash folder, and moved back when it is on again.
	// Manifest: {"stash": dir, "custom_roots": [dirs], "sets": {key: [file names]}}. Folders that do not exist are skipped. Returns the number of files moved.
	int SyncWheelIcons(const std::filesystem::path& a_root, const nlohmann::json& a_manifest, const std::function<bool(const std::string&)>& a_isOn,
		std::vector<std::string>* a_changed, std::vector<std::string>* a_warnings);

	std::string ReadFile(const std::filesystem::path& a_path, bool* a_ok = nullptr);
	bool        WriteFileInPlace(const std::filesystem::path& a_path, const std::string& a_text);  // truncates, keeps the inode (hard links stay valid)
}
