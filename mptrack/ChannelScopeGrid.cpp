/*
 * ChannelScopeGrid.cpp
 * --------------------
 * Назначение: осциллографы по каналам — сетка маленьких окон волны.
 * Авторы   : OpenMPT Devs
 * Исходники OpenMPT распространяются по лицензии BSD. Подробности в LICENSE.
 */

#include "stdafx.h"
#include "ChannelScopeGrid.h"
#include "ChannelWaves.h"
#include "GpuDevice.h"
#include "GpuLayer.h"
#include "HighDPISupport.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "TrackerSettings.h"
#include "../soundlib/Sndfile.h"
#include <cmath>

OPENMPT_NAMESPACE_BEGIN

static std::vector<ChannelScopeGrid *> s_grids;  // Только видимые

static constexpr UINT WM_GRID_CLOSE = WM_APP + 3;
static constexpr UINT ID_GRID_FULLSCREEN = 1;
static constexpr UINT ID_GRID_HIDE = 2;

namespace ScopePan
{

COLORREF Mix(COLORREF a, COLORREF b, float weightB)
{
	const auto part = [weightB](int from, int to) { return static_cast<BYTE>(from + mpt::saturate_round<int>((to - from) * weightB)); };
	return RGB(part(GetRValue(a), GetRValue(b)), part(GetGValue(a), GetGValue(b)), part(GetBValue(a), GetBValue(b)));
}


void Follow(float &shown, float measured, bool canJump)
{
	// Волна с разным звуком слева и справа чуть дрожит от кадра к кадру,
	// а настоящий скачок панорамы должен быть виден сразу.
	if(canJump || std::fabs(measured - shown) > 0.5f)
		shown = measured;
	else
		shown += (measured - shown) * 0.35f;
}


COLORREF Tint(COLORREF wave, float pan)
{
	return Mix(wave, (pan < 0.0f) ? RGB(90, 170, 255) : RGB(255, 165, 80), std::min(std::fabs(pan), 1.0f));
}


CRect Draw(HDC dc, const CRect &rect, COLORREF back, COLORREF wave, float pan, bool audible, int lineWidth)
{
	return DrawTo([dc](const CRect &area, COLORREF color)
	{
		::SetDCBrushColor(dc, color);
		::FillRect(dc, area, GetStockBrush(DC_BRUSH));
	}, rect, back, wave, pan, audible, lineWidth);
}


void Wave(HDC dc, const CRect &area, const std::vector<float> &samples, double start, uint32 span, float gain, std::vector<POINT> &points, int lineWidth)
{
	const int middle = area.top + area.Height() / 2;
	const auto place = [&](float value)
	{
		return std::clamp<int>(middle - static_cast<int>(value * gain * area.Height() * 0.5f), area.top, area.bottom - 1);
	};
	// Через верх и низ каждого столбца: одна точка на столбец у высокой ноты
	// попадала бы то на гребень, то на впадину, и волна мерцала бы.
	if(SmoothWave::Available)
	{
		thread_local SmoothWave::Edges edges;
		edges.clear();
		const auto exact = [&](float value)
		{
			return std::clamp(middle + 0.5f - value * gain * area.Height() * 0.5f, area.top + 0.5f, area.bottom - 0.5f);
		};
		ScopeStabilizer::ForEachColumn(samples.data(), static_cast<uint32>(samples.size()), start, span, area.Width(), [&](int, float low, float high)
		{
			SmoothWave::Add(edges, exact(high), exact(low));
		});
		SmoothWave::Draw(dc, area.left, edges, lineWidth + 0.4f);
		return;
	}
	points.clear();
	points.reserve(static_cast<size_t>(area.Width()) * 2);
	ScopeStabilizer::ForEachColumn(samples.data(), static_cast<uint32>(samples.size()), start, span, area.Width(), [&](int x, float low, float high)
	{
		const int top = place(high), bottom = place(low);
		const bool downwards = (x & 1) != 0;
		points.push_back(POINT{area.left + x, downwards ? top : bottom});
		if(top != bottom)
			points.push_back(POINT{area.left + x, downwards ? bottom : top});
	});
	if(points.size() > 1)
		::Polyline(dc, points.data(), static_cast<int>(points.size()));
}

}  // namespace ScopePan


static constexpr COLORREF LabelColor = RGB(0x90, 0x98, 0xA8);


