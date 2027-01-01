# OpenFMT changelog

[По-русски](CHANGELOG.ru.md)

## 2.2 — 2027-01-01

- Room Reverb has a new sound: early reflections of a room and a dense tail without metallic ringing. Room, studio, hall, church and plate, separate decay of lows, mids and highs, distance, diffusion, modulation, ducking and 15 presets. Songs made with the old one keep its decay time and about the same loudness.
- Furnace YM presets keep and play volume macros across import and export.
- Compact SPC import fits volume and panning to the audible part of each row and follows continuous pitch glides more closely.
- GYB and WOPN banks keep their default LFO rate. WOPN import skips blank slots and checks bank versions and sizes.
- Random for OFM8 adds new keyboard and percussion voices.
- Furnace import preserves all steps in YM2612 CH3 volume macros, including sequences longer than the instrument envelope can hold.

### Timeline

- “Turn into an Instrument and Notes” in the menu of an audio segment cuts the recording at its hits: each piece gets its own key of a new instrument, and the segment becomes notes that play it as before. Rearrange a drum loop, drop hits or change the tempo from there.
- Every track can have its own height: drag the bottom edge of its name. A double-click there, or “Default Height” in the track menu, makes it like the others again. Zooming the height still changes all tracks together, and the song remembers the heights.
- “Arpeggio Up”, “Down” and “Up and Down” in the “Change” menu of the notes play the notes of a selected chord one after another, one grid step each.
- A small mark on the ruler shows the place of the mouse over the tracks and in the piano roll.
- Notes you hear while editing in the piano roll have the volume of the note and the volume, panning and effects of its track. They used to sound at full volume.
- When you last worked in the timeline, playback started from the Samples, Instruments or General tab begins at the timeline cursor, not at the place left in the pattern editor.
- The ruler is a separate lighter strip with beat and grid marks and brighter bar numbers, over the tracks and in the piano roll.
- Faster piano roll rendering during smooth scrolling.
- A new song grows with its segments: while its patterns are empty, a recording longer than the song makes the song longer, and the empty pattern leaves the track area. Del removes an empty last pattern too, and “Song without Patterns” in the pattern menu does the same. The empty pattern track comes back with the button at the right end of the toolbar.
- The end of the song can be dragged on the ruler, or set in its right-click menu, in every song. With notes in the patterns this adds empty patterns at the end.
- Notes typed into the patterns of a song without patterns stay in their bar, and the pattern track comes back. The next change of the timeline used to drop them from the song.
- Tempo from a recording: right-click the tempo or an audio segment. OpenFMT offers the tempo it heard, half and double of it, sets the song to it and moves the segment so that its beats meet the grid.
- Changing the tempo keeps the ends of audio segments at the same place of the recording. Undo brings back the tempo and the segments.
- Songs with classic tempo round a tick to whole samples, so 140 BPM plays as 140.09 at 44100 Hz and a recording drifts away. “Exact Tempo, without Rounding” in the right-click menu of the tempo, or in the compatibility settings, turns this off for a song. Songs with modern tempo, all new ones included, were exact already.
- The piano roll is hidden by default, the tracks take the whole window. Double-click a segment to open it in the whole window, Esc goes back. To keep the editor under the tracks as before, drag their bottom edge up; dragged all the way down, it hides again. The choice is remembered.
- The instruments are chosen in the song tree of the side panel, the timeline has no list of its own. Click one for new notes, drag it onto a track for a new segment. Its menu uses it for the selected notes or the whole segment, or selects the notes it plays.
- Shift+click and Shift+drag in the piano roll add notes to the selection or take them off, and the selection stays while you try instruments from the side panel. Ctrl+drag copies the notes.
- Right-click the button that shows the notes of other segments to choose their transparency.
- Pitch curves of notes can be smooth: the line goes through all points without corners and never beyond them. New curves are smooth, straight lines are drawn with Shift. “Smooth Pitch Curve” in the menu of the notes switches existing ones and removes the double points left by pattern slides. With the pitch curve button on, a right click past the points opens this menu.
- Graphs of volume, effects and tempo have smooth lines too, in the graph editor and in the strip below the notes. New ones are smooth; the “Smooth” button or a right click past the points switches the whole graph, or several selected points. Dragging the middle of a line still bends it.
- Points of graphs and of pitch curves have handles, like the pen in graphics programs. Ctrl+drag pulls them out of a point, dragging a handle shapes the line on both sides, with Ctrl on one side only, with Shift it stays level. Ctrl+click turns a corner into a smooth point and back. A new point on such a line does not change its shape, and cutting a note keeps its pitch curve exactly.
- Right-click past the points of a graph: fill it, or the selected part, with a sine, triangle, ramp, square, sidechain or random steps, repeated every 4 bars to 1/4 beat; flip it vertically or in time.
- Several selected points of a graph have a frame: its sides stretch them in time and in height. Ctrl+C, Ctrl+X, Ctrl+V and Ctrl+A also work with graphs in the strip below the notes.
- Freehand drawing of the pitch of notes is removed: pitch curves are made of points and handles.
- “Split into Tracks” turns a slide written on every other row, or stopping on the first tick of a row, into one even line instead of stairs. “Smooth Pitch Curve” does the same with notes split earlier.
- “Split into Tracks” makes one long segment per channel. Only patterns that are used in the song more than once get segments of their own, so that their repeats stay linked. Volume and pan changes under a held note stay inside that note instead of cutting it into pieces, volume slides go tick by tick, late vibrato is kept as a delay. The change is drawn inside the note and in the strip below; the menu of the notes splits a note at these changes or clears them.
- A pitch curve may go on after the end of its note: the fading sound keeps sliding. “Split into Tracks” uses this for slides that continue after a note off, points can be dragged there by hand.
- Several selected notes have a frame: its left and right sides stretch them in time, together with their pitch curves, slides and commands.
- Shift+drag in the strip below the notes sets a straight line of values: an even crescendo, fade or pan sweep. If some of the notes under it are selected, only they change.
- The note menu copies the pitch curve of a note and pastes it to all selected notes.
- Notes and points of graphs are pasted at the playhead, like segments. They used to go right after the selected ones. The playhead then moves past them by whole beats, so pressing Ctrl+V again repeats a phrase in time. With the playhead outside the open segment, they are pasted after the selected ones as before.
- In the piano roll, S splits notes at the cursor, and [ and ] move their start and end to it, like with segments: selected notes, or all notes under the cursor if none of the selected ones is there. The pitch curve and volume changes stay in place. Slide is now Shift+L.
- Smooth movement: scrolling and zoom start fast and stop softly in the timeline, the piano roll, patterns, samples, envelopes, the tree, lists and tables. Notes, their values in the strip and segments glide to their new place in the same way when moved, changed or undone; new notes grow and deleted ones fade. It can be turned off in the options, page Mouse.
- Select Beat and Select Measure no longer crash when there is no pattern or its signature is not set.
- The piano roll knows the scale of the song: the “Scale” button darkens the rows outside it, its menu finds the scale from the notes. On request new and moved notes stay in the scale; Alt puts a note anywhere. “Add Chord” offers the triad and the seventh chord of the scale, “Change” moves notes into it. The scale is saved with the song.
- Ctrl+click a piano key selects all notes of this pitch in the segment, Shift+click adds them. “Duplicate” in the note menu repeats the selected notes right after themselves.
- The strip below the notes shows operator levels, volume, pan and other graphs as a line or as bars. “By Notes” gives every note a bar of its own: the value holds from the start of the note to the start of the next one, the other notes keep theirs. Drag across several notes, Shift+drag for a straight line, double-click for an exact value, right button for the value of the instrument itself.
- Points of graphs are selected with a frame by plain dragging past the line; Shift adds, Shift+click adds or removes one. A click past the line still adds a point. Points of pitch curves are selected the same way: move them together with the mouse or the arrow keys, delete them, copy them and paste them at the playhead.
- The red line in the editor can be dragged: it sets the end of the segment, longer or shorter, but not before the start of the last note. With no notes at the cursor or after it, ] puts the end there too.
- The playhead can be placed past the end of a segment or of the song. Playing from there starts at the beginning of the open segment.
- Scrolling and zooming the timeline in a large window draw 2 to 3 times as many frames, usually at the rate of the monitor.
- Alt+wheel in the piano roll changes what the strip below shows for the selected notes: volume, pan, fine pitch, glide time, vibrato, or the selected points of a graph. Without a selection it changes the key height, as before.
- Undo and redo keep the selection of notes and points.
- Stretching a segment also stretches the pitch curves, slides and commands of its notes.
- When patterns become segments, a slide over several rows is one line instead of two points on every row.
- In the piano roll, Ctrl+wheel transposes the selected notes by a semitone and Shift+wheel gives them the previous or next instrument of the list, keeping the pitch. Drums go to the previous or next row. Ctrl+Shift+wheel scrolls up and down. With nothing selected, Ctrl and Shift scroll as before. All of it can be changed on the Mouse page of the settings.
- A part can be played with several samples, such as open and muted guitar. A row on the keys sets only the pitch, the color shows the sample. Select notes and click an instrument in the side panel, or Alt+click and Alt+drag over notes. The pitch, the place and the volume stay.
- Drums in the same segment get rows of their own above the keys: a click adds a hit, the right button erases it. They are not on the keys and do not move when the notes are transposed. In merged drum tracks, samples that sound together on a single note become such rows by themselves. The menu of an instrument in the side panel switches it between rows and keys. The arrow next to the keys folds them.
- The transparent notes of other segments come only from tracks you hear: muted ones, and those silenced by solo, are not shown.
- The editor opened on the whole window has a tab of its own next to Timeline. Click Timeline for the tracks and Piano Roll to go back to the notes.
- The wheel over a volume or pan fader of a track changes it without Ctrl.
- The piano roll on the whole window shows the track of its segment in the toolbar: the list opens another track at the same place of the song, M and S mute and solo it. PgUp and PgDn go to the previous and next track, the middle button on a transparent note opens its segment.
- M and S of tracks can be dragged over several tracks. Ctrl+click S leaves solo only on this track, again: on none.
- Parts of the song: in songs without patterns, right-click a marker to repeat everything up to the next marker on all tracks, move it earlier or later, or cut it out. Markers go along, undo takes one step. “Repeat the Loop Part” in the menu of the ruler does the same with the loop.

