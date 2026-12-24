#pragma once

#include <wx/wx.h>
#include <wx/listctrl.h>
#include <wx/timer.h>
#include <fstream>

#include "Cafe/CafeSystem.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/HW/Latte/Core/LatteTAS.h"
#include "config/ActiveSettings.h"
#include "RamSearchWindow.h"

// RAM watch list with poking. Values in Wii U memory are big-endian
class RamWatchWindow : public wxFrame
{
	enum Type { U8, S8, U16, S16, U32, S32, F32, TypeCount };
	static constexpr const char* kTypeNames[TypeCount] = {"u8", "s8", "u16", "s16", "u32", "s32", "float"};
	static constexpr uint32 kTypeSizes[TypeCount] = {1, 1, 2, 2, 4, 4, 4};

	struct Watch
	{
		uint32 address;
		int type;
		wxString name;
	};

public:
	RamWatchWindow(wxWindow* parent)
		: wxFrame(parent, wxID_ANY, "RAM watch", wxDefaultPosition, wxSize(800, 400)), m_timer(this)
	{
		auto* panel = new wxPanel(this);
		auto* sizer = new wxBoxSizer(wxVERTICAL);

		m_list = new wxListCtrl(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
		m_list->AppendColumn("Name", wxLIST_FORMAT_LEFT, 180);
		m_list->AppendColumn("Address", wxLIST_FORMAT_LEFT, 110);
		m_list->AppendColumn("Type", wxLIST_FORMAT_LEFT, 60);
		m_list->AppendColumn("Value", wxLIST_FORMAT_LEFT, 160);
		sizer->Add(m_list, 1, wxEXPAND | wxALL, 5);

		auto* buttons = new wxBoxSizer(wxHORIZONTAL);
		auto addButton = [&](const char* label, auto action) {
			auto* button = new wxButton(panel, wxID_ANY, label);
			button->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
			buttons->Add(button, 0, wxRIGHT, 5);
		};
		addButton("Add", [this] { AddWatch(); });
		addButton("Remove", [this] { RemoveWatch(); });
		addButton("Poke", [this] { Poke(); });
		addButton("Search", [this] {
			(new RamSearchWindow(this, [this](uint32 address, int type) {
				m_watches.push_back({address, type, "found"});
				Rebuild();
				Save();
			}))->Show();
		});
		addButton("Save list", [this] { SaveAs(); });
		addButton("Load list", [this] { LoadFrom(); });
		addButton("Pause / resume", [] { LatteTAS::TogglePause(); });
		addButton("Frame advance", [] { LatteTAS::FrameAdvance(); });
		sizer->Add(buttons, 0, wxALL, 5);
		panel->SetSizer(sizer);

		m_list->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) { Poke(); });
		Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Refresh_(); });
		m_timer.Start(50);
	}

