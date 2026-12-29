#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace dick
{
	// 1.0.1: the coins of C.O.I.N. and M.I.N.T. carry no coin keyword of their own; only OCF's list gives them one, and not to all.
	inline bool IsCoinEditorID(std::string_view a_editorId)
	{
		for (const std::string_view start : { "DES_Drakr", "DES_Gibber" }) {
			if (a_editorId.substr(0, start.size()) == start) {
				return true;
			}
		}
		for (const std::string_view whole : { "DES_Mala", "DES_Mallari", "DES_Nchuark", "DES_Sancar", "DES_Ulfric", "DES_Dram" }) {
			if (a_editorId == whole) {
				return true;
			}
		}
		return false;
	}

	// backstop for when editor IDs are not kept: the same coins by plugin and local ID (does not change with load order)
	inline constexpr std::array<std::uint32_t, 13> kCoinsInUpdate{ 0xDE5012, 0xDE5013, 0xDE5014, 0xDE5015, 0xDE5017, 0xDE5018,
		0xDE5019, 0xDE5020, 0xDE5022, 0xDE5023, 0xDE5024, 0xDE5027, 0xDE5029 };
	inline constexpr std::uint32_t kCoinInBSAssets = 0x6028DC;
}
