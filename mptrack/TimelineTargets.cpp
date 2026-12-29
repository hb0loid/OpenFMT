/*
 * TimelineTargets.cpp
 * -------------------
 * Purpose: Timeline window: what automation graphs can control and the dialog that chooses it.
 * Authors: OpenFMT contributors
 */

#include "stdafx.h"
#include "TimelineWnd.h"
#include "TimelineDraw.h"
#include "DarkUI.h"
#include "DialogBase.h"
#include "HighDPISupport.h"
#include "Lang.h"
#include "Moddoc.h"
#include "resource.h"
#include "../soundlib/Sndfile.h"
#include "../soundlib/plugins/PlugInterface.h"

#include <algorithm>

OPENMPT_NAMESPACE_BEGIN

using Timeline::TargetType;

namespace
{
enum class Group { Song, Touched, Tracks, Instruments, Effects, Channels };

struct TargetItem
{
	Timeline::Target target;
	CString name;
	bool used = false;  // такой граф уже есть
};

// Дорожка, инструмент, эффект — и всё, что у него можно менять.
struct TargetObject
{
	Group group = Group::Song;
	CString name;
	std::vector<TargetItem> items;
};

// Слева — чем управлять, справа — что именно менять.
class TargetDialog : public DialogBase
{
public:
	TargetDialog(CWnd *parent, std::vector<TargetObject> objects, bool samples, const Timeline::Target &selected)
		: DialogBase{IDD_TIMELINE_TARGET, parent}, m_target{selected}, m_objects{std::move(objects)}, m_samples{samples} { }

	Timeline::Target m_target;

protected:
	// Строка списка объектов: первая в группе несёт над собой её название.
	struct Row
	{
		size_t object = 0;
		bool first = false;
	};

	BOOL OnInitDialog() override
	{
		DialogBase::OnInitDialog();
		m_list.SubclassDlgItem(IDC_LIST1, this);
		m_params.SubclassDlgItem(IDC_LIST2, this);
		m_params.SetItemHeight(0, RowHeight());
		for(size_t i = m_objects.size(); i--;)
			for(const auto &item : m_objects[i].items)
				if(item.target == m_target)
					m_wanted = i;
		Fill();
		GetDlgItem(IDC_EDIT1)->SetFocus();
		return FALSE;
	}

	int RowHeight() const { return HighDPISupport::ScalePixels(18, m_hWnd); }
	CString GroupName(Group group) const
	{
		switch(group)
		{
		case Group::Touched: return Lang::Tr(_T("Last Touched"));
		case Group::Tracks: return Lang::Tr(_T("Tracks"));
		case Group::Instruments: return Lang::Tr(m_samples ? _T("Samples") : _T("Instruments"));
		case Group::Effects: return Lang::Tr(_T("Effects"));
		case Group::Channels: return Lang::Tr(_T("Pattern Channels"));
		default: return Lang::Tr(_T("Song"));
		}
	}

	bool Matches(const TargetObject &object, const TargetItem &item) const { return m_search.Finds(GroupName(object.group) + _T(" ") + object.name + _T(" ") + item.name); }

	void Fill()
	{
		CString text;
		GetDlgItemText(IDC_EDIT1, text);
		m_search = TimelineDraw::Search{text};
		m_rows.clear();
		for(size_t i = 0; i < m_objects.size(); i++)
		{
			const auto &object = m_objects[i];
			if(std::any_of(object.items.begin(), object.items.end(), [&](const auto &item) { return Matches(object, item); }))
				m_rows.push_back({i, object.group != Group::Song && (m_rows.empty() || m_objects[m_rows.back().object].group != object.group)});
		}
		m_list.SetRedraw(FALSE);
		m_list.ResetContent();
		int select = 0;
		for(size_t i = 0; i < m_rows.size(); i++)
		{
			m_list.AddString(m_objects[m_rows[i].object].name);
			if(m_rows[i].object == m_wanted)
				select = static_cast<int>(i);
		}
		m_list.SetCurSel(select);
		// Название группы над первой строкой тоже должно быть видно.
		m_list.SetTopIndex(std::max(0, select - 6));
		m_list.SetRedraw(TRUE);
		m_list.Invalidate();
		FillParams();
	}