private:
	static bool Read(const Watch& w, uint32& raw)
	{
		if (!CafeSystem::IsTitleRunning() || !memory_isAddressRangeAccessible(w.address, kTypeSizes[w.type]))
			return false;
		const uint8* p = memory_getPointerFromVirtualOffset(w.address);
		raw = 0;
		for (uint32 i = 0; i < kTypeSizes[w.type]; i++)
			raw = (raw << 8) | p[i];
		return true;
	}

	static wxString Format(const Watch& w)
	{
		uint32 raw;
		if (!Read(w, raw))
			return "---";
		switch (w.type)
		{
		case S8: return wxString::Format("%d", (int)(signed char)raw);
		case S16: return wxString::Format("%d", (int)(short)raw);
		case S32: return wxString::Format("%d", (int)raw);
		case F32:
		{
			float f;
			memcpy(&f, &raw, sizeof(f));
			return wxString::Format("%.6f", f);
		}
		default: return wxString::Format("%u", (unsigned)raw);
		}
	}

	// parses the text as the watch's type and returns the bytes to write
	static bool Parse(int type, const wxString& text, uint32& raw)
	{
		if (type == F32)
		{
			double d;
			if (!text.ToCDouble(&d))
				return false;
			const float f = (float)d;
			memcpy(&raw, &f, sizeof(f));
			return true;
		}
		long long v;
		if (!text.ToLongLong(&v))
			return false;
		const int bits = kTypeSizes[type] * 8;
		const bool isSigned = type == S8 || type == S16 || type == S32;
		const long long lo = isSigned ? -(1LL << (bits - 1)) : 0;
		const long long hi = isSigned ? (1LL << (bits - 1)) - 1 : (1LL << bits) - 1;
		if (v < lo || v > hi)
			return false;
		raw = (uint32)v;
		return true;
	}

	long Selected() const
	{
		return m_list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	}

	void AddWatch()
	{
		if (!CafeSystem::IsTitleRunning())
		{
			wxMessageBox("Start a game first.", "RAM watch", wxOK, this);
			return;
		}
		wxTextEntryDialog addressDialog(this, "Address (hexadecimal, for example 10A3AAE8)", "Add watch");
		if (addressDialog.ShowModal() != wxID_OK)
			return;
		unsigned long address;
		if (!addressDialog.GetValue().ToULong(&address, 16))
		{
			wxMessageBox("That is not a hexadecimal address.", "RAM watch", wxOK, this);
			return;
		}
		wxArrayString types;
		for (const char* name : kTypeNames)
			types.Add(name);
		wxSingleChoiceDialog typeDialog(this, "Value type", "Add watch", types);
		if (typeDialog.ShowModal() != wxID_OK)
			return;
		wxTextEntryDialog nameDialog(this, "Name", "Add watch");
		if (nameDialog.ShowModal() != wxID_OK)
			return;
		m_watches.push_back({(uint32)address, typeDialog.GetSelection(), nameDialog.GetValue()});
		Rebuild();
		Save();
	}

	void RemoveWatch()
	{
		const long i = Selected();
		if (i < 0)
			return;
		m_watches.erase(m_watches.begin() + i);
		Rebuild();
		Save();
	}

	void Poke()
	{
		const long i = Selected();
		if (i < 0)
			return;
		const Watch w = m_watches[i];
		wxTextEntryDialog dialog(this, "New value", "Poke " + w.name, Format(w));
		if (dialog.ShowModal() != wxID_OK)
			return;
		uint32 raw, current;
		if (!Parse(w.type, dialog.GetValue(), raw) || !Read(w, current))
		{
			wxMessageBox("Invalid value or address.", "RAM watch", wxOK, this);
			return;
		}
		uint8* p = memory_getPointerFromVirtualOffset(w.address);
		const uint32 size = kTypeSizes[w.type];
		for (uint32 b = 0; b < size; b++)
			p[b] = (uint8)(raw >> (8 * (size - 1 - b)));
	}

	// one watch list per game
	fs::path ListPath() const
	{
		return ActiveSettings::GetUserDataPath("ramwatch_{:016x}.txt", m_titleId);
	}

	void SaveAs()
	{
		wxFileDialog dialog(this, "Save watch list", "", "watches.txt", "Text files (*.txt)|*.txt", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
		if (dialog.ShowModal() == wxID_OK)
			Save(fs::path(dialog.GetPath().ToStdWstring()));
	}

	void LoadFrom()
	{
		wxFileDialog dialog(this, "Load watch list", "", "", "Text files (*.txt)|*.txt", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
		if (dialog.ShowModal() != wxID_OK)
			return;
		Load(fs::path(dialog.GetPath().ToStdWstring()));
		Rebuild();
		Save();
	}

	// automatic per-game list
	void Save() const
	{
		Save(ListPath());
	}

	void Save(const fs::path& path) const
	{
		std::ofstream file(path);
		for (const auto& w : m_watches)
			file << std::hex << w.address << ' ' << std::dec << w.type << ' ' << w.name.utf8_string() << '\n';
	}

	void Load(const fs::path& path)
	{
		m_watches.clear();
		std::ifstream file(path);
		uint32 address;
		int type;
		std::string name;
		while (file >> std::hex >> address >> std::dec >> type && std::getline(file >> std::ws, name))
		{
			if (type >= 0 && type < TypeCount)
				m_watches.push_back({address, type, wxString::FromUTF8(name.c_str())});
		}
	}

	void Rebuild()
	{
		m_list->DeleteAllItems();
		for (size_t i = 0; i < m_watches.size(); i++)
		{
			const auto& w = m_watches[i];
			m_list->InsertItem(i, w.name);
			m_list->SetItem(i, 1, wxString::Format("%08X", (unsigned)w.address));
			m_list->SetItem(i, 2, kTypeNames[w.type]);
			m_list->SetItem(i, 3, Format(w));
		}
	}

	void Refresh_()
	{
		if (CafeSystem::IsTitleRunning() && CafeSystem::GetForegroundTitleId() != m_titleId)
		{
			m_titleId = CafeSystem::GetForegroundTitleId();
			Load(ListPath());
			Rebuild();
			return;
		}
		for (size_t i = 0; i < m_watches.size(); i++)
		{
			const wxString value = Format(m_watches[i]);
			if (m_list->GetItemText(i, 3) != value)
				m_list->SetItem(i, 3, value);
		}
	}

	wxListCtrl* m_list;
	wxTimer m_timer;
	std::vector<Watch> m_watches;
	uint64 m_titleId{0};
};
