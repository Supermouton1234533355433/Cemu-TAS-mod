#pragma once
#include <cstdint>
#include <filesystem>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <locale>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "Cafe/HW/Latte/Core/LatteTAS.h"
#include "input/motion/MotionHandler.h"

// GamePad movie recording and playback. One line per input read by the game:
// vsync_frame buttons(hex) left_x left_y right_x right_y
namespace TASMovie
{
	enum class Mode { Off, Record, Play };

	// acc(3), accMagnitude, accAcceleration, gyroChange(3), gyroOrientation(3), attitude(9)
	constexpr int kMotionValues = 20;

	template<typename TStatus, typename TFunc>
	void ForEachMotionValue(TStatus& status, TFunc&& f)
	{
		f(status.acc.x); f(status.acc.y); f(status.acc.z);
		f(status.accMagnitude); f(status.accAcceleration);
		f(status.gyroChange.x); f(status.gyroChange.y); f(status.gyroChange.z);
		f(status.gyroOrientation.x); f(status.gyroOrientation.y); f(status.gyroOrientation.z);
		f(status.dir.x.x); f(status.dir.x.y); f(status.dir.x.z);
		f(status.dir.y.x); f(status.dir.y.y); f(status.dir.y.z);
		f(status.dir.z.x); f(status.dir.z.y); f(status.dir.z.z);
	}

	struct Entry
	{
		unsigned long long frame;
		uint32_t hold;
		float lx, ly, rx, ry;
		// touchscreen, as raw values. Movies made before touch support have none
		unsigned touch{0}, tx{0}, ty{0}, validity{3};
		bool hasMotion{false};
		float motion[kMotionValues]{};
	};

	// roll at which New Super Mario Bros. U's platforms stay still
	constexpr float kRestRoll = -1.0f;
	// set while the [ and ] keys are held
	inline std::atomic<bool> tiltLeftKey{false};
	inline std::atomic<bool> tiltRightKey{false};

	// follows one recorded position to tell whether it currently belongs to a character
	struct Track
	{
		float x{0}, y{0};
		int smoothMoves{0};
	};

	struct State
	{
		std::mutex mutex;
		Mode mode{Mode::Off};
		bool recordAfterPlayback{false};
		std::filesystem::path path;
		std::ofstream out;
		// written during playback: input, refresh when recorded, refresh now
		std::ofstream playLog;
		std::ofstream recordLog;
		// Mario's position at this input, for desync hunting
		// one position per level address listed in tas_positions.txt
		std::vector<std::pair<float, float>> positions;
		std::vector<std::string> levelNames;
		std::vector<struct Track> tracks;
		std::string checkedLevel;
		// desync detector: positions from the recording, and this playback compared to them
		std::vector<std::vector<std::pair<float, float>>> expected;
		std::string history;
		std::ofstream desyncLog;
		size_t checked{0}, desyncAt{0};
		// inputs in a row where the position was wrong
		size_t mismatches{0};
		std::vector<Entry> entries;
		size_t index{0};
		uint32_t previousHold{0};
		long long drift{0};
		// TASInput: replaces the real controller while enabled
		bool manual{false};
		uint32_t manualHold{0};
		float manualStick[4]{};
		bool manualTouch{false};
		uint16_t manualTouchX{0}, manualTouchY{0};
		// tilt in degrees: what is wanted, and what the game saw last
		float roll{kRestRoll}, pitch{0}, lastRoll{0}, lastPitch{0};
		float lastAcc[3]{0.0f, -1.0f, 0.0f};
	};
	inline State g_state;

	// only real level positions are compared, other memory holds junk
	inline bool IsPosition(float x, float y)
	{
		return std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 1000000.0f && std::fabs(y) < 1000000.0f && (x != 0 || y != 0);
	}

