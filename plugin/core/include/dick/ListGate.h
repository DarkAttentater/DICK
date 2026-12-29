#pragma once

#include <cstdint>

namespace dick
{
	// 1.0.1: decides whether an item list has to be walked again. Walking every row on every input event caused the inventory lag
	// reported on Nexus (hundreds of rows, several Scaleform calls each, up to once per frame while the mouse moved).
	struct ListState
	{
		int           category = -1;  // selected category (tab)
		std::uint32_t rows = 0;       // entries in the list (SkyUI keeps every item, the category only filters)
		bool          stamped = false;  // the sampled rows still carry our mark (false once the game rebuilt them)
	};

	enum class ListPass
	{
		kSkip,     // nothing changed
		kFresh,    // first look after the menu opened or after Reset()
		kChanged,  // tab, row count or rows changed: look again a few frames later as well
	};

	class ListGate
	{
	public:
		ListPass Check(const ListState& a_now)
		{
			ListPass result = ListPass::kSkip;
			if (!seen_) {
				result = ListPass::kFresh;
			} else if (a_now.category != category_ || a_now.rows != rows_ || !a_now.stamped) {
				result = ListPass::kChanged;
			}
			seen_ = true;
			category_ = a_now.category;
			rows_ = a_now.rows;
			return result;
		}

		void Reset() { seen_ = false; }

	private:
		bool          seen_ = false;
		int           category_ = -1;
		std::uint32_t rows_ = 0;
	};
}
