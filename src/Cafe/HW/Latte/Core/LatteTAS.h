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
	// savestate: 1 = save, 2 = load, handled while paused
	inline std::atomic<int> stateRequest{0};
	// set after loading a state: the GPU's copies of game memory are out of date
	inline std::atomic<bool> reloadGpuBuffers{false};
	// emulated core clock ticks in one 59.94 Hz frame
	constexpr unsigned long long ticksPerFrame = 1243125000ull * 1001ull / 60000ull;

	// the console's clock. It only moves when emulated code runs (or every game thread is waiting),
	// never because time passes on the PC. It stops at each screen refresh until that has been sent
	inline std::atomic<unsigned long long> emulatedTicks{0};
	inline std::atomic<unsigned long long> nextRefresh{ticksPerFrame};

	inline void AdvanceClock(unsigned long long ticks)
	{
		const unsigned long long t = emulatedTicks + ticks;
		const unsigned long long limit = nextRefresh;
		emulatedTicks = t < limit ? t : limit;
	}

	// when the last refresh was sent, on the PC's clock
	inline std::atomic<long long> lastRefreshNs{0};
	// counted for the once a second report in log.txt
	inline std::atomic<unsigned> statRefreshes{0}, statFrames{0}, statAudioQueued{0}, statAudioSent{0};
	inline std::atomic<int> statAudioPeak{0}; // loudest sample sent, 0 means silence

	inline long long NowNs()
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	// used while every game thread waits. Skips ahead in fixed steps, but never faster than
	// real time, so the graphics card keeps the same time to finish as the game expects
	// returns false if the PC's clock has to catch up first
	inline bool AdvanceIdle()
	{
		constexpr unsigned long long step = ticksPerFrame / 200;
		const long long period = 16683333ll * 100 / speedPercent.load();
		const long long elapsed = NowNs() - lastRefreshNs;
		if (elapsed < period)
		{
			const unsigned long long allowed = nextRefresh - ticksPerFrame + ticksPerFrame * (unsigned long long)elapsed / (unsigned long long)period;
			if (emulatedTicks + step > allowed)
				return false;
		}
		AdvanceClock(step);
		return true;
	}

	inline bool IsRefreshDue()
	{
		return emulatedTicks >= nextRefresh;
	}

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

	// true while the next refresh must not happen yet
	inline bool IsHeld()
	{
		return paused && pendingSteps == 0;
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
