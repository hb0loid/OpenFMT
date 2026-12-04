/*
 * FTInstrDlg.cpp
 * --------------
 * Purpose: Editor for FamiTracker instruments (2A03, VRC6, VRC7, FDS, N163, 5B)
 * Notes  : (currently none)
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "FTInstrDlg.h"
#include "HighDPISupport.h"
#include "FileDialog.h"
#include "Mainfrm.h"
#include "Moddoc.h"
#include "Reporting.h"
#include "resource.h"
#include "UpdateHints.h"
#include "../soundlib/Sndfile.h"
#include <cmath>
#include <fstream>
#include <sstream>

OPENMPT_NAMESPACE_BEGIN

using namespace FamiTracker;

namespace
{
enum : UINT
{
	IDC_FT_TYPE = 28700, IDC_FT_TITLE, IDC_FT_HINT, IDC_FT_LOADFTI, IDC_FT_SAVEFTI,
	IDC_FT_SEQCHECK = 28710,
	IDC_FT_SEQGRAPH = 28720,
	IDC_FT_SEQSET = 28730,
	IDC_FT_N163SIZE = 28740, IDC_FT_N163POS, IDC_FT_N163COUNT, IDC_FT_N163WAVE, IDC_FT_N163GRAPH,
	IDC_FT_N163L_SIZE, IDC_FT_N163L_POS, IDC_FT_N163L_COUNT, IDC_FT_N163L_WAVE,
	IDC_FT_FDSWAVE = 28750, IDC_FT_FDSMOD, IDC_FT_FDSSPEED, IDC_FT_FDSDEPTH, IDC_FT_FDSDELAY,
	IDC_FT_FDSL_WAVE, IDC_FT_FDSL_MOD, IDC_FT_FDSL_SPEED, IDC_FT_FDSL_DEPTH, IDC_FT_FDSL_DELAY,
	IDC_FT_DPCMKEYS = 28770, IDC_FT_DPCMSAMPLE, IDC_FT_DPCMPITCH, IDC_FT_DPCMLOOP, IDC_FT_DPCMDELTA,
	IDC_FT_DPCML_SAMPLE, IDC_FT_DPCML_PITCH, IDC_FT_DPCML_DELTA, IDC_FT_LOADDMC,
	IDC_FT_VRC7PATCH = 28790, IDC_FT_VRC7L_PATCH, IDC_FT_VRC7L_MOD, IDC_FT_VRC7L_CAR, IDC_FT_VRC7HINT,
	// Поля операторов VRC7: модулятор с 28800, несущая с 28820; подписи полей — +40.
	IDC_FT_VRC7FIELD = 28800, IDC_FT_VRC7LABEL = 28840, IDC_FT_VRC7LAST = 28879,
};

bool ReadWholeFile(const mpt::PathString &path, std::string &data)
{
	std::ifstream f(path.AsNative().c_str(), std::ios::binary);
	if(!f)
		return false;
	std::ostringstream s;
	s << f.rdbuf();
	data = std::move(s).str();
	return true;
}

std::string SampleName(const mpt::PathString &path)
{
	std::string name = mpt::ToCharset(mpt::Charset::Windows1252, path.GetFilename().ToUnicode());
	if(name.size() > 255)
		name.resize(255);
	return name;
}

// В FT у макроса не больше 252 шагов (MAX_SEQUENCE_ITEMS).
constexpr size_t MaxSequenceItems = 252;
constexpr int FDSWaveSize = 64, FDSModSize = 32;

constexpr const TCHAR *NoteNames[12] = {_T("C-"), _T("C#"), _T("D-"), _T("D#"), _T("E-"), _T("F-"), _T("F#"), _T("G-"), _T("G#"), _T("A-"), _T("A#"), _T("B-")};

struct Range { int32 low, high; };

// Пределы значений макроса — как у редактора последовательностей Dn.
Range SequenceRange(InstType type, int seq, int setting)
{
	switch(seq)
	{
	case SEQ_VOLUME:
		if(type == INST_VRC6 && setting == SettingVolume64Steps) return {0, 63};
		return {0, type == INST_FDS ? 32 : 15};
	case SEQ_ARPEGGIO:
		if(setting == SETTING_ARP_FIXED) return {0, NoteCount - 1};
		if(setting == SETTING_ARP_SCHEME) return {0, 255};
		return {-NoteCount, NoteCount};
	case SEQ_PITCH:
	case SEQ_HIPITCH: return {-128, 127};
	case SEQ_DUTYCYCLE:
		switch(type)
		{
		case INST_VRC6: return {0, 7};
		case INST_N163: return {0, N163MaxWaveCount - 1};
		case INST_S5B: return {0, 31};
		default: return {0, 3};
		}
	}
	return {0, 15};
}

bool HasSetting(InstType type, int seq) { return seq == SEQ_ARPEGGIO || seq == SEQ_PITCH || (seq == SEQ_VOLUME && type == INST_VRC6); }

// Макрос скважности 5B: биты 0-4 — частота шума, выше — режимы (тон, шум, огибающая).
bool FlagDuty(InstType type, int seq) { return type == INST_S5B && seq == SEQ_DUTYCYCLE; }

// Поле патча VRC7: где оно лежит в 8 регистрах у модулятора и у несущей.
struct VRC7Field
{
	const TCHAR *name;
	uint8 reg[2], shift[2], bits;
	bool check, modOnly;
};
constexpr VRC7Field VRC7Fields[] =
{
	{_T("Tremolo (AM)"), {0, 1}, {7, 7}, 1, true, false},
	{_T("Vibrato"), {0, 1}, {6, 6}, 1, true, false},
	{_T("Sustained"), {0, 1}, {5, 5}, 1, true, false},
	{_T("Key scale rate"), {0, 1}, {4, 4}, 1, true, false},
	{_T("Half sine"), {3, 3}, {3, 4}, 1, true, false},
	{_T("Multiplier"), {0, 1}, {0, 0}, 4, false, false},
	{_T("Key scale level"), {2, 3}, {6, 6}, 2, false, false},
	{_T("Attack"), {4, 5}, {4, 4}, 4, false, false},
	{_T("Decay"), {4, 5}, {0, 0}, 4, false, false},
	{_T("Sustain level"), {6, 7}, {4, 4}, 4, false, false},
	{_T("Release"), {6, 7}, {0, 0}, 4, false, false},
	{_T("Level"), {2, 2}, {0, 0}, 6, false, true},
	{_T("Feedback"), {3, 3}, {0, 0}, 3, false, true},
};
constexpr int VRC7FieldCount = static_cast<int>(std::size(VRC7Fields));
UINT VRC7FieldID(int op, int field) { return IDC_FT_VRC7FIELD + op * 20 + field; }
UINT VRC7LabelID(int op, int field) { return IDC_FT_VRC7LABEL + op * 20 + field; }

// Встроенные патчи VRC7 (набор Nuke.YKT, как у Dn по умолчанию).
constexpr uint8 VRC7BuiltinPatches[19 * 8] =
{
#include "../include/emu2413/vrc7tone_nuke.h"
};
constexpr const TCHAR *VRC7PatchNames[16] =
{
	_T("(custom patch)"), _T("Bell"), _T("Guitar"), _T("Piano"), _T("Flute"), _T("Clarinet"), _T("Rattling Bell"), _T("Trumpet"),
	_T("Reed Organ"), _T("Soft Bell"), _T("Xylophone"), _T("Vibraphone"), _T("Brass"), _T("Bass Guitar"), _T("Synthesizer"), _T("Chorus"),
};

bool SameSequence(const Sequence *a, const Sequence *b)
{
	if(!a || !b)
		return a == b;
	return a->items == b->items && a->loop == b->loop && a->release == b->release && a->setting == b->setting;
}

bool SameInstrument(const Instrument *a, const Instrument *b)
{
	if(!a || !b)
		return a == b;
	for(int k = 0; k < SEQ_COUNT; k++)
	{
		if(!SameSequence(a->seq[k].get(), b->seq[k].get()))
			return false;
	}
	const auto sameKey = [](const DPCMKey &x, const DPCMKey &y) { return x.sample == y.sample && x.pitch == y.pitch && x.delta == y.delta; };
	for(size_t o = 0; o < a->keys.size(); o++)
	{
		if(!std::equal(a->keys[o].begin(), a->keys[o].end(), b->keys[o].begin(), sameKey))
			return false;
	}
	return a->type == b->type && a->vrc7Patch == b->vrc7Patch && a->vrc7Regs == b->vrc7Regs && a->waveSize == b->waveSize && a->wavePos == b->wavePos && a->waves == b->waves
		&& a->fdsWave == b->fdsWave && a->fdsMod == b->fdsMod
		&& a->modSpeed == b->modSpeed && a->modDepth == b->modDepth && a->modDelay == b->modDelay;
}

void Resize(PSGSequence &seq, size_t size, int32 fill)
{
	seq.values.resize(size, seq.values.empty() ? fill : seq.values.back());
	seq.loop = seq.release = 255;
}

} // namespace


namespace
{
class NewFamiTrackerDlg : public DialogBase
{
public:
	NewFamiTrackerSong &m_song;
	NewFamiTrackerDlg(CWnd *parent, NewFamiTrackerSong &song) : DialogBase(IDD_NEW_FAMITRACKER, parent), m_song(song) {}

protected:
	BOOL OnInitDialog() override
	{
		DialogBase::OnInitDialog();
		CComboBox *n163 = static_cast<CComboBox *>(GetDlgItem(IDC_NEWFT_N163));
		for(int i = 0; i <= 8; i++)
		{
			CString s;
			s.Format(_T("%d"), i);
			n163->AddString(s);
		}
		n163->SetCurSel(m_song.n163);
		CComboBox *rate = static_cast<CComboBox *>(GetDlgItem(IDC_NEWFT_RATE));
		rate->AddString(_T("NTSC (60 Hz)"));
		rate->AddString(_T("PAL (50 Hz)"));
		rate->SetCurSel(m_song.pal ? 1 : 0);
		CheckDlgButton(IDC_NEWFT_FDS, m_song.fds ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(IDC_NEWFT_VRC6, m_song.vrc6 ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(IDC_NEWFT_VRC7, m_song.vrc7 ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(IDC_NEWFT_MMC5, m_song.mmc5 ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(IDC_NEWFT_S5B, m_song.s5b ? BST_CHECKED : BST_UNCHECKED);
		return TRUE;
	}
	void OnOK() override
	{
		m_song.n163 = std::clamp(static_cast<CComboBox *>(GetDlgItem(IDC_NEWFT_N163))->GetCurSel(), 0, 8);
		m_song.pal = static_cast<CComboBox *>(GetDlgItem(IDC_NEWFT_RATE))->GetCurSel() == 1;
		m_song.fds = IsDlgButtonChecked(IDC_NEWFT_FDS) != BST_UNCHECKED;
		m_song.vrc6 = IsDlgButtonChecked(IDC_NEWFT_VRC6) != BST_UNCHECKED;
		m_song.vrc7 = IsDlgButtonChecked(IDC_NEWFT_VRC7) != BST_UNCHECKED;
		m_song.mmc5 = IsDlgButtonChecked(IDC_NEWFT_MMC5) != BST_UNCHECKED;
		m_song.s5b = IsDlgButtonChecked(IDC_NEWFT_S5B) != BST_UNCHECKED;
		DialogBase::OnOK();
	}
};
}  // namespace


bool AskNewFamiTrackerSong(CWnd *parent, NewFamiTrackerSong &song)
{
	NewFamiTrackerDlg dlg(parent, song);
	return dlg.DoModal() == IDOK;
}


void SetupFamiTrackerSong(CModDoc &modDoc, const NewFamiTrackerSong &options)
{
	CSoundFile &sndFile = modDoc.GetSoundFile();
	const int n163 = std::clamp(options.n163, 0, 8);
	// Каналы в порядке FT: 2A03, VRC6, MMC5, N163, FDS, VRC7, 5B.
	std::vector<std::pair<ChannelID, std::string>> layout;
	static constexpr const char *names2A03[] = {"Pulse 1", "Pulse 2", "Triangle", "Noise", "DPCM"};
	for(int i = 0; i < 5; i++)
		layout.emplace_back(static_cast<ChannelID>(CH_SQUARE1 + i), names2A03[i]);
	if(options.vrc6)
	{
		layout.emplace_back(CH_VRC6_PULSE1, "VRC6 Pulse 1");
		layout.emplace_back(CH_VRC6_PULSE2, "VRC6 Pulse 2");
		layout.emplace_back(CH_VRC6_SAWTOOTH, "Sawtooth");
	}
	if(options.mmc5)
	{
		layout.emplace_back(CH_MMC5_SQUARE1, "MMC5 Pulse 1");
		layout.emplace_back(CH_MMC5_SQUARE2, "MMC5 Pulse 2");
	}
	for(int i = 0; i < n163; i++)
		layout.emplace_back(static_cast<ChannelID>(CH_N163_1 + i), "N163 " + std::to_string(i + 1));
	if(options.fds)
		layout.emplace_back(CH_FDS, "FDS");
	if(options.vrc7)
	{
		for(int i = 0; i < 6; i++)
			layout.emplace_back(static_cast<ChannelID>(CH_VRC7_1 + i), "FM " + std::to_string(i + 1));
	}
	if(options.s5b)
	{
		for(int i = 0; i < 3; i++)
			layout.emplace_back(static_cast<ChannelID>(CH_S5B_1 + i), std::string("5B ") + static_cast<char>('A' + i));
	}
	const CHANNELINDEX channels = static_cast<CHANNELINDEX>(layout.size());
	std::vector<CHANNELINDEX> order(channels);
	for(CHANNELINDEX c = 0; c < channels; c++)
		order[c] = (c < sndFile.GetNumChannels()) ? c : CHANNELINDEX_INVALID;
	modDoc.ReArrangeChannels(order, false);

	auto song = std::make_shared<Song>();
	song->frameRate = options.pal ? 50 : 60;
	song->expansion = static_cast<uint8>((options.vrc6 ? ChipVRC6 : 0) | (options.vrc7 ? ChipVRC7 : 0) | (options.fds ? ChipFDS : 0)
		| (options.mmc5 ? ChipMMC5 : 0) | (n163 ? ChipN163 : 0) | (options.s5b ? ChipS5B : 0));
	song->n163Channels = n163;
	song->samples.assign(MaxDPCMSamples, nullptr);
	song->channelMap.assign(channels, int8(-1));
	for(CHANNELINDEX c = 0; c < channels; c++)
	{
		song->channelMap[c] = static_cast<int8>(layout[c].first);
		sndFile.ChnSettings[c].szName = layout[c].second;
	}

	// Первый инструмент — пустой 2A03, как новый инструмент FT. Он живёт в
	// сэмпле 1, инструмент OpenMPT 1 ведёт на него все клавиши.
	if(ModInstrument *ins = sndFile.AllocateInstrument(1, 1))
	{
		ins->name = "New instrument";
		sndFile.m_nInstruments = std::max<INSTRUMENTINDEX>(sndFile.m_nInstruments, 1);
		if(sndFile.GetNumSamples() < 1)
		{
			sndFile.GetSample(1).Initialize(MOD_TYPE_MPT);
			sndFile.m_nSamples = 1;
		}
		sndFile.m_szNames[1] = ins->name;
		auto inst = std::make_shared<Instrument>();
		inst->type = INST_2A03;
		inst->samples = song->samples;
		song->instruments[0] = std::move(inst);
	}

	{
		CriticalSection cs;
		sndFile.m_playBehaviour = CSoundFile::GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
		sndFile.m_nTempoMode = TempoMode::Classic;
		sndFile.Order().SetDefaultTempo(TEMPO(song->frameRate * 2.5));
		sndFile.Order().SetDefaultSpeed(song->speed);
		sndFile.m_famiTracker = std::move(song);
	}
	modDoc.GetInstrumentUndo().ClearUndo();
	modDoc.GetSampleUndo().ClearUndo();
	modDoc.UpdateAllViews(nullptr, UpdateHint().ModType());
	modDoc.SetModified(false);
}


void ReplaceFamiTrackerSamples(CSoundFile &sndFile, std::vector<std::shared_ptr<const DSample>> samples)
{
	if(!sndFile.m_famiTracker)
		return;
	auto song = std::make_shared<Song>(*sndFile.m_famiTracker);
	song->samples = std::move(samples);
	// Сэмплы по клавишам драйвер берёт из списка у инструмента.
	for(auto &inst : song->instruments)
	{
		if(!inst)
			continue;
		auto copy = std::make_shared<Instrument>(*inst);
		copy->samples = song->samples;
		inst = std::move(copy);
	}
	CriticalSection cs;
	sndFile.m_famiTracker = std::move(song);
}


INSTRUMENTINDEX LinkFamiTrackerSample(CSoundFile &sndFile, SAMPLEINDEX smp)
{
	if(smp < 1 || smp > sndFile.GetNumSamples() || sndFile.GetNumInstruments() == 0)
		return 0;
	for(INSTRUMENTINDEX i = 1; i <= sndFile.GetNumInstruments(); i++)
	{
		if(const ModInstrument *ins = sndFile.Instruments[i]; ins != nullptr)
		{
			if(std::find(std::begin(ins->Keyboard), std::end(ins->Keyboard), smp) != std::end(ins->Keyboard))
				return 0;
		}
	}
	// Свободный номер: тот же, что у сэмпла, иначе первый пустой.
	INSTRUMENTINDEX target = 0;
	if(smp < MAX_INSTRUMENTS && sndFile.Instruments[smp] == nullptr)
		target = smp;
	for(INSTRUMENTINDEX i = 1; i < MAX_INSTRUMENTS && !target; i++)
	{
		if(sndFile.Instruments[i] == nullptr)
			target = i;
	}
	if(!target)
		return 0;
	CriticalSection cs;
	ModInstrument *ins = sndFile.AllocateInstrument(target, smp);
	if(!ins)
		return 0;
	ins->name = sndFile.m_szNames[smp];
	sndFile.m_nInstruments = std::max(sndFile.m_nInstruments, target);
	return target;
}


void ReplaceFamiTrackerInstrument(CSoundFile &sndFile, INSTRUMENTINDEX ins, std::shared_ptr<const Instrument> inst)
{
	if(!sndFile.m_famiTracker || ins < 1 || ins > MaxInstruments)
		return;
	auto song = std::make_shared<Song>(*sndFile.m_famiTracker);
	song->instruments[ins - 1] = std::move(inst);
	CriticalSection cs;
	sndFile.m_famiTracker = std::move(song);
}


BEGIN_MESSAGE_MAP(FTInstrDlg, DialogBase)
	ON_WM_SIZE()
	ON_WM_MOUSEWHEEL()
	ON_CBN_SELCHANGE(IDC_FT_TYPE, &FTInstrDlg::OnTypeChanged)
	ON_CBN_SELCHANGE(IDC_FT_N163WAVE, &FTInstrDlg::OnWaveChanged)
	ON_LBN_SELCHANGE(IDC_FT_DPCMKEYS, &FTInstrDlg::OnDPCMKeyChanged)
	ON_CONTROL_RANGE(BN_CLICKED, IDC_FT_SEQCHECK, IDC_FT_SEQCHECK + SEQ_COUNT - 1, &FTInstrDlg::OnFieldChanged)
	ON_CONTROL_RANGE(CBN_SELCHANGE, IDC_FT_SEQSET, IDC_FT_SEQSET + SEQ_COUNT - 1, &FTInstrDlg::OnSettingChanged)
	ON_CONTROL_RANGE(EN_KILLFOCUS, IDC_FT_N163SIZE, IDC_FT_N163COUNT, &FTInstrDlg::OnFieldChanged)
	ON_CONTROL_RANGE(EN_KILLFOCUS, IDC_FT_FDSSPEED, IDC_FT_FDSDELAY, &FTInstrDlg::OnFieldChanged)
	ON_CONTROL_RANGE(CBN_SELCHANGE, IDC_FT_DPCMSAMPLE, IDC_FT_DPCMPITCH, &FTInstrDlg::OnFieldChanged)
	ON_CONTROL_RANGE(BN_CLICKED, IDC_FT_DPCMLOOP, IDC_FT_DPCMLOOP, &FTInstrDlg::OnFieldChanged)
	ON_CONTROL_RANGE(EN_KILLFOCUS, IDC_FT_DPCMDELTA, IDC_FT_DPCMDELTA, &FTInstrDlg::OnFieldChanged)
	ON_BN_CLICKED(IDC_FT_LOADFTI, &FTInstrDlg::OnLoadFTI)
	ON_BN_CLICKED(IDC_FT_SAVEFTI, &FTInstrDlg::OnSaveFTI)
	ON_BN_CLICKED(IDC_FT_LOADDMC, &FTInstrDlg::OnLoadDMC)
	ON_CBN_SELCHANGE(IDC_FT_VRC7PATCH, &FTInstrDlg::OnVRC7PatchChanged)
	ON_CONTROL_RANGE(BN_CLICKED, IDC_FT_VRC7FIELD, IDC_FT_VRC7FIELD + 39, &FTInstrDlg::OnFieldChanged)
	ON_CONTROL_RANGE(EN_KILLFOCUS, IDC_FT_VRC7FIELD, IDC_FT_VRC7FIELD + 39, &FTInstrDlg::OnFieldChanged)
END_MESSAGE_MAP()


FTInstrDlg::FTInstrDlg(CWnd &parent, Callbacks callbacks)
	: m_cb(std::move(callbacks))
{
	Create(IDD_FT_INSTRUMENT, &parent);
}


// Клавиши — виду сэмплов: ноты прослушки и команды трекера. Кроме полей ввода:
// там цифры и буквы нужны самому полю.
BOOL FTInstrDlg::PreTranslateMessage(MSG *pMsg)
{
	if(pMsg && (pMsg->message == WM_SYSKEYUP || pMsg->message == WM_KEYUP || pMsg->message == WM_SYSKEYDOWN || pMsg->message == WM_KEYDOWN))
	{
		TCHAR cls[16] = {};
		const HWND focus = ::GetFocus();
		const bool edit = focus != nullptr && ::GetClassName(focus, cls, static_cast<int>(std::size(cls))) && !_tcsicmp(cls, _T("Edit"));
		CWnd *parent = GetParent();
		if(!edit && parent != nullptr)
		{
			if(pMsg->hwnd == m_hWnd)
				pMsg->hwnd = parent->m_hWnd;
			if(parent->PreTranslateMessage(pMsg))
				return TRUE;
		}
	} else if(pMsg && pMsg->message == WM_CHAR && (HIWORD(pMsg->lParam) & 0x4000))
	{
		return TRUE;  // без звонка Windows на повторе клавиши
	}
	return DialogBase::PreTranslateMessage(pMsg);
}


FTInstrDlg::~FTInstrDlg()
{
	DestroyWindow();
}


CWnd *FTInstrDlg::MakeControl(LPCTSTR cls, LPCTSTR text, DWORD style, UINT id)
{
	HWND hwnd = ::CreateWindowEx(0, cls, text, WS_CHILD | style, 0, 0, 10, 10, m_hWnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), AfxGetInstanceHandle(), nullptr);
	if(hwnd)
		::SendMessage(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(CMainFrame::GetGUIFont()), FALSE);
	return GetDlgItem(id);
}


void FTInstrDlg::MakeGraph(PSGMacroCtrl &graph, UINT id, PSGSequence *seq, int32 low, int32 high)
{
	MakeControl(_T("STATIC"), _T(""), SS_NOTIFY | WS_TABSTOP, id);
	graph.SubclassDlgItem(id, this);
	graph.Init(seq, low, high, [this] { Commit(); });
}


BOOL FTInstrDlg::OnInitDialog()
{
	DialogBase::OnInitDialog();
	MakeControl(_T("STATIC"), _T("FamiTracker instrument"), WS_VISIBLE, IDC_FT_TITLE);
	MakeControl(_T("COMBOBOX"), _T(""), WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_FT_TYPE);
	m_type.SubclassDlgItem(IDC_FT_TYPE, this);
	MakeControl(_T("STATIC"), _T(""), WS_VISIBLE, IDC_FT_HINT);
	MakeControl(_T("BUTTON"), _T("Load .fti..."), WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, IDC_FT_LOADFTI);
	MakeControl(_T("BUTTON"), _T("Save .fti..."), WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, IDC_FT_SAVEFTI);

	static constexpr const TCHAR *seqNames[SEQ_COUNT] = {_T("Volume"), _T("Arpeggio"), _T("Pitch"), _T("Hi-pitch"), _T("Duty / Noise")};
	for(int k = 0; k < SEQ_COUNT; k++)
	{
		MakeControl(_T("BUTTON"), seqNames[k], BS_AUTOCHECKBOX | WS_TABSTOP, IDC_FT_SEQCHECK + k);
		MakeGraph(m_graphs[k], IDC_FT_SEQGRAPH + k, &m_seq[k], 0, 15);
		MakeControl(_T("COMBOBOX"), _T(""), CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_FT_SEQSET + k);
		m_setting[k].SubclassDlgItem(IDC_FT_SEQSET + k, this);
	}
	for(const auto *name : {_T("Absolute"), _T("Fixed"), _T("Relative"), _T("Scheme")})
		m_setting[SEQ_ARPEGGIO].AddString(name);
	for(const auto *name : {_T("Relative"), _T("Absolute")})
		m_setting[SEQ_PITCH].AddString(name);
	for(const auto *name : {_T("16 steps"), _T("64 steps")})
		m_setting[SEQ_VOLUME].AddString(name);

	// N163
	MakeControl(_T("STATIC"), _T("Wave size"), 0, IDC_FT_N163L_SIZE);
	MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_FT_N163SIZE);
	MakeControl(_T("STATIC"), _T("Position"), 0, IDC_FT_N163L_POS);
	MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_FT_N163POS);
	MakeControl(_T("STATIC"), _T("Waves"), 0, IDC_FT_N163L_COUNT);
	MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_FT_N163COUNT);
	MakeControl(_T("STATIC"), _T("Edit wave"), 0, IDC_FT_N163L_WAVE);
	MakeControl(_T("COMBOBOX"), _T(""), CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_FT_N163WAVE);
	m_waveSel.SubclassDlgItem(IDC_FT_N163WAVE, this);
	MakeGraph(m_n163Graph, IDC_FT_N163GRAPH, &m_n163Wave, 0, 15);

	// FDS
	MakeControl(_T("STATIC"), _T("Wave"), 0, IDC_FT_FDSL_WAVE);
	MakeGraph(m_fdsWaveGraph, IDC_FT_FDSWAVE, &m_fdsWave, 0, 63);
	MakeControl(_T("STATIC"), _T("Modulation table"), 0, IDC_FT_FDSL_MOD);
	MakeGraph(m_fdsModGraph, IDC_FT_FDSMOD, &m_fdsMod, 0, 7);
	MakeControl(_T("STATIC"), _T("Mod speed"), 0, IDC_FT_FDSL_SPEED);
	MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_FT_FDSSPEED);
	MakeControl(_T("STATIC"), _T("Mod depth"), 0, IDC_FT_FDSL_DEPTH);
	MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_FT_FDSDEPTH);
	MakeControl(_T("STATIC"), _T("Mod delay"), 0, IDC_FT_FDSL_DELAY);
	MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_FT_FDSDELAY);

	// DPCM
	MakeControl(_T("LISTBOX"), _T(""), WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_TABSTOP, IDC_FT_DPCMKEYS);
	m_dpcmKeys.SubclassDlgItem(IDC_FT_DPCMKEYS, this);
	MakeControl(_T("STATIC"), _T("Sample"), 0, IDC_FT_DPCML_SAMPLE);
	MakeControl(_T("COMBOBOX"), _T(""), CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_FT_DPCMSAMPLE);
	m_dpcmSample.SubclassDlgItem(IDC_FT_DPCMSAMPLE, this);
	MakeControl(_T("STATIC"), _T("Pitch"), 0, IDC_FT_DPCML_PITCH);
	MakeControl(_T("COMBOBOX"), _T(""), CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_FT_DPCMPITCH);
	m_dpcmPitch.SubclassDlgItem(IDC_FT_DPCMPITCH, this);
	for(int p = 0; p < 16; p++)
	{
		CString s;
		s.Format(_T("%d"), p);
		m_dpcmPitch.AddString(s);
	}
	MakeControl(_T("BUTTON"), _T("Loop"), BS_AUTOCHECKBOX | WS_TABSTOP, IDC_FT_DPCMLOOP);
	MakeControl(_T("STATIC"), _T("Delta (empty = off)"), 0, IDC_FT_DPCML_DELTA);
	MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_FT_DPCMDELTA);
	MakeControl(_T("BUTTON"), _T("Load .dmc..."), BS_PUSHBUTTON | WS_TABSTOP, IDC_FT_LOADDMC);

	// VRC7
	MakeControl(_T("STATIC"), _T("Patch"), 0, IDC_FT_VRC7L_PATCH);
	MakeControl(_T("COMBOBOX"), _T(""), CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_FT_VRC7PATCH);
	m_vrc7Patch.SubclassDlgItem(IDC_FT_VRC7PATCH, this);
	for(int p = 0; p < 16; p++)
	{
		CString s;
		s.Format(_T("%X - %s"), p, VRC7PatchNames[p]);
		m_vrc7Patch.AddString(s);
	}
	MakeControl(_T("STATIC"), _T("Modulator"), 0, IDC_FT_VRC7L_MOD);
	MakeControl(_T("STATIC"), _T("Carrier"), 0, IDC_FT_VRC7L_CAR);
	MakeControl(_T("STATIC"), _T(""), 0, IDC_FT_VRC7HINT);
	for(int op = 0; op < 2; op++)
	{
		for(int f = 0; f < VRC7FieldCount; f++)
		{
			const VRC7Field &field = VRC7Fields[f];
			if(op == 1 && field.modOnly)
				continue;
			if(field.check)
			{
				MakeControl(_T("BUTTON"), field.name, BS_AUTOCHECKBOX | WS_TABSTOP, VRC7FieldID(op, f));
			} else
			{
				CString label;
				label.Format(_T("%s (0-%d)"), field.name, (1 << field.bits) - 1);
				MakeControl(_T("STATIC"), label, 0, VRC7LabelID(op, f));
				MakeControl(_T("EDIT"), _T(""), WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, VRC7FieldID(op, f));
			}
		}
	}
	return TRUE;
}


FamiTracker::InstType FTInstrDlg::CurrentType() const
{
	const int sel = m_type.GetCurSel();
	if(sel < 0)
		return INST_NONE;
	return static_cast<InstType>(m_type.GetItemData(sel));
}


void FTInstrDlg::SetInstrument(const CSoundFile &sndFile, INSTRUMENTINDEX ins)
{
	m_sndFile = &sndFile;
	if(m_applying)
		return;
	if(ins != m_ins)
		m_wave = 0;
	m_ins = ins;
	Fill();
}


void FTInstrDlg::Fill()
{
	if(!m_sndFile)
		return;
	m_filling = true;
	const Song *song = m_sndFile->m_famiTracker.get();
	m_current = (song && m_ins >= 1 && m_ins <= MaxInstruments) ? song->instruments[m_ins - 1] : nullptr;
	m_hasInst = m_current != nullptr;
	m_inst = m_hasInst ? *m_current : Instrument{};
	const InstType type = m_inst.type;

	m_type.ResetContent();
	const auto addType = [this](const TCHAR *name, InstType t)
	{
		m_type.SetItemData(m_type.AddString(name), t);
	};
	addType(_T("(not a FamiTracker instrument)"), INST_NONE);
	addType(_T("2A03"), INST_2A03);
	addType(_T("N163"), INST_N163);
	addType(_T("FDS"), INST_FDS);
	addType(_T("VRC6"), INST_VRC6);
	addType(_T("VRC7"), INST_VRC7);
	addType(_T("Sunsoft 5B"), INST_S5B);
	for(int i = 0; i < m_type.GetCount(); i++)
	{
		if(m_type.GetItemData(i) == static_cast<DWORD_PTR>(m_hasInst ? type : INST_NONE))
			m_type.SetCurSel(i);
	}

	for(int k = 0; k < SEQ_COUNT; k++)
	{
		const Sequence *seq = m_inst.seq[k].get();
		PSGSequence &work = m_seq[k];
		work = {};
		if(seq)
		{
			const bool scheme = (k == SEQ_ARPEGGIO && seq->setting == SETTING_ARP_SCHEME) || FlagDuty(type, k);
			for(int8 v : seq->items)
				work.values.push_back(scheme ? static_cast<int32>(static_cast<uint8>(v)) : v);
			if(seq->loop >= 0 && seq->loop < static_cast<int>(seq->items.size()))
				work.loop = static_cast<uint8>(seq->loop);
			if(seq->release >= 0 && seq->release < static_cast<int>(seq->items.size()))
				work.release = static_cast<uint8>(seq->release);
		}
		CheckDlgButton(IDC_FT_SEQCHECK + k, seq ? BST_CHECKED : BST_UNCHECKED);
		if(HasSetting(type, k))
			m_setting[k].SetCurSel(std::clamp(seq ? seq->setting : 0, 0, m_setting[k].GetCount() - 1));
	}
	SetDlgItemText(IDC_FT_SEQCHECK + static_cast<UINT>(SEQ_DUTYCYCLE),
		type == INST_N163 ? _T("Wave index") : type == INST_S5B ? _T("Noise / Mode") : type == INST_VRC6 ? _T("Duty") : _T("Duty / Noise"));

	FillVRC7();

	// N163
	SetDlgItemInt(IDC_FT_N163SIZE, m_inst.waveSize, FALSE);
	SetDlgItemInt(IDC_FT_N163POS, m_inst.wavePos, FALSE);
	SetDlgItemInt(IDC_FT_N163COUNT, static_cast<UINT>(m_inst.waves.size()), FALSE);
	m_waveSel.ResetContent();
	for(size_t w = 0; w < m_inst.waves.size(); w++)
	{
		CString s;
		s.Format(_T("%u"), static_cast<unsigned>(w));
		m_waveSel.AddString(s);
	}
	m_wave = m_inst.waves.empty() ? 0 : std::clamp(m_wave, 0, static_cast<int>(m_inst.waves.size()) - 1);
	m_waveSel.SetCurSel(m_inst.waves.empty() ? -1 : m_wave);
	m_n163Wave = {};
	if(!m_inst.waves.empty())
	{
		const auto &wave = m_inst.waves[m_wave];
		m_n163Wave.values.assign(wave.begin(), wave.begin() + std::clamp(m_inst.waveSize, 0, N163MaxWaveSize));
	}
	m_n163Graph.SetSequence(&m_n163Wave);

	// FDS
	m_fdsWave = {};
	m_fdsWave.values.assign(m_inst.fdsWave.begin(), m_inst.fdsWave.end());
	m_fdsMod = {};
	m_fdsMod.values.assign(m_inst.fdsMod.begin(), m_inst.fdsMod.end());
	m_fdsWaveGraph.SetSequence(&m_fdsWave);
	m_fdsModGraph.SetSequence(&m_fdsMod);
	SetDlgItemInt(IDC_FT_FDSSPEED, m_inst.modSpeed, FALSE);
	SetDlgItemInt(IDC_FT_FDSDEPTH, m_inst.modDepth, FALSE);
	SetDlgItemInt(IDC_FT_FDSDELAY, m_inst.modDelay, FALSE);

	// DPCM: список сэмплов песни
	m_dpcmSample.ResetContent();
	m_dpcmSample.SetItemData(m_dpcmSample.AddString(_T("(none)")), 0);
	if(song)
	{
		for(size_t i = 0; i < song->samples.size(); i++)
		{
			if(!song->samples[i])
				continue;
			CString s;
			s.Format(_T("%02u: %s"), static_cast<unsigned>(i), mpt::ToCString(mpt::Charset::Windows1252, song->samples[i]->name).GetString());
			m_dpcmSample.SetItemData(m_dpcmSample.AddString(s), i + 1);
		}
	}
	FillDPCMKeys(true);
	FillDPCMFields();

	UpdateRanges();
	ShowControls();
	Layout();
	m_filling = false;
	Invalidate(TRUE);
}


void FTInstrDlg::FillDPCMKeys(bool scrollToKey)
{
	const int top = scrollToKey ? std::max(0, m_dpcmKey - 4) : m_dpcmKeys.GetTopIndex();
	m_dpcmKeys.SetRedraw(FALSE);
	m_dpcmKeys.ResetContent();
	const Song *song = m_sndFile ? m_sndFile->m_famiTracker.get() : nullptr;
	for(int midi = 0; midi < NoteCount; midi++)
	{
		const DPCMKey &key = m_inst.keys[midi / 12][midi % 12];
		CString s;
		s.Format(_T("%s%d"), NoteNames[midi % 12], midi / 12);
		if(key.sample)
		{
			const size_t index = key.sample - 1u;
			const bool present = song && index < song->samples.size() && song->samples[index];
			CString name = present ? mpt::ToCString(mpt::Charset::Windows1252, song->samples[index]->name) : CString(_T("(missing)"));
			CString extra;
			extra.Format(_T("   %02u %s   pitch %d%s"), static_cast<unsigned>(index), name.GetString(), key.pitch & 0x0F, (key.pitch & 0x80) ? _T(", loop") : _T(""));
			s += extra;
			if(key.delta >= 0)
			{
				extra.Format(_T(", delta %d"), key.delta);
				s += extra;
			}
		}
		m_dpcmKeys.AddString(s);
	}
	m_dpcmKeys.SetCurSel(m_dpcmKey);
	m_dpcmKeys.SetTopIndex(top);
	m_dpcmKeys.SetRedraw(TRUE);
	m_dpcmKeys.Invalidate();
}


void FTInstrDlg::FillDPCMFields()
{
	const bool wasFilling = m_filling;
	m_filling = true;
	const DPCMKey &key = m_inst.keys[m_dpcmKey / 12][m_dpcmKey % 12];
	m_dpcmSample.SetCurSel(0);
	for(int i = 0; i < m_dpcmSample.GetCount(); i++)
	{
		if(m_dpcmSample.GetItemData(i) == key.sample)
			m_dpcmSample.SetCurSel(i);
	}
	m_dpcmPitch.SetCurSel(key.pitch & 0x0F);
	CheckDlgButton(IDC_FT_DPCMLOOP, (key.pitch & 0x80) ? BST_CHECKED : BST_UNCHECKED);
	if(key.delta >= 0)
		SetDlgItemInt(IDC_FT_DPCMDELTA, key.delta, FALSE);
	else
		SetDlgItemText(IDC_FT_DPCMDELTA, _T(""));
	m_filling = wasFilling;
}


void FTInstrDlg::FillVRC7()
{
	const bool wasFilling = m_filling;
	m_filling = true;
	const int patch = std::clamp(m_inst.vrc7Patch, 0, 15);
	m_vrc7Patch.SetCurSel(patch);
	// Встроенный патч показывается только для чтения: из набора песни (внешний OPLL) или из набора VRC7.
	std::array<uint8, 8> regs = m_inst.vrc7Regs;
	const Song *song = m_sndFile ? m_sndFile->m_famiTracker.get() : nullptr;
	if(patch != 0)
	{
		const uint8 *src = (song && song->externalOPLL) ? song->opllPatches.data() : VRC7BuiltinPatches;
		std::copy(src + patch * 8, src + patch * 8 + 8, regs.begin());
	}
	for(int op = 0; op < 2; op++)
	{
		for(int f = 0; f < VRC7FieldCount; f++)
		{
			const VRC7Field &field = VRC7Fields[f];
			if(op == 1 && field.modOnly)
				continue;
			const int value = (regs[field.reg[op]] >> field.shift[op]) & ((1 << field.bits) - 1);
			const UINT id = VRC7FieldID(op, f);
			if(field.check)
				CheckDlgButton(id, value ? BST_CHECKED : BST_UNCHECKED);
			else
				SetDlgItemInt(id, value, FALSE);
			if(CWnd *wnd = GetDlgItem(id))
				wnd->EnableWindow(patch == 0);
		}
	}
	SetDlgItemText(IDC_FT_VRC7HINT, patch == 0 ? _T("") : _T("Built-in patch: pick patch 0 to edit the registers."));
	m_filling = wasFilling;
}


void FTInstrDlg::LayoutVRC7()
{
	CRect client;
	GetClientRect(client);
	const auto px = [this](int v) { return HighDPISupport::ScalePixels(v, m_hWnd); };
	const auto place = [this](UINT id, int x, int y, int w, int h)
	{
		if(CWnd *wnd = GetDlgItem(id))
			wnd->SetWindowPos(nullptr, x, y, std::max(w, 1), std::max(h, 1), SWP_NOZORDER | SWP_NOACTIVATE);
	};
	const int line = px(20), gap = px(6), margin = px(8), step = line + gap;
	int y = margin + px(36);
	place(IDC_FT_VRC7L_PATCH, margin, y + px(3), px(60), line);
	place(IDC_FT_VRC7PATCH, margin + px(64), y, px(200), px(300));
	place(IDC_FT_VRC7HINT, margin + px(274), y + px(3), std::max(client.Width() - margin * 2 - px(274), 1), line);
	y += step + gap;
	const int columnWidth = px(260), labelWidth = px(150), fieldWidth = px(50);
	for(int op = 0; op < 2; op++)
	{
		const int x = margin + op * (columnWidth + px(24));
		place(op ? IDC_FT_VRC7L_CAR : IDC_FT_VRC7L_MOD, x, y, columnWidth, line);
		int row = y + step;
		for(int f = 0; f < VRC7FieldCount; f++)
		{
			const VRC7Field &field = VRC7Fields[f];
			if(op == 1 && field.modOnly)
				continue;
			if(field.check)
			{
				place(VRC7FieldID(op, f), x, row, columnWidth, line);
			} else
			{
				place(VRC7LabelID(op, f), x, row + px(3), labelWidth, line);
				place(VRC7FieldID(op, f), x + labelWidth, row, fieldWidth, line);
			}
			row += step;
		}
	}
}


void FTInstrDlg::OnVRC7PatchChanged()
{
	if(m_filling)
		return;
	// Как у Dn: патч 0 возвращает свои регистры, а не копирует встроенные.
	m_inst.vrc7Patch = std::max(0, m_vrc7Patch.GetCurSel());
	FillVRC7();
	Commit();
}


void FTInstrDlg::UpdateRanges()
{
	const InstType type = CurrentType();
	for(int k = 0; k < SEQ_COUNT; k++)
	{
		const int setting = HasSetting(type, k) ? std::max(0, m_setting[k].GetCurSel()) : 0;
		const Range range = SequenceRange(type, k, setting);
		m_graphs[k].Init(&m_seq[k], range.low, range.high, [this] { Commit(); });
	}
	if(type == INST_S5B)
		m_graphs[SEQ_DUTYCYCLE].SetFlags({{S5BModeSquare, _T("Tone")}, {S5BModeNoise, _T("Noise")}, {S5BModeEnvelope, _T("Envelope")}}, S5BModeSquare);
	else
		m_graphs[SEQ_DUTYCYCLE].SetFlags({});
}


void FTInstrDlg::ShowControls()
{
	const InstType type = CurrentType();
	const bool has = m_hasInst && type != INST_NONE;
	const auto show = [this](UINT id, bool visible)
	{
		if(CWnd *wnd = GetDlgItem(id))
			wnd->ShowWindow(visible ? SW_SHOW : SW_HIDE);
	};
	for(int k = 0; k < SEQ_COUNT; k++)
	{
		const bool row = has && type != INST_VRC7 && (type != INST_FDS || k <= SEQ_PITCH);
		show(IDC_FT_SEQCHECK + k, row);
		show(IDC_FT_SEQGRAPH + k, row);
		show(IDC_FT_SEQSET + k, row && HasSetting(type, k));
	}
	for(UINT id = IDC_FT_N163SIZE; id <= IDC_FT_N163L_WAVE; id++)
		show(id, has && type == INST_N163);
	for(UINT id = IDC_FT_FDSWAVE; id <= IDC_FT_FDSL_DELAY; id++)
		show(id, has && type == INST_FDS);
	for(UINT id = IDC_FT_DPCMKEYS; id <= IDC_FT_LOADDMC; id++)
		show(id, has && type == INST_2A03);
	for(UINT id = IDC_FT_VRC7PATCH; id <= IDC_FT_VRC7HINT; id++)
		show(id, has && type == INST_VRC7);
	for(int op = 0; op < 2; op++)
	{
		for(int f = 0; f < VRC7FieldCount; f++)
		{
			const bool visible = has && type == INST_VRC7 && !(op == 1 && VRC7Fields[f].modOnly);
			show(VRC7FieldID(op, f), visible);
			show(VRC7LabelID(op, f), visible && !VRC7Fields[f].check);
		}
	}

	CString hint;
	if(!m_sndFile || !m_sndFile->m_famiTracker)
		hint = _T("");
	else if(m_ins > MaxInstruments)
		hint = _T("A FamiTracker song has at most 64 instruments.");
	else if(!has)
		hint = _T("Pick a chip to make this a FamiTracker instrument.");
	else if(type == INST_VRC7)
		hint = _T("Patch 0 is the custom patch, shared by all FM channels.");
	else if(type == INST_S5B)
		hint = _T("Tick a macro to use it. Click the rows under Noise / Mode to switch tone, noise and envelope.");
	else
		hint = _T("Tick a macro to use it. Draw with the left button; right button sets loop and release.");
	SetDlgItemText(IDC_FT_HINT, hint);
	const bool slot = m_ins >= 1 && m_ins <= MaxInstruments;
	GetDlgItem(IDC_FT_TYPE)->EnableWindow(slot);
	GetDlgItem(IDC_FT_LOADFTI)->EnableWindow(slot);
	GetDlgItem(IDC_FT_SAVEFTI)->EnableWindow(has);
}


void FTInstrDlg::OnSize(UINT type, int cx, int cy)
{
	DialogBase::OnSize(type, cx, cy);
	Layout();
}


void FTInstrDlg::Layout()
{
	if(!::IsWindow(m_hWnd) || !GetDlgItem(IDC_FT_TYPE))
		return;
	CRect client;
	GetClientRect(client);
	const auto px = [this](int v) { return HighDPISupport::ScalePixels(v, m_hWnd); };
	const auto place = [this](UINT id, int x, int y, int w, int h)
	{
		if(CWnd *wnd = GetDlgItem(id))
			wnd->SetWindowPos(nullptr, x, y, std::max(w, 1), std::max(h, 1), SWP_NOZORDER | SWP_NOACTIVATE);
	};
	const int W = client.Width(), H = client.Height();
	const int line = px(20), gap = px(6), margin = px(8);

	place(IDC_FT_TITLE, margin, margin + px(3), px(150), line);
	place(IDC_FT_TYPE, margin + px(154), margin, px(200), px(240));
	place(IDC_FT_LOADFTI, margin + px(362), margin - px(1), px(80), px(24));
	place(IDC_FT_SAVEFTI, margin + px(446), margin - px(1), px(80), px(24));
	place(IDC_FT_HINT, margin + px(540), margin + px(3), std::max(W - margin - px(540) - margin, 1), line);

	const InstType type = CurrentType();
	if(m_hasInst && type == INST_VRC7)
	{
		LayoutVRC7();
		return;
	}
	const bool side = m_hasInst && (type == INST_N163 || type == INST_FDS || type == INST_2A03);
	const int sideWidth = side ? std::min(px(320), W / 3) : 0;
	const int top = margin + px(32), bottom = H - margin;
	const int rows = (type == INST_FDS) ? 3 : SEQ_COUNT;
	const int rowHeight = std::clamp((bottom - top) / rows, px(28), px(140));
	const int checkWidth = px(92), settingWidth = px(80);
	const int graphLeft = margin + checkWidth + gap;
	const int graphRight = W - margin - (side ? sideWidth + px(12) : 0) - settingWidth - gap;
	for(int k = 0; k < SEQ_COUNT; k++)
	{
		const int y = top + k * rowHeight;
		const int h = rowHeight - gap;
		place(IDC_FT_SEQCHECK + k, margin, y + (h - line) / 2, checkWidth, line);
		place(IDC_FT_SEQGRAPH + k, graphLeft, y, graphRight - graphLeft, h);
		place(IDC_FT_SEQSET + k, graphRight + gap, y + (h - line) / 2, settingWidth, px(160));
	}
	if(!side)
		return;

	const int x = W - margin - sideWidth;
	const int labelWidth = px(90), fieldWidth = px(60), step = line + gap;
	const auto field = [&](UINT label, UINT id, int y, int width)
	{
		place(label, x, y + px(3), labelWidth, line);
		place(id, x + labelWidth, y, width, (id == IDC_FT_N163WAVE || id == IDC_FT_DPCMSAMPLE || id == IDC_FT_DPCMPITCH) ? px(200) : line);
	};
	if(type == INST_N163)
	{
		field(IDC_FT_N163L_SIZE, IDC_FT_N163SIZE, top, fieldWidth);
		field(IDC_FT_N163L_POS, IDC_FT_N163POS, top + step, fieldWidth);
		field(IDC_FT_N163L_COUNT, IDC_FT_N163COUNT, top + 2 * step, fieldWidth);
		field(IDC_FT_N163L_WAVE, IDC_FT_N163WAVE, top + 3 * step, fieldWidth);
		const int graphTop = top + 4 * step + gap;
		place(IDC_FT_N163GRAPH, x, graphTop, sideWidth, bottom - graphTop);
	} else if(type == INST_FDS)
	{
		const int fieldsTop = bottom - 3 * step;
		const int graphs = fieldsTop - top - 2 * line - 2 * gap;
		const int waveHeight = graphs * 2 / 3;
		place(IDC_FT_FDSL_WAVE, x, top, sideWidth, line);
		place(IDC_FT_FDSWAVE, x, top + line, sideWidth, waveHeight);
		const int modTop = top + line + waveHeight + gap;
		place(IDC_FT_FDSL_MOD, x, modTop, sideWidth, line);
		place(IDC_FT_FDSMOD, x, modTop + line, sideWidth, graphs - waveHeight);
		field(IDC_FT_FDSL_SPEED, IDC_FT_FDSSPEED, fieldsTop, fieldWidth);
		field(IDC_FT_FDSL_DEPTH, IDC_FT_FDSDEPTH, fieldsTop + step, fieldWidth);
		field(IDC_FT_FDSL_DELAY, IDC_FT_FDSDELAY, fieldsTop + 2 * step, fieldWidth);
	} else
	{
		const int fieldsTop = bottom - 4 * step + gap;
		place(IDC_FT_DPCMKEYS, x, top, sideWidth, fieldsTop - top - gap);
		field(IDC_FT_DPCML_SAMPLE, IDC_FT_DPCMSAMPLE, fieldsTop, sideWidth - labelWidth);
		field(IDC_FT_DPCML_PITCH, IDC_FT_DPCMPITCH, fieldsTop + step, fieldWidth);
		place(IDC_FT_DPCMLOOP, x + labelWidth + fieldWidth + gap, fieldsTop + step, px(80), line);
		place(IDC_FT_DPCML_DELTA, x, fieldsTop + 2 * step + px(3), labelWidth + px(40), line);
		place(IDC_FT_DPCMDELTA, x + labelWidth + px(44), fieldsTop + 2 * step, fieldWidth, line);
		place(IDC_FT_LOADDMC, x + labelWidth + px(44) + fieldWidth + gap, fieldsTop + 2 * step - px(2), sideWidth - labelWidth - px(44) - fieldWidth - gap, px(24));
	}
}


std::shared_ptr<FamiTracker::Instrument> FTInstrDlg::Build()
{
	const InstType type = CurrentType();
	if(!m_hasInst || type == INST_NONE)
		return nullptr;
	auto inst = std::make_shared<Instrument>(m_inst);
	inst->type = type;

	for(int k = 0; k < SEQ_COUNT; k++)
	{
		const bool row = type != INST_VRC7 && (type != INST_FDS || k <= SEQ_PITCH);
		if(!row || IsDlgButtonChecked(IDC_FT_SEQCHECK + k) == BST_UNCHECKED)
		{
			inst->seq[k] = nullptr;
			continue;
		}
		auto seq = std::make_shared<Sequence>();
		seq->setting = HasSetting(type, k) ? std::max(0, m_setting[k].GetCurSel()) : (m_inst.seq[k] ? m_inst.seq[k]->setting : 0);
		const Range range = SequenceRange(type, k, seq->setting);
		const auto &values = m_seq[k].values;
		const size_t count = std::min(values.size(), MaxSequenceItems);
		for(size_t i = 0; i < count; i++)
		{
			int32 v = values[i];
			if(FlagDuty(type, k))
				v = (v & 0xE0) | std::clamp(v & 0x1F, range.low, range.high);
			else
				v = std::clamp(v, range.low, range.high);
			seq->items.push_back(static_cast<int8>(static_cast<uint8>(v & 0xFF)));
		}
		seq->loop = (m_seq[k].loop < count) ? m_seq[k].loop : -1;
		seq->release = (m_seq[k].release < count) ? m_seq[k].release : -1;
		inst->seq[k] = std::move(seq);
	}

	if(type == INST_N163)
	{
		const int size = std::clamp(static_cast<int>(GetDlgItemInt(IDC_FT_N163SIZE, nullptr, FALSE)), 4, N163MaxWaveSize) & ~3;
		const int count = std::clamp(static_cast<int>(GetDlgItemInt(IDC_FT_N163COUNT, nullptr, FALSE)), 1, N163MaxWaveCount);
		inst->waveSize = size;
		inst->wavePos = std::clamp(static_cast<int>(GetDlgItemInt(IDC_FT_N163POS, nullptr, FALSE)), 0, 255);
		const size_t oldCount = inst->waves.size();
		inst->waves.resize(count, oldCount ? inst->waves.back() : std::array<int8, N163MaxWaveSize>{});
		const int wave = std::clamp(m_wave, 0, count - 1);
		if(static_cast<size_t>(wave) < oldCount)
		{
			auto &dst = inst->waves[wave];
			for(int i = 0; i < size; i++)
				dst[i] = static_cast<int8>(std::clamp<int32>(i < static_cast<int>(m_n163Wave.values.size()) ? m_n163Wave.values[i] : dst[i], 0, 15));
		}
	} else if(type == INST_FDS)
	{
		for(int i = 0; i < FDSWaveSize; i++)
			inst->fdsWave[i] = static_cast<int8>(std::clamp<int32>(i < static_cast<int>(m_fdsWave.values.size()) ? m_fdsWave.values[i] : 0, 0, 63));
		for(int i = 0; i < FDSModSize; i++)
			inst->fdsMod[i] = static_cast<int8>(std::clamp<int32>(i < static_cast<int>(m_fdsMod.values.size()) ? m_fdsMod.values[i] : 0, 0, 7));
		inst->modSpeed = std::clamp(static_cast<int>(GetDlgItemInt(IDC_FT_FDSSPEED, nullptr, FALSE)), 0, 4095);
		inst->modDepth = std::clamp(static_cast<int>(GetDlgItemInt(IDC_FT_FDSDEPTH, nullptr, FALSE)), 0, 63);
		inst->modDelay = std::clamp(static_cast<int>(GetDlgItemInt(IDC_FT_FDSDELAY, nullptr, FALSE)), 0, 255);
	} else if(type == INST_VRC7)
	{
		const int sel = m_vrc7Patch.GetCurSel();
		inst->vrc7Patch = std::clamp(sel, 0, 15);
		if(inst->vrc7Patch == 0)
		{
			for(int op = 0; op < 2; op++)
			{
				for(int f = 0; f < VRC7FieldCount; f++)
				{
					const VRC7Field &field = VRC7Fields[f];
					if(op == 1 && field.modOnly)
						continue;
					const int maxValue = (1 << field.bits) - 1;
					const int value = field.check ? (IsDlgButtonChecked(VRC7FieldID(op, f)) != BST_UNCHECKED ? 1 : 0)
						: std::clamp(static_cast<int>(GetDlgItemInt(VRC7FieldID(op, f), nullptr, FALSE)), 0, maxValue);
					uint8 &reg = inst->vrc7Regs[field.reg[op]];
					reg = static_cast<uint8>((reg & ~(maxValue << field.shift[op])) | (value << field.shift[op]));
				}
			}
		}
	} else if(type == INST_2A03)
	{
		DPCMKey &key = inst->keys[m_dpcmKey / 12][m_dpcmKey % 12];
		const int sel = m_dpcmSample.GetCurSel();
		key.sample = static_cast<uint8>(sel >= 0 ? m_dpcmSample.GetItemData(sel) : 0);
		key.pitch = static_cast<uint8>(std::max(0, m_dpcmPitch.GetCurSel()) | (IsDlgButtonChecked(IDC_FT_DPCMLOOP) != BST_UNCHECKED ? 0x80 : 0));
		CString delta;
		GetDlgItemText(IDC_FT_DPCMDELTA, delta);
		delta.Trim();
		const int value = delta.IsEmpty() ? -1 : _ttoi(delta);
		key.delta = static_cast<int8>((value >= 0 && value <= 127) ? value : -1);
	}
	return inst;
}


void FTInstrDlg::Commit()
{
	if(m_filling || !m_sndFile || m_ins < 1 || m_ins > MaxInstruments)
		return;
	std::shared_ptr<const Instrument> inst = Build();
	if(SameInstrument(inst.get(), m_current.get()))
		return;
	m_current = inst;
	m_hasInst = inst != nullptr;
	if(inst)
		m_inst = *inst;
	m_applying = true;
	m_cb.apply(inst);
	m_applying = false;

	// Длина волн задана полями, а не рисованием: подгоняем графики под неё.
	m_filling = true;
	if(m_inst.type == INST_N163)
	{
		if(m_waveSel.GetCount() != static_cast<int>(m_inst.waves.size()))
		{
			m_waveSel.ResetContent();
			for(size_t w = 0; w < m_inst.waves.size(); w++)
			{
				CString s;
				s.Format(_T("%u"), static_cast<unsigned>(w));
				m_waveSel.AddString(s);
			}
			m_wave = std::clamp(m_wave, 0, static_cast<int>(m_inst.waves.size()) - 1);
			m_waveSel.SetCurSel(m_wave);
		}
		SetDlgItemInt(IDC_FT_N163SIZE, m_inst.waveSize, FALSE);
		SetDlgItemInt(IDC_FT_N163POS, m_inst.wavePos, FALSE);
		SetDlgItemInt(IDC_FT_N163COUNT, static_cast<UINT>(m_inst.waves.size()), FALSE);
		if(m_n163Wave.values.size() != static_cast<size_t>(m_inst.waveSize) && !m_inst.waves.empty())
		{
			const auto &wave = m_inst.waves[m_wave];
			m_n163Wave = {};
			m_n163Wave.values.assign(wave.begin(), wave.begin() + std::clamp(m_inst.waveSize, 0, N163MaxWaveSize));
		}
		m_n163Graph.Invalidate(FALSE);
	} else if(m_inst.type == INST_FDS)
	{
		if(m_fdsWave.values.size() != FDSWaveSize)
			Resize(m_fdsWave, FDSWaveSize, 32);
		if(m_fdsMod.values.size() != FDSModSize)
			Resize(m_fdsMod, FDSModSize, 0);
		m_fdsWaveGraph.Invalidate(FALSE);
		m_fdsModGraph.Invalidate(FALSE);
	} else if(m_inst.type == INST_2A03)
	{
		FillDPCMKeys();
	} else if(m_inst.type == INST_VRC7)
	{
		FillVRC7();
	}
	m_filling = false;
}


void FTInstrDlg::OnTypeChanged()
{
	if(m_filling)
		return;
	const InstType type = CurrentType();
	if(type != INST_NONE)
	{
		if(!m_hasInst)
		{
			m_inst = Instrument{};
			if(const Song *song = m_sndFile ? m_sndFile->m_famiTracker.get() : nullptr)
				m_inst.samples = song->samples;
			for(auto &seq : m_seq)
				seq = {};
			for(int k = 0; k < SEQ_COUNT; k++)
				CheckDlgButton(IDC_FT_SEQCHECK + k, BST_UNCHECKED);
			m_hasInst = true;
		}
		if(type == INST_N163 && m_inst.waves.empty())
		{
			m_inst.waveSize = 32;
			m_inst.wavePos = 0;
			std::array<int8, N163MaxWaveSize> wave{};
			for(int i = 0; i < 32; i++)
				wave[i] = static_cast<int8>(i < 16 ? i : 31 - i);  // треугольник
			m_inst.waves.push_back(wave);
			m_wave = 0;
			SetDlgItemInt(IDC_FT_N163SIZE, 32, FALSE);
			SetDlgItemInt(IDC_FT_N163POS, 0, FALSE);
			SetDlgItemInt(IDC_FT_N163COUNT, 1, FALSE);
			m_n163Wave.values.assign(wave.begin(), wave.begin() + 32);
		}
		if(type == INST_FDS && std::all_of(m_inst.fdsWave.begin(), m_inst.fdsWave.end(), [](int8 v) { return v == 0; }))
		{
			m_fdsWave = {};
			for(int i = 0; i < FDSWaveSize; i++)
				m_fdsWave.values.push_back(static_cast<int32>(std::lround(31.5 + 31.5 * std::sin(i * 6.283185307179586 / FDSWaveSize))));
			m_fdsMod = {};
			m_fdsMod.values.assign(FDSModSize, 0);
		}
	}
	Commit();
	// Новый тип — другие поля и пределы: перечитываем всё из песни.
	Fill();
}


void FTInstrDlg::OnSettingChanged(UINT id)
{
	if(m_filling)
		return;
	const int k = static_cast<int>(id - IDC_FT_SEQSET);
	if(k == SEQ_ARPEGGIO)
	{
		// Схема хранит те же байты без знака: переводим, чтобы значения не обрезались.
		const bool scheme = m_setting[k].GetCurSel() == SETTING_ARP_SCHEME;
		for(auto &v : m_seq[k].values)
			v = scheme ? static_cast<int32>(static_cast<uint8>(v & 0xFF)) : static_cast<int32>(static_cast<int8>(static_cast<uint8>(v & 0xFF)));
	}
	if(k == SEQ_VOLUME && CurrentType() == INST_VRC6)
	{
		// 16 и 64 шага: значения переводятся в новую шкалу.
		const bool steps64 = m_setting[k].GetCurSel() == SettingVolume64Steps;
		for(auto &v : m_seq[k].values)
			v = steps64 ? std::min(v * 4 + (v ? 3 : 0), 63) : v / 4;
	}
	UpdateRanges();
	Commit();
	m_graphs[k].Invalidate(FALSE);
}


void FTInstrDlg::OnWaveChanged()
{
	if(m_filling)
		return;
	const int sel = m_waveSel.GetCurSel();
	if(sel < 0 || sel >= static_cast<int>(m_inst.waves.size()))
		return;
	m_wave = sel;
	const auto &wave = m_inst.waves[m_wave];
	m_n163Wave = {};
	m_n163Wave.values.assign(wave.begin(), wave.begin() + std::clamp(m_inst.waveSize, 0, N163MaxWaveSize));
	m_n163Graph.Invalidate(FALSE);
}


void FTInstrDlg::OnDPCMKeyChanged()
{
	if(m_filling)
		return;
	const int sel = m_dpcmKeys.GetCurSel();
	if(sel < 0 || sel >= NoteCount)
		return;
	m_dpcmKey = sel;
	FillDPCMFields();
}


int FTInstrDlg::AddSample(std::vector<std::shared_ptr<const DSample>> &samples, std::shared_ptr<const DSample> sample, std::string &error) const
{
	size_t total = 0;
	for(size_t i = 0; i < samples.size(); i++)
	{
		if(!samples[i])
			continue;
		if(samples[i]->name == sample->name && samples[i]->data == sample->data)
			return static_cast<int>(i);
		total += samples[i]->data.size();
	}
	// Как у FT: на все сэмплы песни 256 КБ.
	if(total + sample->data.size() > 0x40000)
	{
		error = "The song has no room left for DPCM samples (256 KB at most).";
		return -1;
	}
	for(size_t i = 0; i < samples.size() && i < MaxDPCMSamples; i++)
	{
		if(!samples[i])
		{
			samples[i] = std::move(sample);
			return static_cast<int>(i);
		}
	}
	if(samples.size() >= MaxDPCMSamples)
	{
		error = "The song already has 64 DPCM samples.";
		return -1;
	}
	samples.push_back(std::move(sample));
	return static_cast<int>(samples.size() - 1);
}


void FTInstrDlg::OnLoadDMC()
{
	if(!m_sndFile || !m_sndFile->m_famiTracker || !m_hasInst)
		return;
	FileDialog dlg = OpenFileDialog()
		.ExtensionFilter("DPCM Samples (*.dmc)|*.dmc|All Files (*.*)|*.*||");
	if(!dlg.Show(this))
		return;
	std::string data;
	if(!ReadWholeFile(dlg.GetFirstFile(), data) || data.empty())
	{
		Reporting::Error(_T("Could not read the DPCM sample."));
		return;
	}
	if(data.size() > MaxDPCMSampleSize)
	{
		Reporting::Information(MPT_UFORMAT("The sample is {} bytes long; the chip plays at most {}, the rest is cut off.")(data.size(), MaxDPCMSampleSize));
		data.resize(MaxDPCMSampleSize);
	}
	auto sample = std::make_shared<DSample>();
	sample->name = SampleName(dlg.GetFirstFile());
	sample->data.assign(data.begin(), data.end());

	auto samples = m_sndFile->m_famiTracker->samples;
	std::string error;
	const int index = AddSample(samples, std::move(sample), error);
	if(index < 0)
	{
		Reporting::Error(mpt::ToCString(mpt::Charset::UTF8, error));
		return;
	}
	if(samples != m_sndFile->m_famiTracker->samples)
		m_cb.setSamples(samples);
	// Сэмпл сразу ставится на выбранную клавишу.
	Fill();
	for(int i = 0; i < m_dpcmSample.GetCount(); i++)
	{
		if(m_dpcmSample.GetItemData(i) == static_cast<DWORD_PTR>(index + 1))
			m_dpcmSample.SetCurSel(i);
	}
	if(m_inst.keys[m_dpcmKey / 12][m_dpcmKey % 12].sample == 0)
		m_dpcmPitch.SetCurSel(15);
	Commit();
}


void FTInstrDlg::OnLoadFTI()
{
	if(!m_sndFile || !m_sndFile->m_famiTracker || m_ins < 1 || m_ins > MaxInstruments)
		return;
	FileDialog dlg = OpenFileDialog()
		.ExtensionFilter("FamiTracker Instruments (*.fti)|*.fti|All Files (*.*)|*.*||");
	if(!dlg.Show(this))
		return;
	std::string data;
	if(!ReadWholeFile(dlg.GetFirstFile(), data))
	{
		Reporting::Error(_T("Could not read the instrument file."));
		return;
	}
	FTIFile file;
	if(const std::string error = ReadFTI(data, file); !error.empty())
	{
		Reporting::Error(mpt::ToCString(mpt::Charset::UTF8, error));
		return;
	}

	// Сэмплы из файла: такие же уже в песне берутся оттуда, новые добавляются.
	auto samples = m_sndFile->m_famiTracker->samples;
	std::array<int, MaxDPCMSamples> map;
	map.fill(-1);
	for(auto &s : file.samples)
	{
		std::string error;
		const int index = AddSample(samples, s.sample, error);
		if(index < 0)
		{
			Reporting::Error(mpt::ToCString(mpt::Charset::UTF8, error));
			return;
		}
		map[s.fileIndex] = index;
	}
	for(auto &octave : file.inst->keys)
	{
		for(auto &key : octave)
		{
			if(key.sample)
			{
				const int index = map[key.sample - 1];
				key.sample = static_cast<uint8>(index >= 0 ? index + 1 : 0);
			}
		}
	}
	if(samples != m_sndFile->m_famiTracker->samples)
		m_cb.setSamples(samples);
	file.inst->samples = m_sndFile->m_famiTracker->samples;

	m_applying = true;
	m_cb.apply(file.inst);
	if(!file.name.empty())
		m_cb.rename(file.name);
	m_applying = false;
	Fill();
}


void FTInstrDlg::OnSaveFTI()
{
	if(!m_sndFile || !m_sndFile->m_famiTracker || !m_current || m_ins < 1 || m_ins > m_sndFile->GetNumInstruments())
		return;
	const ModInstrument *ins = m_sndFile->Instruments[m_ins];
	const std::string name = ins ? std::string(ins->name) : std::string();
	const std::string data = WriteFTI(*m_current, name, m_sndFile->m_famiTracker->samples);
	if(data.empty())
	{
		Reporting::Error(_T("This instrument type cannot be saved as .fti."));
		return;
	}
	mpt::ustring fileName = mpt::ToUnicode(mpt::Charset::Windows1252, name);
	for(auto &c : fileName)
	{
		if(c < 32 || mpt::ustring(UL_("\\/:*?\"<>|")).find(c) != mpt::ustring::npos)
			c = UC_('_');
	}
	if(fileName.empty())
		fileName = UL_("instrument");
	FileDialog dlg = SaveFileDialog()
		.DefaultExtension("fti")
		.DefaultFilename(mpt::PathString::FromUnicode(fileName))
		.ExtensionFilter("FamiTracker Instruments (*.fti)|*.fti||");
	if(!dlg.Show(this))
		return;
	std::ofstream f(dlg.GetFirstFile().AsNative().c_str(), std::ios::binary | std::ios::trunc);
	f.write(data.data(), static_cast<std::streamsize>(data.size()));
	if(!f)
		Reporting::Error(_T("Could not write the instrument file."));
}


BOOL FTInstrDlg::OnMouseWheel(UINT flags, short delta, CPoint point)
{
	if(WheelStep(delta, point))
		return TRUE;
	return DialogBase::OnMouseWheel(flags, delta, point);
}


bool FTInstrDlg::WheelStep(short delta, CPoint screenPoint)
{
	if(!delta || !::IsWindow(m_hWnd))
		return false;
	CPoint client = screenPoint;
	ScreenToClient(&client);
	CWnd *child = ChildWindowFromPoint(client, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
	if(child == nullptr || child->m_hWnd == m_hWnd)
		return false;
	const UINT id = child->GetDlgCtrlID();
	const int step = delta > 0 ? 1 : -1;
	if(id >= IDC_FT_SEQGRAPH && id < IDC_FT_SEQGRAPH + static_cast<UINT>(SEQ_COUNT))
		return m_graphs[id - IDC_FT_SEQGRAPH].WheelStep(delta, screenPoint);
	if(id == IDC_FT_N163GRAPH)
		return m_n163Graph.WheelStep(delta, screenPoint);
	if(id == IDC_FT_FDSWAVE)
		return m_fdsWaveGraph.WheelStep(delta, screenPoint);
	if(id == IDC_FT_FDSMOD)
		return m_fdsModGraph.WheelStep(delta, screenPoint);

	struct Field { UINT id; int low, high, step; };
	static constexpr Field fields[] =
	{
		{IDC_FT_N163SIZE, 4, N163MaxWaveSize, 4}, {IDC_FT_N163POS, 0, 255, 1}, {IDC_FT_N163COUNT, 1, N163MaxWaveCount, 1},
		{IDC_FT_FDSSPEED, 0, 4095, 1}, {IDC_FT_FDSDEPTH, 0, 63, 1}, {IDC_FT_FDSDELAY, 0, 255, 1},
	};
	for(const auto &f : fields)
	{
		if(f.id != id)
			continue;
		const int value = std::clamp(static_cast<int>(GetDlgItemInt(id, nullptr, FALSE)) + step * f.step, f.low, f.high);
		SetDlgItemInt(id, value, FALSE);
		Commit();
		return true;
	}
	return false;
}

OPENMPT_NAMESPACE_END
