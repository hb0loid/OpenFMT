/*
 * InstrumentFiles.h
 * -----------------
 * Purpose: Sample and instrument files: the Samples and Instruments tabs save to and open the same formats.
 * Notes  : (currently none)
 * Authors: OpenFMT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include "../soundlib/Snd_defs.h"
#include "openmpt/base/FlagSet.hpp"
#include "../common/FileReaderFwd.h"

#include <memory>
#include <optional>

OPENMPT_NAMESPACE_BEGIN

class CModDoc;
class CSoundFile;

namespace InstrumentFiles
{
	// Диалог сохранения и сама запись. fromInstruments — вызвано с вкладки
	// «Инструменты» и slot — номер инструмента, иначе — номер сэмпла.
	// all: сохранить все. Возвращает false, если пользователь отказался или запись не удалась.
	bool Save(CWnd *parent, CModDoc &modDoc, bool fromInstruments, uint32 slot, bool all);

	// Сэмпл, который звучит у инструмента на до пятой октавы (или первый, где есть звук); 0 — сэмплов нет.
	SAMPLEINDEX MainSample(const CSoundFile &sndFile, INSTRUMENTINDEX instr);

	// Файл инструмента (.sfz, .sf2 и другие, которых не знает загрузка сэмплов) в отдельную песню, инструмент 1.
	std::unique_ptr<CSoundFile> ReadAsInstrument(FileReader &file);

	// Файл без заголовка: спросить формат и прочитать в сэмпл. Пусто — пользователь отказался.
	std::optional<bool> ReadRawSample(CWnd *parent, CSoundFile &sndFile, SAMPLEINDEX smp, FileReader &file, bool &rememberFormat);
}

OPENMPT_NAMESPACE_END
