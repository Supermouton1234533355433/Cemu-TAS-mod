#pragma once

#include <wx/wx.h>
#include <wx/vscroll.h>
#include <wx/dcbuffer.h>
#include <functional>
#include <set>
#include <wx/numdlg.h>
#include <wx/textdlg.h>
#include <wx/filedlg.h>
#include <wx/timer.h>
#include <algorithm>
#include <cmath>
#include <vector>

#include "Cafe/HW/Latte/Core/LatteTAS.h"
#include "Cafe/OS/libs/vpad/TASMovie.h"

namespace TASEditor
{
	struct Button { const char* name; uint32_t bit; };
	inline constexpr Button kButtons[] = {{"A", 0x8000}, {"B", 0x4000}, {"X", 0x2000}, {"Y", 0x1000}, {"L", 0x20}, {"R", 0x10},
		{"ZL", 0x80}, {"ZR", 0x40}, {"+", 0x8}, {"-", 0x4}, {"Up", 0x200}, {"Down", 0x100}, {"Left", 0x800}, {"Right", 0x400}};
	inline constexpr int kButtonCount = 14;
	// columns: input number, buttons, then these
	inline constexpr const char* kValueColumns[] = {"LX", "LY", "RX", "RY", "Touch", "Roll", "Pitch"};
	enum { kLX = kButtonCount + 1, kLY, kRX, kRY, kTouch, kRoll, kPitch };

	inline float Roll(const TASMovie::Entry& e)
	{
		return e.hasMotion ? std::asin(std::clamp(-e.motion[0], -1.0f, 1.0f)) * 57.29578f : 0.0f;
	}

	inline float Pitch(const TASMovie::Entry& e)
	{
		return e.hasMotion ? std::atan2(-e.motion[2], -e.motion[1]) * 57.29578f : 0.0f;
	}

	// pushes a stick value and the direction bits games expect
	inline void SetStick(TASMovie::Entry& e, int column, float v)
	{
		float* sticks[] = {&e.lx, &e.ly, &e.rx, &e.ry};
		*sticks[column - kLX] = v;
		const uint32_t negative[] = {0x40000000, 0x08000000, 0x04000000, 0x00800000};
		const uint32_t positive[] = {0x20000000, 0x10000000, 0x02000000, 0x01000000};
		const int i = column - kLX;
		e.hold &= ~(negative[i] | positive[i]);
		if (v <= -0.5f)
			e.hold |= negative[i];
		else if (v >= 0.5f)
			e.hold |= positive[i];
	}

	inline constexpr int kRowHeight = 22;
	inline constexpr int kColumnCount = 1 + kButtonCount + 7;

	inline int ColumnWidth(int column)
	{
		return column == 0 ? 70 : column <= kButtonCount ? 40 : 66;
	}

	inline int ColumnAt(int x)
	{
		for (int c = 0; c < kColumnCount; c++)
		{
			if (x < ColumnWidth(c))
				return c;
			x -= ColumnWidth(c);
		}
		return -1;
	}

	inline wxString CellText(const TASMovie::Entry& e, size_t row, int column)
	{
		if (column == 0)
			return wxString::Format("%zu", row + 1);
		if (column <= kButtonCount)
			return (e.hold & kButtons[column - 1].bit) ? kButtons[column - 1].name : "";
		switch (column)
		{
		case kLX: return wxString::Format("%.3f", e.lx);
		case kLY: return wxString::Format("%.3f", e.ly);
		case kRX: return wxString::Format("%.3f", e.rx);
		case kRY: return wxString::Format("%.3f", e.ry);
		case kTouch:
			if (!e.touch)
				return "";
			return wxString::Format("%d,%d", (int)std::lround((e.tx - 92.0f) / 3883.0f * 853.0f), (int)std::lround((4095.0f - 254.0f - e.ty) / 3694.0f * 479.0f));
		case kRoll: return wxString::Format("%.1f", Roll(e));
		default: return wxString::Format("%.1f", Pitch(e));
		}
	}

