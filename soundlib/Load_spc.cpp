/*
 * Load_spc.cpp
 * ------------
 * Назначение: импорт музыки SNES из SPC.
 *
 * SPC — снимок памяти звукового процессора вместе с драйвером игры, нот в нём
 * нет. Драйвер исполняется (SnesSpc.h), и по миллисекундам записывается, что
 * делает каждый из восьми голосов S-DSP: нажатия, высота, громкость левого и
 * правого, ход огибающей. Из этого собирается модуль: голос — канал, сэмпл
 * BRR — сэмпл, сэмпл с огибающей ADSR — инструмент.
 *
 * Сетка строк берётся из самой музыки: драйвер играет ноты по своему тику
 * (у N-SPC 8–30 мс, свой у каждой песни), и период тика находится по временам
 * нажатий. Строка — тик драйвера, тик модуля — около 2,5 мс; нажатие мимо
 * сетки ставится задержкой SDx.
 *
 * Высота: 0x1000 в регистре — 32 кГц. Частота сэмпла подбирается так, чтобы
 * ноты песни ложились на полутоны, а октава и нота — на настоящую высоту, если
 * у сэмпла есть петля, по которой её можно узнать. Вибрато и слайды идут
 * подстройкой +xx / *xx с глубиной инструмента.
 *
 * Ноты с модуляцией высоты соседним голосом (PMON) — сэмплы, снятые на своей
 * высоте. Эхо — плагин SNES Echo; если драйвер меняет его посреди песни,
 * изменения идут нотами параметров в каналах Echo.
 */

#include "stdafx.h"
#include "Loaders.h"
#ifdef MODPLUG_TRACKER
#include "../mptrack/TrackerSettings.h"
#endif
#include "SnesSpc.h"
#include "plugins/SNESEcho.h"
#include <cmath>
#include <map>
#include <memory>

OPENMPT_NAMESPACE_BEGIN

