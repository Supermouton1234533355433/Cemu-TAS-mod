#pragma once

#include <wx/wx.h>
#include <wx/dcbuffer.h>
#include <wx/spinctrl.h>
#include <algorithm>
#include <cmath>
#include <functional>

#include "Cafe/HW/Latte/Core/LatteTAS.h"
#include "Cafe/OS/libs/vpad/TASMovie.h"

// draggable analog stick with exact value boxes
class TASStick : public wxPanel
{
public:
	TASStick(wxWindow* parent, const char* title, std::function<void()> onChange)
		: wxPanel(parent), m_onChange(onChange)
	{
		auto* sizer = new wxBoxSizer(wxVERTICAL);
		sizer->Add(new wxStaticText(this, wxID_ANY, title), 0, wxALIGN_CENTER);
		m_pad = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxSize(kSize, kSize));
		m_pad->SetBackgroundStyle(wxBG_STYLE_PAINT);
		sizer->Add(m_pad, 0, wxALIGN_CENTER | wxALL, 5);
		for (int i = 0; i < 2; i++)
		{
			auto* row = new wxBoxSizer(wxHORIZONTAL);
			row->Add(new wxStaticText(this, wxID_ANY, i == 0 ? "X " : "Y "), 0, wxALIGN_CENTER_VERTICAL);
			m_box[i] = new wxSpinCtrlDouble(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, -1.0, 1.0, 0.0, 0.01);
			m_box[i]->SetDigits(4);
			m_box[i]->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { Changed(); });
			row->Add(m_box[i], 0);
			sizer->Add(row, 0, wxALIGN_CENTER | wxBOTTOM, 3);
		}
		SetSizer(sizer);

		m_pad->Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
			wxAutoBufferedPaintDC dc(m_pad);
			dc.SetBackground(*wxWHITE_BRUSH);
			dc.Clear();
			const int c = kSize / 2;
			dc.SetBrush(*wxTRANSPARENT_BRUSH);
			dc.SetPen(*wxGREY_PEN);
			dc.DrawCircle(c, c, c - 2);
			dc.DrawLine(c, 0, c, kSize);
			dc.DrawLine(0, c, kSize, c);
			dc.SetBrush(*wxRED_BRUSH);
			dc.DrawCircle(c + (int)(X() * (c - 6)), c - (int)(Y() * (c - 6)), 6);
		});
		auto drag = [this](wxMouseEvent& e) {
			if (!e.LeftIsDown())
				return;
			const double c = kSize / 2;
			double x = (e.GetX() - c) / (c - 6);
			double y = (c - e.GetY()) / (c - 6);
			// keep inside the stick's circle
			const double length = std::sqrt(x * x + y * y);
			if (length > 1.0)
			{
				x /= length;
				y /= length;
			}
			Set(x, y);
		};
		m_pad->Bind(wxEVT_LEFT_DOWN, drag);
		m_pad->Bind(wxEVT_MOTION, drag);
	}

	float X() const { return (float)m_box[0]->GetValue(); }
	float Y() const { return (float)m_box[1]->GetValue(); }

	void Set(double x, double y)
	{
		m_box[0]->SetValue(x);
		m_box[1]->SetValue(y);
		Changed();
	}

private:
	static constexpr int kSize = 140;

	void Changed()
	{
		m_pad->Refresh();
		m_onChange();
	}

	std::function<void()> m_onChange;
	wxPanel* m_pad;
	wxSpinCtrlDouble* m_box[2];
};

class TASInputWindow : public wxFrame
{
	static constexpr int kButtons = 17;

public:
	TASInputWindow(wxWindow* parent)
		: wxFrame(parent, wxID_ANY, "TASInput", wxDefaultPosition, wxDefaultSize)
	{
		static const char* names[kButtons] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "Plus", "Minus", "Home",
			"Up", "Down", "Left", "Right", "L stick click", "R stick click"};
		auto* panel = new wxPanel(this);
		auto* sizer = new wxBoxSizer(wxVERTICAL);