	enum class Param { Same, First, Last };
	void FillParams(Param param = Param::Same)
	{
		// У другой дорожки остаётся выбранным то же самое: громкость у одной — громкость и у другой.
		CString name;
		if(const int current = m_params.GetCurSel(); current >= 0)
			name = m_objects[m_object].items[m_params.GetItemData(current)].name;
		m_params.SetRedraw(FALSE);
		m_params.ResetContent();
		const int row = m_list.GetCurSel();
		int same = -1, original = 0;
		if(row >= 0 && row < static_cast<int>(m_rows.size()))
		{
			m_object = m_rows[row].object;
			const auto &object = m_objects[m_object];
			m_params.InitStorage(static_cast<int>(object.items.size()), 64);
			for(size_t i = 0; i < object.items.size(); i++)
			{
				if(!Matches(object, object.items[i]))
					continue;
				const int added = m_params.AddString(object.items[i].name);
				m_params.SetItemData(added, i);
				if(object.items[i].target == m_target)
					original = added;
				if(object.items[i].name == name)
					same = added;
			}
		}
		m_params.SetCurSel(param == Param::First ? 0 : param == Param::Last ? m_params.GetCount() - 1 : same >= 0 ? same : original);
		m_params.SetRedraw(TRUE);
		m_params.Invalidate();
		GetDlgItem(IDOK)->EnableWindow(m_params.GetCount() > 0);
	}

	void OnOK() override
	{
		const int row = m_params.GetCurSel();
		if(row < 0)
			return;
		m_target = m_objects[m_object].items[m_params.GetItemData(row)].target;
		DialogBase::OnOK();
	}

	BOOL PreTranslateMessage(MSG *msg) override
	{
		if(msg->message == WM_KEYDOWN && msg->hwnd != m_list.m_hWnd)
		{
			// Стрелки ходят по правому списку и из поля поиска, а с его края — к соседу слева.
			const int row = m_params.GetCurSel(), last = m_params.GetCount() - 1, object = m_list.GetCurSel();
			const bool up = msg->wParam == VK_UP, down = msg->wParam == VK_DOWN;
			if((up && row <= 0 && object > 0) || (down && row >= last && object + 1 < m_list.GetCount()))
			{
				m_list.SetCurSel(object + (down ? 1 : -1));
				FillParams(up ? Param::Last : Param::First);
				m_wanted = m_object;
				return TRUE;
			}
			if((up || down || msg->wParam == VK_PRIOR || msg->wParam == VK_NEXT) && msg->hwnd != m_params.m_hWnd)
			{
				m_params.SendMessage(WM_KEYDOWN, msg->wParam, msg->lParam);
				return TRUE;
			}
		}
		if(msg->message == WM_KEYDOWN && ((msg->wParam == VK_RIGHT && msg->hwnd == m_list.m_hWnd) || (msg->wParam == VK_LEFT && msg->hwnd == m_params.m_hWnd)))
		{
			(msg->wParam == VK_RIGHT ? m_params : m_list).SetFocus();
			return TRUE;
		}
		return DialogBase::PreTranslateMessage(msg);
	}

	void OnMeasureItem(int id, LPMEASUREITEMSTRUCT measure)
	{
		const bool titled = id == IDC_LIST1 && measure->itemID < m_rows.size() && m_rows[measure->itemID].first;
		measure->itemHeight = RowHeight() + (titled ? RowHeight() + RowHeight() / 3 : 0);
	}