### General

- The export window says that separate files are made for the tracks of the timeline too, not only for channels.
- Samples have cards on the General tab, next to channels and instruments: name, level, volume, pan, sends and an effect chain of their own. The effects of a sample replace those of its instrument and channel for its notes.
- The sidechain input is chosen by groups: channels, samples, instruments. Several samples and instruments can be chosen together.
- Fixed: the wheel moved horizontal sliders, such as volume and pan on the General tab, the wrong way. Wheel up is more now.

### Main toolbar

- The metronome button moved here from the pattern toolbar, next to MIDI recording. It works on every tab, and so does its key.

### Side panel

- The song tree has a new look: instruments and samples have the colors of the timeline, numbers stand in a column, sections show how many items they hold, long names are shortened. Sounding instruments are larger, muted ones are outlined. An unnamed instrument shows its sample or chip.
- Fixed: saving a song scrolled the tree away from the open list.

### Instruments

- “Turn into an Instrument” in the menu of the sample editor does the same with a sample or its selected part and shows beforehand how many pieces there will be. The sample itself stays as it is.
- Points of an instrument envelope are selected with a frame: drag past the points. Shift adds, Shift+click adds or removes one. Selected points move together with the mouse and the arrow keys, can be deleted, copied and pasted under the mouse; Ctrl+drag also shifts everything to the right of them. Shift+click past the points still adds a new one.
- Samples on the keys: the piano button next to the envelope buttons, or Ctrl+Shift+E, shows a large keyboard in place of the envelope. Every sample is a colored bar above its keys. Drag a sample from the side panel or a file from Explorer onto the keys, drag the borders between bars, press Del to remove one. Several files dropped together get one key each. A right click on a key chooses its sample from a list.
- “One pitch” makes all keys of a bar play the same note, C-5 unless you choose another. “By keys” brings the previous notes back. In XM songs every key always plays its own note, so these buttons are hidden there.
- Click a key to select this one note, or drag over the bars or the keys, or Shift+click, to select several. Up and Down transpose the selection by a semitone, with Ctrl by an octave. A sample dropped on them or chosen from the menu takes only these keys. “One pitch”, “By keys”, transposition and Del also change only the selection, so one instrument can hold drums on one pitch and two octaves that follow the keys. “Original Pitch on This Key” in the right-click menu sets the key that plays the sample unchanged.
- A sample dropped straight on a key takes this key only. Instruments can be dropped too, from the song tree, from other songs, from sound banks and files: they bring their samples and pitches, while volume, envelopes and other settings stay those of the open instrument.
- The keys that sound are lit during playback. The keyboard replaces the note map table and the Sample Map window. Songs keep their maps and sound as before.
- An instrument or a sample from the side panel can be dropped right onto the OFM8 editor and onto the graphs inside the editors. It was not accepted there before.
- Furnace presets (.fui) for OPL, OPLL and ESFM open on their own. Before, they were read only inside a .fur song.
- A preset loaded into an empty slot gets linear volume at once, like a new instrument. Over an existing chip instrument, that instrument's volume setting stays.
- Chip instruments and samples brought from files or other songs get linear volume too, unless the song already has chips with chip volume. Their default volume, volume envelope and fade-out are recalculated, so that they sound as they did. Before, they silently kept chip volume, where half the volume can be about ten times quieter.
- Fixed a crash in the OFM8 editor: type a number with a double-click, click a field at the top of the window, then return to the editor. Leaving the samples page and coming back did the same.
- Fixed: after switching from an FM chip instrument to an ordinary sample, the keyboard focus could stay on a hidden button of the chip editor.

