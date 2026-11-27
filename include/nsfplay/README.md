# nsfplay (NES APU emulation)

Copied from Dn-FamiTracker 0.5.0.2 (`Source/APU/nsfplay`, `Source/utils/variadic_minmax.h`),
which takes it from NSFPlay by Brad Smith (https://github.com/bbbradsmith/nsfplay) via exotracker.
The only change is the relative include of `variadic_minmax.h` in `nes_dmc.cpp`. Only the 2A03 pulse (`nes_apu`) and triangle/noise/DPCM (`nes_dmc`) units are used.
NSFPlay is distributed under a permissive license; see the NSFPlay repository.
