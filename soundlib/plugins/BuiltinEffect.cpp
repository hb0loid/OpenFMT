/*
 * BuiltinEffect.cpp
 * -----------------
 * Purpose: Common base of OpenFMT's built-in effects: parameters, file chunk, plugin plumbing.
 * Notes  : (currently none)
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#include "stdafx.h"

#include "BuiltinEffect.h"
#include "../Sndfile.h"
#ifdef MODPLUG_TRACKER
#include "../../mptrack/plugins/BuiltinEffectEditor.h"
#endif // MODPLUG_TRACKER

OPENMPT_NAMESPACE_BEGIN

BuiltinEffect::BuiltinEffect(VSTPluginLib &factory, CSoundFile &sndFile, SNDMIXPLUGIN &mixStruct, const char (&id)[5], const ParamInfo *params, size_t numParams)
	: IMixPlugin(factory, sndFile, mixStruct)
	, m_info(params)
	, m_sampleRate(sndFile.GetSampleRate())
{
	memcpy(m_id, id, 4);
	m_uid = static_cast<uint8>(id[0]) | (static_cast<uint8>(id[1]) << 8) | (static_cast<uint8>(id[2]) << 16) | (static_cast<uint32>(static_cast<uint8>(id[3])) << 24);
	m_param.resize(numParams);
	for(size_t i = 0; i < numParams; i++)
		m_param[i] = params[i].defaultValue;
	m_mixBuffer.Initialize(2, 2);
}


void BuiltinEffect::Process(float *pOutL, float *pOutR, uint32 numFrames)
{
	if(m_sampleRate != m_SndFile.GetSampleRate())
	{
		m_sampleRate = m_SndFile.GetSampleRate();
		Update();
		Reset();
	}
	ProcessFrames(m_mixBuffer.GetInputBuffer(0), m_mixBuffer.GetInputBuffer(1), m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), numFrames);
	ProcessMixOps(pOutL, pOutR, m_mixBuffer.GetOutputBuffer(0), m_mixBuffer.GetOutputBuffer(1), numFrames);
}


PlugParamValue BuiltinEffect::GetParameter(PlugParamIndex index)
{
	return index < m_param.size() ? m_param[index] : 0.0f;
}


void BuiltinEffect::SetParameter(PlugParamIndex index, PlugParamValue value, PlayState *, CHANNELINDEX)
{
	if(index < m_param.size())
	{
		m_param[index] = mpt::safe_clamp(value, 0.0f, 1.0f);
		Update();
	}
}


bool BuiltinEffect::ReadChunk(mpt::const_byte_span data)
{
	if(data.size() < 4 || memcmp(data.data(), m_id, 4))
		return false;
	// Older presets can omit parameters added in a newer version.
	const size_t count = std::min(m_param.size(), (data.size() - 4) / sizeof(float));
	for(size_t i = 0; i < count; i++)
	{
		float v;
		memcpy(&v, data.data() + 4 + i * sizeof(float), sizeof(float));
		m_param[i] = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : m_info[i].defaultValue;
	}
	for(size_t i = count; i < m_param.size(); i++)
		m_param[i] = m_info[i].defaultValue;
	if(count < m_param.size())
		Upgrade(m_param, count);
	Update();
	return true;
}


void BuiltinEffect::SetAll(const std::vector<float> &values)
{
	for(size_t i = 0; i < std::min(m_param.size(), values.size()); i++)
		m_param[i] = std::clamp(values[i], 0.0f, 1.0f);
	Update();
}


IMixPlugin::ChunkData BuiltinEffect::GetChunk(bool)
{
	m_chunk.resize(4 + m_param.size() * sizeof(float));
	memcpy(m_chunk.data(), m_id, 4);
	memcpy(m_chunk.data() + 4, m_param.data(), m_param.size() * sizeof(float));
	return ChunkData(m_chunk.data(), m_chunk.size());
}


void BuiltinEffect::SetChunk(const ChunkData &chunk, bool)
{
	ReadChunk(chunk);
}


void BuiltinEffect::SaveAllParameters()
{
	m_pMixStruct->defaultProgram = -1;
	const auto chunk = GetChunk(false);
	try
	{
		m_pMixStruct->pluginData.assign(chunk.begin(), chunk.end());
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
		m_pMixStruct->pluginData.clear();
	}
}


void BuiltinEffect::RestoreAllParameters(int32 program)
{
	if(!ReadChunk(mpt::as_span(m_pMixStruct->pluginData)))
		IMixPlugin::RestoreAllParameters(program);
	Update();
}


void BuiltinEffect::Resume()
{
	m_isResumed = true;
	m_sampleRate = m_SndFile.GetSampleRate();
	Update();
	Reset();
}


#ifdef MODPLUG_TRACKER

CString BuiltinEffect::GetParamName(PlugParamIndex param)
{
	return param < m_param.size() ? mpt::ToCString(mpt::Charset::ASCII, m_info[param].name) : CString();
}


CString BuiltinEffect::GetParamLabel(PlugParamIndex param)
{
	return param < m_param.size() ? mpt::ToCString(mpt::Charset::ASCII, m_info[param].label) : CString();
}


CString BuiltinEffect::GetParamDisplay(PlugParamIndex param)
{
	return param < m_param.size() ? Display(param) : CString();
}


CAbstractVstEditor *BuiltinEffect::OpenEditor()
{
	try
	{
		return new BuiltinEffectEditor(*this, *this);
	} catch(mpt::out_of_memory e)
	{
		mpt::delete_out_of_memory(e);
		return nullptr;
	}
}


std::vector<BuiltinEffect::EditorGroup> BuiltinEffect::EditorGroups() const
{
	EditorGroup all{"", {}};
	for(PlugParamIndex i = 0; i < m_param.size(); i++)
		all.params.push_back(i);
	return {all};
}


bool BuiltinEffect::IsBipolar(PlugParamIndex param) const
{
	return param < m_param.size() && m_info[param].defaultValue == 0.5f && !strcmp(m_info[param].label, "dB");
}


CString BuiltinEffect::Display(PlugParamIndex param)
{
	CString s;
	s.Format(_T("%d"), mpt::saturate_round<int>(m_param[param] * 100.0f));
	return s;
}

#endif // MODPLUG_TRACKER

OPENMPT_NAMESPACE_END