	// true once the recorded values have moved in small steps, until they jump
	inline bool UpdateTrack(Track& t, float x, float y)
	{
		const bool valid = IsPosition(x, y);
		const float step = valid ? std::fabs(x - t.x) + std::fabs(y - t.y) : 0.0f;
		if (!valid || step > 30.0f)
			t.smoothMoves = 0;
		else if (step > 0.0001f && t.smoothMoves < 5)
			t.smoothMoves++;
		t.x = x;
		t.y = y;
		return t.smoothMoves >= 5;
	}

	inline void WritePositions(std::ostream& out, const std::vector<std::pair<float, float>>& list)
	{
		for (const auto& [x, y] : list)
			out << ' ' << x << ' ' << y;
	}

	// the lock must be held
	inline void CheckDesync(unsigned long long recordedFrame, unsigned long long frame)
	{
		std::ostringstream line;
		line.imbue(std::locale::classic());
		line << g_state.index << ' ' << recordedFrame << ' ' << frame;
		WritePositions(line, g_state.positions);
		bool mismatch = false;
		if (g_state.index <= g_state.expected.size())
		{
			const auto& recorded = g_state.expected[g_state.index - 1];
			line << " |";
			WritePositions(line, recorded);
			if (g_state.tracks.size() < recorded.size())
				g_state.tracks.resize(recorded.size());
			bool compared = false;
			for (size_t i = 0; i < recorded.size() && i < g_state.positions.size(); i++)
			{
				const auto [x, y] = recorded[i];
				if (!UpdateTrack(g_state.tracks[i], x, y))
					continue;
				compared = true;
				if (i < g_state.levelNames.size())
					g_state.checkedLevel = g_state.levelNames[i];
				const auto [nowX, nowY] = g_state.positions[i];
				// the position can be read just before or after the game updates it,
				// so anything the recording had within 2 inputs counts as correct
				bool found = false;
				const size_t j = g_state.index - 1;
				for (size_t k = j >= 2 ? j - 2 : 0; k <= j + 2 && k < g_state.expected.size(); k++)
				{
					if (i < g_state.expected[k].size() && std::fabs(g_state.expected[k][i].first - nowX) <= 0.01f && std::fabs(g_state.expected[k][i].second - nowY) <= 0.01f)
						found = true;
				}
				if (!found)
					mismatch = true;
			}
			if (compared)
				g_state.checked++;
			g_state.mismatches = mismatch ? g_state.mismatches + 1 : 0;
		}
		line << '\n';
		if (g_state.desyncAt == 0)
		{
			g_state.history += line.str();
			if (g_state.mismatches < 5)
				return;
			// keep this run's log, later playbacks must not overwrite it
			g_state.desyncAt = g_state.index - 4; // where the run of wrong positions began
			std::filesystem::path path = g_state.path;
			path += ".desync-" + std::to_string((long long)std::time(nullptr)) + ".txt";
			g_state.desyncLog = std::ofstream(path);
			g_state.desyncLog << "# input recordedFrame frame positions | recorded positions\n" << g_state.history << std::flush;
			g_state.history.clear();
		}
		else
			g_state.desyncLog << line.str() << std::flush;
	}