// Окно рисует пустые окошки с подписями, когда те меняются; волны в них каждый кадр
// рисует поток слоя.
class GridGpu final : public GpuLayer
{
public:
	struct Scene
	{
		CSize size;
		std::vector<CRect> cells;
		std::vector<CString> labels;
		std::vector<bool> muted;
		COLORREF back = 0, cell = 0, wave = 0, quiet = 0;
		int lineWidth = 1;
		bool operator==(const Scene &other) const
		{
			return size == other.size && labels == other.labels && muted == other.muted && back == other.back && cell == other.cell && wave == other.wave
				&& quiet == other.quiet && lineWidth == other.lineWidth
				&& std::equal(cells.begin(), cells.end(), other.cells.begin(), other.cells.end(), [](const CRect &a, const CRect &b) { return ::EqualRect(&a, &b) != FALSE; });
		}
	};

	explicit GridGpu(const ChannelScopes &scopes) : m_scopes{scopes} { }
	~GridGpu() { Stop(); }

	// draw(dc, окошко, подпись, цвет) рисует одну подпись.
	template <typename DrawLabel>
	void SetScene(Scene &&scene, DrawLabel &&draw)
	{
		FitWindow(scene.size);
		if(m_haveScene && scene == m_scene)
			return;
		Frame &frame = m_frames.items[m_frames.writing];
		HDC dc = frame.picture.Prepare(scene.size.cx, scene.size.cy * 2);
		if(!dc)
			return;
		const auto fill = [dc](const CRect &rect, COLORREF color)
		{
			::SetDCBrushColor(dc, color);
			::FillRect(dc, &rect, GetStockBrush(DC_BRUSH));
		};
		fill(CRect{CPoint{0, 0}, scene.size}, scene.back);
		fill(CRect{0, scene.size.cy, scene.size.cx, scene.size.cy * 2}, RGB(0, 0, 0));
		frame.areas.clear();
		for(size_t i = 0; i < scene.cells.size(); i++)
		{
			CRect mask = scene.cells[i];
			mask.OffsetRect(0, scene.size.cy);
			draw(dc, mask, scene.labels[i], RGB(255, 255, 255));
			frame.areas.push_back({scene.cells[i], static_cast<CHANNELINDEX>(i), scene.muted[i]});
		}
		::GdiFlush();
		frame.size = scene.size;
		frame.look = {};
		frame.look.back = scene.cell;
		frame.look.wave = scene.wave;
		frame.look.quiet = scene.quiet;
		frame.look.lineWidth = frame.look.waveWidth = scene.lineWidth;
		frame.look.labels = {LabelColor};
		frame.look.numLabels = 1;
		{
			std::lock_guard<std::mutex> lock{m_mutex};
			m_frames.Publish();
		}
		m_scene = std::move(scene);
		m_haveScene = true;
	}

protected:
	struct Frame
	{
		GpuPicture picture;
		CSize size{0, 0};
		std::vector<ChannelWaves::Area> areas;
		ChannelWaves::Look look;
	};

	CSize TakeNew() override
	{
		bool fresh = false;
		{
			std::lock_guard<std::mutex> lock{m_mutex};
			fresh = m_frames.Take();
		}
		const Frame &frame = m_frames.items[m_frames.reading];
		if(fresh)
			m_waves.SetPicture(frame.picture, frame.size.cy, frame.areas, frame.look);
		return frame.size;
	}

	bool Render(GpuDevice &device, double heard) override
	{
#if MPT_OS_WINDOWS
		if(!m_waves.Update(device, 0, m_scopes, heard) || !device.pictures[0])
			return false;
		device.context->BeginDraw();
		device.Draw(*device.pictures[0].Get(), m_waves.Width(), m_waves.Height());
		return SUCCEEDED(device.context->EndDraw()) && device.Present();
#else
		MPT_UNUSED_VARIABLE(device);
		MPT_UNUSED_VARIABLE(heard);
		return false;
#endif
	}

	const ChannelScopes &m_scopes;
	GpuExchange<Frame> m_frames;
	Scene m_scene;
	bool m_haveScene = false;
	ChannelWaves m_waves;
};


BEGIN_MESSAGE_MAP(ChannelScopeGrid, CWnd)
	ON_MESSAGE(WM_GRID_CLOSE, &ChannelScopeGrid::OnClosePopup)
	ON_WM_PAINT()
	ON_WM_DESTROY()
	ON_WM_RBUTTONUP()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_KEYDOWN()
	ON_WM_ERASEBKGND()