### Linux

- OpenFMT no longer crashes on start while the screen is shared with system sound, or with any other virtual sound device that has no description. Such devices are listed under their system name.
- MIDI files play at once: the package has its own set of General MIDI instruments, GeneralUser GS. In Windows they come from the system, so the sound differs. The set is also in the side panel.
- If a MIDI file still has instruments without sound, OpenFMT says so and tells where to choose a sound bank.

## 2.1 — 2026-12-31

### Timeline

- The patterns of a song can be split into tracks, one per channel: right-click the pattern strip. Volume, effects and mute of the channel go to the track, the patterns are muted.
- Converting a pattern to notes keeps the effects of its channels.
- Converted notes keep the balance of the patterns: levels and parameters of FM operators, channel volume, volume above the default of the sample, sample offset, panning.
- The piano roll has its own cursor: it runs with the song, a click or drag on the bar numbers moves it. The numbers are bars of the song.
- Double-click a segment, or press E, and its editor takes the whole window. Esc goes back.
- Ctrl+wheel always scrolls up and down, also with notes selected. Ctrl+Shift+wheel transposes by a semitone. The tracks and the piano roll have vertical scroll bars.
- Notes in the piano roll have outlines and do not merge. The key under the mouse shows its name.
- Fixed: a note that started silent stayed silent, and an FM note after a fade had no attack.
- The lane below the piano roll can be resized by its upper edge. Besides note values it shows and edits graphs: volume and panning of the track or instrument, filter, levels of FM operators, any other parameter.
- New graphs for FM instruments: vibrato, tremolo and speed of the LFO.
- J merges the selected segments into one, from one track or several. Notes keep their instruments, volume and panning of the tracks go into the notes. Audio is glued into a new sample as before.
- The strip with the whole song has a menu and can be hidden.
- Fixed: after a jump during playback, notes that were already sounding started at full volume. They now continue with their envelope, fade and slides.
- Undo keeps the same segment open.
- Track volume and pan are real faders: the thumb does not jump when grabbed, Shift moves it ten times finer, Ctrl+wheel changes it in steps, double-click resets it. Volume is shown in decibels, 0 dB is at three quarters of the way; double-click the number to type a value.
- Every effect of a track has its own dry/wet fader in the list.
- Buttons have icons, their descriptions pop up under the mouse. The long hints moved to the status bar.
- The position is shown in large digits above the track names. Below them is a zoom slider.
- When all patterns are muted, their strip becomes thin and leaves room for the tracks.
- Rounder segments and notes, thicker level meters, six tracks visible by default.
- Undo after moving tracks puts their effects back on the right tracks.
- The piano roll opens where most of the notes are. Small arrows show that there are notes above or below; a click scrolls to them.
- In a narrow window the buttons of the piano roll and of the toolbar no longer run off the edge.

