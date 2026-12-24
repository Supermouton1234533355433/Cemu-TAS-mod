#pragma once

#include <wx/wx.h>
#include <wx/listctrl.h>
#include <wx/timer.h>
#include <cmath>
#include <functional>

#include "Cafe/CafeSystem.h"
#include "Cafe/HW/MMU/MMU.h"

// BizHawk style RAM search: compare each value with what it was at the previous filter
class RamSearchWindow : public wxFrame
{
public:
	// type indices match the RAM watch window
	using AddCallback = std::function<void(uint32 address, int watchType)>;

	RamSearchWindow(wxWindow* parent, AddCallback onAdd)
		: wxFrame(parent, wxID_ANY, "RAM search", wxDefaultPosition, wxSize(640, 500)), m_onAdd(onAdd), m_timer(this)
	{
		auto* panel = new wxPanel(this);
		auto* sizer = new wxBoxSizer(wxVERTICAL);
		auto* top = new wxBoxSizer(wxHORIZONTAL);
		auto* bottom = new wxBoxSizer(wxHORIZONTAL);
		auto addButton = [&](wxSizer* row, const char* label, auto action) {
			auto* button = new wxButton(panel, wxID_ANY, label);
			button->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
			row->Add(button, 0, wxRIGHT, 5);
		};

		const wxString types[] = {"float", "s32", "u32", "s16", "u16"};
		m_type = new wxChoice(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, 5, types);
		m_type->SetSelection(0);
		top->Add(m_type, 0, wxRIGHT, 5);
		addButton(top, "New search", [this] { Start(); });
		m_value = new wxTextCtrl(panel, wxID_ANY);
		top->Add(m_value, 0, wxRIGHT, 5);
		addButton(top, "Equal to value", [this] { Filter(Equal); });

		addButton(bottom, "Increased", [this] { Filter(Increased); });
		addButton(bottom, "Decreased", [this] { Filter(Decreased); });
		addButton(bottom, "Changed", [this] { Filter(Changed); });
		addButton(bottom, "Unchanged", [this] { Filter(Unchanged); });
		addButton(bottom, "Add to watch", [this] { AddSelected(); });

		m_status = new wxStaticText(panel, wxID_ANY, "Pick a type and press New search.");
		m_list = new wxListCtrl(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
		m_list->AppendColumn("Address", wxLIST_FORMAT_LEFT, 120);
		m_list->AppendColumn("Value", wxLIST_FORMAT_LEFT, 200);
		m_list->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent&) { AddSelected(); });

		sizer->Add(top, 0, wxALL, 5);
		sizer->Add(bottom, 0, wxALL, 5);
		sizer->Add(m_status, 0, wxALL, 5);
		sizer->Add(m_list, 1, wxEXPAND | wxALL, 5);
		panel->SetSizer(sizer);

		Bind(wxEVT_TIMER, [this](wxTimerEvent&) { UpdateValues(); });
		m_timer.Start(100);
	}