END_MESSAGE_MAP()


bool ChannelScopeGrid::Create(CWnd *parent, UINT id)
{
	m_gain.fill(1.0f);
	m_parent = parent;
	const CRect empty(0, 0, 0, 0);
	return CWnd::Create(nullptr, _T(""), WS_CHILD, empty, parent, id) != FALSE;
}


void ChannelScopeGrid::DrawFrames()
{
	for(ChannelScopeGrid *grid : s_grids)
	{
		if(grid->m_hWnd && !grid->DrawOnGpu() && grid->IsWindowVisible())
			grid->RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
	}
}


ChannelScopeGrid::ChannelScopeGrid() = default;


ChannelScopeGrid::~ChannelScopeGrid()
{
	if(m_popup != nullptr && ::IsWindow(m_popup->m_hWnd))
		m_popup->DestroyWindow();  // копия удаляет себя сама
	m_popup = nullptr;
	std::erase(s_grids, this);
	if(m_running && CMainFrame::GetMainFrame() != nullptr)
		CMainFrame::GetMainFrame()->GetChannelScopes().RemoveUser();
}


void ChannelScopeGrid::Place(const CRect &rect, bool visible)
{
	if(!m_hWnd)
		return;
	const bool show = visible && rect.Height() > HighDPISupport::ScalePixels(24, m_hWnd);
	m_placed = rect;
	SetWindowPos(nullptr, rect.left, rect.top, rect.Width(), rect.Height(),
		SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	if(show == m_running)
		return;
	m_running = show;
	// Писать звук по каналам микшер начинает только когда сетку видно: за
	// невидимую картинку платить нечем.
	if(CMainFrame *main = CMainFrame::GetMainFrame(); main != nullptr)
	{
		if(show)
			main->GetChannelScopes().AddUser();
		else
			main->GetChannelScopes().RemoveUser();
	}
	std::erase(s_grids, this);
	if(show)
		s_grids.push_back(this);
	else if(m_gpu)
		m_gpu->Show(false);
}


// Во весь экран: поверх всего открывается копия сетки, сама сетка остаётся в
// панели. Назад — тем же пунктом меню, двойным щелчком или клавишей Esc.
void ChannelScopeGrid::ToggleFullScreen()
{
	if(m_owner != nullptr)
	{
		// Копия просит выйти свою сетку: закрывать себя из своего же
		// обработчика нельзя.
		m_owner->ToggleFullScreen();
		return;
	}
	if(!m_hWnd)
		return;
	if(!m_fullScreen)
	{
		MONITORINFO monitor{};
		monitor.cbSize = sizeof(monitor);
		if(!::GetMonitorInfo(::MonitorFromWindow(m_hWnd, MONITOR_DEFAULTTONEAREST), &monitor))
			return;
		auto popup = new ChannelScopeGrid;
		if(!popup->CreatePopup(*this, CRect(monitor.rcMonitor)))
		{
			delete popup;
			return;
		}
		m_popup = popup;
		m_fullScreen = true;
	} else
	{
		m_fullScreen = false;
		if(m_popup != nullptr)
		{
			m_popup->m_owner = nullptr;
			m_popup->PostMessage(WM_GRID_CLOSE);
			m_popup = nullptr;
		}
		if(m_parent != nullptr)
			m_parent->SetFocus();
	}
}


bool ChannelScopeGrid::CreatePopup(ChannelScopeGrid &owner, const CRect &screen)
{
	m_gain.fill(1.0f);
	m_owner = &owner;
	const LPCTSTR windowClass = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW));
	if(!CreateEx(WS_EX_TOPMOST, windowClass, _T("OpenFMT"), WS_POPUP, screen, nullptr, 0))
		return false;
	Place(screen, true);
	SetForegroundWindow();
	SetFocus();
	return true;
}


LRESULT ChannelScopeGrid::OnClosePopup(WPARAM, LPARAM)
{
	DestroyWindow();
	return 0;
}


void ChannelScopeGrid::PostNcDestroy()
{
	CWnd::PostNcDestroy();
	// Копию на весь экран создают через new, и после закрытия окна она уходит сама.
	if(m_owner != nullptr || m_parent == nullptr)
	{
		if(m_owner != nullptr && m_owner->m_popup == this)
		{
			m_owner->m_popup = nullptr;
			m_owner->m_fullScreen = false;
		}
		delete this;
	}
}


