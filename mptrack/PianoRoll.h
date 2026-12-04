/*
 * PianoRoll.h
 * -----------
 * Purpose: Piano roll view of a whole song (view only)
 * Notes  : Ноты всех каналов по порядку проигрывания: высота по вертикали,
 *          строки по горизонтали, у каждого канала свой цвет. Во время игры
 *          курсор идёт по песне, щелчок по ноте открывает её в узоре.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "../soundlib/Snd_defs.h"
#include <vector>
#include <atomic>
#include <thread>

OPENMPT_NAMESPACE_BEGIN

class CModDoc;

class CPianoRollWnd : public CWnd
{
public:
	explicit CPianoRollWnd(CModDoc &doc) : m_doc(doc) {}
	bool Open();
	// Внутри вкладки Piano Roll: дочернее окно вида.
	bool OpenChild(CWnd *parent);

protected:
	struct Note
	{
		CHANNELINDEX channel;
		uint16 instr;  // инструмент (или сэмпл), действующий в канале на этой ноте
		uint8 note;
		double start, end;  // строки от начала песни (доли — по тикам: SDx, SCx)
		uint8 endKind;      // 0 следующая нота / конец песни, 1 ===, 2 ^^^, 3 ~~~
		double tailEnd;     // где гаснет звук после === или ~~~ (= end, если хвоста нет)
		ORDERINDEX order;
		ROWINDEX row;
		uint32 firstPoint = 0;  // изгиб высоты и громкость: m_points[firstPoint, +numPoints)
		uint32 numPoints = 0;
	};
	// Состояние ноты с какого-то тика: сдвиг высоты слайдами (полутоны),
	// вибрато и арпеджио поверх него, громкость 0..64.
	struct NotePoint
	{
		double row;
		float pitch;
		float vib;
		uint8 vol;
		bool ramp;  // от прошлой точки сюда — плавно (слайд, вибрато), иначе ступенькой
	};
	std::vector<NotePoint> m_points;
	// Нота-слайд, как в FL: сама не звучит, показывает, куда и за какое время
	// уезжает высота звучащей ноты (E/F, G).
	struct SlideMark
	{
		CHANNELINDEX channel;
		uint16 instr;
		uint8 note;  // ближайший полутон, куда приехал звук
		int8 dir;    // +1 вверх, -1 вниз
		double start, end;
		uint8 base;      // нота, которую тянет слайд
		float from, to;  // сдвиг её высоты в начале и в конце слайда, полутоны
	};
	std::vector<SlideMark> m_slides;
	CModDoc &m_doc;
	bool m_child = false;
	std::vector<Note> m_notes;
	std::vector<uint32> m_orderStart;  // первая строка каждой позиции
	uint32 m_totalRows = 0;
	int m_low = 36, m_high = 96;
	double m_rowWidth = 4.0;  // пикселей на строку
	int m_keyHeight = 7;
	bool m_keyHeightSet = false;  // пользователь менял высоту клавиш (Alt+колесо)
	void FitKeyHeight();
	int m_scrollX = 0, m_scrollY = 0;
	double m_cursor = -1;     // строка проигрывания (с долей строки по тикам)
	uint32 m_maxNoteLength = 1;  // самая длинная нота, для поиска видимых
	int m_rebuildCountdown = 0;
	bool m_follow = false;  // следовать за курсором при игре (F переключает)
	// Return to start: после паузы курсор возвращается к месту начала игры;
	// выключено — остаётся там, где игра остановилась.
	bool m_returnToStart = false;
	// Режим по инструментам: цвета, список справа, соло/мьют — по инструментам.
	bool m_byInstrument = false;
	std::vector<int> m_instrItems;          // инструменты, что встречаются в песне
	std::vector<CString> m_instrLabels;
	int ItemCount() const;
	int ItemId(int index) const;
	int NoteItem(const Note &n) const { return m_byInstrument ? n.instr : n.channel; }
	CString ItemLabel(int index) const;
	COLORREF ItemColor(int id) const { return ChannelColor(static_cast<CHANNELINDEX>(id)); }
	bool ItemMuted(int id) const;
	void MuteItem(int id, bool mute);
	void SetMode(bool byInstrument);
	int64 m_playStartRow = -1;
	CHANNELINDEX m_channels = 0;
	// Панель каналов справа: подсвеченный канал (остальные бледнеют), прокрутка.
	int m_focus = -1;
	// Каналы в соло (можно несколько); пусто — соло нет.
	std::vector<bool> m_solo;
	// Перетаскивание позиции по полосе сверху.
	bool m_seeking = false;
	int64 m_seekRow = -1;
	void SeekTo(CPoint point, bool play);
	struct OrderPos { ORDERINDEX order; ROWINDEX row; };
	bool RowToPos(double row, OrderPos &pos) const;
	void ApplySolo();
	std::vector<CString> m_channelLabels;  // имя канала или самый частый инструмент в нём
	int m_channelScroll = 0;
	bool m_panning = false;
	CPoint m_panFrom;
	int m_panScrollX = 0, m_panScrollY = 0;
	static constexpr int PanelWidth = 170, ChannelRowHeight = 18;
	CRect Panel() const;
	int ChannelAt(CPoint point, int &part) const;  // part: 0 имя, 1 S, 2 M
	void Solo(CHANNELINDEX c);
	void Mute(CHANNELINDEX c);
	void UnmuteAll();
	void ChannelsChanged();

	void Rebuild();
	void UpdateScrollBars();
	COLORREF ChannelColor(CHANNELINDEX c) const;
	int KeyboardWidth() const;  // пианино слева
	int HeaderHeight() const;   // панель кнопок + линейка
	int ToolbarHeight() const { return 28; }
	int RulerHeight() const { return 20; }
	// Кнопки над линейкой: 0 Play/Pause, 1 Stop, 2 Follow, 3 Return to start.
	CRect ToolbarButton(int index) const;
	void TogglePlay();
	void Stop();
	BOOL PreTranslateMessage(MSG *msg) override;
	CRect Canvas() const;

	// Слой без курсора и панелей; перерисовывается, только когда меняется ключ.
	struct LayerKey
	{
		CSize size;
		int scrollX = 0, scrollY = 0;
		double rowWidth = 0;
		int keyHeight = 0, low = 0, high = 0;
		bool byInstrument = false;
		int focus = -1;
		uint32 version = 0;
		std::vector<bool> muted;
		bool operator==(const LayerKey &o) const
		{
			return size == o.size && scrollX == o.scrollX && scrollY == o.scrollY && rowWidth == o.rowWidth && keyHeight == o.keyHeight
				&& low == o.low && high == o.high && byInstrument == o.byInstrument && focus == o.focus && version == o.version && muted == o.muted;
		}
	};
	LayerKey m_layerKey;
	uint32 m_layerVersion = 0;
	uint64 m_layerHash = 0;
	uint64 LayerHash() const;
	bool m_layerValid = false;
	// Битмапы объявлены раньше DC: DC с выбранным битмапом удаляется первым.
	CBitmap m_layer, m_frameBitmap;
	CDC m_layerDC, m_frameDC;
	CSize m_bufferSize;

	// Кадры до 120 в секунду: точный таймер в своём потоке присылает сообщение,
	// следующее — только когда прошлый кадр отрисован.
	std::thread m_frameThread;
	std::atomic<bool> m_frameRun{false}, m_framePending{false};
	void FrameLoop(HWND hwnd);
	void Frame();
	afx_msg LRESULT OnFrame(WPARAM, LPARAM);
	afx_msg void OnDestroy();
	afx_msg int OnCreate(LPCREATESTRUCT cs);
	afx_msg void OnPaint();
	void DrawLayer(CDC &mem, const CRect &client);
	afx_msg BOOL OnEraseBkgnd(CDC *) { return TRUE; }
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnTimer(UINT_PTR id);
	afx_msg void OnHScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg void OnVScroll(UINT code, UINT pos, CScrollBar *bar);
	afx_msg BOOL OnMouseWheel(UINT flags, short delta, CPoint point);
	afx_msg void OnLButtonDown(UINT flags, CPoint point);
	afx_msg void OnRButtonUp(UINT flags, CPoint point);
	afx_msg void OnMButtonDown(UINT flags, CPoint point);
	afx_msg void OnMButtonUp(UINT flags, CPoint point);
	afx_msg void OnMouseMove(UINT flags, CPoint point);
	afx_msg void OnLButtonUp(UINT flags, CPoint point);
	afx_msg void OnLButtonDblClk(UINT flags, CPoint point);
	afx_msg void OnCommandRange(UINT id);
	afx_msg void OnKeyDown(UINT ch, UINT rep, UINT flags);
	void PostNcDestroy() override;
	DECLARE_MESSAGE_MAP()
};

OPENMPT_NAMESPACE_END