private:
	enum Op { Equal, Increased, Decreased, Changed, Unchanged };
	static constexpr size_t kMaxShown = 500;

	struct Region
	{
		uint32 base;
		std::vector<uint8> previous; // copy of memory at the last filter
		std::vector<uint8> alive; // one flag per value
	};

	uint32 Size() const
	{
		return m_searchType >= 3 ? 2 : 4;
	}

	// values are big-endian
	double Decode(const uint8* p) const
	{
		if (m_searchType >= 3)
		{
			const uint16 v = (uint16)((p[0] << 8) | p[1]);
			return m_searchType == 3 ? (double)(short)v : (double)v;
		}
		const uint32 v = ((uint32)p[0] << 24) | ((uint32)p[1] << 16) | ((uint32)p[2] << 8) | p[3];
		if (m_searchType == 0)
		{
			float f;
			memcpy(&f, &v, sizeof(f));
			return f;
		}
		return m_searchType == 1 ? (double)(int)v : (double)v;
	}

	void Start()
	{
		if (!CafeSystem::IsTitleRunning())
			return;
		wxBusyCursor busy;
		m_regions.clear();
		m_searchType = m_type->GetSelection();
		m_titleId = CafeSystem::GetForegroundTitleId();
		m_count = 0;
		for (const auto& range : memory_getMMURanges())
		{
			// MEM2, where games keep their data
			if (!range->isMapped() || range->getBase() < 0x10000000 || range->getBase() >= 0x50000000)
				continue;
			Region r;
			r.base = range->getBase();
			const uint8* p = range->getPtr();
			r.previous.assign(p, p + range->getSize());
			r.alive.assign(range->getSize() / Size(), 1);
			m_count += r.alive.size();
			m_regions.push_back(std::move(r));
		}
		ShowResults();
	}

	bool SameGame() const
	{
		return CafeSystem::IsTitleRunning() && CafeSystem::GetForegroundTitleId() == m_titleId;
	}

	void Filter(Op op)
	{
		if (m_regions.empty() || !SameGame())
			return;
		double wanted = 0;
		if (op == Equal && !m_value->GetValue().ToCDouble(&wanted))
		{
			m_status->SetLabel("Type a number first (use a dot for decimals).");
			return;
		}
		wxBusyCursor busy;
		const uint32 size = Size();
		const double tolerance = m_searchType == 0 ? 0.5 : 0.0;
		m_count = 0;
		for (auto& r : m_regions)
		{
			const uint8* now = memory_getPointerFromVirtualOffset(r.base);
			for (size_t i = 0; i < r.alive.size(); i++)
			{
				if (!r.alive[i])
					continue;
				const double v = Decode(now + i * size);
				const double old = Decode(r.previous.data() + i * size);
				bool keep = std::isfinite(v);
				if (op == Equal) keep = keep && std::fabs(v - wanted) <= tolerance;
				else if (op == Increased) keep = keep && v > old;
				else if (op == Decreased) keep = keep && v < old;
				else if (op == Changed) keep = keep && v != old;
				else keep = keep && v == old;
				r.alive[i] = keep;
				m_count += keep;
			}
			memcpy(r.previous.data(), now, r.previous.size());
		}
		ShowResults();
	}

	void ShowResults()
	{
		m_status->SetLabel(wxString::Format("%llu results (first %d shown)", (unsigned long long)m_count, (int)kMaxShown));
		m_list->DeleteAllItems();
		m_shown.clear();
		for (const auto& r : m_regions)
		{
			for (size_t i = 0; i < r.alive.size() && m_shown.size() < kMaxShown; i++)
			{
				if (!r.alive[i])
					continue;
				const uint32 address = r.base + (uint32)(i * Size());
				m_list->InsertItem(m_shown.size(), wxString::Format("%08X", (unsigned)address));
				m_shown.push_back(address);
			}
		}
		UpdateValues();
	}

	void UpdateValues()
	{
		if (!SameGame())
			return;
		for (size_t i = 0; i < m_shown.size(); i++)
		{
			const wxString value = wxString::Format("%.6f", Decode(memory_getPointerFromVirtualOffset(m_shown[i])));
			if (m_list->GetItemText(i, 1) != value)
				m_list->SetItem(i, 1, value);
		}
	}

	void AddSelected()
	{
		const long i = m_list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
		if (i < 0)
			return;
		const int watchTypes[] = {6, 5, 4, 3, 2};
		m_onAdd(m_shown[i], watchTypes[m_searchType]);
	}

	AddCallback m_onAdd;
	wxTimer m_timer;
	wxChoice* m_type;
	wxTextCtrl* m_value;
	wxStaticText* m_status;
	wxListCtrl* m_list;
	std::vector<Region> m_regions;
	std::vector<uint32> m_shown;
	int m_searchType{0};
	uint64 m_titleId{0};
	unsigned long long m_count{0};
};