namespace
{

constexpr uint32 FrameSamples = 32;                                   // кадр записи — 1 мс
constexpr uint32 FramesPerSecond = SnesSpc::SampleRate / FrameSamples;
constexpr uint32 MaxSeconds = 12 * 60;
constexpr double MaxTickSeconds = 0.0027;                             // тик модуля не длиннее
constexpr uint32 NoFrame = uint32_max;

struct Frame
{
	uint16 env, pitch;
	int8 volL, volR;
	uint8 adsr1, adsr2, gain;
	uint8 source;
	bool noise;
};

struct Note
{
	uint32 time = 0;            // нажатие, отсчёты 32 кГц
	uint32 from = 0, to = 0;    // кадры: от нажатия до следующего нажатия голоса
	uint32 off = NoFrame;       // кадр отпускания
	uint8 voice = 0;
	uint16 sample = 0;
	uint8 adsr1 = 0, adsr2 = 0, gain = 0;
	bool echo = false, noise = false;
	uint8 noiseRate = 0;
	double pitch = 0.0;         // полутоны относительно 0x1000
	double deviation = 0.0;     // наибольший уход высоты от ноты
	int instrument = -1;
	int key = 0;                // нота модуля
	int bake = -1;              // снятый звук: высоту модулировал соседний голос
	bool legato = false;        // смена ноты без нажатия: огибающая идёт дальше
	bool swapped = false;       // сэмпл сменили на ходу, нажатия не было
	bool flat = false;          // огибающую ведёт драйвер: она в колонке громкости
};

struct Sample
{
	uint16 start = 0, loop = 0;
	uint8 source = 0;
	bool noise = false;
	uint8 noiseRate = 0;
	std::vector<int16> data;
	uint32 loopStart = 0;
	bool looped = false;
	double tuning = 0.0;        // сдвиг нот сэмпла, полутоны
	int root = 0;               // сколько полутонов прибавить к ноте
	SAMPLEINDEX index = 0;
	bool baked = false;         // снят на высоте ноты вместе с модуляцией (PMON)
};

struct Tags
{
	std::string title, game, artist, dumper, comment;
	double length = 0.0, fade = 0.0;
};

std::string ReadText(const uint8 *data, size_t size)
{
	std::string s(reinterpret_cast<const char *>(data), size);
	if(const auto end = s.find('\0'); end != std::string::npos)
		s.resize(end);
	while(!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n'))
		s.pop_back();
	return s;
}

Tags ReadTags(const std::vector<uint8> &d)
{
	Tags t;
	if(d[0x23] == 0x1A)
	{
		t.title = ReadText(&d[0x2E], 32);
		t.game = ReadText(&d[0x4E], 32);
		t.dumper = ReadText(&d[0x6E], 16);
		t.comment = ReadText(&d[0x7E], 32);
		// Теги бывают текстовые и двоичные; различаются только содержимым.
		bool text = true;
		for(size_t i = 0xA9; i < 0xAC; i++)
			text = text && (d[i] == 0 || (d[i] >= '0' && d[i] <= '9'));
		if(text && !(d[0xA9] == 0 && d[0xAA] != 0))
		{
			t.length = std::atof(ReadText(&d[0xA9], 3).c_str());
			t.fade = std::atof(ReadText(&d[0xAC], 5).c_str()) / 1000.0;
			t.artist = ReadText(&d[0xB1], 32);
		} else
		{
			t.length = d[0xA9] | (d[0xAA] << 8) | (d[0xAB] << 16);
			t.fade = (d[0xAC] | (d[0xAD] << 8) | (d[0xAE] << 16)) / 1000.0;
			t.artist = ReadText(&d[0xB0], 32);
		}
	}
	// Расширенные теги xid6: полные названия и точная длина.
	if(d.size() > 0x10208 && !std::memcmp(&d[0x10200], "xid6", 4))
	{
		const size_t size = d[0x10204] | (d[0x10205] << 8) | (d[0x10206] << 16);
		const size_t end = std::min(d.size(), 0x10208 + size);
		double intro = -1.0, loop = 0.0, tail = 0.0, loops = 1.0;
		for(size_t at = 0x10208; at + 4 <= end;)
		{
			const uint8 id = d[at], type = d[at + 1];
			const size_t length = d[at + 2] | (d[at + 3] << 8);
			const size_t body = at + 4;
			at = body;
			if(type == 0)
			{
				if(id == 0x35)
					loops = length & 0xFF;
				continue;
			}
			if(body + length > end)
				break;
			at = body + ((length + 3) & ~size_t(3));
			const auto number = [&]() { double v = 0; for(size_t i = std::min<size_t>(length, 4); i-- > 0;) v = v * 256.0 + d[body + i]; return v / 64000.0; };
			switch(id)
			{
			case 0x01: t.title = ReadText(&d[body], length); break;
			case 0x02: t.game = ReadText(&d[body], length); break;
			case 0x03: t.artist = ReadText(&d[body], length); break;
			case 0x07: t.comment = ReadText(&d[body], length); break;
			case 0x30: intro = number(); break;
			case 0x31: loop = number(); break;
			case 0x32: tail = number(); break;
			case 0x33: t.fade = number(); break;
			default: break;
			}
		}
		if(intro >= 0.0)
			t.length = intro + loop * std::max(1.0, loops) + tail;
	}
	return t;
}

// Сэмпл BRR. Фильтр декодера помнит два прошлых отсчёта, поэтому первый проход
// петли может отличаться от следующих: петлю разворачиваем, пока она не
// повторит сама себя.
void DecodeBRR(const std::array<uint8, 0x10000> &ram, Sample &s)
{
	int p1 = 0, p2 = 0;
	const auto decodeBlock = [&](uint16 addr, std::vector<int16> &out) -> uint8
	{
		const uint8 header = ram[addr];
		const int shift = header >> 4, filter = (header >> 2) & 3;
		for(int i = 0; i < 16; i++)
		{
			const uint8 byte = ram[static_cast<uint16>(addr + 1 + i / 2)];
			int v = (i & 1) ? (byte & 0x0F) : (byte >> 4);
			if(v >= 8)
				v -= 16;
			v = (shift <= 12) ? ((v << shift) >> 1) : (v < 0 ? -2048 : 0);
			// p1 и p2 — прошлые отсчёты, удвоенные, как их хранит чип.
			const int a = p1, b = p2 >> 1;
			if(filter == 1)
				v += (a >> 1) + ((-a) >> 5);
			else if(filter == 2)
				v += a - b + (b >> 4) + ((a * -3) >> 6);
			else if(filter == 3)
				v += a - b + ((a * -13) >> 7) + ((b * 3) >> 4);
			v = std::clamp(v, -32768, 32767);
			const int16 sample = static_cast<int16>(v * 2);
			out.push_back(sample);
			p2 = p1;
			p1 = sample;
		}
		return header;
	};
	constexpr size_t MaxBlocks = 0x10000 / 9 + 1;
	uint16 addr = s.start;
	std::vector<std::pair<uint16, size_t>> blocks;  // адрес блока и его начало в сэмпле
	bool ended = false;
	uint8 header = 0;
	while(blocks.size() < MaxBlocks && !ended)
	{
		blocks.emplace_back(addr, s.data.size());
		header = decodeBlock(addr, s.data);
		addr = static_cast<uint16>(addr + 9);
		ended = (header & 1) != 0;
	}
	if(!ended || !(header & 2))
		return;
	s.looped = true;
	// Петля может начинаться внутри сэмпла или вне его.
	std::vector<int16> previous, pass;
	const auto decodeLoop = [&]()
	{
		pass.clear();
		uint16 at = s.loop;
		for(size_t i = 0; i < MaxBlocks; i++)
		{
			const uint8 h = decodeBlock(at, pass);
			at = static_cast<uint16>(at + 9);
			if(h & 1)
			{
				if(!(h & 2))
					s.looped = false;  // цепочка петли сама кончается без петли
				break;
			}
		}
	};
	// Повторяет ли петля первый проход — тогда её можно взять прямо из сэмпла.
	for(const auto &[blockAddr, offset] : blocks)
	{
		if(blockAddr == s.loop)
			previous.assign(s.data.begin() + offset, s.data.end());
	}
	for(int tries = 0; tries < 12; tries++)
	{
		decodeLoop();
		if(!s.looped)
		{
			s.data.insert(s.data.end(), pass.begin(), pass.end());
			return;
		}
		if(pass == previous)
		{
			s.loopStart = static_cast<uint32>(s.data.size() - pass.size());
			return;
		}
		s.data.insert(s.data.end(), pass.begin(), pass.end());
		previous = pass;
	}
	s.loopStart = static_cast<uint32>(s.data.size() - previous.size());
}

// Период петли в отсчётах: настоящая высота сэмпла. 0 — не узнать.
double LoopPeriod(const Sample &s)
{
	if(!s.looped || s.loopStart >= s.data.size())
		return 0.0;
	const size_t length = s.data.size() - s.loopStart;
	const size_t window = std::max<size_t>(length, 512);
	std::vector<double> x(window * 2);
	double mean = 0.0;
	for(size_t i = 0; i < x.size(); i++)
		x[i] = s.data[s.loopStart + i % length];
	for(size_t i = 0; i < length; i++)
		mean += x[i];
	mean /= static_cast<double>(length);
	double energy = 0.0;
	for(auto &v : x)
		v -= mean;
	for(size_t i = 0; i < window; i++)
		energy += x[i] * x[i];
	if(energy < 1.0)
		return 0.0;
	const size_t maxLag = std::min<size_t>(window, 1200);
	std::vector<double> r(maxLag + 1, 0.0);
	double best = -1.0;
	// Длинные петли — шаг побольше: точность задаёт парабола у пика.
	const size_t stride = std::max<size_t>(1, window / 2048);
	for(size_t lag = 8; lag <= maxLag; lag++)
	{
		double sum = 0.0, e1 = 0.0, e2 = 0.0;
		for(size_t i = 0; i < window; i += stride)
		{
			const double a = x[i], b = x[(i + lag) % x.size()];
			sum += a * b;
			e1 += a * a;
			e2 += b * b;
		}
		r[lag] = sum / std::sqrt(e1 * e2 + 1.0);
	}
	// Сначала корреляция должна упасть, потом — первый пик почти не ниже лучшего.
	size_t begin = 8;
	while(begin < maxLag && r[begin + 1] < r[begin])
		begin++;
	for(size_t lag = begin; lag <= maxLag; lag++)
		best = std::max(best, r[lag]);
	if(best < 0.8)
		return 0.0;
	for(size_t lag = begin + 1; lag < maxLag; lag++)
	{
		if(r[lag] > best * 0.95 && r[lag] >= r[lag - 1] && r[lag] >= r[lag + 1])
		{
			const double d = r[lag - 1] - 2.0 * r[lag] + r[lag + 1];
			return static_cast<double>(lag) + (d < 0.0 ? 0.5 * (r[lag - 1] - r[lag + 1]) / d : 0.0);
		}
	}
	return 0.0;
}

// Точки ломаной по отсчётам огибающей на тик: жадно, в пределах tolerance.
std::vector<size_t> ReduceCurve(const std::vector<double> &c, size_t budget)
{
	std::vector<size_t> points;
	for(double tolerance = 0.35; ; tolerance *= 1.5)
	{
		points.assign(1, 0);
		size_t i = 0;
		while(i + 1 < c.size())
		{
			size_t best = i + 1;
			for(size_t j = i + 2; j < c.size() && j - i <= 4000; j++)
			{
				const double a = std::round(c[i]), b = std::round(c[j]);
				bool fits = true;
				const size_t stride = std::max<size_t>(1, (j - i) / 256);
				for(size_t k = i + 1; k < j && fits; k += stride)
					fits = std::abs(a + (b - a) * static_cast<double>(k - i) / static_cast<double>(j - i) - c[k]) <= tolerance;
				if(fits)
					best = j;
				else if(j - best > 64)
					break;
			}
			points.push_back(best);
			i = best;
		}
		if(points.size() <= budget)
			return points;
	}
}

// Огибающая ADSR по отсчётам тиков. seconds — не длиннее.
std::vector<double> EnvelopeCurve(uint8 adsr1, uint8 adsr2, uint8 gain, double tickSamples)
{
	SnesSpc::Envelope e;
	e.mode = SnesSpc::EnvMode::Attack;
	std::vector<double> curve;
	uint32 counter = 0;
	const auto &fires = SnesSpc::RateFires();
	// Уровень тика — на его середине: он за тик и набирается (у мгновенной
	// атаки первый тик сразу полный).
	double next = tickSamples * 0.5;
	uint32 flat = 0;
	for(uint32 i = 0; i < SnesSpc::SampleRate * 40; i++)
	{
		const int before = e.level;
		counter = counter ? counter - 1 : 0x77FF;
		e.Step(adsr1, adsr2, gain, fires[counter]);
		flat = (e.level == before) ? flat + 1 : 0;
		if(i + 1 >= next)
		{
			curve.push_back(e.level / 32.0);
			next += tickSamples;
			if(flat > 0x7800 || (e.level == 0 && e.mode == SnesSpc::EnvMode::Sustain))
				break;
		}
	}
	if(curve.empty())
		curve.push_back(64.0);
	// Ровный хвост не нужен: последняя точка держится.
	while(curve.size() > 1 && std::abs(curve.back() - curve[curve.size() - 2]) < 1e-9)
		curve.pop_back();
	return curve;
}

void BuildEnvelope(InstrumentEnvelope &env, const std::vector<double> &curve, double tickSamples)
{
	const auto value = [](double x) { return static_cast<EnvelopeNode::value_t>(std::clamp(std::lround(x), 0l, 64l)); };
	env.clear();
	for(size_t p : ReduceCurve(curve, 150))
		env.push_back(static_cast<EnvelopeNode::tick_t>(std::min<size_t>(p, 60000)), value(curve[p]));
	env.nSustainStart = env.nSustainEnd = env.LastPoint();
	env.dwFlags.set(ENV_ENABLED | ENV_SUSTAIN);
	// Отпускание S-DSP — 8 единиц из 2047 на отсчёт, 8 мс от полного уровня.
	// Узел отпускания: OpenMPT ведёт хвост относительно уровня в момент ===.
	// Прыгая, он читает уровень на тик дальше точки поддержки, поэтому за ней
	// стоит её повтор.
	const uint32 node = env.back().tick + 2;
	env.push_back(static_cast<EnvelopeNode::tick_t>(node - 1), env.back().value);
	env.push_back(static_cast<EnvelopeNode::tick_t>(node), 64);
	env.nReleaseNode = env.LastPoint();
	const uint32 ticks = std::max<uint32>(1, static_cast<uint32>(std::lround(256.0 / tickSamples)));
	env.push_back(static_cast<EnvelopeNode::tick_t>(node + ticks), 0);
}

// Период тика драйвера по временам нажатий, в отсчётах. 0 — не найден.
double FindTick(const std::vector<double> &onsets)
{
	if(onsets.size() < 12)
		return 0.0;
	const double origin = onsets.front();
	const auto coherence = [&](double period, size_t from, size_t to)
	{
		double c = 0.0, s = 0.0;
		for(size_t i = from; i < to; i++)
		{
			const double phase = (onsets[i] - origin) / period * 6.283185307179586;
			c += std::cos(phase);
			s += std::sin(phase);
		}
		return std::sqrt(c * c + s * s) / static_cast<double>(to - from);
	};
	// Сначала грубо по первым 12 секундам, потом уточняем на всё большем
	// отрезке: точность нужна такая, чтобы сетка не уплыла за песню.
	size_t head = onsets.size();
	for(size_t i = 0; i < onsets.size(); i++)
	{
		if(onsets[i] - origin > 12.0 * SnesSpc::SampleRate && i >= 24)
		{
			head = i;
			break;
		}
	}
	const double span = std::max(onsets[head - 1] - origin, 32000.0);
	constexpr double Shortest = 0.008 * SnesSpc::SampleRate, Longest = 0.026 * SnesSpc::SampleRate;
	double best = 0.0, bestScore = 0.0;
	for(double f = 1.0 / Longest; f <= 1.0 / Shortest; f += 0.15 / span)
	{
		// Крупный тик лучше мелкого: дольную сетку держит и он.
		const double period = 1.0 / f;
		const double score = coherence(period, 0, head) * (1.0 + 0.12 * (period - Shortest) / (Longest - Shortest));
		if(score > bestScore)
		{
			bestScore = score;
			best = period;
		}
	}
	if(best <= 0.0)
		return 0.0;
	for(double reach = span; ; reach = std::min(reach * 2.0, onsets.back() - origin))
	{
		const size_t to = static_cast<size_t>(std::upper_bound(onsets.begin(), onsets.end(), origin + reach) - onsets.begin());
		double top = -1.0, at = best;
		for(int i = -20; i <= 20; i++)
		{
			const double period = 1.0 / (1.0 / best + i * 0.02 / reach);
			const double score = coherence(period, 0, std::max<size_t>(to, 2));
			if(score > top)
			{
				top = score;
				at = period;
			}
		}
		best = at;
		if(reach >= onsets.back() - origin)
			break;
	}
	return best;
}

}  // namespace


CSoundFile::ProbeResult CSoundFile::ProbeFileHeaderSPC(MemoryFileReader file, const uint64 *pfilesize)
{
	MPT_UNREFERENCED_PARAMETER(pfilesize);
	char magic[27]{};
	if(!file.ReadArray(magic))
		return ProbeWantMoreData;
	if(std::memcmp(magic, "SNES-SPC700 Sound File Data", 27))
		return ProbeFailure;
	return ProbeSuccess;
}


bool CSoundFile::ReadSPC(FileReader &file, ModLoadingFlags loadFlags)
{
	file.Rewind();
	char magic[27]{};
	if(!file.ReadArray(magic) || std::memcmp(magic, "SNES-SPC700 Sound File Data", 27))
		return false;
	if(file.GetLength() < SnesSpc::MinFileSize)
		return false;
	if(loadFlags == onlyVerifyHeader)
		return true;
	file.Rewind();
	std::vector<uint8> data;
	file.ReadVector(data, static_cast<size_t>(file.GetLength()));
	if(data.size() < SnesSpc::MinFileSize)
		return false;
	const Tags tags = ReadTags(data);

	auto chip = std::make_unique<SnesSpc::Chip>();
	if(!chip->Load(data.data(), data.size()))
		return false;

	// --- Исполнение драйвера -------------------------------------------------
	// Длина из тега — обычно два прохода петли; запас нужен, чтобы её найти.
	const double wanted = tags.length > 0.0 ? tags.length * 2.1 + tags.fade + 20.0 : 300.0;
	const uint32 maxFrames = static_cast<uint32>(std::min<double>(wanted, MaxSeconds) * FramesPerSecond);
	std::vector<SnesSpc::KeyOn> keyOns;
	std::vector<SnesSpc::Write> log;
	chip->keyOns = &keyOns;
	chip->log = &log;
	chip->gauss = CResampler::GaussianTable;
	// Звук нот, пока в песне есть модуляция высоты. Снимок длиннее минуты не нужен:
	// дальше тянется петля.
	constexpr size_t MaxBake = SnesSpc::SampleRate * 60;
	std::vector<std::vector<int16>> bakes;
	std::array<uint32, 8> modulatedBefore{};
	std::array<std::vector<Frame>, 8> frames;
	for(auto &f : frames)
		f.reserve(maxFrames);
	std::vector<Note> notes;
	std::vector<Sample> samples;
	std::map<std::tuple<uint16, uint16, uint32>, uint16> sampleOf;
	std::map<std::pair<bool, uint8>, uint16> noiseOf;
	std::array<int, 8> current;
	current.fill(-1);
	struct GlobalChange { uint32 frame; uint8 reg, value; };
	std::vector<GlobalChange> globals;
	std::array<uint8, 128> regs = chip->dsp;
	const std::array<uint8, 128> firstRegs = regs;
	uint32 lastSound = 0, quiet = 0;
	uint32 numFrames = 0;
	for(uint32 f = 0; f < maxFrames; f++)
	{
		keyOns.clear();
		log.clear();
		const uint32 frameTime = chip->time;
		for(auto &r : chip->raw)
			r.clear();
		chip->Run(FrameSamples);
		numFrames = f + 1;
		const auto append = [&](uint8 voice, size_t from, size_t to)
		{
			const int bake = current[voice] >= 0 ? notes[current[voice]].bake : -1;
			const auto &raw = chip->raw[voice];
			to = std::min(to, raw.size());
			if(bake >= 0 && from < to && bakes[bake].size() < MaxBake)
				bakes[bake].insert(bakes[bake].end(), raw.begin() + from, raw.begin() + to);
		};
		// Звук без модуляции не понадобится.
		const auto finish = [&](uint8 voice)
		{
			if(current[voice] < 0)
				return;
			Note &n = notes[current[voice]];
			if(n.bake >= 0 && chip->modulated[voice] == modulatedBefore[voice])
			{
				bakes[n.bake] = {};
				n.bake = -1;
			}
		};
		std::array<size_t, 8> rawFrom{};
		for(const auto &w : log)
		{
			const bool global = (w.reg & 0x0F) >= 0x0C && w.reg != 0x4C && w.reg != 0x5C && w.reg != 0x7C;
			if(global && regs[w.reg] != w.value)
			{
				globals.push_back({f, w.reg, w.value});
				regs[w.reg] = w.value;
			}
		}
		for(const auto &k : keyOns)
		{
			// Пять отсчётов после нажатия голос молчит.
			const size_t start = std::min<size_t>(k.time - frameTime + (k.swapped ? 0 : 5), chip->raw[k.voice].size());
			append(k.voice, rawFrom[k.voice], start);
			finish(k.voice);
			rawFrom[k.voice] = start;
			modulatedBefore[k.voice] = chip->modulated[k.voice];
			if(current[k.voice] >= 0)
				notes[current[k.voice]].to = f;
			Note n;
			n.time = k.time;
			n.from = f;
			n.to = maxFrames;
			n.voice = k.voice;
			n.swapped = k.swapped;
			n.echo = (chip->dsp[0x4D] >> k.voice) & 1;
			n.noise = (chip->dsp[0x3D] >> k.voice) & 1;
			if(n.noise)
			{
				n.noiseRate = chip->dsp[0x6C] & 0x1F;
				auto [it, added] = noiseOf.emplace(std::make_pair(true, n.noiseRate), static_cast<uint16>(samples.size()));
				if(added)
				{
					Sample s;
					s.noise = true;
					s.noiseRate = n.noiseRate;
					samples.push_back(std::move(s));
				}
				n.sample = it->second;
			} else
			{
				// Сэмпл узнаём по адресам и началу данных: песня может
				// подгрузить на то же место другой.
				uint32 hash = 0;
				for(uint16 i = 0; i < 27; i++)
					hash = hash * 31 + chip->ram[static_cast<uint16>(k.start + i)];
				auto [it, added] = sampleOf.emplace(std::make_tuple(k.start, k.loop, hash), static_cast<uint16>(samples.size()));
				if(added)
				{
					Sample s;
					s.start = k.start;
					s.loop = k.loop;
					s.source = k.source;
					DecodeBRR(chip->ram, s);
					samples.push_back(std::move(s));
				}
				n.sample = it->second;
			}
			if(chip->sounds && k.voice > 0 && !n.noise)
			{
				n.bake = static_cast<int>(bakes.size());
				bakes.emplace_back();
			}
			current[k.voice] = static_cast<int>(notes.size());
			notes.push_back(n);
		}
		for(uint8 v = 0; v < 8; v++)
			append(v, rawFrom[v], chip->raw[v].size());
		bool sounding = false;
		for(uint8 v = 0; v < 8; v++)
		{
			const uint8 *r = &chip->dsp[v * 16];
			const auto &voice = chip->voices[v];
			Frame frame;
			frame.env = static_cast<uint16>(voice.env.level);
			frame.pitch = static_cast<uint16>((r[2] | (r[3] << 8)) & 0x3FFF);
			frame.volL = static_cast<int8>(r[0]);
			frame.volR = static_cast<int8>(r[1]);
			frame.adsr1 = r[5];
			frame.adsr2 = r[6];
			frame.gain = r[7];
			frame.source = r[4];
			frame.noise = (chip->dsp[0x3D] >> v) & 1;
			frames[v].push_back(frame);
			if(current[v] >= 0)
			{
				Note &n = notes[current[v]];
				if(n.off == NoFrame && f > n.from && !voice.konDelay && voice.env.mode == SnesSpc::EnvMode::Release && !voice.silenced)
					n.off = f;
				sounding = sounding || (voice.env.level && (frame.volL || frame.volR) && n.off == NoFrame);
			}
		}
		quiet = sounding ? 0 : quiet + 1;
		if(sounding)
			lastSound = f + 1;
		// Восемь секунд тишины после музыки — песня кончилась.
		if(chip->stopped || (quiet > 8 * FramesPerSecond && !notes.empty()))
			break;
		if(notes.empty() && f > 30 * FramesPerSecond)
			break;
	}
	for(uint8 v = 0; v < 8; v++)
	{
		if(current[v] >= 0 && chip->modulated[v] == modulatedBefore[v])
			notes[current[v]].bake = -1;
	}
	for(auto &n : notes)
		n.to = std::min(n.to, numFrames);
	if(notes.empty())
		return false;

	// --- Ноты ------------------------------------------------------------------
	const auto semitones = [](uint16 pitch) { return 12.0 * std::log2(std::max<int>(pitch, 1) / 4096.0); };
	for(auto &n : notes)
	{
		// Драйвер часто дописывает высоту и ADSR уже после KON.
		const auto &track = frames[n.voice];
		const uint32 settled = std::min(n.from + 2, std::max(n.to, n.from + 1) - 1);
		const Frame &at = track[settled];
		// Голос могут запустить заранее, с нулевой высотой.
		uint32 tuned = settled;
		while(tuned + 1 < n.to && !track[tuned].pitch)
			tuned++;
		n.adsr1 = at.adsr1;
		n.adsr2 = at.adsr2;
		n.gain = at.gain;
		n.pitch = semitones(track[tuned].pitch);
	}
	// Номер сэмпла следующей ноты драйвер может записать чуть раньше её нажатия:
	// такая подмена — не нота.
	{
		std::array<Note *, 8> previous{};
		for(auto &n : notes)
		{
			Note *&before = previous[n.voice];
			if(n.swapped && before && std::min(n.to, n.off) < n.from + 20)
			{
				before->to = n.to;
				before->off = n.off;
				n.to = n.from;
				continue;
			}
			before = &n;
		}
	}
	notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const Note &n)
	{
		// Нажатие без звука: нулевая высота или громкость весь срок.
		const auto &track = frames[n.voice];
		for(uint32 f = n.from; f < n.to; f++)
		{
			if((track[f].volL || track[f].volR) && track[f].pitch && track[f].env)
				return false;
		}
		return true;
	}), notes.end());
	if(notes.empty())
		return false;
	// Мелодия без новых нажатий: драйвер меняет одну высоту звучащего голоса.
	// Скачок, после которого высота держится, — новая нота легато. Скольжения,
	// быстрые переборы и беспорядочные скачки остаются изгибом высоты.
	{
		constexpr double Jump = 0.8, Same = 0.5;  // полутоны
		constexpr uint32 Hold = 25;               // кадры
		std::vector<Note> split;
		split.reserve(notes.size());
		for(const auto &n : notes)
		{
			split.push_back(n);
			if(n.noise || n.bake >= 0)
				continue;
			const auto &track = frames[n.voice];
			const uint32 last = std::min(n.to, n.off);
			const size_t whole = split.size() - 1;
			double held = n.pitch;
			uint32 jumps = 0;
			for(uint32 f = n.from + 3; f + Hold <= last; f++)
			{
				if(track[f].pitch == track[f - 1].pitch || !track[f].pitch)
					continue;
				const double pitch = semitones(track[f].pitch);
				if(!track[f - 1].pitch || std::abs(pitch - semitones(track[f - 1].pitch)) < Jump)
					continue;
				jumps++;
				if(std::abs(pitch - held) < Jump)
					continue;
				bool stays = true;
				for(uint32 k = f + 1; k < f + Hold && stays; k++)
					stays = track[k].pitch && std::abs(semitones(track[k].pitch) - pitch) < Same;
				if(!stays)
					continue;
				Note next = split.back();
				split.back().to = f;
				split.back().off = NoFrame;
				next.time = f * FrameSamples;
				next.from = f;
				next.pitch = held = pitch;
				next.legato = true;
				split.push_back(next);
			}
			if((split.size() - 1 - whole) * 2 < jumps)
			{
				split.resize(whole);
				split.push_back(n);
			}
		}
		std::stable_sort(split.begin(), split.end(), [](const Note &a, const Note &b) { return a.time < b.time; });
		notes = std::move(split);
	}

	// --- Петля -----------------------------------------------------------------
	// Ищем наименьший период, на который конец записи повторяет сам себя.
	uint32 loopStartTime = 0;
	double loopLength = 0.0;  // отсчёты; 0 — петля не найдена
	constexpr double Slack = 0.06 * SnesSpc::SampleRate;
	const auto findLoop = [&](const std::vector<const Note *> &sequence)
	{
		// Фраза в конце песни может повториться и сама по себе, поэтому из
		// всех периодов берём тот, что тянется дальше всего назад, к началу.
		const size_t count = sequence.size();
		std::vector<std::array<int, 3>> events;
		for(const Note *n : sequence)
			events.push_back({n->voice, n->sample, static_cast<int>(std::lround(n->pitch * 4.0))});
		const auto timeOf = [&](size_t i) { return static_cast<double>(sequence[i]->time); };
		size_t earliest = count;
		loopLength = 0.0;
		loopStartTime = 0;
		for(size_t p = 4; p * 2 <= count; p++)
		{
			const double length = timeOf(count - 1) - timeOf(count - 1 - p);
			if(length < 1.5 * SnesSpc::SampleRate)
				continue;
			// Порядок и время нот на повторе могут чуть разойтись: редкие
			// промахи пропускаем, но кончиться совпадение на них не должно.
			size_t misses = 0, first = count, run = 0;
			for(size_t i = count; i > p; i--)
			{
				const bool same = events[i - 1] == events[i - 1 - p] && std::abs(timeOf(i - 1) - timeOf(i - 1 - p) - length) < Slack;
				if(same)
				{
					if(++run >= 3)
						first = i - 1;
				} else
				{
					run = 0;
					if(++misses > 1 + (count - i) / 60)
						break;
				}
			}
			if(first >= count || count - first < p)
				continue;
			// Заметно раньше прежнего: периоды 2p, 3p дают то же начало.
			if(first - p + 4 < earliest)
			{
				earliest = first - p;
				loopLength = length;
			}
		}
		if(loopLength <= 0.0)
			return false;
		loopStartTime = sequence[earliest]->time;
		// Точная длина петли — среднее по совпавшим нотам.
		size_t p = 0;
		while(earliest + p < count && timeOf(earliest + p) + Slack < loopStartTime + loopLength)
			p++;
		double sum = 0.0;
		size_t used = 0;
		for(size_t i = earliest; i + p < count; i++)
		{
			const double d = timeOf(i + p) - timeOf(i);
			if(events[i] == events[i + p] && std::abs(d - loopLength) < Slack)
			{
				sum += d;
				used++;
			}
		}
		if(used)
			loopLength = sum / static_cast<double>(used);
		return true;
	};
	{
		// Сначала по нажатиям: их время точное. Но голос может вести мелодию и без
		// нажатий, тогда петля должна повторять и её.
		std::vector<const Note *> all, struck;
		std::array<std::vector<const Note *>, 8> byVoice;
		for(const auto &n : notes)
		{
			all.push_back(&n);
			if(!n.legato && !n.swapped)
				struck.push_back(&n);
			byVoice[n.voice].push_back(&n);
		}
		const auto confirmed = [&]()
		{
			size_t checked = 0, missed = 0;
			for(const auto &n : notes)
			{
				const double before = n.time - loopLength;
				if((!n.legato && !n.swapped) || before < loopStartTime)
					continue;
				checked++;
				const auto &mine = byVoice[n.voice];
				auto it = std::lower_bound(mine.begin(), mine.end(), before - Slack, [](const Note *a, double time) { return a->time < time; });
				bool found = false;
				for(; it != mine.end() && (*it)->time < before + Slack && !found; ++it)
					found = (*it)->sample == n.sample && std::abs((*it)->pitch - n.pitch) < 0.5;
				missed += !found;
			}
			return missed <= std::max(checked * 15 / 100, all.size() / 50);
		};
		if((!findLoop(struck) || !confirmed()) && struck.size() < all.size())
			findLoop(all);
	}
	const bool hasLoop = loopLength > 0.0;
	// Конец песни, отсчёты.
	double endTime = 0.0;
	if(hasLoop)
		endTime = loopStartTime + loopLength;
	else if(tags.length > 0.0)
		endTime = std::min<double>((tags.length + tags.fade) * SnesSpc::SampleRate, static_cast<double>(lastSound + 300) * FrameSamples);
	else
		endTime = static_cast<double>(lastSound + 300) * FrameSamples;

	// --- Сетка строк -------------------------------------------------------------
	std::vector<double> onsets;
	for(const auto &n : notes)
	{
		if(!n.legato && !n.swapped && n.time < endTime && (onsets.empty() || n.time - onsets.back() > 0.004 * SnesSpc::SampleRate))
			onsets.push_back(n.time);
	}
	double rowSamples = FindTick(onsets);
	if(rowSamples <= 0.0)
		rowSamples = SnesSpc::SampleRate / 60.0;
	if(hasLoop)
		rowSamples = loopLength / std::max(1.0, std::round(loopLength / rowSamples));
	uint32 speed = std::max<uint32>(1, static_cast<uint32>(std::ceil(rowSamples / (MaxTickSeconds * SnesSpc::SampleRate))));
	const double tickSamples = rowSamples / speed;
	// Фаза сетки: большинство нажатий — в начало строки.
	double origin = 0.0;
	{
		constexpr int Steps = 32;
		std::array<uint32, Steps> histogram{};
		for(const double t : onsets)
			histogram[static_cast<size_t>(std::fmod(t, rowSamples) / rowSamples * Steps) % Steps]++;
		// Окно в четыре тика: его середина — середина нажатий тика драйвера.
		const int width = std::clamp(static_cast<int>(std::lround(Steps * 4.0 / speed / 2.0)), 2, Steps / 2);
		uint32 best = 0;
		int at = 0;
		for(int i = 0; i < Steps; i++)
		{
			uint32 sum = 0;
			for(int k = 0; k < width; k++)
				sum += histogram[(i + k) % Steps];
			if(sum > best)
			{
				best = sum;
				at = i;
			}
		}
		double c = 0.0, weight = 0.0;
		for(int k = 0; k < width; k++)
		{
			c += histogram[(at + k) % Steps] * (at + k + 0.5);
			weight += histogram[(at + k) % Steps];
		}
		origin = (weight > 0.0 ? c / weight : 0.0) / Steps * rowSamples;
	}
	// Первая строка — у первой ноты: тишина до неё не нужна.
	{
		const double first = notes.front().time;
		origin += std::floor((first - origin) / rowSamples + 0.5) * rowSamples;
	}

	const uint32 originalSpeed = speed;
	uint32 compactFactor = 1;
	const auto tickOf = [&](double time) { return static_cast<int64>(std::floor((time - origin) / tickSamples + 0.5)); };
	// Мелкий сдвиг внутри тика драйвера не стоит задержки.
	const uint32 snapTicks = static_cast<uint32>(std::floor(0.0035 * SnesSpc::SampleRate / tickSamples));
	const auto place = [&](double time, int64 &row, uint32 &sub)
	{
		const int64 tick = std::max<int64>(0, tickOf(time));
		row = tick / originalSpeed;
		sub = static_cast<uint32>(tick % originalSpeed);
		if(sub <= snapTicks)
		{
			sub = 0;
		} else if(originalSpeed - sub <= snapTicks)
		{
			sub = 0;
			row++;
		}
		if(compactFactor > 1)
		{
			const uint64 tickInGrid = static_cast<uint64>(row) * originalSpeed + sub;
			row = tickInGrid / speed;
			sub = static_cast<uint32>(tickInGrid % speed);
		}
	};
	ROWINDEX numRows = static_cast<ROWINDEX>(std::max<int64>(1, std::llround((endTime - origin) / rowSamples)));
	ROWINDEX restartRow = ROWINDEX_INVALID;
	if(hasLoop)
	{
		int64 row = 0;
		uint32 sub = 0;
		place(loopStartTime, row, sub);
		restartRow = static_cast<ROWINDEX>(row);
		numRows = static_cast<ROWINDEX>(row + std::llround(loopLength / rowSamples));
	}

	// --- Модуляция высоты ----------------------------------------------------------
	// PMON сдвигает высоту звуком соседнего голоса на каждом отсчёте, эффектами её
	// не передать: такие ноты — сэмплы, снятые на своей высоте. Огибающая,
	// громкость и панорама остаются в узоре. Одинаковые ноты (тот же сэмпл, та же
	// высота, тот же ход соседнего голоса) делят самый длинный снимок.
	{
		struct Step { int pitch, other, level; };
		struct Baked { uint16 source, sample; std::vector<Step> steps; };
		constexpr uint32 StepFrames = 16;
		std::vector<Baked> known;
		std::vector<Note *> modulated;
		for(auto &n : notes)
		{
			if(n.bake >= 0 && n.time < endTime && !bakes[n.bake].empty())
				modulated.push_back(&n);
		}
		std::stable_sort(modulated.begin(), modulated.end(), [&](const Note *a, const Note *b) { return bakes[a->bake].size() > bakes[b->bake].size(); });
		for(Note *n : modulated)
		{
			auto &sound = bakes[n->bake];
			const uint32 until = std::min(n->to, n->off == NoFrame ? n->to : n->off);
			std::vector<Step> steps;
			for(uint32 f = n->from + 2; f < until; f += StepFrames)
			{
				const Frame &own = frames[n->voice][f], &other = frames[n->voice - 1][f];
				const auto quarter = [&](uint16 pitch) { return static_cast<int>(std::lround(semitones(pitch) * 4.0)); };
				steps.push_back({quarter(own.pitch), other.noise ? -1000 : quarter(other.pitch) + other.source * 1000, other.env >> 8});
			}
			const auto same = [&](const Baked &b)
			{
				if(b.source != n->sample)
					return false;
				const size_t count = std::min(steps.size(), b.steps.size());
				size_t misses = 0;
				for(size_t i = 0; i < count; i++)
				{
					const Step &x = steps[i], &y = b.steps[i];
					misses += std::abs(x.pitch - y.pitch) > 1 || std::abs(x.other - y.other) > 1 || std::abs(x.level - y.level) > 1;
				}
				return misses * 20 <= count;
			};
			auto found = std::find_if(known.begin(), known.end(), same);
			if(found == known.end())
			{
				Sample s;
				s.source = samples[n->sample].source;
				s.baked = true;
				s.data = std::move(sound);
				// Нота, которая тянется до конца песни или дольше снимка, идёт петлёй
				// по последним секундам: стык сведён плавно.
				const size_t needed = static_cast<size_t>((endTime - n->time) + 0.5);
				const bool held = n->off == NoFrame && (static_cast<double>(n->to) * FrameSamples >= endTime || s.data.size() >= MaxBake);
				if(s.data.size() > needed)
					s.data.resize(std::max<size_t>(needed, 1));
				if(held && s.data.size() > SnesSpc::SampleRate / 4)
				{
					const size_t loop = std::min<size_t>(s.data.size() / 2, SnesSpc::SampleRate * 8), fade = std::min<size_t>(loop / 4, SnesSpc::SampleRate / 10);
					s.loopStart = static_cast<uint32>(s.data.size() - loop);
					s.looped = true;
					for(size_t i = 0; i < fade; i++)
					{
						const double x = (i + 0.5) / fade;
						int16 &to = s.data[s.data.size() - fade + i];
						to = mpt::saturate_round<int16>(to * std::sqrt(1.0 - x) + s.data[s.loopStart - fade + i] * std::sqrt(x));
					}
				}
				known.push_back({n->sample, static_cast<uint16>(samples.size()), std::move(steps)});
				samples.push_back(std::move(s));
				found = known.end() - 1;
			}
			n->sample = found->sample;
			n->pitch = 0.0;
		}
		bakes.clear();
	}

	// --- Строй сэмплов -------------------------------------------------------------
	for(size_t s = 0; s < samples.size(); s++)
	{
		Sample &sample = samples[s];
		if(sample.noise || sample.baked)
			continue;
		double c = 0.0, q = 0.0;
		double lowest = 1e9, highest = -1e9;
		for(const auto &n : notes)
		{
			if(n.sample != s)
				continue;
			const double angle = n.pitch * 6.283185307179586;
			c += std::cos(angle);
			q += std::sin(angle);
			lowest = std::min(lowest, n.pitch);
			highest = std::max(highest, n.pitch);
		}
		if(lowest > highest)
			continue;
		sample.tuning = std::atan2(q, c) / 6.283185307179586;
		const double period = LoopPeriod(sample);
		if(period > 0.0)
		{
			// 0x1000 — 32 кГц: сколько это полутонов от до средней октавы.
			const double real = 12.0 * std::log2(SnesSpc::SampleRate / period / 261.6255653);
			sample.root = static_cast<int>(std::lround(real + sample.tuning));
		}
		// Ноты должны поместиться в диапазон модуля.
		const int low = NOTE_MIDDLEC + static_cast<int>(std::floor(lowest)) + sample.root, high = NOTE_MIDDLEC + static_cast<int>(std::ceil(highest)) + sample.root;
		if(low < NOTE_MIN + 12)
			sample.root += ((NOTE_MIN + 12 - low) + 11) / 12 * 12;
		else if(high > NOTE_MIN + 107)
			sample.root -= ((high - (NOTE_MIN + 107)) + 11) / 12 * 12;
	}

	// --- Инструменты ---------------------------------------------------------------
	struct InstrumentKey
	{
		uint16 sample;
		uint8 adsr1, adsr2, gain;
		bool echo;
		uint8 depth;
		bool operator<(const InstrumentKey &o) const { return std::tie(sample, adsr1, adsr2, gain, echo, depth) < std::tie(o.sample, o.adsr1, o.adsr2, o.gain, o.echo, o.depth); }
	};
	std::map<InstrumentKey, int> instrumentOf;
	std::vector<InstrumentKey> instruments;
	bool anyEcho = false;
	// Эхо по строкам: EDL, EFB, EVOL и фильтр. Драйвер меняет их и посреди песни.
	// Пока запись в линию выключена (FLG), эха нет: так драйвер её перестраивает.
	using EchoState = std::array<uint8, SNESEcho::kNumParameters>;
	const auto echoOf = [](const std::array<uint8, 128> &r)
	{
		EchoState e{};
		const bool on = !(r[0x6C] & 0x20);
		e[SNESEcho::kDelay] = r[0x7D] & 0x0F;
		e[SNESEcho::kFeedback] = r[0x0D];
		e[SNESEcho::kVolumeL] = on ? r[0x2C] : 0;
		e[SNESEcho::kVolumeR] = on ? r[0x3C] : 0;
		e[SNESEcho::kMasterL] = e[SNESEcho::kMasterR] = 0;
		for(uint8 i = 0; i < 8; i++)
			e[SNESEcho::kFilter0 + i] = r[i * 16 + 0x0F];
		return e;
	};
	EchoState firstEcho = echoOf(firstRegs);
	std::vector<std::pair<double, EchoState>> echoChanges;
	{
		// Что настроено к первой ноте (и чуть после неё) — исходное состояние.
		const double settled = notes.front().time + 0.02 * SnesSpc::SampleRate;
		std::array<uint8, 128> r = firstRegs;
		EchoState last = firstEcho;
		for(size_t i = 0; i < globals.size(); i++)
		{
			r[globals[i].reg] = globals[i].value;
			if(i + 1 < globals.size() && globals[i + 1].frame == globals[i].frame)
				continue;
			const double time = static_cast<double>(globals[i].frame) * FrameSamples;
			if(time >= endTime)
				break;
			const EchoState now = echoOf(r);
			if(now == last)
				continue;
			last = now;
			if(time <= settled)
				firstEcho = now;
			else
				echoChanges.emplace_back(time, now);
		}
	}
	const auto audible = [](const EchoState &e) { return e[SNESEcho::kVolumeL] || e[SNESEcho::kVolumeR]; };
	// Ход огибающей по тикам для каждого набора регистров.
	std::map<std::array<uint8, 3>, std::vector<double>> envelopes;
	const auto envelopeOf = [&](uint8 adsr1, uint8 adsr2, uint8 gain) -> const std::vector<double> &
	{
		const bool adsr = (adsr1 & 0x80) != 0;
		const std::array<uint8, 3> key{adsr ? adsr1 : uint8(0), adsr ? adsr2 : uint8(0), adsr ? uint8(0) : gain};
		auto [it, added] = envelopes.try_emplace(key);
		if(added)
			it->second = EnvelopeCurve(key[0], key[1], key[2], tickSamples);
		return it->second;
	};
	// Огибающую, которую драйвер пишет в GAIN сам, инструмент не повторит: он
	// знает только первое значение (часто ноль). Такая нота берёт ровную
	// огибающую, а уровень идёт в колонку громкости. Так же — нота, у которой
	// смена ADSR поднимает уровень выше ожидаемого: ослабить громкость можно,
	// поднять выше полной нельзя.
	const auto driven = [&](const Note &n, uint32 attack)
	{
		if(n.swapped)
			return true;  // огибающая идёт дальше, а не с начала
		if(n.noise && (n.adsr1 & 0x80))
			return false;
		const auto &track = frames[n.voice];
		const uint32 last = std::min({n.to, n.off, numFrames});
		const auto &curve = envelopeOf(n.adsr1, n.adsr2, n.gain);
		const bool direct = !(n.adsr1 & 0x80) && !(n.gain & 0x80);
		for(uint32 f = n.from + 3; f < last; f++)
		{
			const Frame &at = track[f];
			const bool adsr = (at.adsr1 & 0x80) != 0;
			if(adsr == ((n.adsr1 & 0x80) != 0) && (adsr ? (at.adsr1 == n.adsr1 && at.adsr2 == n.adsr2) : at.gain == n.gain))
				continue;
			if(direct)
				return true;
			const double age = std::max(0.0, (static_cast<double>(f) * FrameSamples - attack) / tickSamples);
			if(at.env / 32.0 > curve[std::min(static_cast<size_t>(age), curve.size() - 1)] * 1.1 + 2.0)
				return true;
		}
		return false;
	};
	const bool echoAudible = audible(firstEcho) || std::any_of(echoChanges.begin(), echoChanges.end(), [&](const auto &change) { return audible(change.second); });
	// Ноты легато звучат на инструменте своего нажатия, поэтому запас изгиба и
	// вид огибающей у них общие.
	std::array<Note *, 8> struck{};
	for(auto &n : notes)
	{
		if(n.time >= endTime)
			continue;
		if(!n.legato)
			struck[n.voice] = &n;
		Note &owner = *struck[n.voice];
		owner.flat = owner.flat || driven(n, owner.time);
		const Sample &sample = samples[n.sample];
		const auto &track = frames[n.voice];
		if(n.noise || sample.baked)
		{
			n.key = NOTE_MIDDLEC;
		} else
		{
			const double exact = n.pitch - sample.tuning;
			n.key = std::clamp(NOTE_MIDDLEC + static_cast<int>(std::lround(exact)) + sample.root, int(NOTE_MIN), int(NOTE_MAX));
			const double base = n.key - NOTE_MIDDLEC - sample.root + sample.tuning;
			const uint32 last = std::min(n.to, n.off == NoFrame ? n.to : n.off + 8);
			for(uint32 f = std::min(n.from + 2, n.to); f < last; f++)
			{
				if(track[f].pitch && track[f].env)
					owner.deviation = std::max(owner.deviation, std::abs(semitones(track[f].pitch) - base));
			}
		}
	}
	for(auto &n : notes)
	{
		if(n.time >= endTime)
			continue;
		if(n.legato)
		{
			n.instrument = struck[n.voice]->instrument;
			n.flat = struck[n.voice]->flat;
			continue;
		}
		struck[n.voice] = &n;
		InstrumentKey key{};
		key.sample = n.sample;
		key.adsr1 = (n.adsr1 & 0x80) ? n.adsr1 : 0;
		key.adsr2 = (n.adsr1 & 0x80) ? n.adsr2 : 0;
		key.gain = (n.adsr1 & 0x80) ? 0 : n.gain;
		if(n.flat)
		{
			key.adsr1 = key.adsr2 = 0;
			key.gain = 0x7F;
		}
		key.echo = n.echo && echoAudible;
		anyEcho = anyEcho || key.echo;
		key.depth = n.deviation < 1.98 ? 2 : n.deviation < 11.9 ? 12 : n.deviation < 23.9 ? 24 : 48;
		auto [it, added] = instrumentOf.emplace(key, static_cast<int>(instruments.size()));
		if(added)
			instruments.push_back(key);
		n.instrument = it->second;
	}

	// --- Модуль --------------------------------------------------------------------

	// Packing is opt-in: controls inside a row are approximated. Keep the
	// original grid whenever notes/releases or loop boundaries cannot fit.