void ChannelScopeGrid::HideScopes()
{
	ChannelScopeGrid &grid = m_owner != nullptr ? *m_owner : *this;
	if(grid.m_fullScreen)
		grid.ToggleFullScreen();
	TrackerSettings::Instance().chipsShowScopes = false;
	if(grid.m_parent != nullptr)
		grid.m_parent->SendMessage(WM_SIZE, SIZE_RESTORED, 0);
}


void ChannelScopeGrid::OnRButtonUp(UINT, CPoint point)
{
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING | (IsFullScreen() ? MF_CHECKED : 0), ID_GRID_FULLSCREEN, _T("&Full Screen	Esc"));
	menu.AppendMenu(MF_STRING, ID_GRID_HIDE, _T("&Hide Oscilloscopes"));
	CPoint screen = point;
	ClientToScreen(&screen);
	const UINT choice = menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
		screen.x, screen.y, this);
	menu.DestroyMenu();
	if(choice == ID_GRID_FULLSCREEN)
	{
		ToggleFullScreen();
	} else if(choice == ID_GRID_HIDE)
	{
		HideScopes();
	}
}


void ChannelScopeGrid::OnLButtonDblClk(UINT, CPoint)
{
	ToggleFullScreen();
}


// Esc по умолчанию занят командой трекера, и до окна клавиша бы не дошла.
BOOL ChannelScopeGrid::PreTranslateMessage(MSG *msg)
{
	if(msg->message == WM_KEYDOWN && msg->wParam == VK_ESCAPE && m_owner != nullptr)
	{
		ToggleFullScreen();
		return TRUE;
	}
	return CWnd::PreTranslateMessage(msg);
}


void ChannelScopeGrid::OnKeyDown(UINT key, UINT repeat, UINT flags)
{
	if(key == VK_ESCAPE && IsFullScreen())
		ToggleFullScreen();
	else
		CWnd::OnKeyDown(key, repeat, flags);
}


void ChannelScopeGrid::OnDestroy()
{
	m_gpu.reset();
	std::erase(s_grids, this);
	if(m_running)
	{
		if(CMainFrame *main = CMainFrame::GetMainFrame(); main != nullptr)
			main->GetChannelScopes().RemoveUser();
		m_running = false;
	}
	CWnd::OnDestroy();
}


void ChannelScopeGrid::OnPaint()
{
	CPaintDC dc(this);
	CRect client;
	GetClientRect(&client);
	if(client.IsRectEmpty() || (m_gpu && m_gpu->IsLive()))
		return;
	if(m_offScreenSize != client.Size() || m_offScreenDC.m_hDC == nullptr)
	{
		if(m_offScreenDC.m_hDC != nullptr)
		{
			m_offScreenBitmap.DeleteObject();
			m_offScreenDC.DeleteDC();
		}
		m_offScreenDC.CreateCompatibleDC(&dc);
		m_offScreenBitmap.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
		m_offScreenDC.SelectObject(&m_offScreenBitmap);
		m_offScreenSize = client.Size();
		m_drawnBack = CLR_INVALID;
	}
	Draw(m_offScreenDC, client);
	dc.BitBlt(0, 0, client.Width(), client.Height(), &m_offScreenDC, 0, 0, SRCCOPY);
}


ChannelScopeGrid::Colors ChannelScopeGrid::GetColors()
{
	// Цвета берутся из схемы (волна и фон сэмпла), как у волны в редакторе
	// сэмплов: своя зелёная игнорировала выбранную схему.
	const auto &colors = TrackerSettings::Instance().rgbCustomColors;
	const COLORREF cell = colors[MODCOLOR_BACKSAMPLE], wave = colors[MODCOLOR_SAMPLE];
	const auto mix = [](COLORREF a, COLORREF b, int weightB)
	{
		return RGB((GetRValue(a) * (8 - weightB) + GetRValue(b) * weightB) / 8,
			(GetGValue(a) * (8 - weightB) + GetGValue(b) * weightB) / 8,
			(GetBValue(a) * (8 - weightB) + GetBValue(b) * weightB) / 8);
	};
	// Щели между окошками чуть темнее самих окошек.
	return {mix(cell, RGB(0, 0, 0), 3), cell, wave, mix(cell, wave, 3)};
}