	void OnDrawItem(int id, LPDRAWITEMSTRUCT draw)
	{
		CDC &dc = *CDC::FromHandle(draw->hDC);
		CRect r = draw->rcItem;
		const COLORREF back = DarkUI::Color(COLOR_WINDOW), dim = DarkUI::Color(COLOR_GRAYTEXT);
		dc.FillSolidRect(r, back);
		const bool left = id == IDC_LIST1;
		if(draw->itemID == UINT_MAX || (left && draw->itemID >= m_rows.size()))
			return;
		const auto &object = m_objects[left ? m_rows[draw->itemID].object : m_object];
		const size_t index = left ? 0 : static_cast<size_t>(draw->itemData);
		if(index >= object.items.size())
			return;
		const int pad = HighDPISupport::ScalePixels(6, m_hWnd), mode = dc.SetBkMode(TRANSPARENT);
		if(left && m_rows[draw->itemID].first)
		{
			CRect title(r.left + pad, r.top, r.right - pad, r.bottom - RowHeight());
			title.top = title.bottom - RowHeight();
			dc.SetTextColor(dim);
			dc.DrawText(GroupName(object.group), title, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
			dc.FillSolidRect(title.left, title.bottom - 1, title.Width(), 1, DarkUI::Color(COLOR_BTNSHADOW));
			r.top = title.bottom;
			dc.SetBkMode(TRANSPARENT);
		}
		const bool selected = (draw->itemState & ODS_SELECTED) != 0;
		if(selected)
			dc.FillSolidRect(r, DarkUI::Color(COLOR_HIGHLIGHT));
		dc.SetBkMode(TRANSPARENT);
		CRect text(r.left + pad * (left ? 2 : 1), r.top, r.right - pad, r.bottom);
		const COLORREF ink = DarkUI::Color(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
		// Чем уже управляет какой-то граф.
		if(left ? std::any_of(object.items.begin(), object.items.end(), [](const auto &item) { return item.used; }) : object.items[index].used)
		{
			const CString mark = left ? CString(_T("\u2022")) : Lang::Tr(_T("has a graph"));
			const int width = dc.GetTextExtent(mark).cx;
			dc.SetTextColor(selected ? ink : dim);
			dc.DrawText(mark, CRect(text.right - width, text.top, text.right, text.bottom), DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
			text.right -= width + pad;
		}
		dc.SetTextColor(ink);
		dc.DrawText(left ? object.name : object.items[index].name, text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
		dc.SetBkMode(mode);
	}

	void OnDPIChanged() override
	{
		DialogBase::OnDPIChanged();
		m_params.SetItemHeight(0, RowHeight());
		Fill();
	}

	afx_msg void OnFilter() { Fill(); }
	afx_msg void OnObject()
	{
		FillParams();
		m_wanted = m_object;
	}
	afx_msg void OnPick() { OnOK(); }
	DECLARE_MESSAGE_MAP()

	std::vector<TargetObject> m_objects;
	std::vector<Row> m_rows;
	TimelineDraw::Search m_search;
	size_t m_object = 0;  // чьи параметры справа
	size_t m_wanted = 0;  // выбран не поиском, а рукой: вернётся, когда поиск очистят
	bool m_samples;
	CListBox m_list, m_params;
};

BEGIN_MESSAGE_MAP(TargetDialog, DialogBase)
	ON_WM_MEASUREITEM()
	ON_WM_DRAWITEM()
	ON_EN_CHANGE(IDC_EDIT1, &TargetDialog::OnFilter)
	ON_LBN_SELCHANGE(IDC_LIST1, &TargetDialog::OnObject)
	ON_LBN_DBLCLK(IDC_LIST2, &TargetDialog::OnPick)
END_MESSAGE_MAP()
}  // namespace


// Инструмент или сэмпл цели.
const ModSample *CTimelineWnd::TargetSample(uint16 index) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	SAMPLEINDEX sample = index;
	if(sndFile.GetNumInstruments())
	{
		const ModInstrument *ins = index <= sndFile.GetNumInstruments() ? sndFile.Instruments[index] : nullptr;
		sample = ins ? ins->Keyboard[NOTE_MIDDLEC - NOTE_MIN] : SAMPLEINDEX(0);
	}
	return (sample >= 1 && sample <= sndFile.GetNumSamples()) ? &sndFile.GetSample(sample) : nullptr;
}


bool CTimelineWnd::TargetExists(const Timeline::Target &target) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	if(target.type == TargetType::Tempo || target.type == TargetType::MasterVolume)
		return true;
	if(target.IsPlugin())
	{
		const auto *plugin = target.index < MAX_MIXPLUGINS ? sndFile.m_MixPlugins[target.index].pMixPlugin : nullptr;
		return plugin && (target.type != TargetType::PluginParam || target.param < static_cast<uint32>(plugin->GetNumParameters()));
	}
	if(target.IsChannel())
		return target.index < sndFile.GetNumChannels();
	if(target.IsTrack())
		return target.index < Data().tracks.size();
	if(target.IsInstrument())
	{
		const int count = sndFile.GetNumInstruments() ? sndFile.GetNumInstruments() : sndFile.GetNumSamples();
		if(target.index < 1 || target.index > count)
			return false;
		if(target.type != TargetType::FMLevel && !target.IsLfo())
			return true;
		const auto *sample = TargetSample(target.index);
		if(target.IsLfo())
			return sample && Timeline::FMLfoOf(*sample, target.type).value >= 0;
		return sample && Timeline::FMLevel(*sample, target.param) >= 0;
	}
	return false;
}


// Чем управляет граф: дорожка, инструмент, эффект или канал.
CString CTimelineWnd::TargetObjectName(const Timeline::Target &target) const
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	CString name;
	if(target.IsPlugin())
	{
		name.Format(_T("FX%d"), target.index + 1);
		if(target.index < MAX_MIXPLUGINS && sndFile.m_MixPlugins[target.index].IsValidPlugin())
			name += _T(" ") + mpt::ToCString(sndFile.m_MixPlugins[target.index].GetName());
		return name;
	}
	if(target.IsChannel())
	{
		name.Format(_T("Channel %d"), target.index + 1);
		name = Lang::Tr(name);
		if(target.index < sndFile.GetNumChannels() && !sndFile.ChnSettings[target.index].szName.empty())
			name += _T(" (") + mpt::ToCString(sndFile.GetCharsetInternal(), sndFile.ChnSettings[target.index].szName) + _T(")");
		return name;
	}
	if(target.IsInstrument())
		return InstrumentName(target.index);
	if(target.IsTrack())
		return TrackName(target.index);
	return Lang::Tr(_T("Song"));
}


// Что именно он меняет.
CString CTimelineWnd::TargetParamName(const Timeline::Target &target) const
{
	switch(target.type)
	{
	case TargetType::Tempo: return Lang::Tr(_T("Tempo"));
	case TargetType::MasterVolume: return Lang::Tr(_T("Master Volume"));
	case TargetType::PluginVolume:
	case TargetType::ChannelVolume:
	case TargetType::TrackVolume:
	case TargetType::InstrumentVolume: return Lang::Tr(_T("Volume"));
	case TargetType::PluginPan:
	case TargetType::ChannelPan:
	case TargetType::TrackPan:
	case TargetType::InstrumentPan: return Lang::Tr(_T("Panning"));
	case TargetType::InstrumentCutoff: return Lang::Tr(_T("Filter Cutoff"));
	case TargetType::InstrumentResonance: return Lang::Tr(_T("Filter Resonance"));
	case TargetType::PluginMix: return Lang::Tr(_T("Dry / Wet"));
	case TargetType::FMVibrato: return Lang::Tr(_T("Vibrato (LFO)"));
	case TargetType::FMTremolo: return Lang::Tr(_T("Tremolo (LFO)"));
	case TargetType::FMLfoSpeed: return Lang::Tr(_T("LFO Speed"));
	case TargetType::FMLevel: return Lang::Tr(MPT_CFORMAT("Operator {} Level")(target.param + 1));
	case TargetType::PluginParam:
		{
			IMixPlugin *plugin = target.index < MAX_MIXPLUGINS ? m_doc.GetSoundFile().m_MixPlugins[target.index].pMixPlugin : nullptr;
			if(plugin && target.param < static_cast<uint32>(plugin->GetNumParameters()))
				return plugin->GetFormattedParamName(target.param);
			return Lang::Tr(MPT_CFORMAT("Parameter {}")(target.param));
		}
	default: return Lang::Tr(_T("(removed)"));
	}
}


CString CTimelineWnd::TargetName(const Timeline::Target &target) const
{
	if(target.IsPlugin() || target.IsChannel() || target.IsInstrument() || target.IsTrack())
		return TargetObjectName(target) + _T(": ") + TargetParamName(target);
	return TargetParamName(target);
}


// Дорожку, на которой граф создают, тоже можно выбрать, даже если она ещё пустая.
bool CTimelineWnd::ChooseTarget(Timeline::Target &target, int track)
{
	const CSoundFile &sndFile = m_doc.GetSoundFile();
	const bool samples = !sndFile.GetNumInstruments();
	std::vector<TargetObject> objects;
	const auto add = [&](Group group, const std::vector<Timeline::Target> &targets)
	{
		if(targets.empty())
			return;
		TargetObject object;
		object.group = group;
		object.name = TargetObjectName(targets.front());
		for(const auto &t : targets)
			object.items.push_back({t, TargetParamName(t), std::any_of(Data().parts.begin(), Data().parts.end(), [&](const auto &part) { return part.IsGraph() && part.target == t; })});
		objects.push_back(std::move(object));
	};
	{
		CWaitCursor wait;
		add(Group::Song, {{TargetType::Tempo}, {TargetType::MasterVolume}});
		const auto [slot, param] = m_doc.TouchedParam();
		if(const Timeline::Target touched{TargetType::PluginParam, static_cast<uint16>(slot), param}; slot != PLUGINDEX_INVALID && TargetExists(touched))
			add(Group::Touched, {touched});
		for(int i = 0; i < std::max(static_cast<int>(Data().tracks.size()), track + 1); i++)
			add(Group::Tracks, {{TargetType::TrackVolume, static_cast<uint16>(i)}, {TargetType::TrackPan, static_cast<uint16>(i)}});
		const int count = samples ? sndFile.GetNumSamples() : sndFile.GetNumInstruments();
		for(int i = 1; i <= count; i++)
		{
			const uint16 index = static_cast<uint16>(i);
			const auto *sample = TargetSample(index);
			if(samples ? (!sample || (!sample->HasSampleData() && !sample->uFlags[CHN_ADLIB])) : !sndFile.Instruments[i])
				continue;
			std::vector<Timeline::Target> targets{{TargetType::InstrumentVolume, index}, {TargetType::InstrumentPan, index}};
			if(sample && sample->HasSampleData())
			{
				targets.push_back({TargetType::InstrumentCutoff, index});
				targets.push_back({TargetType::InstrumentResonance, index});
			}
			for(uint32 op = 0; sample && op < 8; op++)
				if(const Timeline::Target level{TargetType::FMLevel, index, op}; TargetExists(level))
					targets.push_back(level);
			for(const auto type : {TargetType::FMVibrato, TargetType::FMTremolo, TargetType::FMLfoSpeed})
				if(const Timeline::Target lfo{type, index}; TargetExists(lfo))
					targets.push_back(lfo);
			add(Group::Instruments, targets);
		}
		for(PLUGINDEX i = 0; i < MAX_MIXPLUGINS; i++)
		{
			IMixPlugin *plugin = sndFile.m_MixPlugins[i].pMixPlugin;
			if(!plugin)
				continue;
			std::vector<Timeline::Target> targets{{TargetType::PluginVolume, i}, {TargetType::PluginPan, i}, {TargetType::PluginMix, i}};
			for(PlugParamIndex p = 0; p < static_cast<PlugParamIndex>(plugin->GetNumParameters()); p++)
				targets.push_back({TargetType::PluginParam, i, p});
			add(Group::Effects, targets);
		}
		// Песне без паттернов каналы ни к чему, пока паттерны не лежат на дорожках.
		if(!Free() || std::any_of(Data().parts.begin(), Data().parts.end(), [](const auto &part) { return part.IsPattern(); }) || target.IsChannel())
			for(CHANNELINDEX i = 0; i < sndFile.GetNumChannels(); i++)
				add(Group::Channels, {{TargetType::ChannelVolume, i}, {TargetType::ChannelPan, i}});
	}
	TargetDialog dialog(this, std::move(objects), samples, target);
	if(dialog.DoModal() != IDOK)
		return false;
	target = dialog.m_target;
	return true;
}


OPENMPT_NAMESPACE_END