	inline bool StartRecording(const std::filesystem::path& path)
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.out = std::ofstream(path, std::ios::trunc);
		g_state.out.imbue(std::locale::classic());
		g_state.out.precision(9);
		g_state.out << "# Cemu TAS movie v1\n";
		std::filesystem::path logPath = path;
		logPath += ".reclog.txt";
		g_state.recordLog = std::ofstream(logPath, std::ios::trunc);
		g_state.mode = g_state.out ? Mode::Record : Mode::Off;
		g_state.index = 0;
		return g_state.mode == Mode::Record;
	}

	inline bool StartPlayback(const std::filesystem::path& path, bool recordAfter)
	{
		std::scoped_lock lock(g_state.mutex);
		std::ifstream in(path);
		g_state.entries.clear();
		std::string line;
		while (std::getline(in, line))
		{
			if (line.empty() || line[0] == '#')
				continue;
			std::istringstream s(line);
			s.imbue(std::locale::classic());
			Entry e;
			if (!(s >> e.frame >> std::hex >> e.hold >> e.lx >> e.ly >> e.rx >> e.ry))
				return false;
			unsigned touch, tx, ty, validity;
			if (s >> touch >> tx >> ty >> validity)
			{
				e.touch = touch;
				e.tx = tx;
				e.ty = ty;
				e.validity = validity;
				int count = 0;
				while (count < kMotionValues && s >> e.motion[count])
					count++;
				e.hasMotion = count == kMotionValues;
			}
			g_state.entries.push_back(e);
		}
		if (g_state.entries.empty())
			return false;
		g_state.path = path;
		g_state.history.clear();
		g_state.desyncLog = std::ofstream();
		g_state.checked = g_state.desyncAt = 0;
		g_state.mismatches = 0;
		g_state.expected.clear();
		std::filesystem::path recordedPath = path;
		recordedPath += ".reclog.txt";
		std::ifstream recorded(recordedPath);
		std::string recordedLine;
		while (std::getline(recorded, recordedLine))
		{
			std::istringstream s(recordedLine);
			std::string index, recordedFrame, x, y;
			s >> index >> recordedFrame;
			auto& list = g_state.expected.emplace_back();
			while (s >> x >> y)
				list.emplace_back(std::strtof(x.c_str(), nullptr), std::strtof(y.c_str(), nullptr));
		}
		g_state.tracks.clear();
		g_state.checkedLevel.clear();
		std::filesystem::path logPath = path;
		logPath += ".playlog.txt";
		g_state.playLog = std::ofstream(logPath, std::ios::trunc);
		g_state.recordAfterPlayback = recordAfter;
		g_state.index = 0;
		g_state.previousHold = 0;
		g_state.mode = Mode::Play;
		return true;
	}

	inline void SetManual(bool enabled, uint32_t buttons, float lx, float ly, float rx, float ry)
	{
		std::scoped_lock lock(g_state.mutex);
		// add the direction bits games expect when a stick is pushed
		auto direction = [&buttons](float v, uint32_t negative, uint32_t positive) {
			if (v <= -0.5f)
				buttons |= negative;
			else if (v >= 0.5f)
				buttons |= positive;
		};
		direction(lx, 0x40000000, 0x20000000);
		direction(ly, 0x08000000, 0x10000000);
		direction(rx, 0x04000000, 0x02000000);
		direction(ry, 0x00800000, 0x01000000);
		g_state.manual = enabled;
		g_state.manualHold = buttons;
		g_state.manualStick[0] = lx;
		g_state.manualStick[1] = ly;
		g_state.manualStick[2] = rx;
		g_state.manualStick[3] = ry;
	}

	// roll: positive lowers the right side. pitch: positive raises the top edge. 0/0 is lying flat
	inline void SetManualMotion(float roll, float pitch)
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.roll = roll;
		g_state.pitch = pitch;
	}

	// builds motion data for the wanted tilt, using the same maths Cemu uses for real controllers
	// the lock must be held
	template<typename TStatus>
	void ApplyMotion(TStatus& status)
	{
		// TASInput's values, or the resting position when it is not in use
		float roll = g_state.manual ? g_state.roll : kRestRoll;
		const float pitch = g_state.manual ? g_state.pitch : 0.0f;
		if (tiltLeftKey != tiltRightKey)
			roll = tiltLeftKey ? -11.0f : 9.0f;
		constexpr float kRadians = 3.14159265f / 180.0f;
		constexpr int kSteps = 200;
		constexpr float kStepTime = 0.1f / kSteps;
		WiiUMotionHandler handler;
		handler.processMotionSample(kStepTime, 0, 0, 0, 0, 0, 0); // start from flat
		MahonySensorFusion fusion; // tracks the same rotation to find gravity
		auto rotate = [&](float x, float z) {
			for (int i = 0; i < kSteps; i++)
			{
				handler.processMotionSample(kStepTime, x, 0, z, 0, 0, 0);
				fusion.updateIMU(kStepTime, x, 0, z, 0, 0, 0);
			}
		};
		rotate(pitch * kRadians * 10.0f, 0);
		rotate(0, roll * kRadians * 10.0f);
		float q[4];
		fusion.getQuaternion(q);
		Quaternionf orientation(q[0], q[1], q[2], q[3]);
		const auto gravity = orientation.GetVectorZ();
		handler.processMotionSample(kStepTime, 0, 0, 0, gravity.x, gravity.y, gravity.z);
		MotionSample sample = handler.getMotionSample();

		float acc[3], angles[3], attitude[9];
		sample.getVPADAccelerometer(acc);
		sample.getVPADOrientation(angles);
		sample.getVPADAttitudeMatrix(attitude);
		const float magnitude = std::sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
		const float change = MotionSample::calculateAccAcceleration(g_state.lastAcc, acc);
		// an instant turn shows up as one frame of fast rotation (revolutions per second)
		const float perSecond = 60000.0f / 1001.0f / 360.0f;
		const float values[kMotionValues] = {acc[0], acc[1], acc[2], magnitude, change,
			-(pitch - g_state.lastPitch) * perSecond, 0.0f, (roll - g_state.lastRoll) * perSecond,
			angles[0], angles[1], angles[2],
			attitude[0], attitude[1], attitude[2], attitude[3], attitude[4], attitude[5], attitude[6], attitude[7], attitude[8]};
		int i = 0;
		ForEachMotionValue(status, [&](auto& field) { field = values[i++]; });
		g_state.lastRoll = roll;
		g_state.lastPitch = pitch;
		for (int a = 0; a < 3; a++)
			g_state.lastAcc[a] = acc[a];
	}

	// position is a fraction of the GamePad screen, from the top left
	inline void SetManualTouch(bool touching, float x, float y)
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.manualTouch = touching;
		if (!touching)
			return; // games expect the last position to stay after release
		g_state.manualTouchX = (uint16_t)(x * 3883.0f + 92.0f);
		g_state.manualTouchY = (uint16_t)(4095.0f - y * 3694.0f - 254.0f);
	}

	template<typename TStatus>
	void SetTouch(TStatus& status, unsigned touch, unsigned x, unsigned y, unsigned validity)
	{
		status.tpData.touch = (uint16_t)touch;
		status.tpData.x = (uint16_t)x;
		status.tpData.y = (uint16_t)y;
		status.tpData.validity = (uint16_t)validity;
		status.tpProcessed1 = status.tpData;
		status.tpProcessed2 = status.tpData;
	}

	inline void SetDebugPositions(const std::vector<std::string>& names, const std::vector<std::pair<float, float>>& positions)
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.levelNames = names;
		g_state.positions = positions;
	}

	// called each time the game successfully reads the GamePad
	template<typename TStatus>
	void Process(TStatus& status)
	{
		std::scoped_lock lock(g_state.mutex);
		const unsigned long long frame = LatteTAS::frameCount;
		if (g_state.manual && g_state.mode != Mode::Play)
		{
			status.hold = g_state.manualHold;
			status.trig = g_state.manualHold & ~g_state.previousHold;
			status.release = g_state.previousHold & ~g_state.manualHold;
			status.leftStick.x = g_state.manualStick[0];
			status.leftStick.y = g_state.manualStick[1];
			status.rightStick.x = g_state.manualStick[2];
			status.rightStick.y = g_state.manualStick[3];
			SetTouch(status, g_state.manualTouch, g_state.manualTouchX, g_state.manualTouchY, g_state.manualTouch ? 0 : 3);
		}
		if (g_state.mode != Mode::Play)
			ApplyMotion(status);
		if (g_state.mode != Mode::Play)
			g_state.previousHold = status.hold;
		if (g_state.mode == Mode::Record)
		{
			g_state.out << std::dec << frame << ' ' << std::hex << (uint32_t)status.hold << ' '
				<< (float)status.leftStick.x << ' ' << (float)status.leftStick.y << ' '
				<< (float)status.rightStick.x << ' ' << (float)status.rightStick.y << ' '
				<< (unsigned)(uint16_t)status.tpData.touch << ' ' << (unsigned)(uint16_t)status.tpData.x << ' '
				<< (unsigned)(uint16_t)status.tpData.y << ' ' << (unsigned)(uint16_t)status.tpData.validity;
			ForEachMotionValue(status, [](auto& field) { g_state.out << ' ' << (float)field; });
			g_state.out << std::endl;
			g_state.index++;
			g_state.recordLog << g_state.index << ' ' << std::dec << frame;
			WritePositions(g_state.recordLog, g_state.positions);
			g_state.recordLog << std::endl;
		}
		else if (g_state.mode == Mode::Play)
		{
			const Entry& e = g_state.entries[g_state.index++];
			g_state.playLog << g_state.index << ' ' << e.frame << ' ' << frame;
			WritePositions(g_state.playLog, g_state.positions);
			g_state.playLog << std::endl;
			CheckDesync(e.frame, frame);
			status.hold = e.hold;
			status.trig = e.hold & ~g_state.previousHold;
			status.release = g_state.previousHold & ~e.hold;
			status.leftStick.x = e.lx;
			status.leftStick.y = e.ly;
			status.rightStick.x = e.rx;
			status.rightStick.y = e.ry;
			SetTouch(status, e.touch, e.tx, e.ty, e.validity);
			if (e.hasMotion)
			{
				int i = 0;
				ForEachMotionValue(status, [&](auto& field) { field = e.motion[i++]; });
			}
			g_state.previousHold = e.hold;
			g_state.drift = (long long)frame - (long long)e.frame;
			if (g_state.index < g_state.entries.size())
				return;
			// end of movie: pause, and optionally carry on recording
			LatteTAS::pendingSteps = 0;
			LatteTAS::paused = true;
			g_state.mode = Mode::Off;
			if (g_state.recordAfterPlayback)
			{
				g_state.out = std::ofstream(g_state.path, std::ios::app);
				g_state.out.imbue(std::locale::classic());
				g_state.out.precision(9);
				g_state.out << '\n';
				// carry the position log on, so the longer movie can be checked too
				std::filesystem::path recordPath = g_state.path;
				recordPath += ".reclog.txt";
				g_state.recordLog = std::ofstream(recordPath, std::ios::trunc);
				for (size_t i = 0; i < g_state.index && i < g_state.expected.size(); i++)
					{
					g_state.recordLog << i + 1 << ' ' << g_state.entries[i].frame;
					WritePositions(g_state.recordLog, g_state.expected[i]);
					g_state.recordLog << std::endl;
				}
				g_state.mode = Mode::Record;
			}
		}
	}

	inline std::string StatusText()
	{
		std::scoped_lock lock(g_state.mutex);
		// the result stays on screen after the movie ends
		std::string check;
		if (g_state.desyncAt)
			check = "  DESYNC at input " + std::to_string(g_state.desyncAt);
		else if (g_state.checked)
			check = "  in sync (" + std::to_string(g_state.checked) + " checked, " + g_state.checkedLevel + ")";
		else if (g_state.mode == Mode::Play && g_state.expected.empty())
			check = "  no position log";
		if (g_state.mode == Mode::Off)
			return check;
		if (g_state.mode == Mode::Record)
			return "REC input " + std::to_string(g_state.index) + check;
		if (g_state.mode == Mode::Play)
			return "PLAY input " + std::to_string(g_state.index) + "/" + std::to_string(g_state.entries.size()) + "  drift " + std::to_string(g_state.drift) + check;
		return "";
	}
}