	// column titles
	class Header : public wxPanel
	{
	public:
		Header(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, kRowHeight))
		{
			Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
				wxPaintDC dc(this);
				dc.SetFont(GetFont());
				int x = 0;
				for (int c = 0; c < kColumnCount; c++)
				{
					const wxString name = c == 0 ? wxString("Input") : c <= kButtonCount ? wxString(kButtons[c - 1].name) : wxString(kValueColumns[c - kLX]);
					dc.DrawText(name, x + 4, 3);
					x += ColumnWidth(c);
				}
			});
		}
	};

	// draws only the rows on screen
	class Grid : public wxVScrolledWindow
	{
	public:
		std::set<size_t> selected;
		std::function<void(size_t, int)> onCell; // a cell was clicked without Shift or Ctrl

		Grid(wxWindow* parent) : wxVScrolledWindow(parent, wxID_ANY)
		{
			SetBackgroundStyle(wxBG_STYLE_PAINT);
			Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
			Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
			Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { Click(e); });
		}

	protected:
		wxCoord OnGetRowHeight(size_t) const override
		{
			return kRowHeight;
		}

	private:
		void Paint()
		{
			wxAutoBufferedPaintDC dc(this);
			dc.SetBackground(*wxWHITE_BRUSH);
			dc.Clear();
			dc.SetFont(GetFont());
			dc.SetTextForeground(*wxBLACK);
			const size_t used = TASMovie::UsedCount();
			int y = 0;
			for (size_t row = GetVisibleRowsBegin(); row < GetVisibleRowsEnd(); row++, y += kRowHeight)
			{
				TASMovie::Entry e{};
				if (!TASMovie::GetEntry(row, e))
					break;
				const wxColour colour = selected.count(row) ? wxColour(150, 195, 255)
					: row < used ? wxColour(215, 215, 215) : row == used ? wxColour(255, 220, 90) : wxColour(255, 255, 255);
				dc.SetPen(wxPen(wxColour(190, 190, 190)));
				dc.SetBrush(wxBrush(colour));
				int x = 0;
				for (int c = 0; c < kColumnCount; c++)
				{
					dc.DrawRectangle(x, y, ColumnWidth(c) + 1, kRowHeight + 1);
					const wxString text = CellText(e, row, c);
					if (!text.empty())
						dc.DrawText(text, x + 4, y + 3);
					x += ColumnWidth(c);
				}
			}
		}

		void Click(wxMouseEvent& event)
		{
			SetFocus();
			const size_t row = GetVisibleRowsBegin() + event.GetY() / kRowHeight;
			const int column = ColumnAt(event.GetX());
			if (row >= GetRowCount() || column < 0)
				return;
			if (event.ShiftDown() && !selected.empty())
			{
				const size_t from = std::min(m_anchor, row), to = std::max(m_anchor, row);
				selected.clear();
				for (size_t r = from; r <= to; r++)
					selected.insert(r);
			}
			else if (event.ControlDown())
			{
				if (!selected.erase(row))
					selected.insert(row);
				m_anchor = row;
			}
			else
			{
				// clicking inside a selection keeps it, so that all of it can be changed
				if (!selected.count(row) || column == 0)
					selected = {row};
				m_anchor = row;
				if (column > 0 && onCell)
					onCell(row, column);
			}
			Refresh();
		}

		size_t m_anchor{0};
	};
}

class TASEditorWindow : public wxFrame
{
public:
	TASEditorWindow(wxWindow* parent)
		: wxFrame(parent, wxID_ANY, "TAS editor", wxDefaultPosition, wxSize(1150, 600)), m_timer(this)
	{
		auto* panel = new wxPanel(this);
		auto* sizer = new wxBoxSizer(wxVERTICAL);
		auto* buttons = new wxBoxSizer(wxHORIZONTAL);
		auto addButton = [&](const char* label, auto action) {
			auto* button = new wxButton(panel, wxID_ANY, label);
			button->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
			buttons->Add(button, 0, wxRIGHT, 5);
		};
		addButton("Pause / resume", [] { LatteTAS::TogglePause(); });
		addButton("Frame advance", [] { LatteTAS::FrameAdvance(); });
		addButton("Play to selected", [this] { PlayToSelected(); });
		addButton("Insert rows", [this] { Insert(); });
		addButton("Append rows", [this] { Append(); });
		addButton("Delete rows", [this] { Delete(); });
		addButton("Save movie as", [this] { SaveAs(); });
		m_follow = new wxCheckBox(panel, wxID_ANY, "Follow playback");
		m_follow->SetValue(true);
		buttons->Add(m_follow, 0, wxALIGN_CENTER_VERTICAL);
		sizer->Add(buttons, 0, wxALL, 5);
		m_status = new wxStaticText(panel, wxID_ANY, "");
		sizer->Add(m_status, 0, wxLEFT | wxBOTTOM, 5);
		sizer->Add(new TASEditor::Header(panel), 0, wxEXPAND | wxLEFT | wxRIGHT, 5);
		m_list = new TASEditor::Grid(panel);
		m_list->onCell = [this](size_t row, int column) { OnCell(row, column); };
		sizer->Add(m_list, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 5);
		panel->SetSizer(sizer);

		Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Update_(); });
		m_timer.Start(150);
		Update_();
	}

