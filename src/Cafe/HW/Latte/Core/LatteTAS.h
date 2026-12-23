#pragma once
#include <atomic>

// TAS controls shared between the UI thread and the GPU thread
namespace LatteTAS
{
	inline std::atomic<bool> paused{false};
	inline std::atomic<int> pendingSteps{0};
	inline std::atomic<unsigned long long> frameCount{0};
	inline std::atomic<int> speedPercent{100};

	inline void Reset()
	{
		paused = false;
		pendingSteps = 0;
		frameCount = 0;
	}

	inline void TogglePause()
	{
		pendingSteps = 0;
		paused = !paused;
	}

	// pauses if running, otherwise allows exactly one more vsync
	inline void FrameAdvance()
	{
		if (!paused.exchange(true))
			return;
		pendingSteps = 1;
	}

	inline void ChangeSpeed(int direction)
	{
		constexpr int speeds[] = {10, 25, 50, 75, 100, 150, 200};
		int i = 0;
		while (i < 6 && speeds[i] < speedPercent)
			i++;
		i += direction;
		speedPercent = speeds[i < 0 ? 0 : (i > 6 ? 6 : i)];
	}

	// called once per vsync, returns false if this vsync must be held back
	inline bool ConsumeVsync()
	{
		if (paused)
		{
			int expected = 1;
			if (!pendingSteps.compare_exchange_strong(expected, 0))
				return false;
		}
		frameCount++;
		return true;
	}
}
