/*
 * OFM8Patch.h
 * -----------
 * Purpose: Instrument of OFM8, OpenFMT's own virtual FM synthesizer with eight operators.
 * Notes  : Такой микросхемы не существует: OFM8 — синтезатор OpenFMT. Величины
 *          выбраны так, чтобы голоса YM2612, YM2151, YM2414 и OPL3 ложились на
 *          него без подбора: шаг уровня 0,75 дБ, скорости огибающей в шкале YM
 *          (64 ступени, здесь ещё четверти), их же формы волны, SSG-EG, KSL.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "Snd_defs.h"

#include <algorithm>
#include <array>
#include <type_traits>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

struct OFM8Patch
{
	static constexpr size_t Operators = 8;
	static constexpr uint8 MaxLevel = 127;      // Шаг 0,75 дБ
	static constexpr uint8 InstantRate = 255;
	static constexpr uint16 RatioUnity = 1024;
	static constexpr uint16 AutoPlace = 0xFFFF;

	enum Wave : uint8
	{
		// Первые восемь — формы OPL3 в его нумерации.
		WaveSine = 0, WaveHalfSine, WaveAbsSine, WavePulseSine, WaveEvenSine, WaveEvenAbsSine, WaveSquare, WaveDerivedSquare,
		// Формы YM2414, которых нет у OPL3.
		WaveSine2, WaveHalfSine2, WaveEvenSine2, WaveEvenAbsSine2,
		WaveTriangle, WaveSaw, WaveNoise,
		NumWaves
	};
	enum LfoWave : uint8 { LfoTriangle = 0, LfoSaw, LfoSquare, LfoNoise, LfoSine, NumLfoWaves };
	// Закон громкости канала: шаги уровня (YM), закон OPL, амплитуда (как у сэмплов).
	enum VolumeLaw : uint8 { VolumeYM = 0, VolumeOPL, VolumeLinear, NumVolumeLaws };
	// Частота синтеза: от неё зависят обратная связь и заворот спектра.
	enum Clock : uint8 { ClockYM2612 = 0, ClockYM2151, ClockOPL3, NumClocks };
	enum OperatorFlags : uint8
	{
		OpFixed = 1, OpVibrato = 2, OpTremolo = 4,
		// Как у чипов: громкость канала или cutoff правят уровень самого оператора
		// (и его модуляцию тоже). Без этих флагов громкость — на выходе голоса.
		OpVolume = 8, OpCutoff = 16,
	};
	static constexpr uint8 VolumeStep = 255;  // Operator::volumeLevel: закон YM
	enum Flags : uint8
	{
		LfoKeySync = 2,        // LFO начинается с каждой нотой
		LfoOPMUnits = 4,       // команды LFO — в единицах YM2151, иначе YM2612
		FnumSlides = 8,        // слайды вне линейного режима Furnace — в единицах YM2612
		SteppedRates = 16,     // Скорости огибающей меняются с нотой ступенями, как у чипов
		ClipVoice = 1,        // сумма выходов ограничена размахом одного оператора (ЦАП YM2612)
	};

	// Что ведут макросы оператора у этого голоса — в единицах Operator, а не
	// регистров чипа (FMMacro::ForOperator). Арпеджио и высота — как у YM2414.
	enum MacroField : uint8
	{
		MacroTremolo = 0, MacroAttack, MacroDecay, MacroFactor, MacroRelease, MacroSustain, MacroLevel, MacroDelay, MacroPan,
		MacroFixedHz, MacroSustainRate, MacroInput, MacroOutput, MacroLevelScale, MacroVibrato, MacroWave,
	};
	static constexpr int32 FactorUnity = 65536;  // MacroFactor: множитель частоты оператора

	struct Operator
	{
		uint16 ratio = RatioUnity;  // Отношение частоты, 6.10
		int16 detune = 0;      // Сотые доли цента
		int16 beat = 0;        // Сотые доли герца, прибавляются к ноте (до умножения на ratio)
		uint32 fixedHz = 44000;  // Сотые доли герца, при OpFixed
		uint8 wave = WaveSine;
		uint8 level = MaxLevel;  // Ослабление, 0 — громче всего
		// Скорости в четвертях ступени YM на ноте C-5; 0 — стоит на месте.
		uint8 attack = InstantRate, decay = 0, sustainRate = 0, release = 160, reverb = 0;
		uint8 sustain = 0;       // Уровень перехода ко второму спаду, по 0,75 дБ
		uint8 rateScale = 2;     // Ускорение огибающей, четверти ступени на октаву
		uint8 levelScale = 0;    // KSL OPL: 0, 1 — 3 дБ, 2 — 1,5 дБ, 3 — 6 дБ на октаву
		uint8 envShape = 0;      // 0 — обычная огибающая, 8–15 — режимы SSG-EG
		uint8 envShift = 0;      // Глубина огибающей вдвое меньше за шаг (EG shift YM2414)
		uint8 flags = OpVibrato;
		uint8 output = 0;        // Громкость на выходе: 0 — не выходной, 127 — полная
		int8 pan = 0;            // -64…64
		uint8 volumeLevel = VolumeStep;  // При OpVolume / OpCutoff: уровень TL 0–63 для закона OPL
		int8 scaleOffset = 0;    // Поправка KSL, по 0,375 дБ
		// Место на схеме редактора, доли поля; AutoPlace — расставляет редактор.
		uint16 placeX = AutoPlace, placeY = AutoPlace;
		// Чем модулируется: громкость каждого оператора на входе, 0 — нет связи.
		// Свой собственный — обратная связь.
		std::array<uint8, Operators> input{};
		uint16 delay = 0;        // Задержка атаки после начала ноты, десятые доли миллисекунды

		bool operator==(const Operator &) const = default;
	};

	std::array<Operator, Operators> ops{};
	int8 gain = 0;                 // Громкость голоса, четверти децибела
	uint8 volumeLaw = VolumeYM;
	uint8 flags = 0;
	uint8 pitchLfoWave = LfoTriangle, ampLfoWave = LfoTriangle;
	uint16 pitchLfoRate = 500, ampLfoRate = 500;  // Сотые доли герца
	uint16 pitchLfoDepth = 0;      // Десятые доли цента
	uint16 ampLfoDepth = 0;        // Сотые доли децибела
	uint8 clock = ClockYM2612;
	uint8 locked = 0;              // Операторы, которых не трогает Random (бит 0 — первый)

	bool operator==(const OFM8Patch &) const = default;

	// Звучащий голос для нового инструмента: две пары «модулятор → несущая».
	static OFM8Patch Default()
	{
		OFM8Patch p;
		auto &m1 = p.ops[0], &c1 = p.ops[1], &m2 = p.ops[2], &c2 = p.ops[3];
		m1.level = 36; m1.decay = 72; m1.sustain = 40; m1.input[0] = 95;
		c1.level = 8; c1.decay = 60; c1.sustain = 16; c1.sustainRate = 36; c1.release = 120; c1.output = 127; c1.input[0] = 127;
		m2.ratio = 2 * RatioUnity; m2.level = 40; m2.decay = 80; m2.sustain = 48;
		c2.level = 14; c2.decay = 64; c2.sustain = 20; c2.sustainRate = 36; c2.release = 120; c2.detune = 400; c2.output = 127; c2.input[2] = 127;
		return p;
	}

	// Участвует ли оператор в звуке: выходной или модулирует участвующий.
	uint8 UsedMask() const
	{
		uint8 used = 0;
		for(size_t op = 0; op < Operators; op++)
			if(ops[op].output && ops[op].level < MaxLevel)
				used |= static_cast<uint8>(1u << op);
		for(uint8 previous = 0; previous != used;)
		{
			previous = used;
			for(size_t op = 0; op < Operators; op++)
				for(size_t src = 0; (used & (1u << op)) && src < Operators; src++)
					if(ops[op].input[src] && ops[src].level < MaxLevel)
						used |= static_cast<uint8>(1u << src);
		}
		return used;
	}

	// Патч в байтах: версия, общие поля, число операторов, размер записи оператора
	// и записи. Новые поля дописываются в конец записи, старые читатели их пропустят.
	// Заморожен с 1.0: порядок, смысл и номера значений (формы волны, законы, флаги) не
	// меняются; новые номера — только следующие. Проверка — TestOFM8Format в test/test.cpp.
	static constexpr uint8 Version = 1;
	static constexpr size_t HeaderSize = 18, OperatorSize = 39, MinOperatorSize = 35;
	static constexpr size_t DelayOperatorSize = 41;  // С задержкой атаки: пишется, только когда она где-то есть

	std::vector<uint8> Serialize() const
	{
		std::vector<uint8> out;
		const bool delays = std::any_of(ops.begin(), ops.end(), [](const Operator &op) { return op.delay != 0; });
		const size_t operatorSize = delays ? DelayOperatorSize : OperatorSize;
		out.reserve(HeaderSize + Operators * operatorSize);
		const auto u8 = [&out](int v) { out.push_back(static_cast<uint8>(v)); };
		const auto u16 = [&u8](int v) { u8(v); u8(v >> 8); };
		u8(Version); u8(gain); u8(volumeLaw); u8(flags); u8(pitchLfoWave); u8(ampLfoWave);
		u16(pitchLfoRate); u16(ampLfoRate); u16(pitchLfoDepth); u16(ampLfoDepth);
		u8(Operators); u8(static_cast<int>(operatorSize)); u8(clock); u8(locked);
		for(const auto &op : ops)
		{
			u16(op.ratio); u16(op.detune); u16(op.beat); u16(static_cast<int>(op.fixedHz & 0xFFFF)); u16(static_cast<int>(op.fixedHz >> 16));
			u8(op.wave); u8(op.level); u8(op.attack); u8(op.decay); u8(op.sustainRate); u8(op.release); u8(op.reverb);
			u8(op.sustain); u8(op.rateScale); u8(op.levelScale); u8(op.envShape); u8(op.envShift); u8(op.flags); u8(op.output); u8(op.pan); u8(op.volumeLevel); u8(op.scaleOffset);
			for(const auto v : op.input)
				u8(v);
			u16(op.placeX); u16(op.placeY);
			if(delays)
				u16(op.delay);
		}
		return out;
	}

	static bool Deserialize(const uint8 *data, size_t size, OFM8Patch &patch)
	{
		if(size < HeaderSize || data[0] < 1 || data[14] < 1 || data[14] > Operators || data[15] < MinOperatorSize
			|| size < HeaderSize + size_t(data[14]) * data[15])
			return false;
		const auto word = [](const uint8 *p) { return static_cast<uint16>(p[0] | (p[1] << 8)); };
		OFM8Patch p;
		p.gain = static_cast<int8>(data[1]);
		p.volumeLaw = data[2];
		p.flags = data[3];
		p.pitchLfoWave = data[4];
		p.ampLfoWave = data[5];
		p.pitchLfoRate = word(data + 6);
		p.ampLfoRate = word(data + 8);
		p.pitchLfoDepth = word(data + 10);
		p.ampLfoDepth = word(data + 12);
		p.clock = data[16];
		p.locked = data[17];
		for(size_t i = 0; i < data[14]; i++)
		{
			const uint8 *r = data + HeaderSize + i * data[15];
			auto &op = p.ops[i];
			op.ratio = word(r);
			op.detune = static_cast<int16>(word(r + 2));
			op.beat = static_cast<int16>(word(r + 4));
			op.fixedHz = word(r + 6) | (static_cast<uint32>(word(r + 8)) << 16);
			uint8 *const fields[] = {&op.wave, &op.level, &op.attack, &op.decay, &op.sustainRate, &op.release, &op.reverb,
				&op.sustain, &op.rateScale, &op.levelScale, &op.envShape, &op.envShift, &op.flags, &op.output};
			r += 10;
			for(auto *field : fields)
				*field = *r++;
			op.pan = static_cast<int8>(*r++);
			op.volumeLevel = *r++;
			op.scaleOffset = static_cast<int8>(*r++);
			for(auto &v : op.input)
				v = *r++;
			if(data[15] >= OperatorSize)
			{
				op.placeX = word(r);
				op.placeY = word(r + 2);
			}
			if(data[15] >= DelayOperatorSize)
				op.delay = word(r + 4);
		}
		p.Sanitize();
		patch = p;
		return true;
	}

	// Файл может быть испорчен: значения вне диапазона приводятся к допустимым.
	void Sanitize()
	{
		const auto limit = [](auto &v, int lo, int hi) { v = static_cast<std::remove_reference_t<decltype(v)>>(v < lo ? lo : v > hi ? hi : v); };
		limit(volumeLaw, 0, NumVolumeLaws - 1);
		limit(pitchLfoWave, 0, NumLfoWaves - 1);
		limit(ampLfoWave, 0, NumLfoWaves - 1);
		limit(pitchLfoRate, 0, 20000);
		limit(ampLfoRate, 0, 20000);
		limit(pitchLfoDepth, 0, 12000);
		limit(ampLfoDepth, 0, 9600);
		limit(clock, 0, NumClocks - 1);
		for(auto &op : ops)
		{
			limit(op.ratio, 1, 65535);
			limit(op.detune, -12000, 12000);
			if(op.fixedHz > 2000000)
				op.fixedHz = 2000000;
			limit(op.wave, 0, NumWaves - 1);
			limit(op.level, 0, MaxLevel);
			limit(op.sustain, 0, MaxLevel);
			limit(op.rateScale, 0, 32);
			limit(op.levelScale, 0, 3);
			if(op.envShape < 8 || op.envShape > 15)
				op.envShape = 0;
			limit(op.envShift, 0, 3);
			limit(op.output, 0, MaxLevel);
			limit(op.pan, -64, 64);
			for(auto &v : op.input)
				limit(v, 0, MaxLevel);
		}
	}
};

OPENMPT_NAMESPACE_END