### Instruments

- Linear volume for chip instruments: a check box on the Samples page. Half the volume is 6 dB quieter, as with samples. New instruments have it on, and it stays on when a preset is loaded into them. Existing songs keep the old behaviour until it is turned on.
- Scripts > Switch Chip Instruments to Linear Volume turns it on in the whole song and recalculates notes, slides, envelopes and fades, so the song keeps its balance.
- Scripts > Switch Chip Instruments to Chip Volume does the reverse.
- The check box offers to recalculate the song for one instrument.
- Volume of tracks and volume graphs is linear for PSG and AY too.

### Furnace import

- Sound Unit: ring modulation by the next channel; the effects of waveform, pulse width, noise mode, resonance, filter mode and cutoff (10xx, 12xx, 13xx, 14xx, 4xxx) are read; the triangle has its true level.
- Sound Unit: the chip's echo becomes an Echo plugin on its channels; sweeps of volume, frequency and cutoff (15xx-1Dxx, 20xx-22xx), phase reset timer (1Exx, 1Fxx), slides of pulse width and cutoff (23xx-26xx), instrument hardware sequences and swapped frequency and timer roles.
- Sound Unit samples: true level (they were 6 dB too quiet), the channel filter, playback without smoothing, as on the chip.
- Voices with a resonant filter are no longer clipped.
- YM2612, YM2151, YM2414: with hard envelope reset, a note starts from silence as in Furnace. Slow attacks no longer begin at the level of the previous note. Songs saved in 2.0 and earlier sound as before.
- YM2612: the chip type of the song is kept, so the output has the distortion of the YM2612, or none with YM3438 and YMF276.
- FM volume macros have the depth they have on the chip. FM drums on channel 6 are no longer quieter or louder than they should be.
- Hits of the noise channel no longer start dull.
- SID3 songs open: all waveforms, mix modes, feedback, modulation between channels, four filters with distortion, samples and wavetables of the last channel.
- ESFM: macros of the operators play as they change, not only their first value.
- SID and SNES: a note off releases the note instead of cutting it. SNES release modes have their own shapes.
- POKEY: true octave (it was one too low), the filter between channels.
- Songs saved by the development version of Furnace (with the new file header) open. Songs with the klattsch speech chip do not yet.
- New chip: 5E01.
- NES triangle: fades no longer make it quieter, as on the chip it is either on or off.
- OPL4: the levels of FM and samples set in the song are used.

### Settings