		m_enabled = new wxCheckBox(panel, wxID_ANY, "Use TASInput instead of my controller");
		m_enabled->SetValue(true);
		m_enabled->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Apply(); });
		sizer->Add(m_enabled, 0, wxALL, 8);

		auto* grid = new wxGridSizer(4, 5, 10);
		for (int i = 0; i < kButtons; i++)
		{
			m_buttons[i] = new wxCheckBox(panel, wxID_ANY, names[i]);
			m_buttons[i]->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Apply(); });
			grid->Add(m_buttons[i]);
		}
		sizer->Add(grid, 0, wxALL, 8);

		auto* sticks = new wxBoxSizer(wxHORIZONTAL);
		auto changed = [this] { Apply(); };
		m_left = new TASStick(panel, "Left stick", changed);
		m_right = new TASStick(panel, "Right stick", changed);
		sticks->Add(m_left, 0, wxRIGHT, 20);
		sticks->Add(m_right);
		sizer->Add(sticks, 0, wxALL, 8);

		// touchscreen: click or drag to touch, untick to release
		auto* touchRow = new wxBoxSizer(wxHORIZONTAL);
		m_touching = new wxCheckBox(panel, wxID_ANY, "Touching");
		m_touchX = new wxSpinCtrl(panel, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0, 853, 427);
		m_touchY = new wxSpinCtrl(panel, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0, 479, 240);
		touchRow->Add(m_touching, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
		touchRow->Add(new wxStaticText(panel, wxID_ANY, "X "), 0, wxALIGN_CENTER_VERTICAL);
		touchRow->Add(m_touchX, 0, wxRIGHT, 10);
		touchRow->Add(new wxStaticText(panel, wxID_ANY, "Y "), 0, wxALIGN_CENTER_VERTICAL);
		touchRow->Add(m_touchY);
		sizer->Add(touchRow, 0, wxLEFT | wxRIGHT, 8);
		m_touchPad = new wxPanel(panel, wxID_ANY, wxDefaultPosition, wxSize(427, 240));
		m_touchPad->SetBackgroundStyle(wxBG_STYLE_PAINT);
		sizer->Add(m_touchPad, 0, wxALL, 8);
		m_touching->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { Apply(); });
		m_touchX->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { Apply(); });
		m_touchY->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { Apply(); });
		m_touchPad->Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
			wxAutoBufferedPaintDC dc(m_touchPad);
			dc.SetBackground(*wxWHITE_BRUSH);
			dc.Clear();
			dc.SetPen(*wxGREY_PEN);
			dc.SetBrush(*wxTRANSPARENT_BRUSH);
			dc.DrawRectangle(0, 0, 427, 240);
			dc.DrawText("GamePad screen", 5, 5);
			dc.SetBrush(m_touching->GetValue() ? *wxRED_BRUSH : *wxTRANSPARENT_BRUSH);
			dc.DrawCircle(m_touchX->GetValue() / 2, m_touchY->GetValue() / 2, 5);
		});
		auto touchAt = [this](wxMouseEvent& e) {
			if (!e.LeftIsDown())
				return;
			m_touchX->SetValue(std::clamp(e.GetX() * 2, 0, 853));
			m_touchY->SetValue(std::clamp(e.GetY() * 2, 0, 479));
			m_touching->SetValue(true);
			Apply();
		};
		m_touchPad->Bind(wxEVT_LEFT_DOWN, touchAt);
		m_touchPad->Bind(wxEVT_MOTION, touchAt);

		// motion: degrees of tilt, applied instantly
		auto* motionRow = new wxBoxSizer(wxHORIZONTAL);
		auto addAngle = [&](const char* label) {
			motionRow->Add(new wxStaticText(panel, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
			auto* box = new wxSpinCtrlDouble(panel, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, -90.0, 90.0, 0.0, 1.0);
			box->SetDigits(1);
			box->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxSpinDoubleEvent&) { Apply(); });
			motionRow->Add(box, 0, wxRIGHT, 10);
			return box;
		};
		m_roll = addAngle("Roll (+ right)");
		m_pitch = addAngle("Pitch (+ top up)");
		m_roll->SetValue(TASMovie::kRestRoll);
		sizer->Add(motionRow, 0, wxALL, 8);

		auto* row = new wxBoxSizer(wxHORIZONTAL);
		auto addButton = [&](const char* label, auto action) {
			auto* button = new wxButton(panel, wxID_ANY, label);
			button->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
			row->Add(button, 0, wxRIGHT, 5);
		};
		addButton("Frame advance", [] { LatteTAS::FrameAdvance(); });
		addButton("Pause / resume", [] { LatteTAS::TogglePause(); });
		addButton("Clear inputs", [this] {
			for (auto* b : m_buttons)
				b->SetValue(false);
			m_left->Set(0, 0);
			m_right->Set(0, 0);
			m_touching->SetValue(false);
			m_roll->SetValue(TASMovie::kRestRoll);
			m_pitch->SetValue(0);
			Apply();
		});
		sizer->Add(row, 0, wxALL, 8);

		panel->SetSizer(sizer);
		sizer->SetSizeHints(this);
		// give control back to the real controller when closed
		Bind(wxEVT_CLOSE_WINDOW, [](wxCloseEvent& e) {
			TASMovie::SetManual(false, 0, 0, 0, 0, 0);
			e.Skip();
		});
		Apply();
	}

private:
	void Apply()
	{
		// same order as the names above
		static const uint32_t bits[kButtons] = {0x8000, 0x4000, 0x2000, 0x1000, 0x20, 0x10, 0x80, 0x40, 0x8, 0x4, 0x2,
			0x200, 0x100, 0x800, 0x400, 0x40000, 0x20000};
		uint32_t hold = 0;
		for (int i = 0; i < kButtons; i++)
		{
			if (m_buttons[i] && m_buttons[i]->GetValue())
				hold |= bits[i];
		}
		if (m_left && m_right)
			TASMovie::SetManual(m_enabled->GetValue(), hold, m_left->X(), m_left->Y(), m_right->X(), m_right->Y());
		if (m_touchPad)
		{
			TASMovie::SetManualTouch(m_touching->GetValue(), m_touchX->GetValue() / 853.0f, m_touchY->GetValue() / 479.0f);
			m_touchPad->Refresh();
		}
		if (m_roll && m_pitch)
			TASMovie::SetManualMotion((float)m_roll->GetValue(), (float)m_pitch->GetValue());
	}

	wxCheckBox* m_enabled{};
	wxCheckBox* m_buttons[kButtons]{};
	TASStick* m_left{};
	TASStick* m_right{};
	wxCheckBox* m_touching{};
	wxSpinCtrl* m_touchX{};
	wxSpinCtrl* m_touchY{};
	wxPanel* m_touchPad{};
	wxSpinCtrlDouble* m_roll{};
	wxSpinCtrlDouble* m_pitch{};
};