std::vector<CRect> ChannelScopeGrid::Cells(CSize client) const
{
	const CMainFrame *main = CMainFrame::GetMainFrame();
	const CSoundFile *sndFile = main ? main->GetSoundFilePlaying() : nullptr;
	const CHANNELINDEX numChannels = sndFile
		? std::min<CHANNELINDEX>(sndFile->GetNumChannels(), ChannelScopes::Channels)
		: 0;
	std::vector<CRect> cells;
	if(!numChannels)
		return cells;

	// Раскладка. Делить окно только по ширине нельзя: на широком экране все
	// каналы вставали в одну строку, и каждая клетка выходила высотой во всю
	// панель. Поэтому перебираем число столбцов и берём то, при котором
	// клетка ближе всего к привычным пропорциям осциллографа — вдвое шире,
	// чем выше, — не забывая, что уже своей подписи она быть не должна.
	const int minWidth = HighDPISupport::ScalePixels(90, m_hWnd);
	const int minHeight = HighDPISupport::ScalePixels(28, m_hWnd);
	constexpr double TargetRatio = 2.2;
	int columns = 1;
	double bestScore = -1.0;
	for(int candidate = 1; candidate <= numChannels; candidate++)
	{
		const int rowCount = (numChannels + candidate - 1) / candidate;
		const double w = static_cast<double>(client.cx) / candidate;
		const double h = static_cast<double>(client.cy) / rowCount;
		if(w < minWidth && candidate > 1)
			continue;
		// Чем ближе отношение сторон к желаемому, тем меньше оценка.
		double score = std::fabs(std::log((w / std::max(h, 1.0)) / TargetRatio));
		if(h < minHeight)
			score += 4.0;  // Слишком плоско: читать нечего
		if(bestScore < 0.0 || score < bestScore)
		{
			bestScore = score;
			columns = candidate;
		}
	}
	const int rows = (numChannels + columns - 1) / columns;
	const int cellWidth = client.cx / columns;
	const int cellHeight = std::max(HighDPISupport::ScalePixels(20, m_hWnd), static_cast<int>(client.cy) / std::max(rows, 1));
	const int margin = HighDPISupport::ScalePixels(2, m_hWnd);
	for(CHANNELINDEX chn = 0; chn < numChannels; chn++)
	{
		const int column = chn % columns, row = chn / columns;
		CRect cell(column * cellWidth, row * cellHeight, (column + 1) * cellWidth, (row + 1) * cellHeight);
		cell.DeflateRect(margin, margin);
		if(cell.Height() < HighDPISupport::ScalePixels(12, m_hWnd))
			break;
		cells.push_back(cell);
	}
	return cells;
}


// Подпись: имя канала, а если его нет — номер.
CString ChannelScopeGrid::Label(const CSoundFile &sndFile, CHANNELINDEX chn)
{
	if(!sndFile.ChnSettings[chn].szName.empty())
		return mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.ChnSettings[chn].szName);
	CString label;
	label.Format(_T("%u"), static_cast<unsigned>(chn + 1));
	return label;
}