#ifdef MODPLUG_TRACKER
	const bool compactRows = TrackerSettings::Instance().spcCompactRows;
#else
	const bool compactRows = false;
#endif
	if(compactRows)
	{
		struct Mark { uint64 tick; uint8 voice; };
		std::vector<Mark> marks;
		bool sourceCollision = false;
		for(uint8 voice = 0; voice < 8; voice++)
		{
			struct PlacedMark { const Note *note; int64 row; uint32 sub; };
			std::vector<PlacedMark> mine;
			for(const auto &note : notes)
			{
				if(note.voice != voice || note.instrument < 0)
					continue;
				PlacedMark mark{&note, 0, 0};
				place(note.time, mark.row, mark.sub);
				if(!mine.empty() && mark.row <= mine.back().row)
				{
					sourceCollision = true;
					break;
				}
				if(mark.row < numRows)
					mine.push_back(mark);
			}
			for(size_t i = 0; i < mine.size(); i++)
			{
				const auto &on = mine[i];
				marks.push_back({static_cast<uint64>(on.row) * originalSpeed + on.sub, voice});
				if(on.note->off == NoFrame)
					continue;
				int64 row = 0;
				uint32 sub = 0;
				place(static_cast<double>(on.note->off) * FrameSamples, row, sub);
				row = std::max(row, on.row + 1);
				if(row < numRows && (i + 1 == mine.size() || row < mine[i + 1].row))
					marks.push_back({static_cast<uint64>(row) * originalSpeed + sub, voice});
			}
		}
		uint32 baseBeat = 48;
		while(baseBeat > 1 && 60.0 / (rowSamples / SnesSpc::SampleRate * baseBeat) < 32.0)
			baseBeat /= 2;
		for(uint32 candidate : {4u, 2u})
		{
			if(sourceCollision || originalSpeed * candidate > 16 || numRows % candidate || baseBeat % candidate || (restartRow != ROWINDEX_INVALID && restartRow % candidate))
				continue;
			std::map<std::pair<uint64, uint8>, uint32> occupied;
			bool conflict = false;
			for(const auto &mark : marks)
			{
				if(++occupied[{mark.tick / (originalSpeed * candidate), mark.voice}] > 1)
				{
					conflict = true;
					break;
				}
			}
			if(conflict)
				continue;
			compactFactor = candidate;
			rowSamples *= candidate;
			speed *= candidate;
			numRows /= candidate;
			if(restartRow != ROWINDEX_INVALID)
				restartRow /= candidate;
			break;
		}
	}
	// Смены эха — параметрами плагина в отдельных каналах: сколько параметров
	// меняется в строке, столько каналов, но не больше четырёх (фильтр, который
	// меняют целиком, растягивается на несколько строк).
	struct EchoCell { uint32 row; uint8 lane, parameter, value; };
	std::vector<EchoCell> echoCells;
	uint8 echoLanes = 0;
	if(anyEcho && echoAudible)
	{
		constexpr uint8 MaxEchoLanes = 4;
		std::array<bool, SNESEcho::kNumParameters> moves{};
		for(const auto &change : echoChanges)
		{
			for(uint8 p = 0; p < change.second.size(); p++)
				moves[p] = moves[p] || change.second[p] != firstEcho[p];
		}
		EchoState state = firstEcho;
		size_t nextChange = 0;
		std::array<int, SNESEcho::kNumParameters> written;
		written.fill(-1);
		for(uint32 r = 0; r < numRows; r++)
		{
			for(; nextChange < echoChanges.size(); nextChange++)
			{
				int64 row = 0;
				uint32 sub = 0;
				place(echoChanges[nextChange].first, row, sub);
				if(row > r)
					break;
				state = echoChanges[nextChange].second;
			}
			uint8 lane = 0;
			// В начале петли значения могут отличаться от её конца.
			if(r == restartRow)
				written.fill(-1);
			for(uint8 p = 0; p < state.size() && lane < MaxEchoLanes; p++)
			{
				if(!moves[p] || written[p] == state[p])
					continue;
				written[p] = state[p];
				echoCells.push_back({r, lane++, p, state[p]});
			}
			echoLanes = std::max(echoLanes, lane);
		}
	}
	const CHANNELINDEX moduleChannels = static_cast<CHANNELINDEX>(8 + echoLanes);
	InitializeGlobals(MOD_TYPE_MPT, moduleChannels);
	m_playBehaviour = GetDefaultPlaybackBehaviour(MOD_TYPE_MPT);
	m_playBehaviour.set(kFurnacePersistentFinetune);
	m_SongFlags.set(SONG_LINEARSLIDES | SONG_IMPORTED);
	m_nTempoMode = TempoMode::Modern;
	m_nDefaultRowsPerBeat = 48 / compactFactor;
	const double rowSeconds = rowSamples / SnesSpc::SampleRate;
	while(m_nDefaultRowsPerBeat > 1 && 60.0 / (rowSeconds * m_nDefaultRowsPerBeat) < 32.0)
		m_nDefaultRowsPerBeat /= 2;
	m_nDefaultRowsPerMeasure = m_nDefaultRowsPerBeat * 4;
	Order().SetDefaultTempo(TEMPO(std::clamp(60.0 / (rowSeconds * m_nDefaultRowsPerBeat), 32.0, 1000.0)));
	Order().SetDefaultSpeed(speed);

	// Громкость: L + R — громкость канала, доля R — панорама (у OpenMPT она
	// линейная). Каждый канал растянут на свой наибольший уровень.
	constexpr double FullLevel = 0x7F0;  // GAIN 0x7F: ровная огибающая
	std::array<int, 8> channelMax{};
	for(const auto &n : notes)
	{
		if(n.time >= endTime)
			continue;
		for(uint32 f = n.from; f < n.to; f++)
		{
			const Frame &frame = frames[n.voice][f];
			if(frame.env)
			{
				const double level = (std::abs(frame.volL) + std::abs(frame.volR)) * (n.flat ? frame.env / FullLevel : 1.0);
				channelMax[n.voice] = std::max(channelMax[n.voice], static_cast<int>(std::ceil(level)));
			}
		}
	}
	const int songMax = std::max(1, *std::max_element(channelMax.begin(), channelMax.end()));
	std::array<uint32, 8> channelVolume{};
	for(uint8 v = 0; v < 8; v++)
	{
		channelVolume[v] = std::clamp<uint32>(static_cast<uint32>(std::ceil(64.0 * channelMax[v] / songMax)), 1, 64);
		ChnSettings[v].nVolume = static_cast<uint8>(channelVolume[v]);
		ChnSettings[v].nPan = 128;
		ChnSettings[v].szName = "Voice " + std::to_string(v + 1);
	}
	for(uint8 v = 0; v < echoLanes; v++)
		ChnSettings[8 + v].szName = "Echo";
	// Полный размах голоса: 254 (L + R) при общей громкости 127 — два канала
	// по полной шкале. Общая громкость чипа уходит в громкость песни.
	const int masterL = std::abs(static_cast<int8>(regs[0x0C])), masterR = std::abs(static_cast<int8>(regs[0x1C]));
	const double master = (masterL + masterR) / 254.0;
	m_nDefaultGlobalVolume = MAX_GLOBAL_VOLUME;
	m_nResampling = SRCMODE_GAUSS;
	m_nVSTiVolume = 48;
	m_nSamplePreAmp = std::clamp<uint32>(static_cast<uint32>(std::lround(256.0 * master * songMax / 254.0)), 1, 2000);

	// Сэмплы
	for(auto &s : samples)
	{
		if(m_nSamples >= MAX_SAMPLES - 1)
			break;
		s.index = ++m_nSamples;
		ModSample &sample = Samples[s.index];
		sample.Initialize(MOD_TYPE_MPT);
		sample.uFlags.set(CHN_16BIT);
		if(s.noise)
		{
			// Шум S-DSP: 15-битный регистр сдвига, период 32767 отсчётов.
			const uint32 period = std::max<uint32>(1, SnesSpc::RatePeriod[s.noiseRate]);
			sample.nLength = 32767;
			sample.nLoopStart = 0;
			sample.nLoopEnd = 32767;
			sample.uFlags.set(CHN_LOOP);
			sample.nC5Speed = std::max<uint32>(1, SnesSpc::SampleRate / period);
			if(sample.AllocateSample())
			{
				int noise = 0x4000;
				for(uint32 i = 0; i < 32767; i++)
				{
					noise = (((noise << 13) ^ (noise << 14)) & 0x4000) ^ (noise >> 1);
					sample.sample16()[i] = static_cast<int16>(noise * 2);
				}
				sample.PrecomputeLoops(*this, false);
			}
			m_szNames[s.index] = "Noise " + std::to_string(s.noiseRate);
			continue;
		}
		sample.nLength = static_cast<SmpLength>(s.data.size());
		// Нота C-5 звучит со сдвигом -root и строем tuning от 32 кГц.
		sample.nC5Speed = static_cast<uint32>(std::lround(SnesSpc::SampleRate * std::exp2((s.tuning - s.root) / 12.0)));
		if(sample.nLength && sample.AllocateSample())
		{
			std::copy(s.data.begin(), s.data.end(), sample.sample16());
			if(s.looped && s.loopStart < sample.nLength)
			{
				sample.nLoopStart = s.loopStart;
				sample.nLoopEnd = sample.nLength;
				sample.uFlags.set(CHN_LOOP);
			}
			sample.PrecomputeLoops(*this, false);
		}
		m_szNames[s.index] = "SRCN " + std::to_string(s.source) + (s.baked ? " PMON" : "");
	}

	// Эхо — встроенным плагином: параметры чипа, обработка на 32 кГц.