- Automatic updates: with the checkbox on the Update page on, a new version is downloaded in the background, checked and installed after OpenFMT is closed. If something goes wrong, the previous version is restored. Off by default.
- New page Mouse: what the wheel does with and without Ctrl, Shift and Alt in patterns, the timeline, the piano roll, samples and envelopes, and how fast it scrolls.
- The Keyboard page has one list with sections, search by name or by key, and shortcuts next to the names.

## 2.0 — 2026-12-29

### Linux

- First version for Linux with everything the Windows version has.
- VST2, VST3 and CLAP plugins open their windows inside the tracker or run in a separate process.
- Plugins made for Windows run through Wine, each in its own process. If one crashes, the tracker keeps running.
- Sound through PulseAudio, PortAudio or RtAudio, MIDI input.
- Archive for any folder with `install.sh`, and a `.deb` package.
- After a crash the tracker writes a report and saves the modified songs.
- `openfmt -shared` opens files in the tracker that is already running.

### Interface

- New shell: fields, lists, buttons and cards in one rounded style, vector icons.
- Windows follow the scale of the screen they are on, also when moved between screens.
- Smooth lines of samples, envelopes, oscilloscopes and automation. Envelopes are filled, sample loops are shaded.
- Song tabs can be dragged to another place, the order is remembered.
- The main toolbar moves to any edge of the window or floats in its own window.
- Settings show their sections as a list on the left.
- Panes resize while the splitter is dragged, Esc brings the old size back.
- Level meters are solid and mark clipping.
- Names of muted channels are dimmed over the oscilloscopes.
- Screen readers see every control.
- Lower processor load while a song plays, especially on the timeline.
- Remaining windows, lists and key command names are translated.

### Mouse and keyboard

- The wheel changes a number or a list under the mouse without a click.
- Note keys work after clicking any control in Samples and Instruments.
- Enter in a text field finishes typing and returns the keys to the lower half of the window.
- An open list gets all the keys. Lists with a text field understand arrows, Enter, Esc and F4.
- A second click on a drop-down list closes it.

### File browser

- Back, forward, parent folder, favourite and recent folders, sorting.
- The path is clickable and can be typed.
- Search looks into subfolders.
- Files play on selection, the waveform and the format are shown below.
- Double-click or Enter adds the file to the song.
- Looped sounds and chip presets stop when the key is released.

### Timeline

- Segments, loop, markers and the song end stick to edges, markers and the cursor.
- Alt + drag moves the contents inside a segment.
- Ripple editing (R): the following segments move along. Shift+Del deletes and closes the gap.
- Segments can be muted (U), glued into a sample (J), split by silence or by hits, aligned to the grid, repeated.
- Several takes in one segment: every recording pass can become a new one. T and Shift+T choose the take.
- Track folders with their own volume, pan, mute, solo, effects and graphs.
- Track colours, level meters on tracks, duplicating a track with its effects.
- Graphs are drawn by hand (P), the pitch of notes too (Shift+P). Shift makes a straight line.
- Plugin knobs, track volume and pan are recorded into graphs.
- Notes: chords, humanize, swing, strum, reverse, split, extend to the next one.
- Overview strip with the whole song at the bottom.
- The ruler moves the cursor, the strip above it sets the loop.
- Patterns can be moved, copied, repeated, cut, pasted and removed on the pattern strip.
- Audio starts and ends exactly instead of at the next tick.
- Audio that is not on the timeline can be removed from the song.
- Export with one file per track.

### Patterns

- A place in the order can be muted from the order list or the timeline (U). Other repeats of the pattern keep playing.
- Channel separators line up with the channel headers.
- Fixed: neighbour patterns stayed from the old order after an edit of the order list.
- Fixed: a crash when renaming a pattern that is gone.

### Samples and instruments

- Samples and Instruments save and open the same formats: WAV, FLAC, S3I, IFF, RAW, ITS, FUI, TFI, OPNI, OPM, ITI, XI, SFZ.
- Samples also opens SFZ, SF2, DLS and FM banks. Instruments also opens chip presets and raw files.
- SFZ keeps the instruments of all chips.
- Loading a chip preset keeps the transpose of the instrument.
- Copying and pasting works for instruments of all chips.
- The FM, PSG and OPL editors have one layout and follow the screen scale.
- Fixed: scrolling through samples moved the focus into the chip editor.
- Fixed: a crash when optimizing samples if one of them had no data.
- Fixed: a crash in the tuning window on an empty table.

### Import

- Furnace: PC Engine, SID, SCC, N163, VRC6, MMC5, FDS, SAA1099, WonderSwan, TIA, Lynx, TED, Dave, QSound, ES5506, Nintendo DS, SM8521, POKEY, PowerNoise, Supervision and others.
- Furnace: ESFM opens as OFM8, including operator delay.
- Furnace: CSM on YM2612 and OPN chips.
- Furnace: files of the first versions, instruments of old formats.
- Furnace: SNES and Game Boy envelopes, SNES echo.
- Furnace: chip and master volume are applied, so songs come in louder or quieter than before.
- GBS: a window lists the tunes with their lengths and opens the selected ones as separate songs.

