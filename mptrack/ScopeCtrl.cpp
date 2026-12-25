/*
 * ScopeCtrl.cpp
 * -------------
 * Purpose: Oscilloscope showing the shape of the sound that is playing
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "ScopeCtrl.h"
#include "GpuDevice.h"
#include "GpuLayer.h"
#include "Mainfrm.h"
#include "TrackerSettings.h"
#include "../common/mptStringBuffer.h"
#include "HighDPISupport.h"
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

static std::vector<ScopeCtrl *> s_scopes;

BEGIN_MESSAGE_MAP(ScopeCtrl, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_RBUTTONUP()
END_MESSAGE_MAP()


// Пункты меню по правой кнопке. Меню своё и никуда не уходит, поэтому номера
// нужны только внутри этого файла: TrackPopupMenu с TPM_RETURNCMD возвращает
// выбранный номер прямо на месте, без похода через карту сообщений.
namespace ScopeMenu
{
	enum : UINT
	{
		WindowAuto = 100, WindowFirst,
		StyleLine = 200, StyleFilled, StyleDots,
		RateAuto = 300, Rate30, Rate60, Rate120, Rate240,
		Trigger = 400, AutoGain, Level,
		ThicknessFirst = 500,
	};

	// Окна, которые предлагаются в меню: от одного периода высокой ноты до
	// целой фразы.
	static constexpr int Windows[] = {1, 2, 5, 10, 20, 50, 100, 200, 500};
	static constexpr int Thicknesses[] = {1, 2, 3, 4, 5};

	static int RateOf(UINT id)
	{
		switch(id)
		{
		case Rate30: return 30;
		case Rate60: return 60;
		case Rate120: return 120;
		case Rate240: return 240;
		default: return 0;
		}
	}
}


class ScopeGpu final : public GpuLayer
{
public:
	explicit ScopeGpu(const ScopeBuffer &buffer) : m_buffer{buffer} { }
	~ScopeGpu() { Stop(); }

	void SetLook(const ScopePainter::Look &look)
	{
		FitWindow(look.size);
		std::lock_guard<std::mutex> lock{m_mutex};
		m_look = look;
	}

protected:
	CSize TakeNew() override
	{
		std::lock_guard<std::mutex> lock{m_mutex};
		m_shownLook = m_look;
		return m_shownLook.size;
	}

	bool Render(GpuDevice &device, double heard) override
	{
#if MPT_OS_WINDOWS
		const CSize size = m_shownLook.size;
		if(size.cx != m_picture.Width() || size.cy != m_picture.Height())
			m_painter.Forget();
		const HDC dc = m_picture.Prepare(size.cx, size.cy);
		if(!dc)
			return false;
		const bool changed = m_painter.Paint(dc, m_shownLook, m_buffer, heard);
		::GdiFlush();
		if((changed || !device.pictures[0]) && !device.Upload(device.pictures[0], m_picture.Pixels(), size.cx, size.cy))
			return false;
		device.context->BeginDraw();
		device.Draw(*device.pictures[0].Get(), size.cx, size.cy);
		return SUCCEEDED(device.context->EndDraw()) && device.Present();
#else
		MPT_UNUSED_VARIABLE(device);
		MPT_UNUSED_VARIABLE(heard);
		return false;
#endif
	}

	const ScopeBuffer &m_buffer;
	ScopePainter::Look m_look, m_shownLook;
	ScopePainter m_painter;
	GpuPicture m_picture;
};


ScopeCtrl::ScopeCtrl() = default;


ScopeCtrl::~ScopeCtrl()
{
	m_gpu.reset();
	s_scopes.erase(std::remove(s_scopes.begin(), s_scopes.end(), this), s_scopes.end());
}


void ScopeCtrl::Place(const CRect &rect, bool fits)
{
	m_place = rect;
	m_fits = fits;
	Apply();
}


void ScopeCtrl::Apply()
{
	if(!m_hWnd)
		return;
	const bool show = m_fits && TrackerSettings::Instance().showOscilloscope;
	SetWindowPos(nullptr, m_place.left, m_place.top, m_place.Width(), m_place.Height(),
		SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}


void ScopeCtrl::RefreshAll()
{
	for(ScopeCtrl *scope : s_scopes)
		scope->Apply();
}


bool ScopeCtrl::Create(CWnd *parent, UINT id)
{
	s_scopes.push_back(this);
	m_buffer = &CMainFrame::GetMainFrame()->GetScopeBuffer();
	const auto wndClass = AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, nullptr, nullptr, nullptr);
	return CWnd::CreateEx(0, wndClass, nullptr, WS_CHILD | WS_VISIBLE, CRect(0, 0, 0, 0), parent, id) != FALSE;
}


void ScopeCtrl::DrawFrames()
{
	for(ScopeCtrl *scope : s_scopes)
	{
		if(scope->m_hWnd && !scope->DrawOnGpu() && scope->IsWindowVisible())
			scope->RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
	}
}


static uint32 MixingRate()
{
	const uint32 rate = TrackerSettings::Instance().GetMixerSettings().gdwMixingFreq;
	return (rate < 8000 || rate > 192000) ? 48000 : rate;
}


uint32 ScopeCtrl::Span(int width) const
{
	const int window = TrackerSettings::Instance().oscilloscopeWindow;
	if(window <= 0)
	{
		// По ширине окна: на столбец пикселей не меньше двух отсчётов, иначе
		// соседние столбцы берут один и тот же и линия рассыпается в точки.
		return std::clamp<uint32>(static_cast<uint32>(width) * 2, MinSpan, MaxSpan);
	}
	// Заданное окно считается от частоты микшера, чтобы на экране была именно
	// та доля секунды, которую выбрали, независимо от настроек звука.
	const uint64 samples = static_cast<uint64>(MixingRate()) * static_cast<uint32>(window) / 1000u;
	return static_cast<uint32>(std::clamp<uint64>(samples, 16, ScopeBuffer::Size / 2));
}


void ScopeCtrl::OnRButtonUp(UINT, CPoint point)
{
	auto &settings = TrackerSettings::Instance();
	const auto check = [](bool on) -> UINT { return MF_STRING | (on ? MF_CHECKED : 0); };
	const int window = settings.oscilloscopeWindow;
	const int style = settings.oscilloscopeStyle;
	const int rate = settings.oscilloscopeFrameRate;

	const int thickness = settings.oscilloscopeThickness;
	CMenu menu, windowMenu, styleMenu, rateMenu, thicknessMenu;
	menu.CreatePopupMenu();
	thicknessMenu.CreatePopupMenu();
	for(size_t i = 0; i < std::size(ScopeMenu::Thicknesses); i++)
	{
		const int pixels = ScopeMenu::Thicknesses[i];
		thicknessMenu.AppendMenu(check(thickness == pixels), ScopeMenu::ThicknessFirst + static_cast<UINT>(i),
			mpt::cfmt::val(pixels) + _T(" px"));
	}
	windowMenu.CreatePopupMenu();
	windowMenu.AppendMenu(check(window <= 0), ScopeMenu::WindowAuto, _T("&By width"));
	for(size_t i = 0; i < std::size(ScopeMenu::Windows); i++)
	{
		const int ms = ScopeMenu::Windows[i];
		windowMenu.AppendMenu(check(window == ms), ScopeMenu::WindowFirst + static_cast<UINT>(i),
			mpt::cfmt::val(ms) + _T(" ms"));
	}
	styleMenu.CreatePopupMenu();
	styleMenu.AppendMenu(check(style == 0), ScopeMenu::StyleLine, _T("&Line"));
	styleMenu.AppendMenu(check(style == 1), ScopeMenu::StyleFilled, _T("&Filled"));
	styleMenu.AppendMenu(check(style == 2), ScopeMenu::StyleDots, _T("&Dots"));
	rateMenu.CreatePopupMenu();
	rateMenu.AppendMenu(check(rate <= 0), ScopeMenu::RateAuto, _T("&As the screen shows"));
	rateMenu.AppendMenu(check(rate == 30), ScopeMenu::Rate30, _T("&30 fps"));
	rateMenu.AppendMenu(check(rate == 60), ScopeMenu::Rate60, _T("&60 fps"));
	rateMenu.AppendMenu(check(rate == 120), ScopeMenu::Rate120, _T("1&20 fps"));
	rateMenu.AppendMenu(check(rate == 240), ScopeMenu::Rate240, _T("2&40 fps"));
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(windowMenu.m_hMenu), _T("&Time window"));
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(styleMenu.m_hMenu), _T("&Shape"));
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(thicknessMenu.m_hMenu), _T("Line &thickness"));
	menu.AppendMenu(MF_POPUP, reinterpret_cast<UINT_PTR>(rateMenu.m_hMenu), _T("&Frame rate"));
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(check(settings.oscilloscopeTrigger), ScopeMenu::Trigger, _T("S&tanding wave"));
	menu.AppendMenu(check(settings.oscilloscopeAutoGain), ScopeMenu::AutoGain, _T("Auto &gain"));
	menu.AppendMenu(check(settings.oscilloscopeLevel), ScopeMenu::Level, _T("Show le&vel"));

	ClientToScreen(&point);
	const UINT chosen = menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD, point.x, point.y, this);
	switch(chosen)
	{
	case 0:
		return;
	case ScopeMenu::StyleLine:
	case ScopeMenu::StyleFilled:
	case ScopeMenu::StyleDots:
		settings.oscilloscopeStyle = static_cast<int32>(chosen - ScopeMenu::StyleLine);
		break;
	case ScopeMenu::Trigger:
		settings.oscilloscopeTrigger = !settings.oscilloscopeTrigger;
		break;
	case ScopeMenu::AutoGain:
		settings.oscilloscopeAutoGain = !settings.oscilloscopeAutoGain;
		m_painter.ResetGain();
		break;
	case ScopeMenu::Level:
		settings.oscilloscopeLevel = !settings.oscilloscopeLevel;
		break;
	default:
		if(chosen == ScopeMenu::WindowAuto)
			settings.oscilloscopeWindow = 0;
		else if(chosen >= ScopeMenu::WindowFirst && chosen < ScopeMenu::WindowFirst + std::size(ScopeMenu::Windows))
			settings.oscilloscopeWindow = ScopeMenu::Windows[chosen - ScopeMenu::WindowFirst];
		else if(chosen >= ScopeMenu::ThicknessFirst && chosen < ScopeMenu::ThicknessFirst + std::size(ScopeMenu::Thicknesses))
			settings.oscilloscopeThickness = ScopeMenu::Thicknesses[chosen - ScopeMenu::ThicknessFirst];
		else if(chosen >= ScopeMenu::RateAuto && chosen <= ScopeMenu::Rate240)
			settings.oscilloscopeFrameRate = ScopeMenu::RateOf(chosen);
		else
			return;
		break;
	}
	Invalidate(FALSE);
}


ScopePainter::Look ScopeCtrl::GetLook(CSize size) const
{
	const auto &settings = TrackerSettings::Instance();
	ScopePainter::Look look;
	look.size = size;
	look.back = settings.rgbCustomColors[MODCOLOR_BACKSAMPLE];
	look.wave = settings.rgbCustomColors[MODCOLOR_SAMPLE];
	look.style = settings.oscilloscopeStyle;
	look.thickness = std::max(1, HighDPISupport::ScalePixels(std::clamp<int>(settings.oscilloscopeThickness, 1, 8), m_hWnd));
	look.span = Span(size.cx);
	// Запас на сдвиг картинки — сорок миллисекунд, период ноты в 25 Гц. Короткому
	// окну добавляется до двадцати: волна сравнивается по куску шире, чем видно.
	look.search = settings.oscilloscopeTrigger ? MixingRate() / 25 + std::max(MixingRate() / 50, look.span) - look.span : 0;
	look.autoGain = settings.oscilloscopeAutoGain;
	look.level = settings.oscilloscopeLevel;
	look.font = CMainFrame::GetGUIFont();
	return look;
}


void ScopeCtrl::OnPaint()
{
	CPaintDC dc(this);
	CRect rect;
	GetClientRect(&rect);
	if(rect.IsRectEmpty() || !m_buffer || (m_gpu && m_gpu->IsLive()))
		return;

	// Холст заводится один раз и переживает кадры: при шестидесяти кадрах в
	// секунду создавать его заново значит занимать процессор впустую.
	if(!m_offScreenDC.m_hDC)
		m_offScreenDC.CreateCompatibleDC(&dc);
	if(m_offScreenSize != rect.Size())
	{
		m_offScreenBitmap.DeleteObject();
		m_offScreenBitmap.CreateCompatibleBitmap(&dc, rect.Width(), rect.Height());
		m_offScreenSize = rect.Size();
		m_offScreenDC.SelectObject(&m_offScreenBitmap);
		m_painter.Forget();
	}
	m_painter.Paint(m_offScreenDC, GetLook(rect.Size()), *m_buffer, CMainFrame::GetMainFrame()->HeardStreamPosition());
	dc.BitBlt(0, 0, rect.Width(), rect.Height(), &m_offScreenDC, 0, 0, SRCCOPY);
}


// Обновляет слой видеокарты; false — кадр рисует само окно.
bool ScopeCtrl::DrawOnGpu()
{
	CMainFrame *main = CMainFrame::GetMainFrame();
	CRect client;
	GetClientRect(&client);
	if(!main || !m_buffer || !main->DisplayFramesActive() || !IsWindowVisible() || client.IsRectEmpty())
	{
		if(m_gpu)
			m_gpu->Show(false);
		return false;
	}
	if(!m_gpu)
		m_gpu = std::make_unique<ScopeGpu>(*m_buffer);
	if(!m_gpu->Usable() || !m_gpu->Start(*this, main->GetStreamClock()))
	{
		m_gpu->Show(false);
		return false;
	}
	m_gpu->SetEvery(main->ScopeFrameEvery());
	m_gpu->SetLook(GetLook(client.Size()));
	m_gpu->Show(true);
	return m_gpu->IsLive();
}


bool ScopePainter::Paint(HDC dc, const Look &look, const ScopeBuffer &buffer, double heard)
{
	m_samples.resize(look.span + look.search);
	const bool got = buffer.Read(m_samples.data(), static_cast<uint32>(m_samples.size()), heard);
	// Звук не прочитался — остаётся прошлый кадр: пустой мелькнул бы вспышкой.
	if(!got && m_haveFrame)
		return false;
	m_haveFrame = got;

	const int width = look.size.cx, height = look.size.cy, middle = height / 2, thickness = look.thickness;
	const auto fill = [dc](int x, int y, int cx, int cy, COLORREF color)
	{
		const RECT area{x, y, x + cx, y + cy};
		::SetBkColor(dc, color);
		::ExtTextOut(dc, 0, 0, ETO_OPAQUE, &area, nullptr, 0, nullptr);
	};
	fill(0, 0, width, height, look.back);
	// Перо ровно в один пиксель: толстое включает в GDI совсем другой,
	// медленный путь, и кадров выходило двадцать пять вместо сорока трёх.
	// Толщина набирается повторной отрисовкой со сдвигом — это всё равно
	// считанные вызовы против тысяч.
	const HGDIOBJ oldPen = ::SelectObject(dc, ::GetStockObject(DC_PEN));
	::SetDCPenColor(dc, RGB(GetRValue(look.wave) / 3, GetGValue(look.wave) / 3, GetBValue(look.wave) / 3));
	::MoveToEx(dc, 0, middle, nullptr);
	::LineTo(dc, width, middle);

	if(got)
	{
		float whole = 0.0f;
		for(const float value : m_samples)
			whole = std::max(whole, std::abs(value));
		const uint32 total = static_cast<uint32>(m_samples.size());
		const double start = look.search ? m_stabilizer.Find(m_samples.data(), look.span, look.search) : 0.0;

		float peak = 0.0f;
		for(uint32 i = 0; i < look.span; i++)
			peak = std::max(peak, std::abs(m_samples[std::min(static_cast<uint32>(start) + i, total - 1)]));

		// Громкое ужимаем сразу, тихое растягиваем не спеша: иначе картинка
		// дёргается по высоте на каждой ноте и читать её невозможно. Пик берётся
		// со всего куска: в коротком окне помещается не весь период.
		if(look.autoGain)
		{
			const float target = std::clamp(whole > 0.0001f ? 0.85f / whole : 1.0f, 1.0f, 64.0f);
			m_gain = (target < m_gain) ? target : m_gain + (target - m_gain) * 0.1f;
		} else
		{
			m_gain = 1.0f;
		}

		const auto place = [&](float value)
		{
			return middle - static_cast<int>(std::clamp(value * m_gain, -1.0f, 1.0f) * (height - thickness * 2) / 2);
		};
		const auto exact = [&](float value)
		{
			return middle + 0.5f - std::clamp(value * m_gain, -1.0f, 1.0f) * (height - thickness * 2) / 2;
		};
		const bool smooth = SmoothWave::Available && look.style != 2;
		m_edges.clear();

		::SetDCPenColor(dc, look.wave);
		// Ломаная идёт зигзагом через верх и низ каждого столбца, поэтому она
		// же соединяет столбцы между собой: на широком окне, где отсчётов
		// меньше, чем столбцов, линия иначе распадается на точки. Там, где
		// столбец вырождается в точку, вторая вершина не нужна.
		m_points.clear();
		m_points.reserve(static_cast<size_t>(width) * 2);
		ScopeStabilizer::ForEachColumn(m_samples.data(), total, start, look.span, width, [&](int x, float low, float high)
		{
			if(smooth)
			{
				const float top = exact(high), bottom = exact(low), zero = middle + 0.5f;
				if(look.style == 1)
					SmoothWave::Add(m_edges, std::min(top, zero), std::max(bottom, zero));
				else
					SmoothWave::Add(m_edges, top, bottom);
				return;
			}
			const int top = place(high), bottom = place(low);
			if(look.style == 1)
			{
				// Заполненная область: столбец от нулевой линии до волны, так
				// что тихое остаётся тонкой полоской, а громкое заливает окно.
				const int up = std::min(top, middle), down = std::max(bottom, middle);
				fill(x, up, 1, std::max(1, down - up + 1), look.wave);
			} else if(look.style == 2)
			{
				// Точки: размер берётся той же толщины, что и линия, иначе на
				// экране с высокой плотностью их просто не видно.
				fill(x, top, thickness, thickness, look.wave);
				if(top != bottom)
					fill(x, bottom, thickness, thickness, look.wave);
			} else
			{
				const bool downwards = (x & 1) != 0;
				m_points.emplace_back(x, downwards ? top : bottom);
				if(top != bottom)
					m_points.emplace_back(x, downwards ? bottom : top);
			}
		});
		if(smooth)
			SmoothWave::Draw(dc, 0, m_edges, look.style == 1 ? 1.0f : thickness + 0.4f, look.wave);
		if(const int count = static_cast<int>(m_points.size()); count > 1)
		{
			::Polyline(dc, m_points.data(), count);
			for(int pass = 1; pass < thickness; pass++)
			{
				for(CPoint &point : m_points)
					point.y++;
				::Polyline(dc, m_points.data(), count);
			}
		}

		// Уровень подписывается настоящий, до усиления: иначе цифра врала бы.
		if(look.level)
		{
			const CString text = (peak > 0.0f)
				? mpt::cfmt::fix(20.0 * std::log10(static_cast<double>(peak)), 1) + _T(" dB")
				: CString(_T("-inf dB"));
			::SetBkMode(dc, TRANSPARENT);
			::SetTextColor(dc, look.wave);
			const HGDIOBJ oldFont = ::SelectObject(dc, look.font);
			CRect textRect{CPoint{0, 0}, look.size};
			textRect.DeflateRect(4, 2);
			::DrawText(dc, text, text.GetLength(), &textRect, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE);
			::SelectObject(dc, oldFont);
		}
	}
	::SelectObject(dc, oldPen);
	return true;
}


OPENMPT_NAMESPACE_END