#ifndef NO_PLUGINS
	if(anyEcho && echoAudible)
	{
		SNDMIXPLUGIN &plugin = m_MixPlugins[0];
		plugin.Info.dwPluginId1 = SNESEcho::PluginMagic;
		plugin.Info.dwPluginId2 = SNESEcho::PluginID;
		plugin.Info.gain = 10;
		plugin.Info.szName = "SNES Echo";
		plugin.Info.szLibraryName = "SNES Echo";
		SNESEcho::Settings settings;
		settings.delay = firstEcho[SNESEcho::kDelay];
		settings.feedback = static_cast<int8>(firstEcho[SNESEcho::kFeedback]);
		// Доля эха относительно сухого звука: общая громкость у них разная.
		settings.volumeL = static_cast<int8>(firstEcho[SNESEcho::kVolumeL]);
		settings.volumeR = static_cast<int8>(firstEcho[SNESEcho::kVolumeR]);
		settings.masterL = static_cast<int8>(regs[0x0C]);
		settings.masterR = static_cast<int8>(regs[0x1C]);
		for(int i = 0; i < 8; i++)
			settings.fir[i] = static_cast<int8>(firstEcho[SNESEcho::kFilter0 + i]);
		plugin.pluginData = settings.Pack();
	}
#endif

	// Инструменты
	std::vector<std::vector<double>> curves(instruments.size());
	std::map<uint16, int> variants;
	for(const auto &k : instruments)
		variants[k.sample]++;
	for(size_t i = 0; i < instruments.size(); i++)
	{
		const InstrumentKey &k = instruments[i];
		const INSTRUMENTINDEX ins = static_cast<INSTRUMENTINDEX>(i + 1);
		ModInstrument *instrument = ins < MAX_INSTRUMENTS ? AllocateInstrument(ins, 0) : nullptr;
		if(instrument == nullptr)
			return false;
		m_nInstruments = std::max(m_nInstruments, ins);
		instrument->AssignSample(samples[k.sample].index);
		std::string name = m_szNames[samples[k.sample].index];
		if(variants[k.sample] > 1)
		{
			if(k.adsr1 & 0x80)
				name += " A" + std::to_string(k.adsr1 & 15) + " D" + std::to_string((k.adsr1 >> 4) & 7) + " S" + std::to_string(k.adsr2 >> 5) + " R" + std::to_string(k.adsr2 & 31);
			else
				name += " G" + std::to_string(k.gain);
			if(k.depth != 2)
				name += " PB" + std::to_string(k.depth);
			if(anyEcho && !k.echo)
				name += " dry";
		}
		instrument->name = name;
		instrument->nNNA = NewNoteAction::NoteCut;
		instrument->nFadeOut = 0;
		instrument->midiPWD = static_cast<int8>(k.depth);
		instrument->nMixPlug = k.echo ? 1 : 0;
		if(samples[k.sample].baked)
			instrument->resampling = SRCMODE_SINC8LP;  // Интерполяция чипа уже в снимке
		curves[i] = envelopeOf(k.adsr1, k.adsr2, k.gain);
		BuildEnvelope(instrument->VolEnv, curves[i], tickSamples);
	}

	// --- Узоры -----------------------------------------------------------------------
	std::vector<ROWINDEX> patternStart{0};
	constexpr ROWINDEX PatternRows = 192;
	for(ROWINDEX r = 1; r < numRows; r++)
	{
		if(r == restartRow || r - patternStart.back() >= PatternRows)
			patternStart.push_back(r);
	}
	Order().resize(static_cast<ORDERINDEX>(patternStart.size()));
	std::vector<ModCommand *> rowPointer(numRows);
	for(size_t p = 0; p < patternStart.size(); p++)
	{
		const ROWINDEX first = patternStart[p], last = p + 1 < patternStart.size() ? patternStart[p + 1] : numRows;
		const PATTERNINDEX pat = Patterns.InsertAny(last - first);
		if(pat == PATTERNINDEX_INVALID)
			return false;
		Order()[static_cast<ORDERINDEX>(p)] = pat;
		for(ROWINDEX r = first; r < last; r++)
			rowPointer[r] = Patterns[pat].GetpModCommand(r - first, 0);
		if(first == restartRow)
			Order().SetRestartPos(static_cast<ORDERINDEX>(p));
	}

	for(const auto &cell : echoCells)
	{
		const double value = (cell.parameter == SNESEcho::kDelay) ? cell.value / 15.0 : (static_cast<int8>(cell.value) + 128) / 255.0;
		rowPointer[cell.row][8 + cell.lane].Set(NOTE_PC, 1, cell.parameter, static_cast<uint16>(std::lround(value * ModCommand::maxColumnValue)));
	}

	std::array<uint8, 8> usedColumns;
	usedColumns.fill(1);
	for(uint8 v = 0; v < 8; v++)
	{
		const auto &track = frames[v];
		std::vector<const Note *> mine;
		for(const auto &n : notes)
		{
			if(n.voice == v && n.instrument >= 0)
				mine.push_back(&n);
		}
		// Строка каждой ноты; две в одной строке — вторая уходит в следующую.
		struct Placed { const Note *note; int64 row; uint32 sub; };
		std::vector<Placed> placed;
		for(const Note *n : mine)
		{
			Placed p{n, 0, 0};
			place(n->time, p.row, p.sub);
			if(!placed.empty() && p.row <= placed.back().row)
			{
				p.row = placed.back().row + 1;
				p.sub = 0;
			}
			if(p.row < numRows)
				placed.push_back(p);
		}
		size_t next = 0;
		const Note *note = nullptr;
		int64 noteRow = 0;
		int writtenVolume = -1, writtenPan = -1, writtenFine = 0x80;
		bool released = true;
		uint32 attack = 0;
		double base = 0.0, depth = 2.0;
		for(ROWINDEX r = 0; r < numRows; r++)
		{
			ModCommand &m = rowPointer[r][v];
			if(r == restartRow)
			{
				writtenVolume = writtenPan = -1;
				writtenFine = -1;
			}
			const double rowTime = origin + r * rowSamples;
			const auto frameAt = [&](double time) { return static_cast<uint32>(std::clamp(time / FrameSamples, 0.0, static_cast<double>(numFrames - 1))); };
			bool strike = false;
			uint32 delay = 0;
			if(next < placed.size() && placed[next].row == r)
			{
				note = placed[next].note;
				noteRow = r;
				delay = placed[next].sub;
				strike = true;
				released = false;
				if(!note->legato)
					attack = note->time;
				m.note = static_cast<ModCommand::NOTE>(note->key);
				if(!note->legato)
					m.instr = static_cast<ModCommand::INSTR>(note->instrument + 1);
				base = note->key - NOTE_MIDDLEC - samples[note->sample].root + samples[note->sample].tuning;
				depth = instruments[note->instrument].depth;
				next++;
			}
			if(note == nullptr)
				continue;
			uint8 slot = 0;
			const auto effect = [&](EffectCommand command, uint8 param)
			{
				if(slot < ModCommand::Effects())
					m.SetEffect(slot++, command, param);
				usedColumns[v] = std::max(usedColumns[v], slot);
			};
			if(strike && note->legato)
				effect(CMD_TONEPORTAMENTO, 0xFF);
			// Отпускание
			if(!released && !strike && note->off != NoFrame)
			{
				int64 row = 0;
				uint32 sub = 0;
				place(static_cast<double>(note->off) * FrameSamples, row, sub);
				row = std::max(row, noteRow + 1);
				if(row == r && !(next < placed.size() && placed[next].row == r))
				{
					m.note = NOTE_KEYOFF;
					released = true;
					delay = sub;
				}
			}
			if(delay)
				effect(CMD_S3MCMDEX, static_cast<uint8>(0xD0 | std::min<uint32>(delay, 15)));
			const uint32 lastFrame = std::max(note->to, note->from + 1) - 1;
			const uint32 begin = std::clamp(frameAt(strike ? note->time + 2.5 * FrameSamples : rowTime + 2.0 * FrameSamples), note->from, lastFrame);
			const uint32 middle = std::clamp(frameAt(rowTime + rowSamples * 0.5), begin, lastFrame);
			const uint32 end = std::clamp(frameAt(rowTime + rowSamples), begin, lastFrame);
			if(released && m.note != NOTE_KEYOFF)
				continue;
			// Громкость и панорама
			{
				const Frame &f = track[strike ? begin : middle];
				double left = std::abs(f.volL), right = std::abs(f.volR);
				double total = left + right;
				double packedLevel = -1.0;
				if(compactFactor > 1 && !strike && !released)
				{
					// Fit one level and pan position to the audible part of the row.
					const uint32 last = std::min(end, note->off == NoFrame ? lastFrame : note->off - (note->off != 0));
					double leftSum = 0.0, rightSum = 0.0, weightSum = 0.0;
					for(uint32 i = begin; i <= last; i++)
					{
						const Frame &control = track[i];
						const double weight = control.env;
						leftSum += weight * std::abs(control.volL);
						rightSum += weight * std::abs(control.volR);
						weightSum += weight;
					}
					if(weightSum > 0.0)
					{
						left = leftSum / weightSum;
						right = rightSum / weightSum;
						total = left + right;
						if(note->flat)
							packedLevel = (leftSum + rightSum) / ((last - begin + 1) * FullLevel);
					}
				}
				// ADSR сменили посреди ноты: поправка к огибающей инструмента.
				const auto &curve = curves[note->instrument];
				const bool changed = !note->flat && !note->noise && ((f.adsr1 & 0x80) != (note->adsr1 & 0x80) || ((f.adsr1 & 0x80) ? (f.adsr1 != note->adsr1 || f.adsr2 != note->adsr2) : f.gain != note->gain));
				if(packedLevel >= 0.0)
					total = packedLevel;
				else if(note->flat)
					total *= track[released ? std::clamp(note->off, note->from + 1, lastFrame + 1) - 1 : strike ? begin : middle].env / FullLevel;
				if(changed && !released && (!strike || note->legato))
				{
					const double age = std::max(0.0, (static_cast<double>(strike ? begin : middle) * FrameSamples - attack) / tickSamples);
					const double expected = curve[std::min(static_cast<size_t>(age), curve.size() - 1)];
					if(expected >= 0.5)
						total *= std::clamp(f.env / 32.0 / expected, 0.0, 4.0);
				}
				const int volume = std::clamp(static_cast<int>(std::lround(total * 64.0 * 64.0 / (static_cast<double>(songMax) * channelVolume[v]))), 0, 64);
				if(strike || volume != writtenVolume)
				{
					m.volcmd = VOLCMD_VOLUME;
					m.vol = static_cast<ModCommand::VOL>(volume);
					writtenVolume = volume;
				}
				if(left + right > 0)
				{
					const int pan = std::clamp(static_cast<int>(std::lround(256.0 * right / (left + right))), 0, 255);
					if(pan != writtenPan)
					{
						effect(CMD_PANNING8, static_cast<uint8>(pan));
						writtenPan = pan;
					}
				}
			}
			// Высота
			// Preserve the held pitch during the short packed release tail.
			if(!note->noise && !samples[note->sample].baked && !(compactFactor > 1 && released))
			{
				const auto fineOf = [&](uint32 f)
				{
					return track[f].pitch ? std::clamp(0x80 + static_cast<int>(std::lround((semitones(track[f].pitch) - base) * 128.0 / depth)), 0, 255) : writtenFine;
				};
				if(strike)
				{
					const int fine = fineOf(begin);
					if(fine != writtenFine)
					{
						effect(CMD_FINETUNE, static_cast<uint8>(fine));
						writtenFine = fine;
					}
				} else
				{
					const int fine = fineOf(end);
					if(fine != writtenFine)
					{
						// Скачок больше полутона за строку — сразу, остальное плавно.
						bool jump = std::abs(fine - writtenFine) * depth / 128.0 > 0.9 || writtenFine < 0;
						if(compactFactor > 1 && jump && writtenFine >= 0 && end < note->off)
						{
							// A continuous glide can cover more than a semitone in a packed row.
							// Keep the original endpoint and prefer a ramp only if the source supports it.
							double rampError = 0.0, jumpError = 0.0;
							bool continuous = true;
							int previous = writtenFine;
							const int delta = fine - writtenFine;
							for(uint32 tick = 0; tick < speed; tick++)
							{
								const int current = fineOf(std::clamp(frameAt(rowTime + tick * tickSamples), note->from, lastFrame));
								const int change = current - previous;
								continuous &= change * delta >= 0 && std::abs(change) * depth / 128.0 <= 0.45;
								previous = current;
								const double ramp = current - (writtenFine + delta * static_cast<double>(tick + 1) / speed);
								const double step = current - fine;
								rampError += ramp * ramp;
								jumpError += step * step;
							}
							if(continuous && (fine - previous) * delta >= 0 && rampError < 0.5 * jumpError)
								jump = false;
						}
						effect(jump ? CMD_FINETUNE : CMD_FINETUNE_SMOOTH, static_cast<uint8>(fine));
						writtenFine = fine;
					}
				}
			}
		}
	}