### Plugins

- Edits made in a plugin window before the first playback are saved.
- Use Plugin Bridge works for VST3 and CLAP.
- VST3 effects with mono inputs or outputs load.
- Fixed: a CLAP plugin could be replaced by another one with the same ID.

### Program

- Installing updates works again. The button in 1.1 and older versions cannot download the files.
- Shutting the computer down with an unsaved song is stopped, the song is named as the reason.
- A window remembered on a disconnected monitor comes back to the screen.
- With the screen locked the tracker no longer takes a whole processor core.

## 1.1 — 2026-12-24

- Timeline: notes, audio, automation and patterns on tracks, with or without the pattern list. Timeline tab, Alt+T.
- Piano roll with slides, pitch curves, chords and recording from a computer or MIDI keyboard.
- Loop region, markers and segment groups on the timeline.
- Audio on the timeline: stretching without pitch change, pitch shift, reverse, normalizing, fades and crossfades with a choice of shape.
- Track effects, volume and panning.
- New song format `.fmt`, default for new songs.
- CLAP plugins. VST3 plugins can run in a separate process. Smooth VST3 parameter automation.
- Interface in ten languages.
- VGM import: OPL, OPL2, OPL3, YM2413, YM2203, YM2610, Y8950. Tempo and volume are more accurate.
- Furnace and DefleMask import: more accurate slides, volume and tempo.
- Furnace import: YM2413, YM2203, YM2608, YM2610, Sound Unit, changing waveforms, instrument macros.
- Beepola import.
- SPC import: pitch modulation, echo changes, more sound drivers.
- USF import: MusyX, reverb.
- FM editors: right-click mutes an operator, Shift + right-click solos it.
- Random for OFM8: operator count, more varied connections, no repeats.
- Playback from the middle of a song starts without a delay.
- Dark tooltips, menus and controls.

## 1.0.1 — 2026-12-19

- Fixed smooth scrolling: after stopping, the pattern jerked for a couple of frames.
- Fixed effects in extra effect columns not being read.
- Fixed: keys sometimes stopped working until restart.
- Improved dark theme. It is set up correctly on first launch.
- The tracker is now built around OFM8. The old chips moved to the Legacy category. Improved the OFM8 node system.
- Sidechain can come not only from channels but also from instruments.
- Extra columns can be hidden. Unused columns can also be hidden automatically.
- USF import by instrument.

## 1.0 — 2026-12-18

A tracker based on OpenMPT with built-in sound chips.

- FM chips YM2612, YM2151, YM2414, OPL and OFM8, our own eight-operator synthesizer.
- PSG and NES chips.
- A customizable randomizer in every synth.
- Import of Furnace, DefleMask, VGM, FamiTracker and FM patches.
- VST3.
- Dark theme.

## 0.1.12 — 2026-12-16

- Added OFM8, OpenFMT's own FM synthesizer: eight operators, 15 waveforms, free connections between operators.
- YM2612, YM2151, YM2414 and OPL instruments convert to OFM8.
- New look of the OPL, YM2612, YM2151 and YM2414 editors: operator scheme, waveform pictures, envelope graph.
- Solo and mute of OPL operators.
- Random makes instruments of a chosen kind, from bass to hi-hat.
- Channel oscilloscopes show the stereo position.
- Fixed OPL noise after a note had faded and at zero volume.
- Fixed note-off replaying the tail of another note.
- Fixed smooth scrolling disappearing during playback.

## 0.1.11 — 2026-12-15

- YM2612, YM2151 and YM2414 instruments convert to four-operator OPL3 voices.
- Four-operator OPL3 voices convert to YM2612, YM2151 and YM2414.
- OPL to YM conversion: closer waveforms, volume and filter envelopes.
- OPL to YM conversion: arpeggio, pitch and phase reset macros are kept.
- YM2612 and YM2151 conversion: SSG-EG and Detune 2 are approximated.
- The OPL editor shows and edits operators 3 and 4.
- Up to four OPL3 chips per song.
- YM2612 instruments can be saved as `.opni`.
- YM2414 operator note tracking can be edited and is saved to `.fui`.
- Furnace import: tempo changes within a song.
- Fixed OPL volume scaling being lost when a patch was edited.

## 0.1.10 — 2026-12-13

- Added the YM2414 (OPZ) FM chip: per-operator waveforms, fine multiplier, EG shift, reverb, fixed frequency.
- Furnace import: YM2414 songs and instruments.
- Furnace import: OPZ and YM2151 fields of old-format instruments.
- OPL instruments convert to YM2414 using its waveforms.
- Added the Scripts menu with song-wide FM instrument conversion.
- FM patch banks `.opm`, `.gyb` and `.wopn` open in the sample browser: patches can be previewed and dragged into a slot.
- Single `.y12` and `.vgi` patches load into a sample slot.
- A sample can be saved as `.fui`, `.tfi` or `.opm`.
- The piano roll opens as a separate window.
- Fixed YM2414 fixed-frequency operators sounding slightly different on every playback.
- Shorter README.

