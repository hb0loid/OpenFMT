/*
 * RandomRoutes.h
 * --------------
 * Purpose: Random OFM8 instruments that use its free routing.
 * Notes  : Основа — обычный четырёхоператорный голос выбранного вида, поэтому звук
 *          остаётся басом, колоколом или барабаном. Четыре свободных оператора
 *          достаются приёмам, для которых нужны связи, невозможные у микросхем:
 *          общий модулятор, башня, кольцо, медленно плывущая фаза, форманты…
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "RandomLayers.h"
#include "RandomModes.h"

OPENMPT_NAMESPACE_BEGIN

namespace RandomSound
{

enum Route : int
{
	RouteFan, RouteTower, RouteRing, RouteDrift, RouteWah, RouteMorph, RouteFormant, RouteStrike, RouteBeat, RouteCross, RouteMetal, RouteZap,
	NumRoutes
};

class Weaver
{
	static constexpr int Ops = static_cast<int>(OFM8Patch::Operators);
	using Operator = OFM8Patch::Operator;

	Generator &m_random;
	int m_kind;
	int m_next = 4, m_limit = Ops;
	OFM8Patch m_patch;

public:
	int reserve = 0;  // Сколько операторов оставить следующему приёму

	// limit — сколько операторов займёт весь голос.
	explicit Weaver(int kind, int limit = Ops)
		: m_random{Random()}, m_kind{kind}, m_limit{limit}, m_patch{Base()}
	{
		// Маленькому голосу место под приём — за счёт самых тихих операторов основы.
		if(m_limit < Ops)
			TrimOperators(m_patch, std::max(1, std::min(4, m_limit - m_random.Int(0, std::min(m_limit - 1, 2)))));
		Compact();
	}

	OFM8Patch Result() const { return m_patch; }
	int Free() const { return m_limit - m_next - reserve; }

	static int Count(const OFM8Patch &patch)
	{
		int count = 0;
		for(uint8 used = patch.UsedMask(); used; used &= used - 1)
			count++;
		return count;
	}

	// Убрать лишние операторы, начиная с самых незаметных. Связи убранного переходят
	// к тому, что он модулировал. kept не трогаются.
	static void TrimOperators(OFM8Patch &patch, int count, uint8 kept = 0)
	{
		auto &random = Random();
		while(Count(patch) > count)
		{
			const auto roles = Roles(patch);
			const int heard = static_cast<int>(std::count(roles.begin(), roles.end(), RandomSound::Heard));
			int loudest = -1, picked = -1, worst = -1;
			for(int op = 0; op < Ops; op++)
				if(roles[op] == RandomSound::Heard && (loudest < 0 || patch.ops[op].level < patch.ops[loudest].level))
					loudest = op;
			for(int op = 0; op < Ops; op++)
			{
				if(roles[op] == Unused || ((kept >> op) & 1) || (roles[op] == RandomSound::Heard && (heard < 2 || op == loudest)))
					continue;
				const int score = patch.ops[op].level + random.Int(0, 16) + (roles[op] == RandomSound::Heard ? 24 : 0);
				if(score > worst)
				{
					worst = score;
					picked = op;
				}
			}
			if(picked < 0)
				return;
			auto &gone = patch.ops[picked];
			for(int to = 0; to < Ops; to++)
			{
				auto &input = patch.ops[to].input;
				for(int from = 0; from < Ops && input[picked] && to != picked; from++)
					if(from != picked && from != to && gone.input[from] && !input[from])
						input[from] = gone.input[from];
				input[picked] = 0;
			}
			const uint16 x = gone.placeX, y = gone.placeY;
			gone = {};
			gone.placeX = x;
			gone.placeY = y;
		}
	}

	// Добавить оператор на свободное место готового голоса: ещё один модулятор,
	// ещё один обертон или двойник, расстроенный на доли герца.
	static bool AddOperator(OFM8Patch &patch, uint8 kept = 0)
	{
		auto &random = Random();
		const auto roles = Roles(patch);
		int slot = -1, host = -1, seen = 0;
		for(int op = 0; op < Ops; op++)
		{
			if(roles[op] == Unused && slot < 0 && !((kept >> op) & 1))
				slot = op;
			if(roles[op] != Unused && !((kept >> op) & 1) && patch.ops[op].level < 100 && random.OneIn(++seen))
				host = op;
		}
		if(slot < 0 || host < 0)
			return false;
		const auto &like = patch.ops[host];
		Operator op = like;
		op.placeX = patch.ops[slot].placeX;
		op.placeY = patch.ops[slot].placeY;
		const int choice = random.Int(0, 3);
		for(int to = 0; to < Ops; to++)
			patch.ops[to].input[slot] = 0;
		if(choice < 2 || (like.flags & OFM8Patch::OpFixed))
		{
			static constexpr int multiples[] = {1, 1, 2, 2, 3, 4, 5, 7};
			op.input.fill(0);
			op.output = 0;
			op.pan = 0;
			op.envShape = 0;
			op.wave = OFM8Patch::WaveSine;
			op.ratio = static_cast<uint16>(std::clamp(like.ratio * multiples[random.Int(0, 7)], 128, 40960));
			op.level = static_cast<uint8>(random.Int(26, 40));
			patch.ops[slot] = op;
			patch.ops[host].input[slot] = OFM8Patch::MaxLevel;
			return true;
		}
		op.input[slot] = like.input[host];
		op.input[host] = 0;
		if(like.output && choice == 2)
		{
			op.ratio = static_cast<uint16>(std::clamp(like.ratio * random.Int(2, 6), 128, 40960));
			op.level = static_cast<uint8>(std::min(like.level + random.Int(8, 18), 100));
		} else
		{
			op.beat = static_cast<int16>(random.Int(20, 300) * (random.OneIn(2) ? 1 : -1));
			op.level = static_cast<uint8>(std::min(like.level + 6, 110));
			patch.ops[host].level = op.level;
		}
		patch.ops[slot] = op;
		for(int to = 0; to < Ops && !op.output; to++)
			if(to != host && to != slot && !((kept >> to) & 1))
				patch.ops[to].input[slot] = patch.ops[to].input[host];
		return true;
	}

	// Сколько свободных операторов нужно приёму.
	static constexpr int Needs(int route)
	{
		constexpr int needs[NumRoutes] = {2, 1, 2, 1, 0, 2, 3, 1, 1, 4, 2, 1};
		return needs[route];
	}
	// Меняет звук по ходу ноты; остальные меняют само устройство голоса.
	static constexpr bool Moves(int route)
	{
		return route == RouteDrift || route == RouteWah || route == RouteMorph || route == RouteBeat || route == RouteZap;
	}
	// Как часто приём достаётся виду.
	static constexpr int Weight(int kind, int route)
	{
		constexpr uint8 weights[NumKinds][NumRoutes] =
		{
			// веер башня кольцо фаза вау смена форм удар биения крест металл выстрел
			{3, 5, 5, 3, 5, 2, 4, 4, 4, 4, 0, 1},  // Bass
			{4, 4, 5, 4, 5, 4, 5, 2, 5, 4, 0, 1},  // Lead
			{5, 3, 2, 4, 2, 4, 3, 6, 5, 4, 1, 0},  // Keys
			{5, 3, 3, 4, 2, 4, 3, 5, 6, 3, 5, 0},  // Bell
			{4, 4, 4, 4, 4, 2, 4, 6, 4, 4, 0, 1},  // Guitar
			{4, 4, 3, 3, 4, 5, 5, 2, 4, 4, 0, 0},  // Brass
			{4, 2, 2, 4, 2, 4, 5, 5, 5, 3, 0, 0},  // Woodwind
			{4, 3, 3, 6, 4, 6, 4, 2, 6, 4, 0, 0},  // Strings
			{6, 2, 3, 5, 3, 3, 5, 4, 5, 3, 0, 0},  // Organ
			{0, 3, 3, 1, 0, 0, 0, 5, 0, 3, 1, 7},  // Kick
			{1, 3, 4, 1, 0, 0, 0, 5, 0, 4, 4, 5},  // Snare
			{1, 3, 5, 1, 0, 0, 0, 3, 1, 4, 7, 1},  // Hi-hat
			{2, 4, 4, 1, 1, 0, 2, 5, 2, 4, 5, 5},  // Percussion
			{2, 5, 6, 6, 6, 5, 3, 4, 4, 5, 5, 6},  // Effect
		};
		return weights[kind][route];
	}

	void Add(int route)
	{
		switch(route)
		{
		case RouteFan: Fan(); break;
		case RouteTower: Tower(); break;
		case RouteRing: Ring(); break;
		case RouteDrift: Drift(); break;
		case RouteWah: Wah(); break;
		case RouteMorph: Morph(); break;
		case RouteFormant: Formant(); break;
		case RouteStrike: Strike(); break;
		case RouteBeat: Beat(); break;
		case RouteCross: Cross(); break;
		case RouteMetal: Metal(); break;
		case RouteZap: Zap(); break;
		}
	}

private:
	// Основа — голос вида. В Creative части берутся от двух, в Experimental он искажён.
	OFM8Patch Base()
	{
		if((m_kind == Keys || m_kind == Percussion) && m_random.OneIn(2))
			return KeyboardOrPercussion();
		OFM8Patch voice = Voice(false);
		if(CurrentMode == Mode::Creative)
			voice = Mix(voice, Voice(false), DrawParts(PartFrequencies | PartEnvelopes | PartLevels | PartWaves, 50, true));
		else if(CurrentMode == Mode::Experimental)
			VaryOFM8(voice, true);
		return voice;
	}

	// Start with distinct attacks and decays before adding OFM8 routing.
	OFM8Patch KeyboardOrPercussion()
	{
		OFM8Patch voice;
		const bool keys = m_kind == Keys;
		const int character = m_random.Int(0, 2);
		auto &carrier = voice.ops[1];
		carrier.level = static_cast<uint8>(m_random.Int(4, 12));
		carrier.output = OFM8Patch::MaxLevel;
		carrier.attack = OFM8Patch::InstantRate;
		carrier.decay = static_cast<uint8>(keys ? m_random.Int(55, 94) : m_random.Int(118, 174));
		carrier.sustain = static_cast<uint8>(keys ? m_random.Int(18, 42) : 112);
		carrier.sustainRate = static_cast<uint8>(keys ? m_random.Int(32, 61) : carrier.decay);
		carrier.release = static_cast<uint8>(keys ? m_random.Int(80, 114) : 150);

		auto &mod = voice.ops[0];
		mod.attack = OFM8Patch::InstantRate;
		mod.decay = static_cast<uint8>(m_random.Int(92, 142));
		mod.sustain = 104;
		mod.sustainRate = mod.decay;
		mod.release = carrier.release;
		mod.level = static_cast<uint8>(m_random.Int(27, 46));
		carrier.input[0] = OFM8Patch::MaxLevel;
		if(keys)
		{
			// Soft electric piano, bright tine or a short reed-like attack.
			constexpr uint16 ratios[3][3] = {{1024, 2048, 2048}, {3072, 4096, 7168}, {1024, 1536, 3072}};
			mod.ratio = ratios[character][m_random.Int(0, 2)];
			if(character == 1)
				mod.detune = static_cast<int16>(m_random.Int(-450, 450));
			if(character == 2)
				mod.sustain = static_cast<uint8>(m_random.Int(30, 50)), mod.sustainRate = carrier.sustainRate;
		} else
		{
			// Tuned drum, wood block or metallic hit.
			constexpr uint16 ratios[3][3] = {{512, 1024, 1536}, {2176, 2560, 3328}, {3584, 4736, 6528}};
			mod.ratio = ratios[character][m_random.Int(0, 2)];
			carrier.ratio = static_cast<uint16>(1024 + character * 512);
			if(character == 2 && NoiseAllowed() && m_random.OneIn(2))
				mod.wave = OFM8Patch::WaveNoise;
		}
		return voice;
	}

	// Занятые операторы — подряд с начала, свободные — за ними.
	void Compact()
	{
		const uint8 used = m_patch.UsedMask();
		std::array<int, Ops> place;
		place.fill(-1);
		m_next = 0;
		for(int op = 0; op < Ops; op++)
			if((used >> op) & 1)
				place[op] = m_next++;
		const auto old = m_patch.ops;
		m_patch.ops.fill({});
		for(int op = 0; op < Ops; op++)
		{
			if(place[op] < 0)
				continue;
			auto &target = m_patch.ops[place[op]];
			target = old[op];
			target.input.fill(0);
			for(int from = 0; from < Ops; from++)
				if(place[from] >= 0)
					target.input[place[from]] = old[op].input[from];
		}
	}

	bool IsDrum() const { return m_kind >= Kick && m_kind <= Percussion; }

	OFM8Patch Voice(bool similar)
	{
		ModSample sample;
		sample.Initialize(MOD_TYPE_MPT);
		sample.uFlags.set(CHN_ADLIB);
		sample.isOPN2 = true;
		sample.opn2 = m_random.YM(m_kind, false, -1, similar);
		OFM8Patch voice = FMToOFM8::FromYM(sample);
		m_random.Waves(voice, m_kind);
		for(auto &op : voice.ops)
		{
				op.flags &= static_cast<uint8>(~(OFM8Patch::OpVolume | OFM8Patch::OpCutoff));
			op.envShape = 0;  // Повторы огибающей портят случайный звук: их ставит только человек
		}
		return voice;
	}

	double Real(double lo, double hi) { return lo + (hi - lo) * m_random.Int(0, 1000) / 1000.0; }

	// Ослабление, при котором оператор сдвигает фазу на столько радиан (шаги 0,75 дБ).
	static int Attenuation(double radians) { return static_cast<int>(std::lround(20.0 * std::log10(25.133 / std::max(radians, 0.05)) / 0.75)); }
	// То же громкостью связи, когда уровень источника уже занят его собственным звуком.
	static uint8 Amount(double radians, int level) { return static_cast<uint8>(std::clamp(127 - (Attenuation(radians) - level), 1, 127)); }

	bool Heard(int op) const { return m_patch.ops[op].output && m_patch.ops[op].level < 100; }
	bool Modulates(int op) const { return !m_patch.ops[op].output && m_patch.ops[op].level < 100 && ((m_patch.UsedMask() >> op) & 1); }

	// Самый громкий из слышимых: его нота и огибающая — опора для новых операторов.
	int Lead() const
	{
		int lead = 0;
		for(int op = 0; op < m_next; op++)
			if(Heard(op) && (!Heard(lead) || m_patch.ops[op].level < m_patch.ops[lead].level))
				lead = op;
		return lead;
	}

	template<typename Test>
	int PickOperator(Test test)
	{
		int picked = -1, seen = 0;
		for(int op = 0; op < m_next; op++)
			if(test(op) && m_random.OneIn(++seen))
				picked = op;
		return picked;
	}
	int PickHeard() { const int op = PickOperator([this](int i) { return Heard(i); }); return op < 0 ? Lead() : op; }
	int PickModulator() { const int op = PickOperator([this](int i) { return Modulates(i); }); return op < 0 ? PickHeard() : op; }

	uint16 Harmonic(double multiple) const
	{
		return static_cast<uint16>(std::clamp(std::lround(m_patch.ops[Lead()].ratio * multiple), 128l, 40960l));
	}
	double LowMultiple() { static constexpr double values[] = {1, 1, 1, 2, 2, 3, 4, 0.5}; return values[m_random.Int(0, 7)]; }

	// Новый оператор на свободном месте. Огибающая — слышимого оператора-опоры,
	// у модулятора быстрее на hurry четвертей ступени и глубже на deeper.
	int Spawn(int like, double multiple, int hurry = 0, int deeper = 0)
	{
		const int index = m_next++;
		Operator op = m_patch.ops[like];
		op.input.fill(0);
		op.output = 0;
		op.pan = 0;
		op.wave = OFM8Patch::WaveSine;
		op.envShape = 0;
		op.level = 40;
		op.ratio = Harmonic(multiple);
		op.beat = 0;
		op.detune = static_cast<int16>(m_random.Int(-250, 250));
		op.placeX = op.placeY = OFM8Patch::AutoPlace;
		if(hurry && op.decay)
			op.decay = static_cast<uint8>(std::clamp(op.decay + hurry, 8, 220));
		if(op.decay)
			op.sustain = static_cast<uint8>(std::clamp(op.sustain + deeper, 0, 110));
		m_patch.ops[index] = op;
		return index;
	}

	void Connect(int from, int to, uint8 amount = 127) { m_patch.ops[to].input[from] = amount; }

	// Слышимый оператор тише опоры на quieter шагов.
	void Hear(int op, int quieter, int pan = 0)
	{
		m_patch.ops[op].output = OFM8Patch::MaxLevel;
		m_patch.ops[op].level = static_cast<uint8>(std::clamp(m_patch.ops[Lead()].level + quieter, 0, 100));
		m_patch.ops[op].pan = static_cast<int8>(pan);
	}

	int Spread() { return m_kind == Bass || IsDrum() ? 0 : m_random.Int(6, 30) * (m_random.OneIn(2) ? 1 : -1); }

	uint8 SoftWave()
	{
		static constexpr uint8 waves[] = {OFM8Patch::WaveSine, OFM8Patch::WaveSine, OFM8Patch::WaveSine2, OFM8Patch::WaveHalfSine, OFM8Patch::WaveTriangle, OFM8Patch::WaveHalfSine2};
		const uint8 wave = waves[m_random.Int(0, 5)];
		return ((Parts & PartWaves) && ((WaveMask >> wave) & 1)) ? wave : static_cast<uint8>(OFM8Patch::WaveSine);
	}
	bool NoiseAllowed() const { return (Parts & PartWaves) && ((WaveMask >> OFM8Patch::WaveNoise) & 1); }

	// Веер: один модулятор на все несущие и новые обертоны.
	void Fan()
	{
		const int lead = Lead(), mod = Spawn(lead, LowMultiple(), m_random.Int(4, 24), m_random.Int(6, 24));
		m_patch.ops[mod].level = static_cast<uint8>(Attenuation(Real(0.7, 2.6)));
		m_patch.ops[mod].wave = SoftWave();
		for(int op = 0; op < mod; op++)
			if(Heard(op))
				Connect(mod, op, static_cast<uint8>(m_random.Int(108, 124)));
		static constexpr double multiples[] = {2, 3, 4, 5, 6, 8, 1.5};
		int pan = Spread();
		const int count = std::min(Free(), m_random.Int(1, 3));
		for(int i = 0, at = m_random.Int(0, 3); i < count; i++, at += m_random.Int(1, 2), pan = -pan)
		{
			const int op = Spawn(lead, multiples[at % 7], m_random.Int(0, 20), m_random.Int(0, 20));
			Hear(op, m_random.Int(8, 20), pan);
			Connect(mod, op, static_cast<uint8>(m_random.Int(112, 127)));
		}
	}

	// Башня: модуляторы друг на друге над модулятором голоса.
	void Tower()
	{
		int target = PickModulator();
		const int lead = Lead(), floors = std::min(Free(), m_random.Int(2, 3));
		for(int i = 0; i < floors; i++)
		{
			const int op = Spawn(lead, LowMultiple(), m_random.Int(4, 30), m_random.Int(4, 30));
			m_patch.ops[op].level = static_cast<uint8>(Attenuation(Real(0.6, 2.4)));
			if(!i)
				m_patch.ops[op].wave = SoftWave();
			Connect(op, target);
			// Верхушка иногда возвращается в самый низ.
			if(i == floors - 1 && m_random.OneIn(3))
				Connect(lead, op, Amount(Real(0.2, 0.9), m_patch.ops[lead].level));
			target = op;
		}
	}

	// Кольцо: слышимый оператор через два новых модулирует сам себя.
	void Ring()
	{
		const int heard = PickHeard(), first = Spawn(heard, LowMultiple()), second = Spawn(heard, m_random.OneIn(2) ? 1.0 : LowMultiple());
		m_patch.ops[first].level = static_cast<uint8>(Attenuation(Real(0.5, 2.0)));
		m_patch.ops[second].level = static_cast<uint8>(Attenuation(Real(0.6, 2.4)));
		Connect(heard, first, Amount(Real(0.5, 2.0), m_patch.ops[heard].level));
		Connect(first, second);
		Connect(second, heard);
		if(m_random.OneIn(3))
			Connect(second, second, static_cast<uint8>(m_random.Int(96, 116)));
	}

	int Slow(double hertz, double radians)
	{
		const int op = Spawn(Lead(), 1.0);
		auto &slow = m_patch.ops[op];
		slow.flags = static_cast<uint8>((slow.flags | OFM8Patch::OpFixed) & ~(OFM8Patch::OpVibrato | OFM8Patch::OpTremolo));
		slow.fixedHz = static_cast<uint32>(std::max(1l, std::lround(hertz * 100.0)));
		slow.level = static_cast<uint8>(std::clamp(Attenuation(radians), 0, 100));
		slow.levelScale = 0;
		slow.rateScale = 0;
		slow.attack = OFM8Patch::InstantRate;
		slow.decay = slow.sustainRate = slow.sustain = 0;
		slow.release = 12;
		return op;
	}

	// Плывущая фаза: оператор в доли герца двигает фазу модуляторов, и обертоны
	// медленно перетекают, а высота стоит на месте.
	void Drift()
	{
		const int count = std::min(Free(), m_random.OneIn(3) ? 2 : 1);
		for(int i = 0; i < count; i++)
		{
			const double hertz = 0.25 * std::exp2(Real(0.0, 4.0));
			const int op = Slow(hertz, Real(3.0, 7.0) / std::max(1.0, hertz));
			const int target = PickOperator([&](int j) { return j != op && Modulates(j); });
			const int second = PickOperator([&](int j) { return j != op && j != target && (Heard(j) || Modulates(j)); });
			if(target >= 0)
				Connect(op, target);
			if(second >= 0 && (target < 0 || m_random.OneIn(2)))
				Connect(op, second, static_cast<uint8>(m_random.Int(100, 118)));
		}
	}

	// Яркость качается: LFO громкости только у модуляторов.
	void Wah()
	{
		const bool dull = PickOperator([this](int op) { return Modulates(op); }) < 0;
		if(Free() > 0 && (dull || m_random.OneIn(2)))
		{
			const int lead = Lead(), op = Spawn(lead, LowMultiple(), 8, 8);
			m_patch.ops[op].level = static_cast<uint8>(Attenuation(Real(1.0, 3.0)));
			Connect(op, lead);
		}
		static constexpr uint8 waves[] = {OFM8Patch::LfoSine, OFM8Patch::LfoSine, OFM8Patch::LfoTriangle, OFM8Patch::LfoSaw, OFM8Patch::LfoSquare, OFM8Patch::LfoNoise, OFM8Patch::LfoNoise};
		m_patch.ampLfoWave = waves[m_random.Int(0, 6)];
		m_patch.ampLfoRate = static_cast<uint16>(std::lround((m_patch.ampLfoWave == OFM8Patch::LfoNoise ? 400.0 : 60.0) * std::exp2(Real(0.0, m_patch.ampLfoWave == OFM8Patch::LfoNoise ? 2.0 : 3.6))));
		m_patch.ampLfoDepth = static_cast<uint16>(m_random.Int(600, 1900));
		if(m_random.OneIn(2))
			m_patch.flags |= OFM8Patch::LfoKeySync;
		for(int op = 0; op < m_next; op++)
		{
			if(!Modulates(op) || (m_patch.ops[op].flags & OFM8Patch::OpFixed))
				continue;
			m_patch.ops[op].flags |= OFM8Patch::OpTremolo;
			// LFO только ослабляет: середина хода остаётся на прежней яркости.
			m_patch.ops[op].level = static_cast<uint8>(std::max(m_patch.ops[op].level - m_patch.ampLfoDepth / 200, 8));
		}
	}

	// Смена тембра: второй голос нарастает, пока первый стихает.
	void Morph()
	{
		const int lead = Lead(), heard = Spawn(lead, m_random.OneIn(3) ? 2.0 : 1.0), mod = Spawn(lead, LowMultiple());
		const uint8 swell = static_cast<uint8>(m_random.Int(44, 84));
		for(int op : {heard, mod})
		{
			auto &o = m_patch.ops[op];
			o.attack = static_cast<uint8>(std::max(swell - (op == mod ? 6 : 0), 1));
			o.decay = static_cast<uint8>(m_random.Int(0, 40));
			o.sustain = static_cast<uint8>(m_random.Int(4, 16));
			o.sustainRate = static_cast<uint8>(std::min<int>(o.sustainRate, 48));
		}
		m_patch.ops[mod].level = static_cast<uint8>(Attenuation(Real(0.8, 3.0)));
		m_patch.ops[mod].wave = SoftWave();
		Hear(heard, m_random.Int(2, 9), Spread());
		Connect(mod, heard);
		if(m_random.OneIn(2))
			Connect(lead, heard, Amount(Real(0.3, 1.2), m_patch.ops[lead].level));
	}

	// Форманты: высокие несущие, которых раскачивает основной тон, — голосовой призвук.
	void Formant()
	{
		const int lead = Lead(), mod = Spawn(lead, 1.0);
		m_patch.ops[mod].level = static_cast<uint8>(Attenuation(Real(0.7, 2.0)));
		int multiple = m_random.Int(2, 5), pan = Spread();
		const int count = std::min(Free(), m_random.Int(2, 3));
		for(int i = 0; i < count; i++, pan = -pan)
		{
			const int op = Spawn(lead, multiple, i * m_random.Int(0, 16), i * m_random.Int(0, 12));
			Hear(op, m_random.Int(5, 12) + i * 4, pan);
			Connect(mod, op, static_cast<uint8>(m_random.Int(112, 127)));
			// Гласная меняется по ходу ноты.
			if(i && m_random.OneIn(2))
				m_patch.ops[op].attack = static_cast<uint8>(m_random.Int(56, 100));
			multiple += m_random.Int(2, 5);
		}
	}

	// Щелчок или дыхание в начале: быстрый оператор бьёт в фазу слышимых.
	void Strike()
	{
		const int lead = Lead(), op = Spawn(lead, 1.0);
		auto &hit = m_patch.ops[op];
		hit.attack = OFM8Patch::InstantRate;
		hit.decay = static_cast<uint8>(m_random.Int(120, 172));
		hit.sustain = static_cast<uint8>(m_random.Int(40, 100));
		hit.sustainRate = static_cast<uint8>(m_random.Int(60, 120));
		hit.levelScale = 0;
		const bool breath = !IsDrum() && m_random.OneIn(3);
		if(NoiseAllowed() && (IsDrum() || breath || m_random.OneIn(2)))
		{
			hit.wave = OFM8Patch::WaveNoise;
			hit.ratio = Harmonic(m_random.Int(2, 12));
			if(breath)
			{
				hit.sustain = static_cast<uint8>(m_random.Int(24, 40));
				hit.sustainRate = 0;
			}
			hit.level = static_cast<uint8>(Attenuation(Real(0.6, 2.2)));
		} else
		{
			static constexpr double multiples[] = {7, 9, 11, 13.5, 6.35, 14, 3.53};
			hit.ratio = Harmonic(multiples[m_random.Int(0, 6)]);
			hit.level = static_cast<uint8>(Attenuation(Real(1.0, 4.0)));
		}
		for(int i = 0; i < op; i++)
			if(Heard(i) && (i == lead || m_random.OneIn(2)))
				Connect(op, i, static_cast<uint8>(m_random.Int(116, 127)));
	}

	// Двойник модулятора в стороне на доли герца: тембр дышит одинаково на любой ноте.
	void Beat()
	{
		const int count = std::min(Free(), m_random.Int(1, 2));
		for(int i = 0; i < count; i++)
		{
			const int source = m_random.OneIn(3) ? PickHeard() : PickModulator();
			const int op = m_next++;
			m_patch.ops[op] = m_patch.ops[source];
			m_patch.ops[op].beat = static_cast<int16>(std::lround(100.0 * 0.4 * std::exp2(Real(0.0, 3.5))) * (m_random.OneIn(2) ? 1 : -1));
			m_patch.ops[op].input[op] = m_patch.ops[source].input[source];
			m_patch.ops[op].input[source] = 0;
			const uint8 quieter = static_cast<uint8>(std::min(m_patch.ops[source].level + 6, 110));
			m_patch.ops[op].level = m_patch.ops[source].level = quieter;
			if(m_patch.ops[op].output)
			{
				const int pan = Spread();
				m_patch.ops[op].pan = static_cast<int8>(pan);
				m_patch.ops[source].pan = static_cast<int8>(-pan);
			} else
			{
				for(int to = 0; to < op; to++)
					if(to != source && m_patch.ops[to].input[source])
						Connect(op, to, m_patch.ops[to].input[source]);
			}
		}
	}

	// Второй голос того же вида, и слышимый оператор одного раскачивает другого.
	void Cross()
	{
		const OFM8Patch other = Voice(m_random.OneIn(2));
		const int lead = Lead(), base = m_next, quieter = m_random.Int(3, 9), detune = m_random.Int(0, 500), pan = Spread();
		m_next += 4;
		for(int i = 0; i < 4; i++)
		{
			auto &op = m_patch.ops[base + i];
			op = other.ops[i];
			op.input.fill(0);
			for(int from = 0; from < 4; from++)
				op.input[base + from] = other.ops[i].input[from];
			op.detune = static_cast<int16>(op.detune + detune);
			if(op.output)
			{
				op.level = static_cast<uint8>(std::min(op.level + quieter, 126));
				op.pan = static_cast<int8>(pan);
			}
		}
		const int target = PickOperator([&](int i) { return i >= base && Heard(i); });
		if(target < 0)
			return;
		Connect(lead, target, Amount(Real(0.4, 2.0), m_patch.ops[lead].level));
		if(m_random.OneIn(2))
			Connect(target, m_random.OneIn(2) ? lead : PickOperator([](int i) { return i < 4; }), Amount(Real(0.2, 1.2), m_patch.ops[target].level));
	}

	// Негармонический куст: операторы на некратных частотах раскачивают друг друга.
	void Metal()
	{
		static constexpr double multiples[] = {1.41, 1.73, 2.09, 2.76, 3.53, 4.24, 5.4, 6.27, 7.13, 8.93};
		const int lead = Lead(), first = m_next, count = std::min(Free(), m_random.Int(3, 4));
		for(int i = 0, at = m_random.Int(0, 4); i < count; i++, at += m_random.Int(1, 2))
		{
			const int op = Spawn(lead, multiples[at % 10], m_random.Int(0, 24), m_random.Int(0, 20));
			m_patch.ops[op].level = static_cast<uint8>(Attenuation(Real(0.6, 2.4)));
			if(i & 1)
				Hear(op, m_random.Int(4, 14), Spread());
		}
		for(int i = 0; i < count; i++)
		{
			const int to = first + (i + 1) % count;
			Connect(first + i, to, Amount(Real(0.4, 1.8), m_patch.ops[first + i].level));
		}
		if(!m_random.OneIn(3))
			Connect(first, lead, Amount(Real(0.3, 1.5), m_patch.ops[first].level));
	}

	// Выстрел: медленный оператор с быстрым спадом — высота слетает вниз сама.
	void Zap()
	{
		const bool effect = m_kind == Effect || !IsDrum();
		const int op = Slow(Real(effect ? 1.5 : 4.0, effect ? 12.0 : 16.0), Real(8.0, 25.0));
		auto &zap = m_patch.ops[op];
		zap.decay = static_cast<uint8>(m_random.Int(effect ? 76 : 100, effect ? 128 : 144));
		zap.sustain = 90;
		zap.sustainRate = zap.decay;
		for(int i = 0; i < op; i++)
			if(Heard(i))
				Connect(op, i);
	}
};

// Голос выбранного вида со связями OFM8. amount приёмов: сначала устройство голоса,
// за ним движение; недавние приёмы выпадают реже.
inline OFM8Patch WovenOFM8(int kind, int amount, int operators = 0)
{
	static std::array<int, 4> recent{-1, -1, -1, -1};
	auto &random = Random();
	Weaver weaver{kind, operators ? operators : static_cast<int>(OFM8Patch::Operators)};
	uint32 taken = 0;
	const int moving = amount > 1 ? amount - 1 : random.OneIn(2) ? 0 : 1;
	for(int done = 0; done < amount; done++)
	{
		const bool more = done + 1 < amount;
		weaver.reserve = more && !random.OneIn(3) ? 1 : 0;
		int total = 0, picked = -1;
		for(int route = 0; route < NumRoutes; route++)
		{
			if(((taken >> route) & 1) || Weaver::Needs(route) > weaver.Free() || Weaver::Moves(route) != (done == moving))
				continue;
			const bool fresh = std::find(recent.begin(), recent.end(), route) == recent.end();
			const int weight = Weaver::Weight(kind, route) * (fresh ? 5 : 1);
			total += weight;
			if(weight && random.Int(1, total) <= weight)
				picked = route;
		}
		if(picked < 0)
			continue;
		weaver.Add(picked);
		taken |= 1u << picked;
		std::move_backward(recent.begin(), recent.end() - 1, recent.end());
		recent.front() = picked;
	}
	OFM8Patch patch = weaver.Result();
	if(random.HasVibrato(kind))
	{
		patch.pitchLfoDepth = static_cast<uint16>(random.Int(30, 120));
		patch.pitchLfoRate = static_cast<uint16>(random.Int(400, 650));
	}
	return patch;
}

// Новый голос для кнопки Random — по режиму. Без права менять схему связи ни к чему.
inline OFM8Patch FreshOFM8(int kind)
{
	auto &random = Random();
	const bool plain = CurrentMode == Mode::Classic ? random.Int(1, 5) <= 2 : random.OneIn(5);
	if((Parts & PartScheme) && !plain)
		return WovenOFM8(kind, CurrentMode == Mode::Classic ? random.Int(1, 2) : CurrentMode == Mode::Creative ? 2 : random.Int(2, 3), ChosenOperators);
	OFM8Patch patch = LayeredOFM8(kind);
	if(CurrentMode == Mode::Creative)
		patch = Mix(patch, LayeredOFM8(kind), DrawParts(PartFrequencies | PartEnvelopes | PartLevels | PartWaves, 50, true));
	else if(CurrentMode == Mode::Experimental)
		VaryOFM8(patch, true);
	return patch;
}

// Мутация схемы: иногда новая несильная связь между операторами, которые уже звучат.
inline void VaryLinks(OFM8Patch &patch)
{
	auto &random = Random();
	if(!Chance(Strength / 2))
		return;
	const uint8 used = patch.UsedMask();
	int target = -1, source = -1, seen = 0;
	for(int to = 0; to < static_cast<int>(OFM8Patch::Operators); to++)
		for(int from = 0; from < static_cast<int>(OFM8Patch::Operators); from++)
			if(((used >> to) & 1) && ((used >> from) & 1) && !patch.ops[to].input[from] && !(patch.ops[from].flags & OFM8Patch::OpFixed) && random.OneIn(++seen))
			{
				target = to;
				source = from;
			}
	if(target < 0)
		return;
	// 26–38 шагов по 0,75 дБ — сдвиг фазы от одного до трети радиана.
	const int quiet = random.Int(26, 38) - std::min<int>(patch.ops[source].level, 25);
	patch.ops[target].input[source] = static_cast<uint8>(OFM8Patch::MaxLevel - std::max(quiet, 1));
}

// Ровно столько операторов, сколько выбрал автор. Запертые и всё, что с ними
// соединено, остаются как есть, даже если их больше.
inline void FitOperators(OFM8Patch &patch, int count)
{
	if(!count)
		return;
	uint8 kept = patch.locked;
	for(size_t to = 0; to < OFM8Patch::Operators; to++)
	{
		for(size_t from = 0; from < OFM8Patch::Operators; from++)
		{
			if(!patch.ops[to].input[from])
				continue;
			if((patch.locked >> to) & 1)
				kept |= static_cast<uint8>(1u << from);
			if((patch.locked >> from) & 1)
				kept |= static_cast<uint8>(1u << to);
		}
	}
	Weaver::TrimOperators(patch, count, kept);
	for(int tries = 0; tries < 16 && Weaver::Count(patch) < count; tries++)
		Weaver::AddOperator(patch, kept);
}

}  // namespace RandomSound

OPENMPT_NAMESPACE_END