#ifdef OPENFMT_CHANNEL_LOOK
	for(uint8 v = 0; v < 8; v++)
		ChnSettings[v].effectColumns = usedColumns[v];
#endif

	// --- Сведения ----------------------------------------------------------------------
	const auto text = [](const std::string &s) { return mpt::ToCharset(mpt::Charset::UTF8, mpt::ToUnicode(mpt::Charset::Windows1252, s)); };
	m_songName = text(tags.title);
	m_songArtist = mpt::ToUnicode(mpt::Charset::Windows1252, tags.artist);
	std::string message;
	if(!tags.game.empty())
		message += "Game: " + text(tags.game) + "\n";
	if(!tags.dumper.empty())
		message += "Dumped by: " + text(tags.dumper) + "\n";
	if(!tags.comment.empty())
		message += text(tags.comment) + "\n";
	m_songMessage.Read(reinterpret_cast<const std::byte *>(message.data()), message.size(), SongMessage::leAutodetect);
#ifndef MODPLUG_TRACKER
	AddToLog(LogInformation, MPT_UFORMAT("SPC: row {} ms, speed {}, {} notes, {} samples, loop {} s from {} s.")(mpt::ufmt::fix(rowSamples / 32.0, 3), speed, notes.size(), samples.size(), mpt::ufmt::fix(loopLength / 32000.0, 2), mpt::ufmt::fix(loopStartTime / 32000.0, 2)));
#endif
	m_modFormat.formatName = UL_("SNES SPC700");
	m_modFormat.type = UL_("spc");
	m_modFormat.madeWithTracker = UL_("SNES sound driver");
	m_modFormat.charset = mpt::Charset::UTF8;
	return true;
}

OPENMPT_NAMESPACE_END
