#pragma once
#include <atomic>
#include <chrono>

// TAS controls shared between the UI thread and the GPU thread
namespace LatteTAS
{
	inline std::atomic<bool> paused{false};
	inline std::atomic<int> pendingSteps{0};
	inline std::atomic<unsigned long long> frameCount{0};
	inline std::atomic<int> speedPercent{100};
	// emulated clock ticks still allowed to pass while paused
	inline std::atomic<unsigned long long> clockBudget{0};
	// emulated core clock ticks in one 59.94 Hz frame
	constexpr unsigned long long ticksPerFrame = 1243125000ull * 1001ull / 60000ull;

	// file requests being processed. The game is held still meanwhile, so that
	// loading takes the same number of frames however fast the PC reads
	inline std::atomic<int> fileOpsActive{0};
	inline std::atomic<long long> lastFileOp{0};

	inline long long NowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	struct FileOpScope
	{
		FileOpScope() { fileOpsActive++; }
		~FileOpScope()
		{
			lastFileOp = NowMs();
			fileOpsActive--;
		}
	};

	inline bool IsLoading()
	{
		// the short extra wait covers the gap between back-to-back requests
		return fileOpsActive > 0 || NowMs() - lastFileOp < 15;
	}

	inline void Reset()
	{
		paused = false;
		pendingSteps = 0;
		clockBudget = 0;
		frameCount = 0;
	}

	inline void TogglePause()
	{
		pendingSteps = 0;
		clockBudget = 0;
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
		if (IsLoading())
			return false;
		if (paused)
		{
			int expected = 1;
			if (!pendingSteps.compare_exchange_strong(expected, 0))
				return false;
			// let the game's clock run for exactly this one frame
			clockBudget = ticksPerFrame;
		}
		frameCount++;
		return true;
	}

	inline bool IsClockRunning()
	{
		return !paused || clockBudget > 0;
	}

	// takes the real time passed (in core clock ticks) and returns how much the game gets to see
	// only call while holding the timer lock
	inline unsigned long long FilterClock(unsigned long long elapsed)
	{
		static unsigned long long remainder = 0;
		if (IsLoading())
			return 0;
		const unsigned long long scaled = elapsed * (unsigned long long)speedPercent.load() + remainder;
		remainder = scaled % 100;
		const unsigned long long ticks = scaled / 100;
		if (!paused)
			return ticks;
		unsigned long long budget = clockBudget.load();
		const unsigned long long granted = ticks < budget ? ticks : budget;
		clockBudget.compare_exchange_strong(budget, budget - granted);
		return granted;
	}
}
