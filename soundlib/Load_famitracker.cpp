/*
 * Load_famitracker.cpp
 * --------------------
 * Purpose: FamiTracker (.ftm), 0CC-FamiTracker (.0cc) and Dn-FamiTracker (.dnm) import.
 * Notes  : Чтение — как CFamiTrackerDoc::OpenDocumentNew в Dn-FamiTracker
 *          0.5.0.2 (сверено построчно с его текстовой выгрузкой на 38 модулях).
 *          Ноты, инструменты и эффекты ложатся в обычные узоры OpenMPT, а
 *          играет их драйвер FamiTracker (FamiTracker.h): у FT период канала
 *          меняют и макросы, и эффекты, и движок OpenMPT так не умеет.
 * Authors: OpenFMT
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "stdafx.h"
#include "Loaders.h"
#include "FamiTracker.h"

#include <map>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr char FTMagic[] = "FamiTracker Module";
constexpr char DnMagic[] = "Dn-FamiTracker Module";

constexpr uint8 SndChipVRC6 = 1, SndChipVRC7 = 2, SndChipFDS = 4, SndChipMMC5 = 8, SndChipN163 = 16, SndChipS5B = 32;

struct FTCell
{
	int8 note = 0, octave = 0;
	uint8 instrument = FamiTracker::MaxInstruments;
	int8 vol = FamiTracker::MaxVolume;
	std::array<uint8, 4> fx{}, param{};
};

struct FTTrack
{
	std::string name;
	int speed = 6, tempo = 150, rows = 64;
	bool groove = false;
	std::vector<std::vector<uint8>> frames;
	std::vector<uint8> columns;
	std::map<std::tuple<int, int, int>, FTCell> cells;  // канал, узор, строка
};

struct FTSeqKey
{
	int chip, type, index;
	bool operator<(const FTSeqKey &o) const { return std::tie(chip, type, index) < std::tie(o.chip, o.type, o.index); }
};

struct FTInst
{
	uint8 type = 0;
	std::array<int, 5> seq{-1, -1, -1, -1, -1};
	std::array<std::array<FamiTracker::DPCMKey, 12>, 8> keys{};
	int waveSize = 32, wavePos = 0;
	std::vector<std::array<int8, FamiTracker::N163MaxWaveSize>> waves;
	std::array<int8, 64> fdsWave{};
	std::array<int8, 32> fdsMod{};
	int modSpeed = 0, modDepth = 0, modDelay = 0;
	std::array<std::shared_ptr<FamiTracker::Sequence>, 3> fdsSeq;
	int vrc7Patch = 0;
	std::array<uint8, 8> vrc7Regs{};
	std::string name;
};

struct FTModule
{
	bool dn = false;
	uint32 version = 0;
	std::string title, author, copyright, comment;
	uint8 expansion = 0;
	uint32 channels = 5;
	int machine = 0, engineSpeed = 0, vibrato = 0, split = 32, n163 = 0;
	std::vector<FTTrack> tracks;
	std::map<FTSeqKey, std::shared_ptr<FamiTracker::Sequence>> seqs;
	std::map<int, FTInst> insts;
	std::map<int, std::shared_ptr<FamiTracker::DSample>> samples;
	std::array<std::vector<uint8>, 32> grooves;
	bool externalOPLL = false;
	std::array<uint8, 19 * 8> opllPatches{};

	FTTrack &Track(size_t t)
	{
		while(tracks.size() <= t)
		{
			tracks.emplace_back();
			tracks.back().columns.assign(channels, 0);
		}
		return tracks[t];
	}

	// Канал по номеру: 2A03, VRC6, MMC5, N163, FDS, VRC7, S5B.
	uint8 ChipOf(uint32 ch) const
	{
		std::vector<uint8> order(5, 0);
		if(expansion & SndChipVRC6) order.insert(order.end(), 3, SndChipVRC6);
		if(expansion & SndChipMMC5) order.insert(order.end(), 2, SndChipMMC5);
		if(expansion & SndChipN163) order.insert(order.end(), n163, SndChipN163);
		if(expansion & SndChipFDS) order.push_back(SndChipFDS);
		if(expansion & SndChipVRC7) order.insert(order.end(), 6, SndChipVRC7);
		if(expansion & SndChipS5B) order.insert(order.end(), 3, SndChipS5B);
		return ch < order.size() ? order[ch] : 0xFF;
	}
};

std::string ReadCString(FileReader &b)
{
	std::string s;
	b.ReadNullString(s, 65536);
	return s;
}

bool ReadSequences(FTModule &m, FileReader &b, uint32 version, int chip)
{
	const uint32 count = b.ReadUint32LE();
	if(chip == FamiTracker::INST_2A03 && version < 3)
		return false;
	std::vector<std::pair<int, int>> order;
	for(uint32 i = 0; i < count && b.CanRead(9); i++)
	{
		const int index = b.ReadInt32LE(), type = b.ReadInt32LE();
		const uint8 n = b.ReadUint8();
		if(index < 0 || index >= 128 || type < 0 || type >= 5)
			return false;
		auto seq = std::make_shared<FamiTracker::Sequence>();
		seq->loop = b.ReadInt32LE();
		if(chip == FamiTracker::INST_2A03 && seq->loop == n)
			seq->loop = -1;
		if(chip == FamiTracker::INST_N163 || chip == FamiTracker::INST_S5B || version == 4)
		{
			seq->release = b.ReadInt32LE();
			seq->setting = b.ReadInt32LE();
		}
		for(uint8 j = 0; j < n; j++)
		{
			const int8 v = b.ReadInt8();
			if(j < 252)
				seq->items.push_back(v);
		}
		m.seqs[{chip, type, index}] = seq;
		order.emplace_back(type, index);
	}
	if(chip == FamiTracker::INST_2A03 || chip == FamiTracker::INST_VRC6)
	{
		if(version == 5)
		{
			for(int i = 0; i < 128; i++)
			{
				for(int j = 0; j < 5; j++)
				{
					const int release = b.ReadInt32LE(), setting = b.ReadInt32LE();
					auto it = m.seqs.find({chip, j, i});
					if(it != m.seqs.end() && !it->second->items.empty())
					{
						it->second->release = release;
						it->second->setting = setting;
					}
				}
			}
		} else if(version >= 6)
		{
			for(const auto &[type, index] : order)
			{
				auto &seq = m.seqs[{chip, type, index}];
				seq->release = b.ReadInt32LE();
				seq->setting = b.ReadInt32LE();
			}
		}
	}
	return true;
}

bool ReadInstruments(FTModule &m, FileReader &b, uint32 version)
{
	const uint32 count = b.ReadUint32LE();
	for(uint32 i = 0; i < count; i++)
	{
		const int index = b.ReadInt32LE();
		FTInst inst;
		inst.type = b.ReadUint8();
		if(index < 0 || index >= FamiTracker::MaxInstruments)
			return false;
		const bool seqInst = inst.type == FamiTracker::INST_2A03 || inst.type == FamiTracker::INST_VRC6
			|| inst.type == FamiTracker::INST_N163 || inst.type == FamiTracker::INST_S5B;
		if(seqInst)
		{
			b.Skip(4);  // число макросов: читаются всегда пять
			for(int k = 0; k < 5; k++)
			{
				const int8 enable = b.ReadInt8();
				const uint8 idx = b.ReadUint8();
				inst.seq[k] = enable ? idx : -1;
			}
		}
		if(inst.type == FamiTracker::INST_2A03)
		{
			const int octaves = (version == 1) ? 6 : 8;
			const auto assignment = [&](int octave, int note)
			{
				int idx = b.ReadInt8();
				if(idx > 64)
					idx = 0;
				const int8 pitch = b.ReadInt8();
				int8 delta = -1;
				if(version > 5)
				{
					delta = b.ReadInt8();
					if(delta < -1)
						delta = -1;
				}
				if(octave >= 0 && octave < 8 && note >= 0 && note < 12)
					inst.keys[octave][note] = {static_cast<uint8>(std::max(idx, 0)), static_cast<uint8>(pitch & 0x8F), delta};
			};
			if(version >= 7)
			{
				const uint32 n = b.ReadUint32LE();
				for(uint32 k = 0; k < n; k++)
				{
					const int note = b.ReadInt8();
					assignment(note / 12, note % 12);
				}
			} else
			{
				for(int o = 0; o < octaves; o++)
					for(int n = 0; n < 12; n++)
						assignment(o, n);
			}
		} else if(inst.type == FamiTracker::INST_N163)
		{
			const int size = b.ReadInt32LE();
			const int pos = b.ReadInt32LE();
			if(version >= 8)
				b.Skip(4);  // автоматическая позиция
			const int waves = b.ReadInt32LE();
			if(size < 4 || size > FamiTracker::N163MaxWaveSize || pos < 0 || pos >= FamiTracker::N163MaxWaveSize
			   || waves < 1 || waves > FamiTracker::N163MaxWaveCount)
				return false;
			inst.waveSize = size;
			inst.wavePos = pos;
			inst.waves.resize(waves);
			for(auto &wave : inst.waves)
				for(int j = 0; j < size; j++)
					wave[j] = b.ReadInt8();
		} else if(inst.type == FamiTracker::INST_FDS)
		{
			for(auto &v : inst.fdsWave)
				v = b.ReadInt8();
			for(auto &v : inst.fdsMod)
				v = b.ReadInt8();
			inst.modSpeed = b.ReadInt32LE();
			inst.modDepth = b.ReadInt32LE();
			inst.modDelay = b.ReadInt32LE();
			const uint32 a = b.ReadUint32LE();
			const uint32 c = b.ReadUint32LE();
			b.SkipBack(8);
			if(!(a < 256 && (c & 0xFF) != 0))
			{
				for(int k = 0; k < (version > 2 ? 3 : 2); k++)
				{
					auto seq = std::make_shared<FamiTracker::Sequence>();
					const uint8 n = b.ReadUint8();
					seq->loop = b.ReadInt32LE();
					seq->release = b.ReadInt32LE();
					seq->setting = b.ReadInt32LE();
					for(uint8 j = 0; j < n; j++)
					{
						const int8 v = b.ReadInt8();
						if(j < 252)
							seq->items.push_back(v);
					}
					inst.fdsSeq[k] = seq;
				}
			}
			// Файлы до версии 4 хранили громкость 0-15, теперь 0-31 (DoubleVolume).
			if(version <= 3 && inst.fdsSeq[0])
				for(auto &v : inst.fdsSeq[0]->items)
					v = static_cast<int8>(v * 2);
		} else if(inst.type == FamiTracker::INST_VRC7)
		{
			inst.vrc7Patch = std::clamp(b.ReadInt32LE(), int32(0), int32(15));
			for(auto &r : inst.vrc7Regs)
				r = b.ReadUint8();
		}
		const uint32 nameLength = b.ReadUint32LE();
		if(nameLength > 256)
			return false;
		b.ReadString<mpt::String::maybeNullTerminated>(inst.name, nameLength);
		m.insts[index] = inst;
	}
	return true;
}

bool ReadFTModule(FileReader &file, FTModule &m)
{
	file.Rewind();
	if(file.ReadMagic(FTMagic))
		m.dn = false;
	else if(file.Rewind(), file.ReadMagic(DnMagic))
		m.dn = true;
	else
		return false;
	m.version = file.ReadUint32LE();
	if(m.version < 0x0200 || m.version > 0x0450)
		return false;
	if(m.version < 0x0210)
		m.Track(0);
	while(file.CanRead(24))
	{
		char id[16];
		file.ReadArray(id);
		if(!memcmp(id, "END", 3))
			break;
		const uint32 version = file.ReadUint32LE(), size = file.ReadUint32LE();
		if(!file.CanRead(size))
			return false;
		FileReader b = file.ReadChunk(size);
		const std::string name(id, strnlen(id, 16));
		if(name == "PARAMS")
		{
			if(version == 1)
				m.Track(0).speed = b.ReadInt32LE();
			else
				m.expansion = b.ReadUint8();
			m.channels = b.ReadUint32LE();
			if(m.channels < 1 || m.channels > 28)
				return false;
			for(auto &t : m.tracks)
				t.columns.resize(m.channels);
			m.machine = b.ReadInt32LE();
			if(version >= 7)
			{
				const int rateType = b.ReadInt32LE(), rate = b.ReadInt32LE();
				m.engineSpeed = (rateType == 1 && rate) ? static_cast<int>(1000000. / rate + .5) : 0;
			} else
			{
				m.engineSpeed = b.ReadInt32LE();
			}
			m.vibrato = version > 2 ? b.ReadInt32LE() : 0;
			if(version >= 9)
				b.Skip(4);
			if(version > 3 && version <= 6)
				b.Skip(8);
			if(m.channels == 5)
				m.expansion = 0;
			m.n163 = (version >= 5 && (m.expansion & SndChipN163)) ? b.ReadInt32LE() : 0;
			m.split = version >= 6 ? b.ReadInt32LE() : 21;
		} else if(name == "PARAMS_EMU")
		{
			// ReadBlock_ParamsEmu: VRC7 как внешний YM2413 со своими 19 патчами.
			m.externalOPLL = b.ReadUint32LE() != 0;
			if(m.externalOPLL)
			{
				for(int i = 0; i < 19; i++)
				{
					for(int j = 0; j < 8; j++)
						m.opllPatches[i * 8 + j] = (i == 0) ? 0 : b.ReadUint8();
					if(i == 0)
						b.Skip(8);
					ReadCString(b);
				}
			}
		} else if(name == "INFO")
		{
			b.ReadString<mpt::String::maybeNullTerminated>(m.title, 32);
			b.ReadString<mpt::String::maybeNullTerminated>(m.author, 32);
			b.ReadString<mpt::String::maybeNullTerminated>(m.copyright, 32);
		} else if(name == "HEADER")
		{
			if(version == 1)
			{
				auto &t = m.Track(0);
				for(uint32 ch = 0; ch < m.channels; ch++)
				{
					b.Skip(1);
					t.columns[ch] = b.ReadUint8();
				}
			} else
			{
				const int count = b.ReadUint8() + 1;
				for(int i = 0; i < count; i++)
					m.Track(i);
				if(version >= 3)
					for(int i = 0; i < count; i++)
						m.tracks[i].name = ReadCString(b);
				for(uint32 ch = 0; ch < m.channels; ch++)
				{
					b.Skip(1);
					for(int j = 0; j < count; j++)
						m.tracks[j].columns[ch] = b.ReadUint8();
				}
			}
		} else if(name == "COMMENTS")
		{
			b.Skip(4);
			m.comment = ReadCString(b);
		} else if(name == "INSTRUMENTS")
		{
			if(!ReadInstruments(m, b, version))
				return false;
		} else if(name == "SEQUENCES")
		{
			if(!ReadSequences(m, b, version, FamiTracker::INST_2A03))
				return false;
		} else if(name == "SEQUENCES_VRC6")
		{
			if(!ReadSequences(m, b, version, FamiTracker::INST_VRC6))
				return false;
		} else if(name == "SEQUENCES_N163" || name == "SEQUENCES_N106")
		{
			if(!ReadSequences(m, b, version, FamiTracker::INST_N163))
				return false;
		} else if(name == "SEQUENCES_S5B")
		{
			if(!ReadSequences(m, b, version, FamiTracker::INST_S5B))
				return false;
		} else if(name == "FRAMES")
		{
			if(version == 1)
				return false;
			for(auto &t : m.tracks)
			{
				const uint32 frames = b.ReadUint32LE();
				const int speed = b.ReadInt32LE();
				if(frames < 1 || frames > 256)
					return false;
				if(version >= 3)
				{
					t.tempo = b.ReadInt32LE();
					t.speed = speed;
				} else if(speed < 20)
				{
					t.tempo = m.machine == 0 ? 150 : 125;
					t.speed = speed;
				} else
				{
					t.tempo = speed;
					t.speed = 6;
				}
				t.rows = b.ReadInt32LE();
				if(t.rows < 1 || t.rows > 256)
					return false;
				t.frames.assign(frames, std::vector<uint8>(m.channels));
				for(auto &frame : t.frames)
					for(auto &p : frame)
						p = b.ReadUint8();
			}
		} else if(name == "PATTERNS")
		{
			if(version == 1)
				return false;
			while(b.CanRead(16))
			{
				const uint32 track = b.ReadUint32LE(), channel = b.ReadUint32LE(), pattern = b.ReadUint32LE(), items = b.ReadUint32LE();
				if(track >= m.tracks.size() || channel >= m.channels || pattern >= 256 || items > 256)
					return false;
				auto &t = m.tracks[track];
				for(uint32 i = 0; i < items; i++)
				{
					const uint32 row = (m.version == 0x0200 || version >= 6) ? b.ReadUint8() : b.ReadUint32LE();
					FTCell cell;
					cell.note = b.ReadInt8();
					cell.octave = b.ReadInt8();
					cell.instrument = b.ReadUint8();
					cell.vol = b.ReadInt8();
					const int fxCount = m.version == 0x200 ? 1 : version >= 6 ? 4 : t.columns[channel] + 1;
					for(int n = 0; n < fxCount && n < 4; n++)
					{
						const uint8 num = b.ReadUint8();
						cell.fx[n] = num;
						if(num)
						{
							cell.param[n] = b.ReadUint8();
							if(version < 3 && num == FamiTracker::EF_PORTAOFF)
							{
								cell.fx[n] = FamiTracker::EF_PORTAMENTO;
								cell.param[n] = 0;
							} else if(version < 3 && num == FamiTracker::EF_PORTAMENTO && cell.param[n] < 0xFF)
							{
								cell.param[n]++;
							}
						} else if(version < 6)
						{
							b.Skip(1);
						}
					}
					if(version == 3)
					{
						// Старые файлы: у VRC7 (как и у всех каналов после 2A03) 1xx и 2xx
						// поменяны местами, у FDS обращён Pxx.
						if((m.expansion & SndChipVRC7) && channel > 4)
						{
							for(auto &e : cell.fx)
							{
								if(e == FamiTracker::EF_PORTA_DOWN)
									e = FamiTracker::EF_PORTA_UP;
								else if(e == FamiTracker::EF_PORTA_UP)
									e = FamiTracker::EF_PORTA_DOWN;
							}
						} else if(m.ChipOf(channel) == SndChipFDS)
						{
							for(int n = 0; n < 4; n++)
								if(cell.fx[n] == FamiTracker::EF_PITCH && cell.param[n] != 0x80)
									cell.param[n] = static_cast<uint8>((0x100 - cell.param[n]) & 0xFF);
						}
					}
					if(m.ChipOf(channel) == SndChipN163)
					{
						for(auto &e : cell.fx)
							if(e == FamiTracker::EF_SAMPLE_OFFSET)
								e = FamiTracker::EF_N163_WAVE_BUFFER;
					}
					if(m.version < 0x450 || m.dn)
					{
						// Порядок эффектов FT 0.5.0+ -> порядок 0CC (EFF_CONVERSION_050).
						static constexpr std::pair<uint8, uint8> conv[] = {
							{33, 36}, {34, 37}, {35, 38}, {36, 39}, {37, 40}, {38, 41}, {39, 33}, {40, 34}, {41, 35}};
						for(auto &e : cell.fx)
						{
							for(const auto &[from, to] : conv)
							{
								if(e == from)
								{
									e = to;
									break;
								}
							}
						}
					}
					if(row < 256)
						t.cells[{static_cast<int>(channel), static_cast<int>(pattern), static_cast<int>(row)}] = cell;
				}
			}
		} else if(name == "DPCM SAMPLES")
		{
			const uint8 count = b.ReadUint8();
			for(uint8 i = 0; i < count; i++)
			{
				const uint8 index = b.ReadUint8();
				auto sample = std::make_shared<FamiTracker::DSample>();
				const uint32 nameLength = b.ReadUint32LE();
				if(nameLength > 256)
					return false;
				b.ReadString<mpt::String::maybeNullTerminated>(sample->name, nameLength);
				const uint32 size = b.ReadUint32LE();
				if(size > 0x7FFF)
					return false;
				const uint32 trueSize = size + ((1 - size) & 0x0F);
				b.ReadVector(sample->data, size);
				sample->data.resize(trueSize, 0xAA);
				m.samples[index] = sample;
			}
		} else if(name == "GROOVES")
		{
			const int count = b.ReadInt8();
			for(int i = 0; i < count; i++)
			{
				const int index = b.ReadInt8(), size = b.ReadInt8();
				std::vector<uint8> entries;
				for(int j = 0; j < size; j++)
					entries.push_back(b.ReadUint8());
				if(index >= 0 && index < 32)
					m.grooves[index] = std::move(entries);
			}
			const uint8 tracks = b.ReadUint8();
			for(uint8 i = 0; i < tracks; i++)
			{
				const int use = b.ReadInt8();
				if(i < m.tracks.size())
					m.tracks[i].groove = use == 1;
			}
		}
	}
	return !m.tracks.empty();
}


// Эффект FT -> команда OpenMPT (обратно — FamiTrackerEffect в Sndmix.cpp).
EffectCommand MPTEffect(uint8 fx)
{
	using namespace FamiTracker;
	switch(fx)
	{
	case EF_JUMP: return CMD_POSITIONJUMP;
	case EF_SKIP: return CMD_PATTERNBREAK;
	case EF_HALT: return CMD_FT_HALT;
	case EF_VOLUME: return CMD_FT_VOLUME;
	case EF_PORTAMENTO: return CMD_TONEPORTAMENTO;
	case EF_SWEEPUP: return CMD_FT_SWEEPUP;
	case EF_SWEEPDOWN: return CMD_FT_SWEEPDOWN;
	case EF_ARPEGGIO: return CMD_ARPEGGIO;
	case EF_VIBRATO: return CMD_VIBRATO;
	case EF_TREMOLO: return CMD_TREMOLO;
	case EF_PITCH: return CMD_FT_PITCH;
	case EF_DELAY: return CMD_FT_DELAY;
	case EF_DAC: return CMD_FT_DAC;
	case EF_PORTA_UP: return CMD_PORTAMENTOUP;
	case EF_PORTA_DOWN: return CMD_PORTAMENTODOWN;
	case EF_DUTY_CYCLE: return CMD_FT_DUTY;
	case EF_SAMPLE_OFFSET: return CMD_OFFSET;
	case EF_SLIDE_UP: return CMD_FT_SLIDEUP;
	case EF_SLIDE_DOWN: return CMD_FT_SLIDEDOWN;
	case EF_VOLUME_SLIDE: return CMD_VOLUMESLIDE;
	case EF_NOTE_CUT: return CMD_FT_NOTECUT;
	case EF_RETRIGGER: return CMD_RETRIG;
	case EF_DELAYED_VOLUME: return CMD_FT_DELAYVOL;
	case EF_FDS_MOD_DEPTH: return CMD_FT_SWEEPUP;
	case EF_FDS_MOD_SPEED_HI: return CMD_FT_SWEEPDOWN;
	case EF_FDS_MOD_SPEED_LO: return CMD_FT_MODSPEEDLO;
	case EF_DPCM_PITCH: return CMD_FT_DPCMPITCH;
	case EF_NOTE_RELEASE: return CMD_KEYOFF;
	case EF_GROOVE: return CMD_FT_GROOVE;
	case EF_TRANSPOSE: return CMD_FT_TRANSPOSE;
	case EF_N163_WAVE_BUFFER: return CMD_FT_DAC;
	case EF_FDS_VOLUME: return CMD_FT_VOLUME;
	case EF_FDS_MOD_BIAS: return CMD_FT_DAC;
	// Буквы 5B и VRC7 — те же H, I, J, W, что у 2A03/FDS; смысл даёт канал.
	case EF_SUNSOFT_ENV_TYPE: return CMD_FT_SWEEPUP;
	case EF_SUNSOFT_ENV_HI: return CMD_FT_SWEEPDOWN;
	case EF_SUNSOFT_ENV_LO: return CMD_FT_MODSPEEDLO;
	case EF_SUNSOFT_NOISE: return CMD_FT_DPCMPITCH;
	case EF_VRC7_PORT: return CMD_FT_SWEEPUP;
	case EF_VRC7_WRITE: return CMD_FT_SWEEPDOWN;
	case EF_PHASE_RESET: return CMD_FT_PHASERESET;
	case EF_HARMONIC: return CMD_FT_HARMONIC;
	case EF_TARGET_VOLUME_SLIDE: return CMD_FT_TARGETVOL;
	default: return CMD_NONE;
	}
}

}  // namespace


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderFamiTracker(MemoryFileReader file, const uint64 *)
{
	if(!file.CanRead(sizeof(DnMagic) - 1))
		return ProbeWantMoreData;
	if(file.ReadMagic(FTMagic))
		return ProbeSuccess;
	file.Rewind();
	if(file.ReadMagic(DnMagic))
		return ProbeSuccess;
	return ProbeFailure;
}


bool CSoundFile::ReadFamiTracker(FileReader &file, ModLoadingFlags loadFlags)
{
	file.Rewind();
	if(!file.ReadMagic(FTMagic))
	{
		file.Rewind();
		if(!file.ReadMagic(DnMagic))
			return false;
	}
	if(loadFlags == onlyVerifyHeader)
		return true;
	FTModule m;
	if(!ReadFTModule(file, m))
		return false;
	const FTTrack &track = m.tracks[0];
	const auto channels = static_cast<CHANNELINDEX>(m.channels);

	InitializeGlobals(MOD_TYPE_MPT, channels);
	m_SongFlags.set(SONG_IMPORTED);
	m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);

	auto song = std::make_shared<FamiTracker::Song>();
	song->frameRate = m.engineSpeed ? m.engineSpeed : (m.machine == 0 ? 60 : 50);
	song->splitPoint = m.split;
	song->newVibrato = m.vibrato == 1;
	song->expansion = m.expansion;
	song->speed = track.speed;
	song->tempo = track.tempo;
	song->useGroove = track.groove;
	song->grooves = m.grooves;
	song->n163Channels = m.n163;
	song->externalOPLL = m.externalOPLL;
	song->opllPatches = m.opllPatches;
	song->channelMap.assign(channels, -1);

	// Тики идут с частотой движка FT: темп 2,5 × частота — тик ровно 1/частота
	// секунды. Строку отмеряет сам драйвер (накопитель темпа FT).
	m_nTempoMode = TempoMode::Classic;
	Order().SetDefaultTempo(TEMPO(std::clamp(song->frameRate * 2.5, 32.0, 1000.0)));
	Order().SetDefaultSpeed(6);

	// Каналы
	int n163 = 0, vrc6 = 0, mmc5 = 0, s5b = 0, vrc7 = 0;
	for(CHANNELINDEX c = 0; c < channels; c++)
	{
		const uint8 chip = m.ChipOf(c);
		static constexpr const char *names2A03[] = {"Pulse 1", "Pulse 2", "Triangle", "Noise", "DPCM"};
		std::string name;
		if(chip == 0 && c < 5)
		{
			name = names2A03[c];
			song->channelMap[c] = static_cast<int8>(c);
		} else if(chip == SndChipN163)
		{
			song->channelMap[c] = static_cast<int8>(FamiTracker::CH_N163_1 + n163);
			name = "N163 " + std::to_string(++n163);
		} else if(chip == SndChipFDS)
		{
			song->channelMap[c] = static_cast<int8>(FamiTracker::CH_FDS);
			name = "FDS";
		} else if(chip == SndChipVRC6 && vrc6 < 3)
		{
			static constexpr const char *namesVRC6[] = {"VRC6 Pulse 1", "VRC6 Pulse 2", "Sawtooth"};
			song->channelMap[c] = static_cast<int8>(FamiTracker::CH_VRC6_PULSE1 + vrc6);
			name = namesVRC6[vrc6++];
		} else if(chip == SndChipMMC5 && mmc5 < 2)
		{
			song->channelMap[c] = static_cast<int8>(FamiTracker::CH_MMC5_SQUARE1 + mmc5);
			name = "MMC5 Pulse " + std::to_string(++mmc5);
		} else if(chip == SndChipS5B && s5b < 3)
		{
			song->channelMap[c] = static_cast<int8>(FamiTracker::CH_S5B_1 + s5b);
			name = std::string("5B ") + static_cast<char>('A' + s5b++);
		} else if(chip == SndChipVRC7 && vrc7 < 6)
		{
			song->channelMap[c] = static_cast<int8>(FamiTracker::CH_VRC7_1 + vrc7);
			name = "FM " + std::to_string(++vrc7);
		} else
		{
			name = "Expansion";
		}
		ChnSettings[c].szName = name;
	}

	// DPCM
	for(int i = 0; i < 64; i++)
	{
		auto it = m.samples.find(i);
		song->samples.push_back(it != m.samples.end() ? it->second : nullptr);
	}

	// Инструменты: номер FT + 1. Сам инструмент FT живёт в сэмпле с тем же
	// номером (звука у сэмпла нет — его даёт чип), инструмент OpenMPT лишь
	// ведёт на него все клавиши.
	m_nInstruments = 0;
	m_nSamples = 0;
	for(const auto &[index, src] : m.insts)
	{
		const auto ins = static_cast<INSTRUMENTINDEX>(index + 1);
		ModInstrument *instr = AllocateInstrument(ins, ins);
		if(!instr)
			continue;
		instr->name = src.name;
		m_nInstruments = std::max(m_nInstruments, ins);
		for(SAMPLEINDEX smp = m_nSamples + 1; smp <= ins; smp++)
			Samples[smp].Initialize(MOD_TYPE_MPT);
		m_nSamples = std::max(m_nSamples, static_cast<SAMPLEINDEX>(ins));
		m_szNames[ins] = src.name;
		auto inst = std::make_shared<FamiTracker::Instrument>();
		inst->type = static_cast<FamiTracker::InstType>(src.type);
		inst->keys = src.keys;
		inst->samples = song->samples;
		inst->waveSize = src.waveSize;
		inst->wavePos = src.wavePos;
		inst->waves = src.waves;
		inst->fdsWave = src.fdsWave;
		inst->fdsMod = src.fdsMod;
		inst->modSpeed = src.modSpeed;
		inst->modDepth = src.modDepth;
		inst->modDelay = src.modDelay;
		inst->vrc7Patch = src.vrc7Patch;
		inst->vrc7Regs = src.vrc7Regs;
		if(src.type == FamiTracker::INST_FDS)
		{
			// У FDS свои три макроса: громкость, арпеджио, высота — всегда включены.
			for(int k = 0; k < 3; k++)
				inst->seq[k] = src.fdsSeq[k];
		}
		const int seqChip = (src.type == FamiTracker::INST_FDS) ? -1 : src.type;
		for(int k = 0; k < 5; k++)
		{
			if(src.seq[k] < 0 || seqChip < 0)
				continue;
			auto it = m.seqs.find({seqChip, k, src.seq[k]});
			if(it != m.seqs.end())
				inst->seq[k] = it->second;
		}
		song->instruments[index] = std::move(inst);
	}

	m_songName = m.title;
	m_songArtist = mpt::ToUnicode(mpt::Charset::Windows1252, m.author);
	if(!m.comment.empty())
		m_songMessage.Read(reinterpret_cast<const std::byte *>(m.comment.data()), m.comment.size(), SongMessage::leAutodetect);

	// Узоры: одна позиция FT — один узор OpenMPT.
	if(loadFlags & loadPatternData)
	{
		const ROWINDEX rows = static_cast<ROWINDEX>(track.rows);
		Order().resize(static_cast<ORDERINDEX>(track.frames.size()));
		for(ORDERINDEX order = 0; order < track.frames.size(); order++)
		{
			const PATTERNINDEX pat = Patterns.InsertAny(rows);
			if(pat == PATTERNINDEX_INVALID)
				return false;
			Order()[order] = pat;
			for(ROWINDEX row = 0; row < rows; row++)
			{
				for(CHANNELINDEX c = 0; c < channels; c++)
				{
					const auto it = track.cells.find({static_cast<int>(c), static_cast<int>(track.frames[order][c]), static_cast<int>(row)});
					if(it == track.cells.end())
						continue;
					const FTCell &src = it->second;
					ModCommand &cell = *Patterns[pat].GetpModCommand(row, c);
					if(src.note >= FamiTracker::NOTE_C && src.note <= FamiTracker::NOTE_B)
						cell.note = static_cast<ModCommand::NOTE>(NOTE_MIN + std::clamp(src.octave, int8(0), int8(7)) * 12 + src.note - 1);
					else if(src.note == FamiTracker::HALT)
						cell.note = NOTE_NOTECUT;
					else if(src.note == FamiTracker::RELEASE)
						cell.note = NOTE_KEYOFF;
					if(src.instrument < FamiTracker::MaxInstruments)
						cell.instr = static_cast<ModCommand::INSTR>(src.instrument + 1);
					if(src.vol >= 0 && src.vol < FamiTracker::MaxVolume)
					{
						cell.volcmd = VOLCMD_VOLUME;
						cell.vol = FamiTracker::VolumeToMPT(src.vol);
					}
					for(uint8 slot = 0; slot < 4 && slot < ModCommand::Effects(); slot++)
					{
						if(src.fx[slot] == FamiTracker::EF_SPEED)
							cell.SetEffect(slot, FamiTracker::SpeedCommand(*song, src.param[slot]), src.param[slot]);
						else if(src.fx[slot])
							cell.SetEffect(slot, MPTEffect(src.fx[slot]), src.param[slot]);
					}
				}
			}
		}
	}

	m_famiTracker = std::move(song);
	m_modFormat.formatName = m.dn ? UL_("Dn-FamiTracker") : UL_("FamiTracker");
	m_modFormat.type = m.dn ? UL_("dnm") : UL_("ftm");
	m_modFormat.madeWithTracker = m.dn ? UL_("Dn-FamiTracker") : (m.version == 0x0440 ? UL_("FamiTracker / 0CC-FamiTracker") : UL_("FamiTracker"));
	m_modFormat.charset = mpt::Charset::Windows1252;
	return true;
}

OPENMPT_NAMESPACE_END
