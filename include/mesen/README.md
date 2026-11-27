# Mesen (Namco 163 and FDS sound)

`Namco163Audio.h`, `FdsAudio.h`, `ModChannel.h` and `BaseFdsChannel.h` are copied from Dn-FamiTracker 0.5.0.2 (`Source/APU/mesen`), which takes it
from Mesen by Sour (https://github.com/SourMesen/Mesen). Mesen is licensed under the
GNU GPL version 3 only, so OpenFMT as a whole is distributed under GPL-3.0-only.
The only changes are the include lists (`<cstdint>` instead of FamiTracker's headers) and the class `ModChannel` renamed to `FdsModChannel` (OpenMPT has its own `ModChannel`).