private:
	std::vector<size_t> Selection() const
	{
		return std::vector<size_t>(m_list->selected.begin(), m_list->selected.end());
	}

	// redraws only when the movie or the playback position changed
	void Update_()
	{
		const size_t count = TASMovie::EntryCount();
		const size_t used = TASMovie::UsedCount();
		if (count == m_lastCount && used == m_lastUsed)
			return;
		if (count != m_lastCount)
		{
			m_list->SetRowCount(count);
			m_list->selected.clear();
		}
		m_status->SetLabel(count == 0 ? wxString("No movie loaded. Choose Tools > Play TAS movie before launching the game.")
			: wxString::Format("Next input: %zu of %zu. Grey rows have been played: changing those needs Save, then a replay from boot.", std::min(used + 1, count), count));
		if (used != m_lastUsed && m_follow->GetValue() && count)
			m_list->ScrollToRow(used > 5 ? used - 5 : 0);
		m_lastCount = count;
		m_lastUsed = used;
		m_list->Refresh();
	}

	// click a button cell to toggle it, or a value cell to type one. Applies to all selected rows
	void OnCell(size_t row, int column)
	{
		const std::vector<size_t> rows = Selection();
		TASMovie::Entry e{};
		if (!TASMovie::GetEntry(row, e))
			return;
		if (column <= TASEditor::kButtonCount)
		{
			const uint32_t bit = TASEditor::kButtons[column - 1].bit;
			const bool press = (e.hold & bit) == 0;
			TASMovie::EditEntries(rows, [&](TASMovie::Entry& x) { x.hold = press ? (x.hold | bit) : (x.hold & ~bit); });
		}
		else
			EditValue(column, e, rows);
		m_list->Refresh();
	}

	void EditValue(int column, const TASMovie::Entry& e, const std::vector<size_t>& rows)
	{
		using namespace TASEditor;
		const bool touch = column == kTouch;
		wxTextEntryDialog dialog(this, touch ? "Touch position as X,Y (0-853, 0-479). Leave empty for no touch."
			: column >= kRoll ? "Angle in degrees (-90 to 90)" : "Stick value (-1 to 1)",
			kValueColumns[column - kLX], CellText(e, 0, column));
		if (dialog.ShowModal() != wxID_OK)
			return;
		const wxString text = dialog.GetValue().Trim().Trim(false);
		if (touch)
		{
			long x = 0, y = 0;
			const bool pressed = !text.empty();
			if (pressed && (!text.BeforeFirst(',').ToLong(&x) || !text.AfterFirst(',').ToLong(&y) || x < 0 || x > 853 || y < 0 || y > 479))
				return;
			TASMovie::EditEntries(rows, [&](TASMovie::Entry& t) {
				t.touch = pressed;
				t.validity = pressed ? 0 : 3;
				if (pressed)
				{
					t.tx = (unsigned)(x / 853.0f * 3883.0f + 92.0f);
					t.ty = (unsigned)(4095.0f - y / 479.0f * 3694.0f - 254.0f);
				}
			});
			return;
		}
		double v;
		if (!text.ToDouble(&v) && !text.ToCDouble(&v))
			return;
		if (column >= kRoll)
		{
			const float angle = (float)std::clamp(v, -90.0, 90.0);
			TASMovie::SetTilt(rows, column == kRoll ? angle : Roll(e), column == kPitch ? angle : Pitch(e));
			return;
		}
		const float value = (float)std::clamp(v, -1.0, 1.0);
		TASMovie::EditEntries(rows, [&](TASMovie::Entry& t) { SetStick(t, column, value); });
	}

	void PlayToSelected()
	{
		const auto rows = Selection();
		if (rows.empty() || !TASMovie::PlayUntil(rows.front()))
			wxMessageBox("Select a row after the next input, while a movie is playing.", "TAS editor", wxOK, this);
	}

	long AskCount()
	{
		return wxGetNumberFromUser("How many rows?", "Rows", "TAS editor", 1, 1, 100000, this);
	}

	void Insert()
	{
		const auto rows = Selection();
		if (rows.empty())
			return;
		const long count = AskCount();
		if (count > 0)
			TASMovie::InsertEntries(rows.front(), (size_t)count);
		Update_();
	}

	void Append()
	{
		const long count = AskCount();
		if (count > 0)
			TASMovie::InsertEntries(TASMovie::EntryCount(), (size_t)count);
		Update_();
	}

	void Delete()
	{
		TASMovie::DeleteEntries(Selection());
		Update_();
	}

	void SaveAs()
	{
		wxFileDialog dialog(this, "Save movie", "", "movie_edited.txt", "Text files (*.txt)|*.txt", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
		if (dialog.ShowModal() == wxID_OK && !TASMovie::SaveMovie(fs::path(dialog.GetPath().ToStdWstring())))
			wxMessageBox("Could not save the movie.", "TAS editor", wxOK, this);
	}

	wxTimer m_timer;
	TASEditor::Grid* m_list;
	wxStaticText* m_status;
	wxCheckBox* m_follow;
	size_t m_lastUsed{(size_t)-1};
	size_t m_lastCount{(size_t)-1};
};
