#pragma once
#include <cstdint>
#include <filesystem>
#include <atomic>
#include <cmath>
#include <algorithm>
#include <cstring>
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

	struct State
	{
		std::mutex mutex;
		Mode mode{Mode::Off};
		bool recordAfterPlayback{false};
		std::filesystem::path path;
		std::ofstream out;
		// desync detector: X speed, Y speed, X and Y position of every level in tas_positions.txt,
		// as raw bits, so that they are compared with no tolerance at all
		std::vector<std::string> levelNames;
		std::vector<uint32_t> values;
		std::vector<std::vector<uint32_t>> expected;
		std::ofstream exactLog; // written while recording
		std::ofstream desyncLog;
		size_t checked{0}, desyncAt{0}, badInputs{0};
		std::string desyncWhat;
		std::vector<Entry> entries;
		unsigned rerecords{0};
		size_t pauseAt{0}; // editor: pause once this many inputs have been used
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
		struct Tilt
		{
			bool manual;
			float roll, pitch, lastRoll, lastPitch, lastAcc[3];
		};
	};
	inline State g_state;

	constexpr const char* kValueNames[4] = {"X speed", "Y speed", "X position", "Y position"};

	inline std::filesystem::path WithSuffix(std::filesystem::path path, const std::string& suffix)
	{
		path += suffix;
		return path;
	}

	inline void WriteValues(std::ostream& out, size_t index, const std::vector<uint32_t>& values)
	{
		out << std::dec << index << std::hex;
		for (const uint32_t v : values)
			out << ' ' << v;
		out << std::dec << std::endl;
	}

	inline float AsFloat(uint32_t bits)
	{
		float f;
		std::memcpy(&f, &bits, sizeof(f));
		return f;
	}

	// the lock must be held
	inline void CheckDesync()
	{
		if (g_state.index > g_state.expected.size())
			return;
		const auto& recorded = g_state.expected[g_state.index - 1];
		g_state.checked++;
		bool bad = false;
		for (size_t i = 0; i < recorded.size() && i < g_state.values.size(); i++)
		{
			if (recorded[i] == g_state.values[i])
				continue;
			const std::string level = i / 4 < g_state.levelNames.size() ? g_state.levelNames[i / 4] : "?";
			const std::string what = level + " " + kValueNames[i % 4];
			if (!g_state.desyncAt)
			{
				g_state.desyncAt = g_state.index;
				g_state.desyncWhat = what;
				g_state.desyncLog = std::ofstream(WithSuffix(g_state.path, ".desync-" + std::to_string((long long)std::time(nullptr)) + ".txt"));
				g_state.desyncLog << "# first 200 inputs with a difference: input, value, recorded, now (with raw bits)\n";
			}
			if (g_state.badInputs < 200)
				g_state.desyncLog << g_state.index << " | " << what << " | " << AsFloat(recorded[i]) << " (" << std::hex << recorded[i]
					<< ") | " << std::dec << AsFloat(g_state.values[i]) << " (" << std::hex << g_state.values[i] << std::dec << ")" << std::endl;
			bad = true;
		}
		if (bad)
			g_state.badInputs++;
	}

	// ends recording or playback, so nothing read during shutdown ends up in the movie
	inline void Stop()
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.mode = Mode::Off;
		g_state.out.close();
		g_state.exactLog.close();
		g_state.desyncLog.close();
	}

	inline bool StartRecording(const std::filesystem::path& path)
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.out = std::ofstream(path, std::ios::trunc);
		g_state.out.imbue(std::locale::classic());
		g_state.out.precision(9);
		g_state.out << "# Cemu TAS movie v1\n";
		g_state.path = path;
		g_state.rerecords = 0;
		g_state.exactLog = std::ofstream(WithSuffix(path, ".exact.txt"), std::ios::trunc);
		g_state.path = path;
		g_state.desyncLog = std::ofstream();
		g_state.checked = g_state.desyncAt = g_state.badInputs = 0;
		g_state.expected.clear();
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
		g_state.desyncLog = std::ofstream();
		g_state.checked = g_state.desyncAt = g_state.badInputs = 0;
		g_state.expected.clear();
		std::ifstream exact(WithSuffix(path, ".exact.txt"));
		std::string exactLine;
		while (std::getline(exact, exactLine))
		{
			std::istringstream s(exactLine);
			size_t index;
			if (!(s >> index))
				continue;
			auto& list = g_state.expected.emplace_back();
			uint32_t v;
			while (s >> std::hex >> v)
				list.push_back(v);
		}
		g_state.recordAfterPlayback = recordAfter;
		g_state.rerecords = 0;
		g_state.pauseAt = 0;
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

	inline void SetDebugValues(const std::vector<std::string>& names, const std::vector<uint32_t>& values)
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.levelNames = names;
		g_state.values = values;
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
			WriteValues(g_state.exactLog, g_state.index, g_state.values);
		}
		else if (g_state.mode == Mode::Play)
		{
			const Entry& e = g_state.entries[g_state.index++];
			CheckDesync();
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
			if (g_state.pauseAt && g_state.index == g_state.pauseAt)
			{
				g_state.pauseAt = 0;
				LatteTAS::pendingSteps = 0;
				LatteTAS::paused = true;
			}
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
				// carry the exact log on, so the longer movie can be checked too
				g_state.exactLog = std::ofstream(WithSuffix(g_state.path, ".exact.txt"), std::ios::trunc);
				for (size_t i = 0; i < g_state.index && i < g_state.expected.size(); i++)
					WriteValues(g_state.exactLog, i + 1, g_state.expected[i]);
				g_state.mode = Mode::Record;
			}
		}
	}

	// ---- piano roll editor ----
	// the motion fields of a GamePad status, for building tilt values outside the game
	struct MotionStatus
	{
		struct Vec { float x, y, z; };
		Vec acc; float accMagnitude, accAcceleration; Vec gyroChange, gyroOrientation;
		struct { Vec x, y, z; } dir;
	};

	inline size_t EntryCount()
	{
		std::scoped_lock lock(g_state.mutex);
		return g_state.entries.size();
	}

	inline bool GetEntry(size_t row, Entry& out)
	{
		std::scoped_lock lock(g_state.mutex);
		if (row >= g_state.entries.size())
			return false;
		out = g_state.entries[row];
		return true;
	}

	inline size_t UsedCount()
	{
		std::scoped_lock lock(g_state.mutex);
		return g_state.index;
	}

	// the lock must be held. The game will differ from the recording after this row
	inline void ForgetExpected(size_t row)
	{
		if (g_state.expected.size() > row + 1)
			g_state.expected.resize(row + 1);
	}

	template<typename TFunc>
	void EditEntries(const std::vector<size_t>& rows, TFunc&& change)
	{
		std::scoped_lock lock(g_state.mutex);
		for (const size_t row : rows)
		{
			if (row >= g_state.entries.size())
				continue;
			change(g_state.entries[row]);
			ForgetExpected(row);
		}
	}

	// sets roll and pitch (degrees) for the rows, with no rotation speed
	inline void SetTilt(const std::vector<size_t>& rows, float roll, float pitch)
	{
		MotionStatus m{};
		{
			std::scoped_lock lock(g_state.mutex);
			const State::Tilt before{g_state.manual, g_state.roll, g_state.pitch, g_state.lastRoll, g_state.lastPitch,
				{g_state.lastAcc[0], g_state.lastAcc[1], g_state.lastAcc[2]}};
			g_state.manual = true;
			g_state.roll = g_state.lastRoll = roll;
			g_state.pitch = g_state.lastPitch = pitch;
			ApplyMotion(m);
			g_state.manual = before.manual;
			g_state.roll = before.roll;
			g_state.pitch = before.pitch;
			g_state.lastRoll = before.lastRoll;
			g_state.lastPitch = before.lastPitch;
			std::copy(before.lastAcc, before.lastAcc + 3, g_state.lastAcc);
		}
		EditEntries(rows, [&](Entry& e) {
			int i = 0;
			ForEachMotionValue(m, [&](float& v) { e.motion[i++] = v; });
			e.hasMotion = true;
		});
	}

	// adds copies of the row at 'at' in front of it, or after the last row
	inline void InsertEntries(size_t at, size_t count)
	{
		std::scoped_lock lock(g_state.mutex);
		if (g_state.entries.empty())
			return;
		const bool ended = g_state.index == g_state.entries.size();
		at = std::min(at, g_state.entries.size());
		const Entry copy = g_state.entries[std::min(at, g_state.entries.size() - 1)];
		g_state.entries.insert(g_state.entries.begin() + at, count, copy);
		ForgetExpected(at);
		if (at < g_state.index)
			g_state.index += count; // keep playing from the same input
		// rows added after the movie finished: carry on playing, if the game is still paused there
		if (ended && at >= g_state.index && g_state.mode == Mode::Off && LatteTAS::paused)
			g_state.mode = Mode::Play;
	}

	// rows must be in increasing order
	inline void DeleteEntries(const std::vector<size_t>& rows)
	{
		std::scoped_lock lock(g_state.mutex);
		for (auto it = rows.rbegin(); it != rows.rend(); ++it)
		{
			if (*it >= g_state.entries.size() || g_state.entries.size() == 1)
				continue;
			g_state.entries.erase(g_state.entries.begin() + *it);
			ForgetExpected(*it);
			if (*it < g_state.index)
				g_state.index--;
		}
		if (g_state.mode == Mode::Play && g_state.index >= g_state.entries.size())
		{
			g_state.mode = Mode::Off;
			LatteTAS::pendingSteps = 0;
			LatteTAS::paused = true;
		}
	}

	// plays until the given row is the next to be used, then pauses
	inline bool PlayUntil(size_t row)
	{
		std::scoped_lock lock(g_state.mutex);
		if (g_state.mode != Mode::Play || row <= g_state.index || row >= g_state.entries.size())
			return false;
		g_state.pauseAt = row;
		LatteTAS::paused = false;
		return true;
	}

	inline bool SaveMovie(const std::filesystem::path& path)
	{
		std::scoped_lock lock(g_state.mutex);
		std::ofstream out(path, std::ios::trunc);
		out.imbue(std::locale::classic());
		out.precision(9);
		out << "# Cemu TAS movie v1\n";
		for (const Entry& e : g_state.entries)
		{
			out << std::dec << e.frame << ' ' << std::hex << e.hold << ' ' << e.lx << ' ' << e.ly << ' ' << e.rx << ' ' << e.ry
				<< ' ' << e.touch << ' ' << e.tx << ' ' << e.ty << ' ' << e.validity;
			if (e.hasMotion)
			{
				for (const float v : e.motion)
					out << ' ' << v;
			}
			out << '\n';
		}
		// the exact log stays valid up to the first edited row
		std::ofstream exact(WithSuffix(path, ".exact.txt"), std::ios::trunc);
		for (size_t i = 0; i < g_state.expected.size(); i++)
			WriteValues(exact, i + 1, g_state.expected[i]);
		return (bool)out;
	}

	// ---- savestates ----
	// keeps the comments and the first 'count' inputs of a movie, and counts one more rerecord
	inline unsigned CutMovie(const std::filesystem::path& path, size_t count)
	{
		std::ifstream in(path);
		std::vector<std::string> lines;
		std::string line;
		unsigned rerecords = 0;
		size_t kept = 0;
		while (std::getline(in, line))
		{
			if (line.rfind("# rerecords ", 0) == 0)
				rerecords = (unsigned)std::strtoul(line.c_str() + 12, nullptr, 10);
			else if (!line.empty() && line[0] != '#' && kept < count)
			{
				lines.push_back(line);
				kept++;
			}
		}
		in.close();
		rerecords++;
		std::error_code ec; // keep what was there before the cut
		std::filesystem::copy_file(path, WithSuffix(path, ".backup.txt"), std::filesystem::copy_options::overwrite_existing, ec);
		std::ofstream out(path, std::ios::trunc);
		out << "# Cemu TAS movie v1\n# rerecords " << rerecords << '\n';
		for (const auto& l : lines)
			out << l << '\n';
		return rerecords;
	}

	struct SavedState
	{
		Mode mode{Mode::Off};
		size_t index{0};
		uint32_t previousHold{0};
		float lastRoll{0}, lastPitch{0}, lastAcc[3]{};
	};
	inline SavedState g_saved;

	inline void SaveState()
	{
		std::scoped_lock lock(g_state.mutex);
		g_saved = {g_state.mode, g_state.index, g_state.previousHold, g_state.lastRoll, g_state.lastPitch,
			{g_state.lastAcc[0], g_state.lastAcc[1], g_state.lastAcc[2]}};
	}

	// rewinds the movie together with the game
	inline void LoadState()
	{
		std::scoped_lock lock(g_state.mutex);
		g_state.previousHold = g_saved.previousHold;
		g_state.lastRoll = g_saved.lastRoll;
		g_state.lastPitch = g_saved.lastPitch;
		std::copy(g_saved.lastAcc, g_saved.lastAcc + 3, g_state.lastAcc);
		g_state.pauseAt = 0;
		if (g_state.desyncAt > g_saved.index)
		{
			g_state.desyncAt = g_state.badInputs = 0;
			g_state.desyncLog.close();
		}
		g_state.checked = std::min(g_state.checked, g_saved.index);
		if (g_state.mode == Mode::Record)
		{
			// throw away what was recorded after the state was saved
			g_state.out.close();
			g_state.exactLog.close();
			g_state.rerecords = CutMovie(g_state.path, g_saved.index);
			g_state.out.open(g_state.path, std::ios::app);
			g_state.out.imbue(std::locale::classic());
			g_state.out.precision(9);

			const auto exactPath = WithSuffix(g_state.path, ".exact.txt");
			std::ifstream in(exactPath);
			std::vector<std::string> lines;
			std::string line;
			while (std::getline(in, line))
			{
				if (std::strtoull(line.c_str(), nullptr, 10) <= g_saved.index && !line.empty())
					lines.push_back(line);
			}
			in.close();
			g_state.exactLog.open(exactPath, std::ios::trunc);
			for (const auto& l : lines)
				g_state.exactLog << l << std::endl;
			g_state.index = g_saved.index;
		}
		else if (g_saved.mode == Mode::Play && g_saved.index < g_state.entries.size())
		{
			g_state.mode = Mode::Play;
			g_state.index = g_saved.index;
		}
	}

	inline std::string StatusText()
	{
		std::scoped_lock lock(g_state.mutex);
		// the result stays on screen after the movie ends
		std::string check;
		if (g_state.desyncAt)
			check = "  DESYNC at input " + std::to_string(g_state.desyncAt) + " (" + g_state.desyncWhat + ")";
		else if (g_state.checked)
			check = "  exact match (" + std::to_string(g_state.checked) + " inputs)";
		else if (g_state.mode == Mode::Play && g_state.expected.empty())
			check = "  no exact log";
		if (g_state.mode == Mode::Off)
			return check;
		if (g_state.mode == Mode::Record)
			return "REC input " + std::to_string(g_state.index) + "  rerecords " + std::to_string(g_state.rerecords) + check;
		if (g_state.mode == Mode::Play)
			return "PLAY input " + std::to_string(g_state.index) + "/" + std::to_string(g_state.entries.size()) + "  drift " + std::to_string(g_state.drift) + check;
		return "";
	}
}