void ChannelScopeGrid::DrawLabel(HDC dc, const CRect &cell, const CString &label, COLORREF color) const
{
	const HGDIOBJ oldFont = ::SelectObject(dc, CMainFrame::GetGUIFont());
	::SetBkMode(dc, TRANSPARENT);
	::SetTextColor(dc, color);
	CRect text(cell.left + HighDPISupport::ScalePixels(2, m_hWnd), cell.top, cell.right, cell.top + HighDPISupport::ScalePixels(13, m_hWnd));
	::DrawText(dc, label, label.GetLength(), &text, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	::SelectObject(dc, oldFont);
}


void ChannelScopeGrid::Draw(CDC &dc, const CRect &client)
{
	CMainFrame *main = CMainFrame::GetMainFrame();
	const Colors colors = GetColors();
	if(main == nullptr)
	{
		dc.FillSolidRect(&client, colors.back);
		m_drawnBack = CLR_INVALID;
		return;
	}
	const CSoundFile *sndFile = main->GetSoundFilePlaying();
	const ChannelScopes &scopes = main->GetChannelScopes();
	const int lineWidth = HighDPISupport::ScalePixels(1, m_hWnd);
	CPen quietPen(PS_SOLID, lineWidth, colors.quiet);

	constexpr uint32 Span = ChannelScopes::ShownSpan, Search = ChannelScopes::ShownSearch;
	m_samples.resize(Span + Search);
	const double heard = main->HeardStreamPosition();
	const std::vector<CRect> cells = Cells(client.Size());
	if(m_drawnBack != colors.back || m_drawnCells != cells)
	{
		dc.FillSolidRect(&client, colors.back);
		m_drawnBack = colors.back;
		m_drawnCells = cells;
	}
	for(CHANNELINDEX chn = 0; chn < cells.size(); chn++)
	{
		const CRect &cell = cells[chn];
		dc.FillSolidRect(&cell, colors.cell);

		float peak = 0.0f, pan = 0.0f;
		const bool haveData = scopes.Read(chn, m_samples.data(), Span + Search, heard, peak, pan);
		// Усиление: быстро вниз на громком, медленно вверх на тихом.
		float &gain = m_gain[chn];
		const bool audible = haveData && peak > ChannelScopes::SilencePeak;
		if(audible)
			ScopePan::Follow(m_pan[chn], pan, !m_audible[chn]);
		m_audible[chn] = audible;
		const float wanted = audible ? 0.45f / peak : gain;
		gain = (wanted < gain) ? wanted : gain + (wanted - gain) * 0.05f;
		gain = std::clamp(gain, 0.2f, 0.45f / ChannelScopes::SilencePeak);

		const CRect area = ScopePan::Draw(dc, cell, colors.cell, colors.wave, m_pan[chn], audible, lineWidth);
		const int middle = area.top + area.Height() / 2;
		CPen wavePen;
		if(audible)
			wavePen.CreatePen(PS_SOLID, lineWidth, ScopePan::Tint(colors.wave, m_pan[chn]));
		HGDIOBJ oldPen = ::SelectObject(dc.m_hDC, audible ? wavePen : quietPen);
		if(!audible)
		{
			m_stabilizers[chn].Reset();
			dc.MoveTo(cell.left, middle);
			dc.LineTo(cell.right, middle);
		} else
		{
			ScopePan::Wave(dc, area, m_samples, m_stabilizers[chn].Find(m_samples.data(), Span, Search), Span, gain, m_points, lineWidth);
		}
		::SelectObject(dc.m_hDC, oldPen);
		DrawLabel(dc, cell, Label(*sndFile, chn), sndFile->ChnSettings[chn].dwFlags[CHN_MUTE] ? ChannelWaves::MutedLabel : LabelColor);
	}
}


// Обновляет слой видеокарты; false — кадр рисует само окно.
bool ChannelScopeGrid::DrawOnGpu()
{
	CMainFrame *main = CMainFrame::GetMainFrame();
	const CSoundFile *sndFile = main ? main->GetSoundFilePlaying() : nullptr;
	CRect client;
	GetClientRect(&client);
	if(!sndFile || !main->DisplayFramesActive() || !IsWindowVisible() || client.IsRectEmpty())
	{
		if(m_gpu)
			m_gpu->Show(false);
		return false;
	}
	if(!m_gpu)
		m_gpu = std::make_unique<GridGpu>(main->GetChannelScopes());
	if(!m_gpu->Usable() || !m_gpu->Start(*this, main->GetStreamClock()))
	{
		m_gpu->Show(false);
		return false;
	}
	const Colors colors = GetColors();
	GridGpu::Scene scene;
	scene.size = client.Size();
	scene.cells = Cells(scene.size);
	for(CHANNELINDEX chn = 0; chn < scene.cells.size(); chn++)
	{
		scene.labels.push_back(Label(*sndFile, chn));
		scene.muted.push_back(sndFile->ChnSettings[chn].dwFlags[CHN_MUTE]);
	}
	scene.back = colors.back;
	scene.cell = colors.cell;
	scene.wave = colors.wave;
	scene.quiet = colors.quiet;
	scene.lineWidth = HighDPISupport::ScalePixels(1, m_hWnd);
	m_gpu->SetEvery(main->ScopeFrameEvery());
	m_gpu->SetScene(std::move(scene), [this](HDC dc, const CRect &cell, const CString &label, COLORREF color) { DrawLabel(dc, cell, label, color); });
	m_gpu->Show(true);
	return m_gpu->IsLive();
}

OPENMPT_NAMESPACE_END
