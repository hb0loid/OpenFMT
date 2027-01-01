/*
 * PianoRoll.cpp
 * -------------
 * Purpose: Piano roll view of a whole song (view only)
 * Notes  : (currently none)
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "PianoRoll.h"
#include "HighDPISupport.h"
#include "Lang.h"
#include "DarkUI.h"
#include "FrameClock.h"
#include "Mainfrm.h"
#include "MouseConfigDlg.h"
#include "Moddoc.h"
#include "resource.h"
#include "UpdateHints.h"
#include <map>
#include <algorithm>
#include "../soundlib/Sndfile.h"
#include <atlbase.h>
#include <dwmapi.h>
#include <uxtheme.h>
#if MPT_COMPILER_MSVC
#pragma warning(push)
#pragma warning(disable : 4458)  // declaration of 'x' hides class member
#endif
#ifdef OPENFMT_QT
#include "../shell/qt/vector.h"
#else
#include <gdiplus.h>
#endif
#if MPT_COMPILER_MSVC
#pragma warning(pop)
#endif

OPENMPT_NAMESPACE_BEGIN

namespace
{
constexpr UINT_PTR RefreshTimer = 1;
constexpr const TCHAR *NoteNames[12] = {_T("C-"), _T("C#"), _T("D-"), _T("D#"), _T("E-"), _T("F-"), _T("F#"), _T("G-"), _T("G#"), _T("A-"), _T("A#"), _T("B-")};
}  // namespace

BEGIN_MESSAGE_MAP(CPianoRollWnd, CWnd)
	ON_WM_CREATE()
	ON_WM_DESTROY()
	ON_MESSAGE(WM_PIANOROLL_FRAME, &CPianoRollWnd::OnFrame)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_SIZE()
	ON_WM_TIMER()
	ON_WM_HSCROLL()
	ON_WM_VSCROLL()
	ON_WM_MOUSEWHEEL()
	ON_WM_LBUTTONDOWN()
	ON_WM_RBUTTONUP()
	ON_WM_MBUTTONDOWN()
	ON_WM_MBUTTONUP()
	ON_WM_MOUSEMOVE()
	ON_WM_LBUTTONUP()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_KEYDOWN()
	ON_COMMAND_RANGE(1, 3, &CPianoRollWnd::OnCommandRange)
END_MESSAGE_MAP()


bool CPianoRollWnd::Open()
{
	const CString cls = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW), nullptr, AfxGetApp()->LoadIcon(IDR_MAINFRAME));
	CString title = Lang::Tr(_T("Piano Roll - ")) + m_doc.GetTitle();
	CRect frame;
	CMainFrame::GetMainFrame()->GetWindowRect(frame);
	const auto scale = [](int size) { return HighDPISupport::ScalePixels(size, CMainFrame::GetMainFrame()->m_hWnd); };
	const CRect rect(CPoint(frame.left + scale(60), frame.top + scale(120)), CSize(std::max(scale(800), frame.Width() * 3 / 4), scale(420)));
	return CreateEx(WS_EX_TOOLWINDOW, cls, title, WS_OVERLAPPEDWINDOW | WS_HSCROLL | WS_VSCROLL | WS_VISIBLE, rect, CMainFrame::GetMainFrame(), 0) != FALSE;
}


bool CPianoRollWnd::OpenChild(CWnd *parent)
{
	m_child = true;
	const CString cls = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(nullptr, IDC_ARROW));
	return Create(cls, _T(""), WS_CHILD | WS_VISIBLE | WS_HSCROLL | WS_VSCROLL | WS_TABSTOP, CRect(0, 0, 100, 100), parent, 1) != FALSE;
}


void CPianoRollWnd::PostNcDestroy()
{
	// Во вкладке окно принадлежит виду и удаляется им.
	if(m_child)
		return;
	// Окно живёт отдельно от документа: сообщаем ему, что окна больше нет.
	m_doc.PianoRollClosed();
	delete this;
}


int CPianoRollWnd::OnCreate(LPCREATESTRUCT cs)
{
	if(CWnd::OnCreate(cs) == -1)
		return -1;
	if(DarkUI::Enabled())
		SetWindowTheme(m_hWnd, L"DarkMode_Explorer", nullptr);  // полосы прокрутки
	Rebuild();
	m_frameRun = true;
	m_frameThread = std::thread([this, hwnd = m_hWnd] { FrameLoop(hwnd); });
	return 0;
}


// Ноты песни по порядку проигрывания: нота длится до следующей ноты, отпускания
// или обрыва в своём канале.
void CPianoRollWnd::Rebuild()
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	m_notes.clear();
	m_orderStart.clear();
	m_channels = sndFile.GetNumChannels();
	std::vector<int> active(m_channels, -1);
	std::vector<int> tailOpen(m_channels, -1);  // нота с хвостом, ждущая следующего события
	std::vector<uint16> lastInstr(m_channels, 0);
	double speed = std::max<uint32>(sndFile.Order().GetDefaultSpeed(), 1);
	constexpr double MaxTailRows = 8.0;
	// В IT/S3M/MPTM тонкие слайды записаны в самих E/F/D (xF, Fx, Ex),
	// а E и F делят память параметра.
	const bool itLike = sndFile.GetType() & (MOD_TYPE_IT | MOD_TYPE_MPT | MOD_TYPE_S3M);
	// Длина хвоста после === и ~~~ в строках: из огибающей громкости и Fadeout
	// инструмента; без них — до следующей ноты канала (не больше 8 строк).
	const auto releaseRows = [&](uint16 instr, bool fade) -> double
	{
		if(!sndFile.GetNumInstruments() || !instr || instr > sndFile.GetNumInstruments() || !sndFile.Instruments[instr])
			return -1.0;
		const ModInstrument &ins = *sndFile.Instruments[instr];
		if(fade)
			return ins.nFadeOut ? std::min(32.0, 32768.0 / ins.nFadeOut / speed) : -1.0;
		const auto &env = ins.VolEnv;
		if(env.dwFlags[ENV_ENABLED] && env.dwFlags[ENV_SUSTAIN] && env.nSustainEnd < env.size())
			return std::min(32.0, (env.back().tick - env[env.nSustainEnd].tick) / speed);
		if(ins.nFadeOut)
			return std::min(32.0, 32768.0 / ins.nFadeOut / speed);
		return -1.0;
	};
	// Громкость ноты по умолчанию — громкость её сэмпла.
	const auto defaultVolume = [&](uint16 instr, uint8 note) -> int
	{
		SAMPLEINDEX smp = instr;
		if(sndFile.GetNumInstruments())
		{
			smp = 0;
			if(instr && instr <= sndFile.GetNumInstruments() && sndFile.Instruments[instr] && note >= NOTE_MIN && note <= NOTE_MAX)
				smp = sndFile.Instruments[instr]->Keyboard[note - NOTE_MIN];
		}
		if(!smp || smp > sndFile.GetNumSamples())
			return 64;
		return std::min(64, sndFile.GetSample(smp).nVolume / 4);
	};
	const auto closeTail = [&](CHANNELINDEX c, double at)
	{
		if(tailOpen[c] < 0)
			return;
		Note &n = m_notes[tailOpen[c]];
		n.tailEnd = std::min(n.tailEnd, std::max(at, n.end));
		tailOpen[c] = -1;
	};
	// Эффекты канала, которые меняют звучащую ноту: слайды, портаменто к ноте,
	// вибрато, арпеджио, громкость. Высота в полутонах: единица слайда — 1/16
	// полутона за тик, как в линейных слайдах IT и XM.
	struct ChannelFx
	{
		double pitch = 0, target = 0, vibPhase = 0;
		int vol = 64;
		uint8 vibSpeed = 0, vibDepth = 0;
		uint8 memUp = 0, memDown = 0, memPorta = 0, memVolSlide = 0, memArp = 0;
		NotePoint last{};
		// Текущий слайд: от начала до последнего тика, где высота ещё менялась.
		bool run = false;
		int8 runDir = 0;
		uint8 runBase = 0;
		uint16 runInstr = 0;
		double runStart = 0, runEnd = 0, runFrom = 0, runTo = 0;
	};
	std::vector<ChannelFx> fx(m_channels);
	std::vector<std::pair<uint32, NotePoint>> points;  // (нота, точка)
	const auto addPoint = [&](CHANNELINDEX c, double at, bool force)
	{
		ChannelFx &f = fx[c];
		NotePoint &pt = f.last;
		if(!force && pt.pitch == static_cast<float>(f.pitch) && pt.vib == 0.0f && pt.vol == f.vol)
			return;
		pt = {at, static_cast<float>(f.pitch), 0.0f, static_cast<uint8>(f.vol), false};
		points.push_back({static_cast<uint32>(active[c]), pt});
	};
	m_slides.clear();
	const auto closeRun = [&](CHANNELINDEX c)
	{
		ChannelFx &f = fx[c];
		if(!f.run)
			return;
		f.run = false;
		if(f.runEnd <= f.runStart)
			return;
		const int target = std::clamp(static_cast<int>(f.runBase) + static_cast<int>(std::lround(f.runTo)), static_cast<int>(NOTE_MIN), static_cast<int>(NOTE_MAX));
		m_slides.push_back({c, f.runInstr, static_cast<uint8>(target), f.runDir, f.runStart, f.runEnd, f.runBase, static_cast<float>(f.runFrom), static_cast<float>(f.runTo)});
	};
	static constexpr uint8 VolPortaTable[10] = {0, 1, 4, 8, 16, 32, 64, 96, 128, 255};
	uint32 row = 0;
	const auto &order = sndFile.Order();
	for(ORDERINDEX ord = 0; ord < order.GetLength(); ord++)
	{
		const PATTERNINDEX pat = order[ord];
		// "---" кончает песню, "+++" — разделитель без строк: метки ему не нужно.
		if(pat == PATTERNINDEX_INVALID)
			break;
		m_orderStart.push_back(sndFile.Patterns.IsValidPat(pat) ? row : uint32_max);
		if(!sndFile.Patterns.IsValidPat(pat))
			continue;
		const CPattern &pattern = sndFile.Patterns[pat];
		for(ROWINDEX r = 0; r < pattern.GetNumRows(); r++, row++)
		{
			// Смена скорости действует на всю строку, в каком бы канале ни стояла.
			for(CHANNELINDEX c = 0; c < pattern.GetNumChannels(); c++)
			{
				const ModCommand &m = *pattern.GetpModCommand(r, c);
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					const auto [cmd, param] = m.GetEffect(slot);
					if(cmd == CMD_SPEED && param)
						speed = param;
				}
			}
			const int ticks = std::max(1, static_cast<int>(speed));
			for(CHANNELINDEX c = 0; c < m_channels && c < pattern.GetNumChannels(); c++)
			{
				const ModCommand &m = *pattern.GetpModCommand(r, c);
				ChannelFx &f = fx[c];
				if(m.instr)
					lastInstr[c] = m.instr;
				// SDx — нота позже на x тиков, SCx — срез через x тиков.
				double delay = 0.0, cutAt = -1.0;
				bool porta = (m.volcmd == VOLCMD_TONEPORTAMENTO);
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					const auto [cmd, param] = m.GetEffect(slot);
					if(cmd == CMD_S3MCMDEX || cmd == CMD_MODCMDEX)
					{
						if((param >> 4) == 0x0D)
							delay = (param & 0x0F) / speed;
						else if((param >> 4) == 0x0C)
							cutAt = (param & 0x0F) / speed;
					} else if(cmd == CMD_TONEPORTAMENTO || cmd == CMD_TONEPORTAVOL)
					{
						porta = true;
					}
				}
				if(m.note == NOTE_NONE)
				{
					// Срез без ноты обрывает звучащую ноту.
					if(cutAt >= 0 && active[c] >= 0)
					{
						closeRun(c);
						Note &n = m_notes[active[c]];
						n.end = n.tailEnd = std::max(n.start, row + cutAt);
						n.endKind = 2;
						active[c] = -1;
					}
					// Номер инструмента без ноты возвращает громкость сэмпла.
					if(m.instr && active[c] >= 0)
						f.vol = defaultVolume(m.instr, m_notes[active[c]].note);
				} else if(porta && m.IsNote() && active[c] >= 0)
				{
					// Нота с портаменто не начинает новую, а ведёт к себе звучащую.
					f.target = static_cast<double>(m.note) - m_notes[active[c]].note;
				} else
				{
					const double at = row + delay;
					closeTail(c, at);
					closeRun(c);
					if(active[c] >= 0)
					{
						Note &n = m_notes[active[c]];
						n.end = std::max(n.start, at);
						n.tailEnd = n.end;
						n.endKind = 0;
						if(m.note == NOTE_KEYOFF || m.note == NOTE_FADE)
						{
							n.endKind = (m.note == NOTE_KEYOFF) ? 1 : 3;
							const double rel = releaseRows(n.instr, m.note == NOTE_FADE);
							n.tailEnd = n.end + (rel >= 0 ? rel : MaxTailRows);
							tailOpen[c] = active[c];
						} else if(m.note == NOTE_NOTECUT)
						{
							n.endKind = 2;
						}
						active[c] = -1;
					}
					if(m.IsNote())
					{
						active[c] = static_cast<int>(m_notes.size());
						const double end = (cutAt >= 0 && cutAt > delay) ? row + cutAt : row + 1.0;
						m_notes.push_back({c, lastInstr[c], m.note, at, end, static_cast<uint8>(cutAt > delay ? 2 : 0), end, ord, r});
						f.pitch = f.target = 0;
						f.vibPhase = 0;
						f.vol = defaultVolume(lastInstr[c], m.note);
						if(m.volcmd == VOLCMD_VOLUME)
							f.vol = std::min<int>(m.vol, 64);
						addPoint(c, at, true);
						if(cutAt > delay)
							active[c] = -1;
					}
				}
				if(active[c] < 0)
					continue;

				// Эффекты строки по тикам.
				double slide = 0, fineSlide = 0, portaSpeed = 0;
				int volSlide = 0, fineVol = 0, setVol = -1, arp = -1;
				bool vibrato = false, fineVibrato = false;
				const auto volumeSlide = [&](uint8 param)
				{
					if(!param)
						param = f.memVolSlide;
					f.memVolSlide = param;
					const int x = param >> 4, y = param & 0x0F;
					if(itLike && y == 0x0F && x)
						fineVol += x;
					else if(itLike && x == 0x0F && y)
						fineVol -= y;
					else
						volSlide += x ? x : -y;
				};
				const auto pitchSlide = [&](uint8 param, bool up)
				{
					uint8 &mem = (up || itLike) ? f.memUp : f.memDown;
					if(!param)
						param = mem;
					mem = param;
					const double sign = up ? 1.0 : -1.0;
					if(itLike && param >= 0xF0)
						fineSlide += sign * (param & 0x0F) / 16.0;
					else if(itLike && param >= 0xE0)
						fineSlide += sign * (param & 0x0F) / 64.0;
					else
						slide += sign * param / 16.0;
				};
				const auto tonePorta = [&](uint8 param)
				{
					if(!param)
						param = f.memPorta;
					f.memPorta = param;
					portaSpeed = param / 16.0;
				};
				const auto setVibrato = [&](uint8 param, bool fine)
				{
					if(param >> 4)
						f.vibSpeed = param >> 4;
					if(param & 0x0F)
						f.vibDepth = param & 0x0F;
					vibrato = true;
					fineVibrato = fine;
				};
				for(uint8 slot = 0; slot < ModCommand::Effects(); slot++)
				{
					const auto [cmd, param] = m.GetEffect(slot);
					switch(cmd)
					{
					case CMD_PORTAMENTOUP: pitchSlide(param, true); break;
					case CMD_PORTAMENTODOWN: pitchSlide(param, false); break;
					case CMD_TONEPORTAMENTO: tonePorta(param); break;
					case CMD_TONEPORTAVOL: tonePorta(0); volumeSlide(param); break;
					case CMD_VIBRATO: setVibrato(param, false); break;
					case CMD_FINEVIBRATO: setVibrato(param, true); break;
					case CMD_VIBRATOVOL: setVibrato(0, false); volumeSlide(param); break;
					case CMD_VOLUMESLIDE: volumeSlide(param); break;
					case CMD_VOLUME: setVol = std::min<int>(param, 64); break;
					case CMD_ARPEGGIO:
						arp = param ? param : f.memArp;
						f.memArp = static_cast<uint8>(arp);
						break;
					case CMD_MODCMDEX:
						switch(param >> 4)
						{
						case 0x1: fineSlide += (param & 0x0F) / 16.0; break;
						case 0x2: fineSlide -= (param & 0x0F) / 16.0; break;
						case 0xA: fineVol += param & 0x0F; break;
						case 0xB: fineVol -= param & 0x0F; break;
						}
						break;
					case CMD_XFINEPORTAUPDOWN:
						if((param >> 4) == 0x1)
							fineSlide += (param & 0x0F) / 64.0;
						else if((param >> 4) == 0x2)
							fineSlide -= (param & 0x0F) / 64.0;
						break;
					default:
						break;
					}
				}
				switch(m.volcmd)
				{
				case VOLCMD_VOLUME: setVol = std::min<int>(m.vol, 64); break;
				case VOLCMD_VOLSLIDEUP: volSlide += m.vol; break;
				case VOLCMD_VOLSLIDEDOWN: volSlide -= m.vol; break;
				case VOLCMD_FINEVOLUP: fineVol += m.vol; break;
				case VOLCMD_FINEVOLDOWN: fineVol -= m.vol; break;
				case VOLCMD_PORTAUP: slide += m.vol * 4 / 16.0; break;
				case VOLCMD_PORTADOWN: slide -= m.vol * 4 / 16.0; break;
				case VOLCMD_VIBRATOSPEED: if(m.vol) f.vibSpeed = m.vol; break;
				case VOLCMD_VIBRATODEPTH: if(m.vol) f.vibDepth = m.vol; vibrato = true; break;
				case VOLCMD_TONEPORTAMENTO:
					tonePorta(itLike ? VolPortaTable[std::min<int>(m.vol, 9)] : static_cast<uint8>(std::min(255, m.vol * 16)));
					break;
				default:
					break;
				}
				const double noteStart = m_notes[active[c]].start;
				const double tickLen = 1.0 / ticks;
				bool rowGlided = false;
				for(int t = 0; t < ticks; t++)
				{
					const double before = f.pitch;
					if(t == 0)
					{
						if(setVol >= 0)
							f.vol = setVol;
						f.vol += fineVol;
						f.pitch += fineSlide;
					} else
					{
						f.vol += volSlide;
						f.pitch += slide;
						if(portaSpeed > 0)
						{
							if(f.pitch < f.target)
								f.pitch = std::min(f.target, f.pitch + portaSpeed);
							else
								f.pitch = std::max(f.target, f.pitch - portaSpeed);
						}
					}
					f.vol = std::clamp(f.vol, 0, 64);
					f.pitch = std::clamp(f.pitch, -96.0, 96.0);
					const double at = row + static_cast<double>(t) / ticks;
					if(at < noteStart)
						continue;
					// Высота едет по тикам (не тонкий слайд) — это слайд.
					const bool gliding = t > 0 && f.pitch != before;
					if(gliding)
					{
						const int8 dir = f.pitch > before ? 1 : -1;
						if(f.run && f.runDir != dir)
							closeRun(c);
						if(!f.run)
						{
							const Note &n = m_notes[active[c]];
							f.run = true;
							f.runDir = dir;
							f.runBase = n.note;
							f.runInstr = n.instr;
							f.runStart = std::max(noteStart, at - tickLen);
							f.runFrom = before;
						}
						f.runEnd = at;
						f.runTo = f.pitch;
						rowGlided = true;
					}
					float vib = 0.0f;
					if(vibrato && f.vibDepth)
					{
						vib = static_cast<float>(std::sin(f.vibPhase * 6.283185307179586 / 64.0) * f.vibDepth / (fineVibrato ? 64.0 : 16.0));
						f.vibPhase += f.vibSpeed;
					}
					if(arp >= 0)
					{
						const int step = t % 3;
						vib += static_cast<float>(step == 1 ? (arp >> 4) : step == 2 ? (arp & 0x0F) : 0);
					}
					if(gliding || vib != 0.0f || f.last.vib != 0.0f)
					{
						// Слайд начинается с прошлого тика на старой высоте.
						if(gliding && f.last.row < at - tickLen - 1e-9 && f.last.vib == 0.0f)
						{
							f.last = {at - tickLen, static_cast<float>(before), 0.0f, static_cast<uint8>(f.vol), false};
							points.push_back({static_cast<uint32>(active[c]), f.last});
						}
						// Слайд и вибрато — плавно по тикам, арпеджио — ступеньками.
						f.last = {at, static_cast<float>(f.pitch), vib, static_cast<uint8>(f.vol), gliding || (vibrato && arp < 0)};
						points.push_back({static_cast<uint32>(active[c]), f.last});
					} else
					{
						addPoint(c, at, false);
					}
				}
				if(!rowGlided)
					closeRun(c);
			}
		}
	}
	for(CHANNELINDEX c = 0; c < m_channels; c++)
		closeRun(c);
	std::sort(m_slides.begin(), m_slides.end(), [](const SlideMark &a, const SlideMark &b) { return a.start < b.start; });
	for(CHANNELINDEX c = 0; c < m_channels; c++)
	{
		if(active[c] >= 0)
			m_notes[active[c]].end = m_notes[active[c]].tailEnd = row;
	}
	// Точки каждой ноты подряд, по времени.
	std::stable_sort(points.begin(), points.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
	m_points.clear();
	m_points.reserve(points.size());
	for(const auto &[index, pt] : points)
	{
		Note &n = m_notes[index];
		if(!n.numPoints)
			n.firstPoint = static_cast<uint32>(m_points.size());
		n.numPoints++;
		m_points.push_back(pt);
	}
	// Ноты могли сдвинуться задержкой — порядок по началу для поиска видимых.
	std::stable_sort(m_notes.begin(), m_notes.end(), [](const Note &a, const Note &b) { return a.start < b.start; });
	m_totalRows = row;
	m_maxNoteLength = 1;
	for(const auto &n : m_notes)
		m_maxNoteLength = std::max<uint32>(m_maxNoteLength, static_cast<uint32>(std::ceil(n.tailEnd - n.start)));
	// Инструменты песни для режима по инструментам.
	{
		std::vector<bool> used(MAX_INSTRUMENTS > MAX_SAMPLES ? MAX_INSTRUMENTS : MAX_SAMPLES, false);
		for(const auto &n : m_notes)
			if(n.instr < used.size())
				used[n.instr] = true;
		m_instrItems.clear();
		m_instrLabels.clear();
		for(size_t i = 0; i < used.size(); i++)
		{
			if(!used[i])
				continue;
			m_instrItems.push_back(static_cast<int>(i));
			CString name;
			if(i == 0)
				name = _T("(none)");
			else if(sndFile.GetNumInstruments() && i <= sndFile.GetNumInstruments() && sndFile.Instruments[i])
			{
				name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.Instruments[i]->name.str());
				if(name.IsEmpty())
				{
					const SAMPLEINDEX smp = sndFile.Instruments[i]->Keyboard[NOTE_MIDDLEC - NOTE_MIN];
					if(smp && smp <= sndFile.GetNumSamples())
						name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.m_szNames[smp].str());
				}
			} else if(i <= sndFile.GetNumSamples())
				name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.m_szNames[i].str());
			CString label;
			label.Format(_T("%02u"), static_cast<unsigned>(i));
			if(!name.IsEmpty())
				label += _T(": ") + name;
			m_instrLabels.push_back(label);
		}
	}
	// Подписи каналов: своё имя, а у безымянных — номер и самый частый инструмент.
	{
		std::vector<std::map<int, int>> uses(m_channels);
		for(ORDERINDEX ord = 0; ord < order.GetLength(); ord++)
		{
			const PATTERNINDEX pat = order[ord];
			if(pat == PATTERNINDEX_INVALID)
				break;
			if(!sndFile.Patterns.IsValidPat(pat))
				continue;
			const CPattern &pattern = sndFile.Patterns[pat];
			for(ROWINDEX r = 0; r < pattern.GetNumRows(); r++)
				for(CHANNELINDEX c = 0; c < m_channels && c < pattern.GetNumChannels(); c++)
					if(const auto instr = pattern.GetpModCommand(r, c)->instr; instr)
						uses[c][instr]++;
		}
		m_channelLabels.assign(m_channels, CString());
		for(CHANNELINDEX c = 0; c < m_channels; c++)
		{
			CString name = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.ChnSettings[c].szName.str());
			if(name.IsEmpty())
			{
				int best = 0, count = 0;
				for(const auto &[instr, n] : uses[c])
					if(n > count) { best = instr; count = n; }
				CString what;
				if(best)
				{
					if(sndFile.GetNumInstruments() && best <= sndFile.GetNumInstruments() && sndFile.Instruments[best])
					{
						const ModInstrument &ins = *sndFile.Instruments[best];
						what = mpt::ToCString(sndFile.GetCharsetInternal(), ins.name.str());
						// Безымянный инструмент — имя его сэмпла на средней ноте.
						if(what.IsEmpty())
						{
							const SAMPLEINDEX smp = ins.Keyboard[NOTE_MIDDLEC - NOTE_MIN];
							if(smp && smp <= sndFile.GetNumSamples())
								what = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.m_szNames[smp].str());
						}
					}
					else if(best <= sndFile.GetNumSamples())
						what = mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.m_szNames[best].str());
				}
				name.Format(_T("%u"), static_cast<unsigned>(c + 1));
				if(!what.IsEmpty())
					name += _T(": ") + what;
			}
			m_channelLabels[c] = name;
		}
	}
	if(!m_notes.empty())
	{
		int lo = NOTE_MAX, hi = NOTE_MIN;
		for(const auto &n : m_notes)
		{
			lo = std::min<int>(lo, n.note);
			hi = std::max<int>(hi, n.note);
		}
		m_low = std::max<int>(NOTE_MIN, lo - 2);
		m_high = std::min<int>(NOTE_MAX, hi + 2);
	}
	// Слой перерисовываем, только если ноты или сетка действительно изменились.
	if(const uint64 hash = LayerHash(); hash != m_layerHash)
	{
		m_layerHash = hash;
		m_layerVersion++;
	}
	FitKeyHeight();
	UpdateScrollBars();
	Invalidate(FALSE);
}


// Отпечаток всего, из чего рисуется слой: ноты, точки, слайды, позиции и сетка.
uint64 CPianoRollWnd::LayerHash() const
{
	uint64 h = 14695981039346656037ull;
	const auto mix = [&h](uint64 v) { h = (h ^ v) * 1099511628211ull; };
	const auto mixDouble = [&mix](double v) { uint64 u; std::memcpy(&u, &v, sizeof(u)); mix(u); };
	const auto mixFloat = [&mix](float v) { uint32 u; std::memcpy(&u, &v, sizeof(u)); mix(u); };
	mix(m_notes.size());
	for(const auto &n : m_notes)
	{
		mix(n.channel); mix(n.instr); mix(n.note); mix(n.endKind);
		mixDouble(n.start); mixDouble(n.end); mixDouble(n.tailEnd);
		mix(n.firstPoint); mix(n.numPoints);
	}
	mix(m_points.size());
	for(const auto &p : m_points)
	{
		mixDouble(p.row); mixFloat(p.pitch); mixFloat(p.vib); mix(p.vol); mix(p.ramp);
	}
	mix(m_slides.size());
	for(const auto &s : m_slides)
	{
		mix(s.channel); mix(s.instr); mix(s.note); mix(static_cast<uint8>(s.dir)); mix(s.base);
		mixDouble(s.start); mixDouble(s.end); mixFloat(s.from); mixFloat(s.to);
	}
	mix(m_maxNoteLength);
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	mix(sndFile.m_nDefaultRowsPerBeat);
	mix(sndFile.m_nDefaultRowsPerMeasure);
	const auto &order = sndFile.Order();
	mix(m_orderStart.size());
	for(size_t ord = 0; ord < m_orderStart.size(); ord++)
	{
		mix(m_orderStart[ord]);
		if(ord < order.GetLength() && sndFile.Patterns.IsValidPat(order[ord]))
		{
			const CPattern &pattern = sndFile.Patterns[order[ord]];
			mix(pattern.GetNumRows());
			mix(pattern.GetOverrideSignature() ? (static_cast<uint64>(pattern.GetRowsPerBeat()) << 32) | pattern.GetRowsPerMeasure() : 0);
		}
	}
	return h;
}


int CPianoRollWnd::KeyboardWidth() const { return 60; }
int CPianoRollWnd::HeaderHeight() const { return ToolbarHeight() + RulerHeight(); }


CRect CPianoRollWnd::ToolbarButton(int index) const
{
	static constexpr int widths[5] = {78, 60, 70, 110, 110};
	int x = 6;
	for(int i = 0; i < index; i++)
		x += widths[i] + 6;
	return CRect(x, 4, x + widths[index], ToolbarHeight() - 4);
}


// Play/Pause: играет с курсора пианоролла, повторно — пауза на месте.
void CPianoRollWnd::TogglePlay()
{
	CMainFrame *mainFrm = CMainFrame::GetMainFrame();
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const bool playing = mainFrm->GetModPlaying() == &m_doc && !sndFile.m_PlayState.m_flags[SONG_PAUSED];
	if(playing)
	{
		// Куда встаёт курсор после паузы: к началу игры или туда, где остановились.
		if(m_returnToStart && m_playStartRow >= 0)
			m_seekRow = m_playStartRow;
		else if(m_cursor >= 0)
			m_seekRow = static_cast<int64>(m_cursor);
		m_doc.OnPlayerPause();
		OrderPos pos;
		if(m_seekRow >= 0 && RowToPos(static_cast<double>(m_seekRow), pos))
		{
			CriticalSection cs;
			m_doc.SetElapsedTime(pos.order, pos.row, true);
		}
	} else
	{
		m_playStartRow = m_seekRow;
		OrderPos pos;
		if(m_seekRow >= 0 && RowToPos(static_cast<double>(m_seekRow), pos))
		{
			CriticalSection cs;
			m_doc.SetElapsedTime(pos.order, pos.row, true);
		}
		m_doc.OnPlayerPlay();
	}
	Invalidate(FALSE);
}


void CPianoRollWnd::Stop()
{
	m_doc.OnPlayerStop();
	Invalidate(FALSE);
}


// Пробел в пианоролле — Play/Pause от его курсора, а не от курсора узоров;
// F — следовать за курсором. Перехватываем до общих клавиш трекера.
BOOL CPianoRollWnd::PreTranslateMessage(MSG *msg)
{
	if(msg->message == WM_KEYDOWN && !(::GetKeyState(VK_CONTROL) & 0x8000) && !(::GetKeyState(VK_MENU) & 0x8000) && !(::GetKeyState(VK_SHIFT) & 0x8000))
	{
		if(msg->wParam == VK_SPACE)
		{
			if(!(msg->lParam & (1 << 30)))
				TogglePlay();
			return TRUE;
		}
		if(msg->wParam == 'F')
		{
			if(!(msg->lParam & (1 << 30)))
			{
				m_follow = !m_follow;
				Invalidate(FALSE);
			}
			return TRUE;
		}
	}
	return CWnd::PreTranslateMessage(msg);
}


CRect CPianoRollWnd::Canvas() const
{
	CRect rect;
	GetClientRect(rect);
	rect.left += KeyboardWidth();
	rect.top += HeaderHeight();
	rect.right = std::max<int>(rect.left + 10, rect.right - PanelWidth);
	return rect;
}


CRect CPianoRollWnd::Panel() const
{
	CRect rect;
	GetClientRect(rect);
	rect.left = std::max<int>(rect.left, rect.right - PanelWidth);
	rect.top += ToolbarHeight();
	return rect;
}


int CPianoRollWnd::ItemCount() const
{
	return m_byInstrument ? static_cast<int>(m_instrItems.size()) : m_channels;
}


int CPianoRollWnd::ItemId(int index) const
{
	return m_byInstrument ? m_instrItems[index] : index;
}


CString CPianoRollWnd::ItemLabel(int index) const
{
	if(m_byInstrument)
		return m_instrLabels[index];
	CString name = (static_cast<size_t>(index) < m_channelLabels.size()) ? m_channelLabels[index] : CString();
	if(name.IsEmpty())
		name.Format(_T("Channel %d"), index + 1);
	return name;
}


// Мьют инструмента — тот же, что во вкладке Instruments (или сэмпла, если
// инструментов в песне нет).
bool CPianoRollWnd::ItemMuted(int id) const
{
	if(!m_byInstrument)
		return id >= 0 && id < m_channels && m_doc.IsChannelMuted(static_cast<CHANNELINDEX>(id));
	if(id <= 0)
		return false;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	return sndFile.GetNumInstruments() ? m_doc.IsInstrumentMuted(static_cast<INSTRUMENTINDEX>(id)) : m_doc.IsSampleMuted(static_cast<SAMPLEINDEX>(id));
}


void CPianoRollWnd::MuteItem(int id, bool mute)
{
	if(!m_byInstrument)
	{
		if(id >= 0 && id < m_channels)
			m_doc.MuteChannel(static_cast<CHANNELINDEX>(id), mute);
		return;
	}
	if(id <= 0)
		return;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(sndFile.GetNumInstruments())
		m_doc.MuteInstrument(static_cast<INSTRUMENTINDEX>(id), mute);
	else
		m_doc.MuteSample(static_cast<SAMPLEINDEX>(id), mute);
}


void CPianoRollWnd::SetMode(bool byInstrument)
{
	if(byInstrument == m_byInstrument)
		return;
	m_byInstrument = byInstrument;
	m_focus = -1;
	m_solo.clear();
	m_channelScroll = 0;
	Invalidate(FALSE);
}


int CPianoRollWnd::ChannelAt(CPoint point, int &part) const
{
	const CRect panel = Panel();
	if(!panel.PtInRect(point) || point.y < panel.top + RulerHeight())
		return -1;
	const int index = (point.y - panel.top - RulerHeight()) / ChannelRowHeight + m_channelScroll;
	if(index < 0 || index >= ItemCount())
		return -1;
	const int x = point.x - panel.left;
	part = (x >= PanelWidth - 44 && x < PanelWidth - 24) ? 1 : (x >= PanelWidth - 22 ? 2 : 0);
	return ItemId(index);
}


void CPianoRollWnd::ChannelsChanged()
{
	m_doc.UpdateAllViews(nullptr, GeneralHint().Channels());
	Invalidate(FALSE);
}


// Соло можно набрать на несколько каналов: S переключает канал в наборе,
// звучат только каналы набора. Последнее снятое соло возвращает звук всем.
void CPianoRollWnd::Solo(CHANNELINDEX c)
{
	const size_t id = c;
	if(m_solo.size() <= id)
		m_solo.resize(id + 1, false);
	m_solo[id] = !m_solo[id];
	ApplySolo();
}


void CPianoRollWnd::ApplySolo()
{
	const bool any = std::find(m_solo.begin(), m_solo.end(), true) != m_solo.end();
	for(int i = 0; i < ItemCount(); i++)
	{
		const int id = ItemId(i);
		MuteItem(id, any && !(static_cast<size_t>(id) < m_solo.size() && m_solo[id]));
	}
	ChannelsChanged();
}


void CPianoRollWnd::Mute(CHANNELINDEX c)
{
	MuteItem(c, !ItemMuted(c));
	ChannelsChanged();
}


void CPianoRollWnd::UnmuteAll()
{
	m_solo.clear();
	for(int i = 0; i < ItemCount(); i++)
		MuteItem(ItemId(i), false);
	ChannelsChanged();
}


void CPianoRollWnd::UpdateScrollBars()
{
	if(!m_hWnd)
		return;
	const CRect canvas = Canvas();
	SCROLLINFO si{sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS};
	si.nMax = std::max(0, static_cast<int>(m_totalRows * m_rowWidth));
	si.nPage = std::max(1, canvas.Width());
	m_scrollX = std::clamp(m_scrollX, 0, std::max(0, si.nMax - static_cast<int>(si.nPage)));
	si.nPos = m_scrollX;
	SetScrollInfo(SB_HORZ, &si, TRUE);
	si.nMax = std::max(0, (m_high - m_low + 1) * m_keyHeight);
	si.nPage = std::max(1, canvas.Height());
	m_scrollY = std::clamp(m_scrollY, 0, std::max(0, si.nMax - static_cast<int>(si.nPage)));
	si.nPos = m_scrollY;
	SetScrollInfo(SB_VERT, &si, TRUE);
}


COLORREF CPianoRollWnd::ChannelColor(CHANNELINDEX c) const
{
	// Равномерно по кругу оттенков, через золотое сечение — соседние каналы различимы.
	const double hue = std::fmod(c * 0.618033988749895, 1.0) * 6.0;
	const double s = 0.6, v = 0.95;
	const int i = static_cast<int>(hue);
	const double f = hue - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
	double r, g, b;
	switch(i % 6)
	{
	case 0: r = v; g = t; b = p; break;
	case 1: r = q; g = v; b = p; break;
	case 2: r = p; g = v; b = t; break;
	case 3: r = p; g = q; b = v; break;
	case 4: r = t; g = p; b = v; break;
	default: r = v; g = p; b = q; break;
	}
	return RGB(static_cast<int>(r * 255), static_cast<int>(g * 255), static_cast<int>(b * 255));
}


// Неподвижный слой кадра: фон, клавиши, сетка, линейка, ноты и слайды.
void CPianoRollWnd::DrawLayer(CDC &mem, const CRect &client)
{
	const COLORREF back = RGB(22, 24, 28), white = RGB(36, 38, 44), black = RGB(30, 32, 37), octave = RGB(62, 64, 72),
		bar = RGB(50, 52, 60), text = RGB(160, 160, 170);
	mem.FillSolidRect(client, back);
	const CRect canvas = Canvas();
	const auto noteY = [&](int note) { return canvas.top + (m_high - note) * m_keyHeight - m_scrollY; };
	const auto rowX = [&](double row) { return canvas.left + static_cast<int>(row * m_rowWidth) - m_scrollX; };

	// Полосы клавиш.
	for(int n = m_low; n <= m_high; n++)
	{
		const int y = noteY(n);
		if(y + m_keyHeight < canvas.top || y > canvas.bottom)
			continue;
		const bool isBlack = ((n - NOTE_MIN) % 12) == 1 || ((n - NOTE_MIN) % 12) == 3 || ((n - NOTE_MIN) % 12) == 6 || ((n - NOTE_MIN) % 12) == 8 || ((n - NOTE_MIN) % 12) == 10;
		mem.FillSolidRect(canvas.left, y, canvas.Width(), m_keyHeight, isBlack ? black : white);
		if((n - NOTE_MIN) % 12 == 0)
			mem.FillSolidRect(canvas.left, y + m_keyHeight - 1, canvas.Width(), 1, octave);
	}
	// Сетка: пунктир на строку, ярче на долю, сплошная на такт (как в узорах).
	// Пунктир рисуется пером целиком, а не по точкам: так кадр в разы быстрее.
	CPen beatPen(PS_DOT, 1, RGB(70, 72, 82)), rowPen(PS_DOT, 1, RGB(52, 54, 62));
	CPen *gridOldPen = mem.SelectObject(&rowPen);
	mem.SetBkMode(TRANSPARENT);
	{
		const CSoundFile &sndFile = m_doc.GetSoundFile();
		const auto &order = sndFile.Order();
		const double firstVisible = m_scrollX / m_rowWidth, lastVisible = (m_scrollX + canvas.Width()) / m_rowWidth;
		for(size_t ord = 0; ord < m_orderStart.size() && ord < order.GetLength(); ord++)
		{
			if(m_orderStart[ord] == uint32_max || !sndFile.Patterns.IsValidPat(order[ord]))
				continue;
			const CPattern &pattern = sndFile.Patterns[order[ord]];
			const uint32 start = m_orderStart[ord], rows = pattern.GetNumRows();
			if(start > lastVisible || start + rows < firstVisible)
				continue;
			const ROWINDEX perBeat = std::max<ROWINDEX>(1, pattern.GetOverrideSignature() ? pattern.GetRowsPerBeat() : sndFile.m_nDefaultRowsPerBeat);
			const ROWINDEX perMeasure = std::max<ROWINDEX>(perBeat, pattern.GetOverrideSignature() ? pattern.GetRowsPerMeasure() : sndFile.m_nDefaultRowsPerMeasure);
			for(ROWINDEX r = 1; r < rows; r++)
			{
				const int x = rowX(start + r);
				if(x < canvas.left || x > canvas.right)
					continue;
				if(r % perMeasure == 0)
					mem.FillSolidRect(x, canvas.top, 1, canvas.Height(), RGB(64, 66, 76));
				else if(r % perBeat == 0)
				{
					if(m_rowWidth * perBeat >= 6)
					{
						mem.SelectObject(&beatPen);
						mem.MoveTo(x, canvas.top);
						mem.LineTo(x, canvas.bottom);
					}
				} else if(m_rowWidth >= 6)
				{
					mem.SelectObject(&rowPen);
					mem.MoveTo(x, canvas.top);
					mem.LineTo(x, canvas.bottom);
				}
			}
		}
	}
	mem.SelectObject(gridOldPen);
	// Границы позиций и номера на линейке сверху.
	mem.FillSolidRect(canvas.left, client.top + ToolbarHeight(), canvas.Width(), RulerHeight(), RGB(62, 64, 74));
	mem.SetTextColor(text);
	for(size_t ord = 0; ord < m_orderStart.size(); ord++)
	{
		if(m_orderStart[ord] == uint32_max)
			continue;
		const int x = rowX(m_orderStart[ord]);
		if(x < canvas.left - 40 || x > canvas.right)
			continue;
		if(x >= canvas.left)
			mem.FillSolidRect(x, canvas.top, 1, canvas.Height(), bar);
		CString s;
		s.Format(_T("%u"), static_cast<unsigned>(ord));
		mem.TextOut(std::max<int>(x, canvas.left) + 2, client.top + ToolbarHeight() + 2, s);
	}
	// Ноты: ищем первую видимую, дальше до правого края.
	const double firstRow = m_scrollX / m_rowWidth, lastRow = (m_scrollX + canvas.Width()) / m_rowWidth;
	// Ноты отсортированы по началу: сразу к первой, что может быть видна.
	const auto from = std::lower_bound(m_notes.begin(), m_notes.end(), firstRow - m_maxNoteLength,
		[](const Note &n, double row) { return n.start < row; });
	// Два прохода: сначала бледные ноты (заглушённые и не выбранные), потом
	// яркие поверх — иначе бледные закрывали бы яркие и их хвосты.
	const int clipState = mem.SaveDC();
	mem.IntersectClipRect(canvas);
	mem.SelectStockObject(DC_BRUSH);
	mem.SelectStockObject(NULL_PEN);
	const auto mix = [](COLORREF a, COLORREF b, int part, int whole)
	{
		return RGB((GetRValue(a) * part + GetRValue(b) * (whole - part)) / whole,
			(GetGValue(a) * part + GetGValue(b) * (whole - part)) / whole,
			(GetBValue(a) * part + GetBValue(b) * (whole - part)) / whole);
	};
	const auto gdipColor = [](COLORREF c) { return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); };
	// Сглаженные линии (слайды, вибрато) — через GDI+.
	auto gfxOwner = std::make_unique<Gdiplus::Graphics>(mem.m_hDC);
	Gdiplus::Graphics &gfx = *gfxOwner;
	gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
	gfx.SetClip(Gdiplus::Rect(canvas.left, canvas.top, canvas.Width(), canvas.Height()));
	for(int pass = 0; pass < 2; pass++)
	{
	for(auto it = from; it != m_notes.end() && it->start <= lastRow; ++it)
	{
		const Note &n = *it;
		if(n.tailEnd < firstRow)
			continue;
		const int y = noteY(n.note);
		if(y + m_keyHeight < canvas.top || y > canvas.bottom)
			continue;
		const int item = NoteItem(n);
		COLORREF color = ItemColor(item);
		const bool dim = ItemMuted(item) || (m_focus >= 0 && item != m_focus);
		if(dim != (pass == 0))
			continue;
		// Заглушённые и не выбранные каналы (инструменты) — полупрозрачные.
		if(dim)
			color = mix(color, back, 1, 8);
		const auto blend = [&](int percent) { return mix(color, back, percent, 100); };
		// Тело ноты — пока клавиша нажата; не уже 4 пикселей, чтобы короткие
		// ноты не терялись при любом масштабе. Нота всегда ровная на своей
		// высоте: слайды и вибрато рисуются поверх линиями.
		const int bodyStart = rowX(n.start);
		const int bodyEnd = std::max<int>(rowX(n.end) - 1, bodyStart + 4);
		const int hgt = std::max(1, m_keyHeight - 2);
		// Громкость — яркость ноты.
		const auto volColor = [&](int vol) { return blend(25 + 75 * vol / 64); };
		const NotePoint *pts = n.numPoints ? &m_points[n.firstPoint] : nullptr;
		const int lastVol = pts ? pts[n.numPoints - 1].vol : 64;
		// Хвост после === или ~~~: звук ещё гаснет (тоньше и бледнее тела).
		if(n.tailEnd > n.end)
		{
			const int t0 = std::max<int>(bodyEnd, canvas.left), t1 = std::min<int>(rowX(n.tailEnd), canvas.right);
			if(t1 > t0)
			{
				const int th = std::max(1, hgt / 2), ty = y + 1 + (hgt - th) / 2;
				const int level = 25 + 75 * lastVol / 64;
				if(n.endKind == 3)
				{
					// ~~~ — плавное угасание в четыре ступени.
					const int steps = 4;
					for(int k = 0; k < steps; k++)
					{
						const int a = t0 + (t1 - t0) * k / steps, b = t0 + (t1 - t0) * (k + 1) / steps;
						mem.FillSolidRect(a, ty, std::max(1, b - a), th, blend((45 - k * 10) * level / 100));
					}
				} else
				{
					mem.FillSolidRect(t0, ty, t1 - t0, th, blend(35 * level / 100));
				}
			}
		}
		if(bodyEnd < canvas.left || bodyStart > canvas.right)
			continue;
		// Тело по кускам одной громкости. Уголки срезаны у начала и конца ноты.
		const auto piece = [&](int a, int b, COLORREF col, bool first, bool last)
		{
			const int x0 = std::max<int>(a, canvas.left), x1 = std::min<int>(b, canvas.right);
			if(x1 <= x0 && !(first && last))
				return;
			const int w = std::max(1, x1 - x0);
			if(w >= 4 && hgt >= 4)
			{
				const int cl = (first && x0 == a) ? 1 : 0, cr = (last && x1 == b) ? 1 : 0;
				mem.FillSolidRect(x0 + cl, y + 1, w - cl - cr, hgt, col);
				mem.FillSolidRect(x0, y + 2, w, hgt - 2, col);
			} else
			{
				mem.FillSolidRect(x0, y + 1, w, hgt, col);
			}
		};
		uint32 k0 = 0;
		if(pts)
		{
			// Точки до левого края не рисуем — только последнюю из них.
			while(k0 + 1 < n.numPoints && rowX(pts[k0 + 1].row) < canvas.left)
				k0++;
		}
		if(!pts)
		{
			piece(bodyStart, bodyEnd, color, true, true);
		} else
		{
			for(uint32 k = k0; k < n.numPoints;)
			{
				const int a = (k == 0) ? bodyStart : rowX(pts[k].row);
				if(a > canvas.right || a >= bodyEnd)
					break;
				uint32 j = k + 1;
				while(j < n.numPoints && pts[j].vol == pts[k].vol)
					j++;
				const int b = (j < n.numPoints) ? std::min<int>(rowX(pts[j].row), bodyEnd) : bodyEnd;
				piece(a, b, volColor(pts[k].vol), k == 0, b >= bodyEnd);
				k = j;
			}
		}
		// ^^^ — резкий обрыв: светлая черта на конце.
		if(n.endKind == 2 && bodyEnd <= canvas.right && bodyEnd >= canvas.left)
			mem.FillSolidRect(bodyEnd - 1, y + 1, 2, hgt, RGB(240, 240, 245));
		if(!pts)
			continue;
		// Вибрато — тонкая волна по середине ноты; арпеджио — короткие черты на
		// высотах аккорда. Сама нота при этом не двигается.
		const COLORREF lineColor = dim ? color : mix(color, RGB(255, 255, 255), 55, 100);
		const float center = y + 1 + hgt * 0.5f;
		std::vector<Gdiplus::PointF> wave;
		bool waveMoves = false;
		const auto flushWave = [&]()
		{
			if(wave.size() >= 2 && waveMoves)
			{
				Gdiplus::Pen pen(gdipColor(lineColor), 1.5f);
				gfx.DrawLines(&pen, wave.data(), static_cast<INT>(wave.size()));
			}
			wave.clear();
			waveMoves = false;
		};
		for(uint32 k = k0; k < n.numPoints; k++)
		{
			const NotePoint &pt = pts[k];
			const int x = (k == 0) ? bodyStart : rowX(pt.row);
			if(x > canvas.right || x > bodyEnd)
				break;
			const bool vibratoPoint = pt.ramp && (pt.vib != 0.0f || (k > 0 && pts[k - 1].vib != 0.0f));
			if(vibratoPoint)
			{
				if(wave.empty() && k > 0)
					wave.push_back({static_cast<float>(rowX(pts[k - 1].row)), center});
				float v = pt.vib * m_keyHeight;
				if(v != 0.0f && std::abs(v) < 1.5f)
					v = v > 0 ? 1.5f : -1.5f;
				wave.push_back({static_cast<float>(x), center - v});
				waveMoves = waveMoves || pt.vib != 0.0f;
				continue;
			}
			flushWave();
			if(!pt.ramp && pt.vib != 0.0f)
			{
				const int b = (k + 1 < n.numPoints) ? std::min<int>(rowX(pts[k + 1].row), bodyEnd) : bodyEnd;
				const int ay = static_cast<int>(center - pt.vib * m_keyHeight);
				mem.FillSolidRect(x, ay - 1, std::max(2, b - x), 2, lineColor);
			}
		}
		flushWave();
	}
	// Ноты-слайды, как в FL: нота там, куда приехал звук, на время скольжения,
	// с треугольником в сторону движения; ход звука — тонкая прямая к её концу.
	for(const auto &sl : m_slides)
	{
		if(sl.start > lastRow)
			break;
		if(sl.end < firstRow)
			continue;
		const int item = m_byInstrument ? sl.instr : sl.channel;
		const bool dim = ItemMuted(item) || (m_focus >= 0 && item != m_focus);
		if(dim != (pass == 0))
			continue;
		const COLORREF color = ItemColor(item);
		const int x0 = rowX(sl.start), x1 = std::max<int>(rowX(sl.end), x0 + 4);
		const int hgt = std::max(1, m_keyHeight - 2);
		const int y = noteY(sl.note);
		if(y + m_keyHeight >= canvas.top && y <= canvas.bottom)
		{
			const COLORREF fill = dim ? mix(color, back, 1, 10) : mix(color, back, 55, 100);
			mem.FillSolidRect(x0 + 1, y + 1, x1 - x0 - 2, hgt, fill);
			mem.FillSolidRect(x0, y + 2, x1 - x0, std::max(1, hgt - 2), fill);
			if(!dim && hgt >= 5 && x1 - x0 >= 10)
			{
				const int th = std::min(hgt - 2, 7), tx = x1 - th - 3, ty = y + 1 + (hgt - th) / 2;
				POINT tri[3];
				if(sl.dir > 0)
					tri[0] = {tx, ty + th}, tri[1] = {tx + th + 1, ty + th}, tri[2] = {tx + th / 2, ty};
				else
					tri[0] = {tx, ty}, tri[1] = {tx + th + 1, ty}, tri[2] = {tx + th / 2, ty + th};
				::SetDCBrushColor(mem.m_hDC, mix(color, back, 30, 100));
				mem.Polygon(tri, 3);
			}
		}
		const float ya = noteY(sl.base) + 1 + hgt * 0.5f - sl.from * m_keyHeight;
		const float yb = noteY(sl.base) + 1 + hgt * 0.5f - sl.to * m_keyHeight;
		Gdiplus::Pen pen(gdipColor(dim ? mix(color, back, 1, 6) : color), 2.0f);
		pen.SetStartCap(Gdiplus::LineCapRound);
		pen.SetEndCap(Gdiplus::LineCapRound);
		gfx.DrawLine(&pen, static_cast<float>(x0), ya, static_cast<float>(x1), yb);
	}
	}
	gfx.Flush(Gdiplus::FlushIntentionSync);
	gfxOwner.reset();
	mem.RestoreDC(clipState);
}


void CPianoRollWnd::OnPaint()
{
	// Кадр отрисован — можно просить следующий (см. OnFrame).
	struct FrameDone { std::atomic<bool> &pending; ~FrameDone() { pending = false; } } frameDone{m_framePending};
	CPaintDC dc(this);
	CRect client;
	GetClientRect(client);
	// Буферы кадра и слоя живут между кадрами и пересоздаются при смене размера.
	if(!m_frameDC.m_hDC || m_bufferSize != client.Size())
	{
		m_frameDC.DeleteDC();
		m_layerDC.DeleteDC();
		m_frameBitmap.DeleteObject();
		m_layer.DeleteObject();
		m_frameDC.CreateCompatibleDC(&dc);
		m_layerDC.CreateCompatibleDC(&dc);
		m_frameBitmap.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
		m_layer.CreateCompatibleBitmap(&dc, client.Width(), client.Height());
		m_frameDC.SelectObject(&m_frameBitmap);
		m_layerDC.SelectObject(&m_layer);
		m_bufferSize = client.Size();
		m_layerValid = false;
	}
	CDC &mem = m_frameDC;
	auto *oldFont = mem.SelectObject(CMainFrame::GetGUIFont());
	mem.SetBkMode(TRANSPARENT);

	const COLORREF back = RGB(22, 24, 28), text = RGB(160, 160, 170), cursorColor = RGB(255, 255, 255);
	// Всё, что не меняется от кадра к кадру при игре (клавиши, сетка, ноты),
	// рисуется в отдельный слой и перерисовывается только при изменении вида
	// или песни. Каждый кадр — только курсор, пианино и панели поверх.
	LayerKey key{client.Size(), m_scrollX, m_scrollY, m_rowWidth, m_keyHeight, m_low, m_high, m_byInstrument, m_focus, m_layerVersion, {}};
	for(int i = 0; i < ItemCount(); i++)
		key.muted.push_back(ItemMuted(ItemId(i)));
	if(!m_layerValid || !(key == m_layerKey))
	{
		auto *oldLayerFont = m_layerDC.SelectObject(CMainFrame::GetGUIFont());
		m_layerDC.SetBkMode(TRANSPARENT);
		DrawLayer(m_layerDC, client);
		m_layerDC.SelectObject(oldLayerFont);
		m_layerKey = std::move(key);
		m_layerValid = true;
	}
	// Копируем только то, что Windows просит перерисовать.
	const CRect paintRect = dc.m_ps.rcPaint;
	mem.BitBlt(paintRect.left, paintRect.top, paintRect.Width(), paintRect.Height(), &m_layerDC, paintRect.left, paintRect.top, SRCCOPY);
	const CRect canvas = Canvas();
	const auto noteY = [&](int note) { return canvas.top + (m_high - note) * m_keyHeight - m_scrollY; };
	const auto rowX = [&](double row) { return canvas.left + static_cast<int>(row * m_rowWidth) - m_scrollX; };
	// Курсор проигрывания (или место, куда его поставили мышью).
	const double shownCursor = m_seeking ? static_cast<double>(m_seekRow) : (m_cursor >= 0 ? m_cursor : static_cast<double>(m_seekRow));
	if(shownCursor >= 0)
	{
		const int x = rowX(static_cast<double>(shownCursor));
		if(x >= canvas.left && x <= canvas.right)
		{
			// Пока курсор тащат мышью — тусклое свечение вокруг; иначе простая линия.
			if(m_seeking)
			{
				mem.FillSolidRect(x - 3, canvas.top, 8, canvas.Height(), RGB(66, 58, 34));
				mem.FillSolidRect(x - 1, canvas.top, 4, canvas.Height(), RGB(150, 130, 70));
			}
			mem.FillSolidRect(x, canvas.top, 2, canvas.Height(), cursorColor);
			// Треугольник на линейке остриём вниз, к нотам.
			const int baseY = canvas.top - RulerHeight() + 4;
			for(int i = 0; i < 7; i++)
				mem.FillSolidRect(x + 1 - (6 - i), baseY + i, 2 * (6 - i) + 1, 1, cursorColor);
		}
	}
	// Пианино слева: белые и чёрные клавиши, на до — октава. Звучащие сейчас
	// ноты подсвечивают свои клавиши цветом канала (инструмента).
	{
		std::vector<COLORREF> lit(NOTE_MAX + 1, CLR_INVALID);
		if(m_cursor >= 0)
		{
			const auto from = std::lower_bound(m_notes.begin(), m_notes.end(), m_cursor - m_maxNoteLength,
				[](const Note &n, double row) { return n.start < row; });
			for(auto it = from; it != m_notes.end() && it->start <= m_cursor; ++it)
			{
				if(it->end > m_cursor && it->note <= NOTE_MAX && !ItemMuted(NoteItem(*it)))
					lit[it->note] = ItemColor(NoteItem(*it));
			}
		}
		const int kx = client.left, kw = KeyboardWidth();
		mem.FillSolidRect(kx, canvas.top, kw, canvas.Height(), RGB(28, 30, 34));
		for(int n = m_low; n <= m_high; n++)
		{
			const int y = noteY(n);
			if(y + m_keyHeight < canvas.top || y > canvas.bottom)
				continue;
			const int pc = (n - NOTE_MIN) % 12;
			const bool isBlack = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
			if(isBlack)
			{
				mem.FillSolidRect(kx, y, kw, m_keyHeight, RGB(205, 205, 210));
				mem.FillSolidRect(kx, y, kw * 3 / 5, m_keyHeight, lit[n] != CLR_INVALID ? lit[n] : RGB(30, 30, 34));
			} else
			{
				mem.FillSolidRect(kx, y, kw, m_keyHeight, lit[n] != CLR_INVALID ? lit[n] : RGB(222, 222, 228));
			}
			// Граница между белыми клавишами (между B и C, E и F).
			if(pc == 0 || pc == 5)
				mem.FillSolidRect(kx, y + m_keyHeight - 1, kw, 1, RGB(120, 120, 128));
			if(pc == 0 && m_keyHeight >= 7)
			{
				CString label;
				label.Format(_T("C%d"), (n - NOTE_MIN) / 12);
				mem.SetTextColor(RGB(60, 60, 70));
				CRect r(kx + kw * 3 / 5, y, kx + kw - 2, y + m_keyHeight);
				mem.DrawText(label, -1, r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
			}
		}
		mem.FillSolidRect(kx + kw - 1, canvas.top, 1, canvas.Height(), RGB(50, 52, 60));
	}
	mem.FillSolidRect(client.left, client.top, KeyboardWidth(), HeaderHeight(), back);
	// Панели рисуем, только если их нужно перерисовать: при игре обычно
	// обновляются лишь полосы курсора.
	const auto needs = [&](const CRect &r) { CRect common; return common.IntersectRect(r, paintRect) != FALSE; };
	// Панель каналов: цвет, имя, S, M.
	if(const CRect panel = Panel(); needs(panel))
	{
		mem.FillSolidRect(panel, RGB(28, 30, 34));
		mem.FillSolidRect(panel.left, panel.top, 1, panel.Height(), RGB(50, 52, 60));
		mem.SetTextColor(text);
		mem.TextOut(panel.left + 8, panel.top + 2, Lang::Tr(m_byInstrument ? _T("Instruments") : _T("Channels")));
		const CSoundFile &sndFile = m_doc.GetSoundFile();
		for(int i = m_channelScroll; i < ItemCount(); i++)
		{
			const int y = panel.top + RulerHeight() + (i - m_channelScroll) * ChannelRowHeight;
			if(y > panel.bottom)
				break;
			const int id = ItemId(i);
			const bool muted = ItemMuted(id);
			if(m_focus == id)
				mem.FillSolidRect(panel.left + 1, y, panel.Width() - 1, ChannelRowHeight, RGB(44, 48, 60));
			mem.FillSolidRect(panel.left + 6, y + 4, 10, ChannelRowHeight - 8, muted ? RGB(70, 72, 80) : ItemColor(id));
			const CString name = ItemLabel(i);
			mem.SetTextColor(muted ? RGB(100, 100, 110) : RGB(210, 210, 220));
			CRect nameRect(panel.left + 22, y, panel.right - 48, y + ChannelRowHeight);
			mem.DrawText(name, nameRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
			const bool solo = static_cast<size_t>(id) < m_solo.size() && m_solo[id];
			const auto button = [&](int x, const TCHAR *label, bool on, COLORREF onColor)
			{
				CRect r(panel.left + x, y + 2, panel.left + x + 18, y + ChannelRowHeight - 2);
				mem.FillSolidRect(r, on ? onColor : RGB(44, 46, 52));
				mem.SetTextColor(on ? RGB(20, 20, 20) : RGB(170, 170, 180));
				mem.DrawText(label, -1, r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			};
			button(PanelWidth - 44, _T("S"), solo, RGB(240, 200, 80));
			button(PanelWidth - 22, _T("M"), muted, RGB(230, 90, 90));
		}
	}
	// Панель кнопок над линейкой.
	if(needs(CRect(client.left, client.top, client.right, client.top + ToolbarHeight())))
	{
		mem.FillSolidRect(client.left, client.top, client.Width(), ToolbarHeight(), RGB(26, 28, 32));
		mem.FillSolidRect(client.left, client.top + ToolbarHeight() - 1, client.Width(), 1, RGB(50, 52, 60));
		const CSoundFile &sndFile = m_doc.GetSoundFile();
		const bool playing = CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc && !sndFile.m_PlayState.m_flags[SONG_PAUSED];
		const auto button = [&](int index, const TCHAR *label, bool on)
		{
			const CRect r = ToolbarButton(index);
			mem.FillSolidRect(r, on ? RGB(70, 110, 170) : RGB(44, 46, 54));
			mem.Draw3dRect(r, RGB(64, 66, 76), RGB(30, 32, 36));
			mem.SetTextColor(on ? RGB(255, 255, 255) : RGB(210, 210, 220));
			CRect tr = r;
			mem.DrawText(Lang::Tr(label), tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		};
		button(0, playing ? _T("\x275A\x275A Pause") : _T("\x25B6 Play"), playing);
		button(1, _T("\x25A0 Stop"), false);
		button(2, _T("Follow"), m_follow);
		button(3, _T("Return to start"), m_returnToStart);
		button(4, m_byInstrument ? _T("By instrument") : _T("By channel"), m_byInstrument);
		mem.SetTextColor(RGB(120, 122, 132));
		CRect hint(ToolbarButton(4).right + 12, client.top, client.right - 8, client.top + ToolbarHeight());
		mem.DrawText(Lang::Tr(_T("Space: play/pause from the cursor    F: follow")) + _T("    ") + Wheel::Describe(Wheel::Place::Keys), hint, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	}
	mem.SelectObject(oldFont);
	dc.BitBlt(paintRect.left, paintRect.top, paintRect.Width(), paintRect.Height(), &mem, paintRect.left, paintRect.top, SRCCOPY);
}


// Пока высоту клавиш не меняли руками, песня заполняет окно по высоте.
void CPianoRollWnd::FitKeyHeight()
{
	if(m_keyHeightSet || !m_hWnd)
		return;
	const CRect canvas = Canvas();
	const int keys = std::max(1, m_high - m_low + 1);
	m_keyHeight = std::clamp(canvas.Height() / keys, 4, 20);
}


void CPianoRollWnd::OnSize(UINT type, int cx, int cy)
{
	CWnd::OnSize(type, cx, cy);
	FitKeyHeight();
	UpdateScrollBars();
	Invalidate(FALSE);
}


void CPianoRollWnd::FrameLoop(HWND hwnd)
{
	FrameClock clock{83333};
	int waited = 0;
	while(m_frameRun)
	{
		clock.Wait(hwnd);
		// Кадр ещё не отрисован — ждём его, а не копим сообщения. Если отрисовка
		// не пришла (окно свёрнуто), через ~0,25 с просим кадр снова.
		if(m_framePending && ++waited < 30)
			continue;
		waited = 0;
		m_framePending = true;
		if(m_frameRun)
			::PostMessage(hwnd, WM_PIANOROLL_FRAME, 0, 0);
	}
}


LRESULT CPianoRollWnd::OnFrame(WPARAM, LPARAM)
{
	// Пока кадр не отрисован, новый не просим: при медленной отрисовке очередь
	// не забивается кадрами и между ними остаётся время на остальные сообщения
	// (ввод, закрытие программы). Если перерисовывать нечего — следующий сразу.
	Frame();
	if(!m_hWnd || !::GetUpdateRect(m_hWnd, nullptr, FALSE))
		m_framePending = false;
	return 0;
}


void CPianoRollWnd::OnDestroy()
{
	m_frameRun = false;
	if(m_frameThread.joinable())
		m_frameThread.join();
	CWnd::OnDestroy();
}


void CPianoRollWnd::OnTimer(UINT_PTR id)
{
	if(id == RefreshTimer)
		Frame();
}


void CPianoRollWnd::Frame()
{
	if(!IsWindowVisible())
		return;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	// Песня изменилась (правка узоров) — пересобираем ноты примерно раз в секунду.
	if(--m_rebuildCountdown <= 0)
	{
		m_rebuildCountdown = 120;
		Rebuild();
	}
	double cursor = -1;
	ORDERINDEX playOrder;
	PATTERNINDEX playPattern;
	ROWINDEX playRow;
	double playTick;
	uint32 playTicks;
	if(CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc
		&& CMainFrame::GetMainFrame()->GetPlayPosition(playOrder, playPattern, playRow, playTick, playTicks))
	{
		// Слышимое положение с долей тика: курсор идёт с частотой монитора и
		// не опережает звук на длину буфера.
		if(playOrder < m_orderStart.size() && m_orderStart[playOrder] != uint32_max)
			cursor = static_cast<double>(m_orderStart[playOrder]) + playRow + std::clamp(playTick / playTicks, 0.0, 0.999);
	} else if(CMainFrame::GetMainFrame()->GetModPlaying() == &m_doc)
	{
		const auto &state = sndFile.m_PlayState;
		const ORDERINDEX ord = sndFile.GetCurrentOrder();
		if(ord < m_orderStart.size() && m_orderStart[ord] != uint32_max)
		{
			// Доля строки по тикам: курсор идёт плавно, а не прыгает по строкам.
			const uint32 ticks = std::max<uint32>(state.TicksOnRow(), 1);
			const double fraction = std::clamp(static_cast<double>(state.m_nTickCount) / ticks, 0.0, 0.999);
			cursor = static_cast<double>(m_orderStart[ord]) + state.m_nRow + fraction;
		}
	}
	if(cursor != m_cursor)
	{
		const double oldCursor = m_cursor;
		const int oldScrollX = m_scrollX;
		m_cursor = cursor;
		const CRect canvas = Canvas();
		if(m_follow && m_cursor >= 0)
		{
			// При игре окно едет непрерывно, курсор стоит на трети ширины.
			const int target = std::max(0, static_cast<int>(m_cursor * m_rowWidth) - canvas.Width() / 3);
			if(target != m_scrollX)
			{
				m_scrollX = target;
				UpdateScrollBars();
			}
		}
		if(oldCursor >= 0 && m_cursor >= 0 && m_scrollX == oldScrollX && !m_seeking)
		{
			// Окно стоит на месте — перерисовываем только полосы старого и нового
			// курсора и пианино слева (подсветка звучащих клавиш).
			const auto strip = [&](double row)
			{
				const int x = canvas.left + static_cast<int>(row * m_rowWidth) - m_scrollX;
				return CRect(x - 8, canvas.top - RulerHeight(), x + 10, canvas.bottom);
			};
			CRect keys;
			GetClientRect(keys);
			keys.top = canvas.top;
			keys.right = keys.left + KeyboardWidth();
			InvalidateRect(strip(oldCursor), FALSE);
			InvalidateRect(strip(m_cursor), FALSE);
			InvalidateRect(keys, FALSE);
		} else
		{
			Invalidate(FALSE);
		}
	}
}


void CPianoRollWnd::OnHScroll(UINT code, UINT, CScrollBar *)
{
	SCROLLINFO si{sizeof(si), SIF_ALL};
	GetScrollInfo(SB_HORZ, &si);
	const int page = static_cast<int>(si.nPage);
	switch(code)
	{
	case SB_LINELEFT: m_scrollX -= 20; break;
	case SB_LINERIGHT: m_scrollX += 20; break;
	case SB_PAGELEFT: m_scrollX -= page; break;
	case SB_PAGERIGHT: m_scrollX += page; break;
	case SB_THUMBTRACK: case SB_THUMBPOSITION: m_scrollX = si.nTrackPos; break;
	default: return;
	}
	m_follow = false;  // пользователь листает сам — не мешаем до новой игры
	UpdateScrollBars();
	Invalidate(FALSE);
}


void CPianoRollWnd::OnVScroll(UINT code, UINT, CScrollBar *)
{
	SCROLLINFO si{sizeof(si), SIF_ALL};
	GetScrollInfo(SB_VERT, &si);
	const int page = static_cast<int>(si.nPage);
	switch(code)
	{
	case SB_LINEUP: m_scrollY -= m_keyHeight; break;
	case SB_LINEDOWN: m_scrollY += m_keyHeight; break;
	case SB_PAGEUP: m_scrollY -= page; break;
	case SB_PAGEDOWN: m_scrollY += page; break;
	case SB_THUMBTRACK: case SB_THUMBPOSITION: m_scrollY = si.nTrackPos; break;
	default: return;
	}
	UpdateScrollBars();
	Invalidate(FALSE);
}


BOOL CPianoRollWnd::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	ScreenToClient(&point);
	const int steps = delta / WHEEL_DELTA;
	if(Panel().PtInRect(point))
	{
		// Над панелью каналов колесо листает список.
		m_channelScroll = std::clamp(m_channelScroll - steps * 3, 0, std::max(0, ItemCount() - 1));
		Invalidate(FALSE);
		return TRUE;
	}
	const CRect canvas = Canvas();
	const auto action = Wheel::Get(Wheel::Place::Keys, flags);
#ifdef OPENFMT_QT
	// Линейка едет вместе с нотами, клавиши — тоже
	const bool sideways = action == Wheel::Action::Zoom || action == Wheel::Action::Horizontal;
	const CRect moving(sideways ? canvas.left : 0, sideways ? ToolbarHeight() : canvas.top, canvas.right, canvas.bottom);
	const double wasWidth = m_rowWidth, wasHeight = m_keyHeight, wasX = m_scrollX - canvas.left, wasY = m_scrollY - canvas.top;
	QS_GlideFrom(m_hWnd, &moving);
#endif
	if(action == Wheel::Action::Zoom)
	{
		// Масштаб по времени вокруг курсора мыши.
		const double rowAtMouse = (point.x - canvas.left + m_scrollX) / m_rowWidth;
		m_rowWidth = std::clamp(m_rowWidth * (delta > 0 ? 1.25 : 0.8), 0.05, 40.0);
		m_scrollX = std::max<int>(0, static_cast<int>(rowAtMouse * m_rowWidth) - static_cast<int>(point.x - canvas.left));
	} else if(action == Wheel::Action::Horizontal)
	{
		m_scrollX -= steps * std::max(40, canvas.Width() / 8);
		m_follow = false;
	} else if(action == Wheel::Action::Height)
	{
		// Высота клавиш вокруг курсора мыши.
		const double noteAtMouse = (point.y - canvas.top + m_scrollY) / static_cast<double>(m_keyHeight);
		m_keyHeight = std::clamp(m_keyHeight + (delta > 0 ? 1 : -1), 3, 24);
		m_keyHeightSet = true;
		m_scrollY = std::max<int>(0, static_cast<int>(noteAtMouse * m_keyHeight) - static_cast<int>(point.y - canvas.top));
	} else if(action == Wheel::Action::Vertical)
	{
		m_scrollY -= steps * m_keyHeight * 3;
	}
	UpdateScrollBars();
	Invalidate(FALSE);
#ifdef OPENFMT_QT
	const double scaleX = wasWidth / m_rowWidth, scaleY = wasHeight / m_keyHeight;
	QS_GlideTo(m_hWnd, scaleX, scaleY, (m_scrollX - canvas.left) * scaleX - wasX, (m_scrollY - canvas.top) * scaleY - wasY);
#endif
	return TRUE;
}


bool CPianoRollWnd::RowToPos(double row, OrderPos &pos) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	bool found = false;
	for(ORDERINDEX o = 0; o < m_orderStart.size(); o++)
	{
		if(m_orderStart[o] == uint32_max || m_orderStart[o] > row)
			continue;
		const PATTERNINDEX pat = sndFile.Order()[o];
		if(!sndFile.Patterns.IsValidPat(pat))
			continue;
		const ROWINDEX r = static_cast<ROWINDEX>(row - m_orderStart[o]);
		if(r < sndFile.Patterns[pat].GetNumRows())
		{
			pos = {o, r};
			found = true;
		}
	}
	return found;
}


// Полоса с номерами позиций сверху работает как линейка времени: щелчок или
// перетаскивание ставит курсор; если песня играет, она перескакивает туда.
void CPianoRollWnd::SeekTo(CPoint point, bool play)
{
	const CRect canvas = Canvas();
	const double row = std::max(0.0, (point.x - canvas.left + m_scrollX) / m_rowWidth);
	OrderPos pos;
	if(!RowToPos(row, pos))
		return;
	m_seekRow = static_cast<int64>(m_orderStart[pos.order]) + pos.row;
	Invalidate(FALSE);
	if(!play)
		return;
	// Позиция песни ставится сюда и при игре (перескок), и без неё: тогда Play
	// начнёт отсюда.
	{
		CriticalSection cs;
		m_doc.SetElapsedTime(pos.order, pos.row, true);
	}
	// Переставили курсор — это новое место начала для Return to start.
	m_playStartRow = m_seekRow;
}


void CPianoRollWnd::OnLButtonUp(UINT, CPoint point)
{
	if(m_seeking)
	{
		m_seeking = false;
		ReleaseCapture();
		SeekTo(point, true);
	}
}


void CPianoRollWnd::OnMButtonDown(UINT, CPoint point)
{
	m_panning = true;
	m_panFrom = point;
	m_panScrollX = m_scrollX;
	m_panScrollY = m_scrollY;
	m_follow = false;
	SetCapture();
}


void CPianoRollWnd::OnMButtonUp(UINT, CPoint)
{
	if(m_panning)
	{
		m_panning = false;
		ReleaseCapture();
	}
}


void CPianoRollWnd::OnMouseMove(UINT, CPoint point)
{
	if(m_seeking)
	{
		SeekTo(point, false);
		return;
	}
	if(!m_panning)
		return;
	m_scrollX = m_panScrollX - (point.x - m_panFrom.x);
	m_scrollY = m_panScrollY - (point.y - m_panFrom.y);
	UpdateScrollBars();
	Invalidate(FALSE);
}


void CPianoRollWnd::OnRButtonUp(UINT, CPoint point)
{
	int part = 0;
	const int c = ChannelAt(point, part);
	if(c < 0)
		return;
	m_focus = c;
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, 1, _T("&Solo"));
	menu.AppendMenu(MF_STRING | (ItemMuted(c) ? MF_CHECKED : 0), 2, _T("&Mute"));
	menu.AppendMenu(MF_STRING, 3, _T("&Unmute All"));
	ClientToScreen(&point);
	menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_RIGHTBUTTON, point.x, point.y, this);
	Invalidate(FALSE);
}


void CPianoRollWnd::OnCommandRange(UINT id)
{
	if(m_focus < 0)
		return;
	switch(id)
	{
	case 1: Solo(static_cast<CHANNELINDEX>(m_focus)); break;
	case 2: Mute(static_cast<CHANNELINDEX>(m_focus)); break;
	case 3: UnmuteAll(); break;
	}
}


void CPianoRollWnd::OnLButtonDown(UINT, CPoint point)
{
	SetFocus();
	for(int b = 0; b < 5; b++)
	{
		if(ToolbarButton(b).PtInRect(point))
		{
			if(b == 0)
				TogglePlay();
			else if(b == 1)
				Stop();
			else if(b == 2)
				m_follow = !m_follow;
			else if(b == 3)
				m_returnToStart = !m_returnToStart;
			else
				SetMode(!m_byInstrument);
			Invalidate(FALSE);
			return;
		}
	}
	if(point.y < ToolbarHeight())
		return;
	int part = 0;
	if(const int c = ChannelAt(point, part); c >= 0)
	{
		if(part == 1)
			Solo(static_cast<CHANNELINDEX>(c));
		else if(part == 2)
			Mute(static_cast<CHANNELINDEX>(c));
		else
			m_focus = (m_focus == c) ? -1 : c;  // подсветить канал или снять подсветку
		Invalidate(FALSE);
		return;
	}
	const CRect canvas = Canvas();
	if(point.y < canvas.top && point.y >= ToolbarHeight() && point.x >= canvas.left && point.x < canvas.right)
	{
		// Линейка сверху: тянуть курсор.
		m_seeking = true;
		SetCapture();
		SeekTo(point, false);
		return;
	}
	if(!canvas.PtInRect(point))
		return;
	const double row = (point.x - canvas.left + m_scrollX) / m_rowWidth;
	const int note = m_high - (point.y - canvas.top + m_scrollY) / m_keyHeight;
	// Нота под мышью.
	const Note *hit = nullptr;
	for(const auto &n : m_notes)
	{
		if(n.note == note && row >= n.start && row < n.end)
		{
			hit = &n;
			break;
		}
	}
	// Щелчок только подсвечивает канал ноты; открыть узор — двойной щелчок.
	m_focus = hit ? NoteItem(*hit) : -1;
	Invalidate(FALSE);
}


void CPianoRollWnd::OnLButtonDblClk(UINT, CPoint point)
{
	const CRect canvas = Canvas();
	if(!canvas.PtInRect(point))
		return;
	const double row = (point.x - canvas.left + m_scrollX) / m_rowWidth;
	OrderPos pos;
	if(!RowToPos(row, pos))
		return;
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	m_doc.ViewPattern(sndFile.Order()[pos.order], pos.order);
}


void CPianoRollWnd::OnKeyDown(UINT ch, UINT rep, UINT flags)
{
	if(ch == VK_ESCAPE && !m_child)
	{
		DestroyWindow();
		return;
	}
	if(ch == 'F')
	{
		m_follow = !m_follow;
		Invalidate(FALSE);
		return;
	}
	CWnd::OnKeyDown(ch, rep, flags);
}

OPENMPT_NAMESPACE_END