## 0.1.9 — 2026-12-09

- Added effect hints in the pattern: on hover and after typing an effect. Can be turned off in Options > General.
- Effect commands of FM/OPL, PSG/SSG and FamiTracker chips have their own colours, editable in the colour settings.
- Effect lists in Note Properties and Find/Replace are grouped by section.
- The status bar describes effects in every effect column.
- Fixed missing effect letters and symbols in the built-in pattern font.
- Fixed a black pattern background after choosing some built-in colour schemes.
- Added the Scopes tab with per-channel oscilloscopes.
- Channel oscilloscopes show VST instruments played from a single channel.
- Furnace import: OPL 4-op, OPL effects and volume, F1–FC effects.
- OPL parameters are set by one command with a value on the next row instead of eight separate commands.
- Tempo commands are read from any effect column.
- USF and MiniUSF import: mixer voices become channels with notes and samples.
- Faster tab switching, smoother pattern scrolling and lower CPU load during playback.
- The tracker no longer steals focus when started or working in the background.

## 0.1.8 — 2026-12-07

- Added 64-bit VST3 effects and instruments with native editors and project state recall.
- Added routing for additional VST3 instrument outputs to mixer channels.
- Restored support for 32-bit VST2 plugins through the bridge.
- Separated built-in and third-party plugins. Added saved scan folders, **Scan All**, **Scan Selected**, and a VST3 scan cache.
- Added **Go to Instrument** to plugin editors.
- Added a graphical plugin automation editor with points and linear transitions.
- Added send buses with effect chains, channel and instrument sends, and sidechain routing.
- Updated the master and send panels and reduced mixer redraw time.
- Added Tremolo and Saturation, detune for Tempo Echo repeats, and graphical controls for built-in effects. Improved Distortion and Gargle.
- Added VGM import for YM2413 and YM2608 ADPCM-B. Improved PSG balance and fixed clock handling in older VGM files and playback of one-shot PCM.
- Added extended YM2612 channel 3 import from Furnace and DefleMask.
- Added USF and MiniUSF import as a stereo sample.

## 0.1.7 — 2026-12-04

### New

- FamiTracker: VRC6, VRC7, MMC5 and Sunsoft 5B
- FamiTracker: instrument editor in the Samples tab, all chip types, VRC7 patches
- FamiTracker: expansion choice for a new song
- FamiTracker: instrument preview from the keyboard
- FamiTracker: per-channel oscilloscopes
- General tab: channel and instrument strips with effect chains and level meters
- Send effects: a shared chain fed by a per-channel send level
- Chip volume faders beside the main volumes
- Chip channels play through their channel and instrument plugins
- Built-in effects: Tempo Echo, Equalizer, Room Reverb, Bitcrusher, Bus Compressor, each with its own window

### Improved

- Piano roll: lighter redraw during playback
- FamiTracker: Lxx kept when saving
- Polyphony: chips are added as the song needs more voices

### Changed

- Chips tab removed; its controls are on the General tab

### Known issues

- YM2608 ADPCM-B is not supported yet
- YM2612 extended channel 3 is not supported yet

## 0.1.6 — 2026-12-03

### New

- Piano roll tab (Alt+R): the whole song as notes, with slides, vibrato, arpeggio and volume shown on them
- Piano roll: play from the cursor, Play/Pause, Stop and Follow, channel solo, piano keyboard, instrument mode
- VGM: YM2608 (FM, rhythm, SSG)
- VGM: AY-3-8910
- VGM: NES, opened as a FamiTracker song
- VGM: HuC6280
- VGM: Game Boy
- ProTracker 3 / Vortex Tracker II (`.pt3`) and ProTracker 2 (`.pt2`) import as editable patterns
- TurboSound `.pt3` on two AY chips
- Exact PT2/PT3 import option: plays the module as an AY register log

### Known issues

- YM2608 ADPCM-B is not supported yet
- FamiTracker: VRC6, VRC7, MMC5 and Sunsoft 5B channels are silent
- FamiTracker songs cannot be saved back to `.ftm` yet
- YM2612 extended channel 3 is not supported yet

## 0.1.5 — 2026-12-01

### New

- FM and OPL editors: algorithm diagram, carriers and modulators marked on each operator
- FM and OPL editors: envelope graph per operator with times in milliseconds, editable by dragging
- FM editor: operator solo and mute for listening
- FM editor: slider values in plain units (multiplier, dB)
- Warning when the chips run out of voices during playback
- Optional compact SPC import

### Improved

