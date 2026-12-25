/*
 * ChannelScopeGrid.h
 * ------------------
 * Назначение: осциллографы по каналам — сетка маленьких окон волны.
 * Заметки  : Это одно окно, а не по окну на канал: у каждого окна свой таймер
 *            и свой холст, и на двадцати каналах это обошлось бы дороже самой
 *            отрисовки. Здесь один таймер и один холст на всю сетку.
 * Авторы   : OpenMPT Devs
 * Исходники OpenMPT распространяются по лицензии BSD. Подробности в LICENSE.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "../soundlib/ChannelScopes.h"
#include "../misc/mptClock.h"
#include <atomic>
#include "ScopeStabilizer.h"
#include "SmoothWave.h"
#include <bitset>
#include <memory>
#include <thread>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

// Сторона канала на осциллографе: полоска под волной и оттенок самой волны.
// Общее для сетки на вкладке и для шапок каналов в паттерне.
namespace ScopePan
{
	COLORREF Mix(COLORREF a, COLORREF b, float weightB);
	// Плавно ведёт показанное положение к измеренному; canJump — канал молчал,
	// и новая нота встаёт на место сразу.
	void Follow(float &shown, float measured, bool canJump);
	// Цвет волны: слева синеет, справа желтеет, по центру свой.
	COLORREF Tint(COLORREF wave, float pan);
	// Занимает низ rect под полоску и возвращает остаток для волны. Если окошко слишком низкое — не трогает.
	CRect Draw(HDC dc, const CRect &rect, COLORREF back, COLORREF wave, float pan, bool audible, int lineWidth);
	// То же, но закрашивает fill(область, цвет) — не обязательно на экране.
	template <typename Fill>
	CRect DrawTo(const Fill &fill, const CRect &rect, COLORREF back, COLORREF wave, float pan, bool audible, int lineWidth)
	{
		const int thickness = 3 * lineWidth, side = 3 * lineWidth;
		if(rect.Height() < 6 * thickness || rect.Width() < 8 * side)
			return rect;
		const CRect track(rect.left + side, rect.bottom - thickness - lineWidth, rect.right - side, rect.bottom - lineWidth);
		const COLORREF contrast = (GetRValue(back) * 3 + GetGValue(back) * 6 + GetBValue(back) > 1280) ? RGB(0, 0, 0) : RGB(255, 255, 255);
		fill(track, Mix(back, contrast, 0.16f));
		const int center = (track.left + track.right) / 2;
		if(audible)
		{
			const int end = center + mpt::saturate_round<int>(std::clamp(pan, -1.0f, 1.0f) * track.Width() * 0.5f);
			CRect bar(std::min(center, end), track.top, std::max(center, end), track.bottom);
			if(bar.Width() > 0)
				fill(bar & track, Tint(wave, pan));
		}
		// Метка середины — от неё и отсчитывается сдвиг.
		fill(CRect(center, track.top - lineWidth, center + lineWidth, rect.bottom), Mix(back, contrast, audible ? 0.85f : 0.4f));
		return CRect(rect.left, rect.top, rect.right, track.top - lineWidth);
	}
	// Сама волна текущим пером; points — рабочая память вызывающего.
	void Wave(HDC dc, const CRect &area, const std::vector<float> &samples, double start, uint32 span, float gain, std::vector<POINT> &points, int lineWidth);
}  // namespace ScopePan


class CSoundFile;
class GridGpu;

class ChannelScopeGrid : public CWnd
{
public:
	bool Create(CWnd *parent, UINT id);
	// Вкладка говорит, где сетке стоять; включение капчи в микшере она берёт
	// на себя сама, по тому, видно её или нет.
	void Place(const CRect &rect, bool visible);
	// Во весь экран и обратно: окно уходит из панели на отдельный слой поверх
	// всего, а потом возвращается на своё место.
	void ToggleFullScreen();
	bool IsFullScreen() const { return m_fullScreen || m_owner != nullptr; }
	ChannelScopeGrid();
	~ChannelScopeGrid();
	// Следующий кадр всем видимым сеткам — от главного окна, в такт монитору.
	static void DrawFrames();

protected:
	std::vector<float> m_samples;
	std::vector<POINT> m_points;
	std::array<ScopeStabilizer, ChannelScopes::Channels> m_stabilizers;
	CDC m_offScreenDC;
	CBitmap m_offScreenBitmap;
	CSize m_offScreenSize{0, 0};
	std::vector<CRect> m_drawnCells;  // Что уже нарисовано в m_offScreenBitmap: фон между ячейками не меняется
	COLORREF m_drawnBack = CLR_INVALID;
	// Усиление на канал подбирается само и отпускается медленно: иначе тихая
	// нота после громкой прыгала бы на весь экран.
	std::array<float, ChannelScopes::Channels> m_gain{};
	std::array<float, ChannelScopes::Channels> m_pan{};
	std::bitset<ChannelScopes::Channels> m_audible;
	bool m_running = false;
	// Полный экран — отдельное окно-копия поверх всего. Сама сетка остаётся в
	// панели: раньше её вынимали из окна и вставляли обратно, и обратно она
	// вставала на всё окно трека.
	bool m_fullScreen = false;
	ChannelScopeGrid *m_popup = nullptr;   // у сетки в панели — её копия на весь экран
	ChannelScopeGrid *m_owner = nullptr;   // у копии — сетка, которой она принадлежит
	bool CreatePopup(ChannelScopeGrid &owner, const CRect &screen);
	void HideScopes();
	void PostNcDestroy() override;
	BOOL PreTranslateMessage(MSG *msg) override;
	afx_msg LRESULT OnClosePopup(WPARAM, LPARAM);
	CWnd *m_parent = nullptr;
	CRect m_placed{0, 0, 0, 0};

	void Draw(CDC &dc, const CRect &client);
	// Окошки каналов в окне такого размера.
	std::vector<CRect> Cells(CSize client) const;
	struct Colors
	{
		COLORREF back, cell, wave, quiet;
	};
	static Colors GetColors();
	static CString Label(const CSoundFile &sndFile, CHANNELINDEX chn);
	void DrawLabel(HDC dc, const CRect &cell, const CString &label, COLORREF color) const;

	// Во время игры сетку показывает видеокарта.
	std::unique_ptr<GridGpu> m_gpu;
	bool DrawOnGpu();

	afx_msg void OnPaint();
	afx_msg void OnDestroy();
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnKeyDown(UINT key, UINT repeat, UINT flags);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