- OPL → YM2612 / YM2151: OPL waveforms rebuilt from harmonics, key scale level kept
- OPL → YM2612 / YM2151: volume and modulator control respond as on OPL
- OPL → YM2612 / YM2151: closer sustain decay and pitch
- YM2612 ↔ YM2151 conversion keeps loudness
- VGM: DAC drum hits no longer cut short
- VGM compact import: attacks and release pitch kept
- PSG: notes starting together get their own voices
- Saving keeps a manual two-effect-column layout

### Known issues

- FamiTracker: VRC6, VRC7, MMC5 and Sunsoft 5B channels are silent
- FamiTracker songs cannot be saved back to `.ftm` yet
- YM2612 extended channel 3 is not supported yet

## 0.1.4 — 2026-11-29

### New

- FamiTracker / 0CC / Dn-FamiTracker import: 2A03, N163, FDS
- New FamiTracker songs: File → New → FamiTracker Song
- FamiTracker instrument editor: macros, N163 waves, FDS, DPCM key map
- FamiTracker instruments `.fti` (load and save), DPCM samples `.dmc`
- FamiTracker effect letters in the pattern editor
- FamiTracker songs save to `.mptm`
- FM instrument conversion: YM2612 ↔ YM2151, OPL → YM2612 / YM2151, one instrument or the whole song
- SNES SPC import, SNES Echo plugin, Gaussian resampling
- Furnace: LFO commands mid-song for YM2612 and YM2151

### Improved

- VGM: rows follow the YM2151 driver tick
- VGM: tempo changes in the middle of a song
- VGM: compact rows keep the tempo of timer drivers
- FM: LFO phase and chip timing after seeking
- Effect lists show only the commands the song can use
- MPTM: notes up to G-A in transpose, find/replace and note entry

### Known issues

- FamiTracker: VRC6, VRC7, MMC5 and Sunsoft 5B channels are silent
- FamiTracker songs cannot be saved back to `.ftm` yet
- OPL waveforms other than sine become sine on YM2612 / YM2151
- YM2612 extended channel 3 is not supported yet

## 0.1.3 — 2026-11-26

### New

- Effects for FM LFO: `<xy` channel depth, `>xx` YM2612 LFO speed
- VGM: rows can follow the YM2612 timer

### Improved

- VGM: steadier rhythm, correct 50/60 Hz detection
- VGM: more accurate FM pitch, detune, envelopes and note tails
- VGM: LFO depth and speed changes
- VGM: DAC drum splitting and level
- VGM: 32X balance
- PSG: cleaner noise
- Nintendo DS: finer rows, more accurate vibrato

### Fixed

- VGM: FM notes struck twice
- VGM: stuck PSG notes
- VGM: lost PSG attacks and FM drum hits, cut endings
- VGM: silent or distorted 32X PWM drums
- Notes above B-9 were lost when saving MPTM
- Saving switched off Furnace finetune in imported songs
- Ctrl+S no longer overwrites VGM / 2SF files

Songs already saved as `.mptm` keep the old import: open the `.vgm` again.

### Known issues

- YM2612 extended channel 3 is not supported yet
- VGM: songs that change the timer tempo use frame rows

## 0.1.2 — 2026-11-19

### New

- Nintendo DS music import: `.mini2sf` / `.2sflib`
- VGM: OKIM6295, 32X PWM, Mega CD RF5C164 (with sample loops)
- VGM: Master System / Game Gear files (PSG only), Game Gear stereo
- Channels show only the effect columns they use

### Improved

- VGM: more accurate timing, PSG noise modes and chip balance
- VGM: no duplicate DAC drum instruments
- Each effect type keeps its own column in VGM imports
- VGM import is one frame per row by default, 128-row patterns

### Fixed

- High squeak with several PSG chips
- No "approximate import" message after every file
- Update dialogs and messages say OpenFMT

### Known issues

- Nintendo DS: some tracks get coarse rows; vibrato can differ
- YM2612 extended channel 3 is not supported yet

## 0.1.1 — 2026-11-18

### New

- DefleMask `.dmf` import
- VGM import: YM2151, YMZ280B, YM2612 DAC, slides and vibrato, compact rows
- Polyphony: up to 4 YM2612 / YM2151 / SN76489 chips (Chips tab)
- 1–4 effect columns per channel
- Furnace ADSR volume macros
- YMZ280B: chip panning and note-offs
- Update check and one-click update install
- Saved songs tell plain OpenMPT where to get OpenFMT
- Initialize YM2151 Instrument, Random for PSG instruments
- Default resampling: No Interpolation

### Fixed

- Held notes were silent after starting playback mid-song
- PSG vibrato phase
- Light line in dark message boxes

### Known issues

- YM2612 extended channel 3 is not supported yet

0.1.0 can't update itself: unpack the zip over your OpenFMT folder.

## 0.1.0 — 2026-11-17

- First public preview: YM2612, YM2151 and SN76489 chips, Furnace and VGM import.
