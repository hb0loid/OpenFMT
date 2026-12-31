/*
 * VectorIcons.h
 * -------------
 * Purpose: Toolbar, tree and tab icons of the new shell, drawn from shapes for any screen scale
 * Notes  : The old shell keeps using the PNG strips. The order of each list is the order in ImageLists.h.
 *          One line of an icon = colour, mode, shapes on a 16 x 16 grid.
 *          Colours: n text, m muted, b blue, r red, g green, y amber, x erases what is below.
 *          Modes: s line, t thin line, f filled, w pale fill.
 *          Shapes: M L H V C Q Z as in SVG, O circle (x y radius), R rounded box (x y w h radius), T text x y size.
 * Authors: OpenMPT Devs
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#pragma once

#include "openmpt/all/BuildSettings.hpp"
#include "Image.h"
#include "ImageLists.h"
#include "resource.h"
#include "mpt/base/saturate_round.hpp"
#include "mpt/base/span.hpp"

OPENMPT_NAMESPACE_BEGIN

namespace VectorIcons
{
#ifdef OPENFMT_QT

inline constexpr const char *MainBar[] =
{
	"bs M3.5 1V6M1 3.5H6\nns M8.5 1.5H10.5L13.5 4.5V13.5Q13.5 14.5 12.5 14.5H5.5Q4.5 14.5 4.5 13.5V8.5\nns M10.5 1.5V4.5H13.5",  // new
	"nw M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z\nns M2.5 13.5V3.5Q2.5 2.5 3.5 2.5H6.5L8 4.5H11.5Q12.5 4.5 12.5 5.5V7.5M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z",  // open
	"ns M2.5 3.5Q2.5 2.5 3.5 2.5H11L13.5 5V12.5Q13.5 13.5 12.5 13.5H3.5Q2.5 13.5 2.5 12.5Z\nns M5.5 2.5V5.5H9.5V2.5\nbw R4.5 8.5 7 5 0\nbs M4.5 13.5V8.5H11.5V13.5",  // save
	"ns M4 1.5L10 10.6M12 1.5L6 10.6\nbs O4.5 12.5 2O11.5 12.5 2",  // cut
	"ns M5.5 10.5H3.5Q2.5 10.5 2.5 9.5V2.5Q2.5 1.5 3.5 1.5H8.5Q9.5 1.5 9.5 2.5V4.5\nbw R5.5 4.5 8 10 1\nbs R5.5 4.5 8 10 1",  // copy
	"ns M6.5 14.5H3.5Q2.5 14.5 2.5 13.5V3.5Q2.5 2.5 3.5 2.5H4.5M9.5 2.5H10.5Q11.5 2.5 11.5 3.5V5.5\nns R4.5 1.5 5 2 0.5\nbw R7.5 7.5 6 7 1\nbs R7.5 7.5 6 7 1",  // paste
	"ns M7.5 6.5H2.5Q1.5 6.5 1.5 7.5V12.5Q1.5 13.5 2.5 13.5H13.5Q14.5 13.5 14.5 12.5V9.5\nnf R4 6.5 2 4 0R7 6.5 2 4 0\nnt M5 10V13.5M8 10V13.5M11.5 9.5V13.5\nrf O11.8 4.4 3.1",  // midirec
	"ns M6 1.5H10L13 13.5Q13.2 14.5 12.2 14.5H3.8Q2.8 14.5 3 13.5Z\nns M3.7 10.5H12.3\nbs M8 10.5L13 3.5",  // metronome
	"bf R3.5 3.5 9 9 1.5",  // stop
	"bf R4 3 3 10 1R9 3 3 10 1",  // pause
	"bf R2 3 2 10 0.7\nbf M6 3.3Q6 2.6 6.7 3L13.6 7.4Q14.3 8 13.6 8.6L6.7 13Q6 13.4 6 12.7Z",  // playstart
	"ns M2 4.5H8M12 4.5H14M2 11.5H4M8 11.5H14\nbs O10 4.5 2O6 11.5 2",  // options
	"ns M2.5 6V10H5L8.5 13V3L5 6Z\nrs M10.7 6L14.5 10M14.5 6L10.7 10",  // panic
	"bs M13.4 7Q12.8 2.6 8 2.5Q4.8 2.6 3.2 5.2M3 2V5.5H6.5M2.6 9Q3.2 13.4 8 13.5Q11.2 13.4 12.8 10.8M13 14V10.5H9.5",  // update
	"bf M4.5 2.8Q4.5 2 5.3 2.4L13 7.4Q13.7 8 13 8.6L5.3 13.6Q4.5 14 4.5 13.2Z",  // play
	"ns O8 8 6.3\nbs M6 6.4Q6 4.6 8 4.6Q10 4.6 10 6.3Q10 7.5 8 8.6V9.3\nbf O8 11.4 0.8",  // help
};

inline constexpr const char *Misc[] =
{
	"ns M9.5 1.5H4.5Q3.5 1.5 3.5 2.5V13.5Q3.5 14.5 4.5 14.5H11.5Q12.5 14.5 12.5 13.5V4.5L9.5 1.5V4.5H12.5\nbt M6 7.5H10M6 9.5H10M6 11.5H9",  // comments
	"nf O4.6 12 2.1O11.1 10.8 2.1\nns M6.2 12V4L12.7 2.6V10.8M6.2 6.2L12.7 4.8",  // note
	"rs M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9",  // wave
	"ns R1.5 3.5 13 9 1\nnf R4 3.5 2 5 0R7 3.5 2 5 0R10 3.5 2 5 0\nnt M5 8.5V12.5M8 8.5V12.5M11 8.5V12.5",  // keys
	"ns M3.5 2V14M8 2V14M12.5 2V14\nbf R1.7 8.5 3.6 3 1R6.2 4 3.6 3 1R10.7 9.5 3.6 3 1",  // general
	"yw M2.5 12.5V3.5H6.5L8 5.5H13.5V12.5Z\nys M2.5 11.5V4.5Q2.5 3.5 3.5 3.5H6.5L8 5.5H12.5Q13.5 5.5 13.5 6.5V11.5Q13.5 12.5 12.5 12.5H3.5Q2.5 12.5 2.5 11.5Z",  // folder
	"yw M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z\nys M2.5 13.5V3.5Q2.5 2.5 3.5 2.5H6.5L8 4.5H11.5Q12.5 4.5 12.5 5.5V7.5M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z",  // folderopen
	"ns R2.5 2.5 11 11 1\nnt M2.5 6H13.5M2.5 10H13.5\nbf O6 10.8 1.4\nbs M7.3 10.8V5",  // partition
	"ms M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9",  // wave_none
	"yw M2.5 12.5V3.5H6.5L8 5.5H13.5V12.5Z\nys M2.5 11.5V4.5Q2.5 3.5 3.5 3.5H6.5L8 5.5H12.5Q13.5 5.5 13.5 6.5V11.5Q13.5 12.5 12.5 12.5H3.5Q2.5 12.5 2.5 11.5Z\nys M8 11V7.5M6.3 9L8 7.3L9.7 9",  // folderup
	"yw M2.5 12.5V3.5H6.5L8 5.5H13.5V12.5Z\nys M2.5 11.5V4.5Q2.5 3.5 3.5 3.5H6.5L8 5.5H12.5Q13.5 5.5 13.5 6.5V11.5Q13.5 12.5 12.5 12.5H3.5Q2.5 12.5 2.5 11.5Z\nyf O6.8 10.6 1.1\nyt M7.6 10.6V7.3L10 8.2",  // foldersong
	"ns O8 8 6.2\nys M5 4.8L11 11.2M11 4.8L5 11.2",  // directx
	"ns M2.5 6V10H5L8.5 13V3L5 6Z\nbs M10.5 6Q11.8 8 10.5 10M12.5 4Q15 8 12.5 12",  // speaker
	"rf T AS 8 5 8.4\nrf T IO 8 12 8.4",  // asio
	"nw R4.5 4.5 7 7 1\nns R4.5 4.5 7 7 1\nnt M6.5 2V4M9.5 2V4M6.5 12V14M9.5 12V14M2 6.5H4M2 9.5H4M12 6.5H14M12 9.5H14",  // chip
	"ms M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9",  // wave_mute
	"ms R1.5 3.5 13 9 1\nmf R4 3.5 2 5 0R7 3.5 2 5 0R10 3.5 2 5 0\nmt M5 8.5V12.5M8 8.5V12.5M11 8.5V12.5",  // keys_mute
	"rs M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9\nxf O12.4 12.1 4.4\ngf M10 8.6L15.4 12.1L10 15.6Z",  // wave_act
	"ns R1.5 3.5 13 9 1\nnf R4 3.5 2 5 0R7 3.5 2 5 0R10 3.5 2 5 0\nnt M5 8.5V12.5M8 8.5V12.5M11 8.5V12.5\nxf O12.4 12.1 4.4\ngf M10 8.6L15.4 12.1L10 15.6Z",  // keys_act
	"ms M2.5 6V10H5L8.5 13V3L5 6Z\nms M10.5 6Q11.8 8 10.5 10M12.5 4Q15 8 12.5 12",  // noplugin
	"ns M8 1.8Q5.4 1.8 5.4 5Q5.4 6.5 4 8.8Q2.8 11 3.8 13.2H12.2Q13.2 11 12 8.8Q10.6 6.5 10.6 5Q10.6 1.8 8 1.8Z\nnf O7 4.6 0.7O9 4.6 0.7\nyf M6.7 6L8 7.4L9.3 6Z\nys M2.6 13.8H6.4M9.6 13.8H13.4",  // tux
	"nf O4.6 12 2.1O11.1 10.8 2.1\nns M6.2 12V4L12.7 2.6V10.8M6.2 6.2L12.7 4.8\nxf O12.4 12.1 4.4\ngf M10 8.6L15.4 12.1L10 15.6Z",  // note_act
	"mf O4.6 12 2.1O11.1 10.8 2.1\nms M6.2 12V4L12.7 2.6V10.8M6.2 6.2L12.7 4.8",  // note_mute
	"ms M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9\nxf R6.6 9.4 9.4 6.6 2\nrs R7.7 11.2 4 2.8 1.4R11 11.2 4 2.8 1.4",  // ext_miss
	"rs M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9\nxf R6.6 9.4 9.4 6.6 2\nbs R7.7 11.2 4 2.8 1.4R11 11.2 4 2.8 1.4",  // ext
	"rs M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9\nxf R6.6 9.4 9.4 6.6 2\ngs R7.7 11.2 4 2.8 1.4R11 11.2 4 2.8 1.4",  // ext_act
	"ms M2.5 6.5V9.5M5.5 3.5V12.5M8.5 5.5V10.5M11.5 2.5V13.5M14 7V9\nxf R6.6 9.4 9.4 6.6 2\nms R7.7 11.2 4 2.8 1.4R11 11.2 4 2.8 1.4",  // ext_mute
	"bf R1.5 2.5 8 3 1\nyf R11 2.5 3.5 3 1\ngf R4 6.5 7 3 1\nyf R1.5 10.5 4 3 1\nbf R7 10.5 7.5 3 1\nns M8.5 1V15",  // timeline
};
static_assert(std::size(Misc) == IMGLIST_NUMIMAGES);

inline constexpr const char *Patterns[] =
{
	"bs M3.5 1V6M1 3.5H6\nns M8.5 1.5H10.5L13.5 4.5V13.5Q13.5 14.5 12.5 14.5H5.5Q4.5 14.5 4.5 13.5V8.5\nns M10.5 1.5V4.5H13.5\nbt M7 8.5H11M7 11.5H11",  // newpat
	"bf R3.5 3.5 9 9 1.5",  // stop
	"bf M3 5.2Q2.6 4.5 3.4 4.5H12.6Q13.4 4.5 13 5.2L8.6 11.6Q8 12.3 7.4 11.6Z",  // pplay
	"bf R3 2 10 2 0.7\nbf M3 6.5Q2.6 5.8 3.4 5.8H12.6Q13.4 5.8 13 6.5L8.6 12.9Q8 13.6 7.4 12.9Z",  // prestart
	"rf O8 8 4.6",  // record
	"bs M4.5 11.5Q1.5 11.5 1.5 8Q1.5 4.5 4.5 4.5H11M9 2.2L11.3 4.5L9 6.8\nns M14 6.3Q14.5 7 14.5 8Q14.5 11.5 11.5 11.5H7",  // loop
	"bs M3.5 1V6M1 3.5H6\nns M8.5 1.5H10.5L13.5 4.5V13.5Q13.5 14.5 12.5 14.5H5.5Q4.5 14.5 4.5 13.5V8.5\nns M10.5 1.5V4.5H13.5\nbs M6.5 9.5V10.5M8.5 7.5V12.5M10.5 8.5V11.5",  // newsmp
	"bs M3.5 1V6M1 3.5H6\nns M8.5 1.5H10.5L13.5 4.5V13.5Q13.5 14.5 12.5 14.5H5.5Q4.5 14.5 4.5 13.5V8.5\nns M10.5 1.5V4.5H13.5\nbs M6.5 12.5L8 8L9.5 10H11.5",  // newins
	"rt M1.5 1.5H14.5M1.5 14.5H14.5\nns M3.5 6V10M6 3.8V12.2M8.5 5.5V10.5M11 3.8V12.2M13.2 6.5V9.5",  // normalize
	"ns O8 9 4.4\nbs M8 9L5.4 6.2\nmt M2.2 13L3 12.3M1 8.5H2M3 3.8L3.8 4.6M8 1.5V2.7M13 3.8L12.2 4.6M15 8.5H14M13.8 13L13 12.3",  // knob
	"ns M6 6.5V9.5M8 3.5V12.5M10 6.5V9.5\nbs M3.6 5.5L1.2 8L3.6 10.5M12.4 5.5L14.8 8L12.4 10.5",  // widen
	"bf M8 3.8Q8 3 7.3 3.5L2 7.5Q1.4 8 2 8.5L7.3 12.5Q8 13 8 12.2ZM14.3 3.8Q14.3 3 13.6 3.5L8.6 7.5Q8 8 8.6 8.5L13.6 12.5Q14.3 13 14.3 12.2Z",  // reverse
	"nw M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z\nns M2.5 13.5V3.5Q2.5 2.5 3.5 2.5H6.5L8 4.5H11.5Q12.5 4.5 12.5 5.5V7.5M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z",  // open
	"ns M2.5 3.5Q2.5 2.5 3.5 2.5H11L13.5 5V12.5Q13.5 13.5 12.5 13.5H3.5Q2.5 13.5 2.5 12.5Z\nns M5.5 2.5V5.5H9.5V2.5\nbw R4.5 8.5 7 5 0\nbs M4.5 13.5V8.5H11.5V13.5",  // save
	"nf O4.6 12 2.1O11.1 10.8 2.1\nns M6.2 12V4L12.7 2.6V10.8M6.2 6.2L12.7 4.8",  // note
	"ns M4.8 1.5V5.5Q4.8 8.5 8 8.5Q11.2 8.5 11.2 5.5V1.5M8 8.5V14.5\nbs M2 3Q1.2 4.5 2 6M14 3Q14.8 4.5 14 6",  // tune
	"rf R3 1.5 4 2 0.5R9 1.5 4 2 0.5\nyf R3 4.5 4 2 0.5R9 4.5 4 2 0.5\ngf R3 7.5 4 2 0.5R9 7.5 4 2 0.5R3 10.5 4 2 0.5R9 10.5 4 2 0.5",  // vu
	"nf T Zxx 8 8 9",  // macro
	"ns R2.5 2.5 11 11 1\nnt M6 8.5V13.5M10 8.5V13.5\nnf R5 2.5 2 6 0R9 2.5 2 6 0\nbf O4.3 11 1.3O8 11 1.3O11.8 11 1.3",  // chord
	"mt M2 3.5H8M2 6.5H5.5M2 9.5H5M2 12.5H6\nbs O10 7 2.2\nns M10 3.4V4.6M10 9.4V10.6M6.4 7H7.6M12.4 7H13.6M7.5 4.5L8.3 5.3M12.5 4.5L11.7 5.3M7.5 9.5L8.3 8.7M12.5 9.5L11.7 8.7",  // patprops
	"mt M2 1.5H14M2 8H14M2 14.5H14\nbf M8 2.8L10.8 6.3H5.2ZM8 13.2L10.8 9.7H5.2Z",  // expand
	"mt M2 1.5H14M2 8H14M2 14.5H14\nbf M8 6.9L10.8 3.4H5.2ZM8 9.1L10.8 12.6H5.2Z",  // shrink
	"mt M1.5 3.5H14.5M1.5 12.5H14.5\nbs M1.5 8H14.5",  // silence
	"ns R1.5 1.5 6 9 1R8.5 5.5 6 9 1\nbs M4.5 4V8M4.5 8L3 6.5M4.5 8L6 6.5M11.5 8V12M11.5 12L10 10.5M11.5 12L13 10.5",  // overflow
	"bs M5.5 2.5L2.5 5.5L5.5 8.5M2.5 5.5H9.5Q13.5 5.5 13.5 9.5Q13.5 13.5 9.5 13.5H6",  // undo
	"bs M10.5 2.5L13.5 5.5L10.5 8.5M13.5 5.5H6.5Q2.5 5.5 2.5 9.5Q2.5 13.5 6.5 13.5H10",  // redo
	"bf R3 2 10 2 0.7R3 12.2 10 2 0.7\nbf M4.2 6.3Q3.8 5.7 4.6 5.7H11.4Q12.2 5.7 11.8 6.3L8.5 10Q8 10.6 7.5 10Z",  // prow
	"ns M8 2.5V13.5\nbs M2 5.5L4.5 8L2 10.5M14 5.5L11.5 8L14 10.5M1 8H4M15 8H12",  // narrow
	"ns R1.5 2.5 13 11 1\nbw R1.5 2.5 13 3 1\nns M1.5 5.5H14.5M5.5 5.5V13.5M10.5 5.5V13.5",  // detail
	"ns M9.5 1.5H4.5Q3.5 1.5 3.5 2.5V13.5Q3.5 14.5 4.5 14.5H11.5Q12.5 14.5 12.5 13.5V4.5L9.5 1.5V4.5H12.5\nbf O6.6 11.2 1.3\nbs M7.8 11.2V6.8L10 7.8",  // module
	"ns M6 1.5H10L13 13.5Q13.2 14.5 12.2 14.5H3.8Q2.8 14.5 3 13.5Z\nns M3.7 10.5H12.3\nbs M8 10.5L13 3.5",  // metronome
	"nf T Fx 8 8 11",  // fx
	"ns R3.5 1.5 10 13 1\nnt M1.5 4.5H4.5M1.5 8H4.5M1.5 11.5H4.5\nbs M7 4.5H11M7 8H11M7 11.5H11",  // channels
	"mt M1.5 8H14.5\nrs M1.5 8Q4.7 -1 8 8Q11.3 17 14.5 8\nbs M1.5 8Q4.7 17 8 8Q11.3 -1 14.5 8",  // invert
	"ns M8 2V14\nbs M1.8 8H5.8M3.8 6V10\nbs M10.2 4.8H14.2M12.2 2.8V6.8M10.2 11.5H14.2",  // unsign
	"mt M1.5 11.5H14.5\nns M2 5.5Q4.5 -0.5 7 5.5Q9.5 11.5 12 5.5\nbs M13.5 5.5V10M12 8.6L13.5 10.1L15 8.6",  // dc
	"bs O5.7 8 4.2\nrs O10.3 8 4.2",  // stereo
};
static_assert(std::size(Patterns) == PATTERNIMG_NUMIMAGES);

inline constexpr const char *Envelope[] =
{
	"bw R-1 0 18 16 2",  // checked
	"ns O8 9 4.4\nbs M8 9L5.4 6.2\nmt M2.2 13L3 12.3M1 8.5H2M3 3.8L3.8 4.6M8 1.5V2.7M13 3.8L12.2 4.6M15 8.5H14M13.8 13L13 12.3",  // knob
	"ns M2.5 10.5V8Q2.5 2.5 8 2.5Q13.5 2.5 13.5 8V10.5\nbf R1.8 8.8 3 5 1\nrf R11.2 8.8 3 5 1",  // phones
	"rs M1.5 8Q3.1 1 4.7 8Q6.3 15 8 8Q9.7 1 11.3 8Q12.9 15 14.5 8",  // sine
	"ms M1.5 8Q3.1 1 4.7 8Q6.3 15 8 8Q9.7 1 11.3 8Q12.9 15 14.5 8",  // sine_off
	"mt M2 1.5V14.5M14 1.5V14.5\nbs M4.5 5H11.5M9.5 3L11.5 5L9.5 7M11.5 11H4.5M6.5 9L4.5 11L6.5 13",  // eloop
	"rs M1.5 4.5H7.5L11 11Q12 12.5 14.5 12.5\nmt M7.5 1V15\nbf O7.5 4.5 1.8",  // esus
	"bs M2 3.5H13.5M11.5 1.5L13.5 3.5L11.5 5.5\nns R2.5 7.5 11 7 1\nnf R5 7.5 1.8 4 0R9 7.5 1.8 4 0",  // carry
	"ms M2 3.5H13.5M11.5 1.5L13.5 3.5L11.5 5.5\nms R2.5 7.5 11 7 1\nmf R5 7.5 1.8 4 0R9 7.5 1.8 4 0",  // carry_off
	"nf T Vol 8 8 9",  // vol
	"nf T Pan 8 8 9",  // pan
	"nf T Ptch 8 8 9",  // ptch
	"nf T Flt 8 8 9",  // flt
	"mf T Ptch 8 8 9",  // ptch_off
	"mf T Flt 8 8 9",  // flt_off
	"bw R2.5 2.5 5.5 11 0\nns R2.5 2.5 11 11 1\nnf R5 2.5 2 6 0R9 2.5 2 6 0\nnt M6 8.5V13.5M10 8.5V13.5",  // map
	"ns R2.5 2.5 11 11 1\nmt M5.5 3V13M8 3V13M10.5 3V13",  // grid
	"ns O6.8 6.8 4.6M10.3 10.3L14 14\nbs M4.8 6.8H8.8M6.8 4.8V8.8",  // zin
	"ms O6.8 6.8 4.6M10.3 10.3L14 14\nms M4.8 6.8H8.8M6.8 4.8V8.8",  // zin_off
	"ns O6.8 6.8 4.6M10.3 10.3L14 14\nbs M4.8 6.8H8.8",  // zout
	"ms O6.8 6.8 4.6M10.3 10.3L14 14\nms M4.8 6.8H8.8",  // zout_off
	"ns M2.5 3.5Q2.5 2.5 3.5 2.5H11L13.5 5V12.5Q13.5 13.5 12.5 13.5H3.5Q2.5 13.5 2.5 12.5Z\nns M5.5 2.5V5.5H9.5V2.5\nbw R4.5 8.5 7 5 0\nbs M4.5 13.5V8.5H11.5V13.5",  // save
	"nw M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z\nns M2.5 13.5V3.5Q2.5 2.5 3.5 2.5H6.5L8 4.5H11.5Q12.5 4.5 12.5 5.5V7.5M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z",  // open
};
static_assert(std::size(Envelope) == ENVIMG_NUMIMAGES);

inline constexpr const char *Sample[] =
{
	"bw R-1 0 18 16 2",  // checked
	"ns O6.8 6.8 4.6M10.3 10.3L14 14\nbs M4.8 6.8H8.8M6.8 4.8V8.8",  // zin
	"ns O6.8 6.8 4.6M10.3 10.3L14 14\nbs M4.8 6.8H8.8",  // zout
	"ns M2.5 13.5L3.4 10.2L10.8 2.8Q11.5 2.1 12.2 2.8L13.2 3.8Q13.9 4.5 13.2 5.2L5.8 12.6Z\nbs M9.3 4.3L11.7 6.7",  // pencil
	"ns R1.5 3.5 7 9 1\nbs M10.5 8H15M12.8 5.8V10.2",  // resize
	"nf T f(x) 8 8 9",  // generate
	"mt M4.5 2V14M8 2V14M11.5 2V14\nbs M1.5 8Q3.1 2 4.7 8Q6.3 14 8 8Q9.7 2 11.3 8Q12.9 14 14.5 8",  // sgrid
};
static_assert(std::size(Sample) == SAMPLEIMG_NUMIMAGES);

inline constexpr const char *Browser[] =
{
	"ns M10 3L5 8L10 13",  // back
	"ns M6 3L11 8L6 13",  // forward
	"ns M8 13.5V3M3.5 7.5L8 3L12.5 7.5",  // up
	"ns M8 1.8L9.9 5.9L14.3 6.4L11 9.4L11.9 13.8L8 11.6L4.1 13.8L5 9.4L1.7 6.4L6.1 5.9Z",  // favorites
	"ns M2 4H9M2 8H7M2 12H5\nbs M12 3V13M9.5 10.5L12 13L14.5 10.5",  // sort
	"ns M2.5 10.5V8Q2.5 2.5 8 2.5Q13.5 2.5 13.5 8V10.5\nbf R1.8 8.8 3 5 1R11.2 8.8 3 5 1",  // listen
	"yf M8 1.8L9.9 5.9L14.3 6.4L11 9.4L11.9 13.8L8 11.6L4.1 13.8L5 9.4L1.7 6.4L6.1 5.9Z",  // is a favorite
	"ms M4.5 4.5L11.5 11.5M11.5 4.5L4.5 11.5",  // clear
	"ms O6.8 6.8 4.6M10.3 10.3L14 14",  // search
};

inline constexpr const char *NewFile[] =
{
	"bs M3.5 1V6M1 3.5H6\nns M8.5 1.5H10.5L13.5 4.5V13.5Q13.5 14.5 12.5 14.5H5.5Q4.5 14.5 4.5 13.5V8.5\nns M10.5 1.5V4.5H13.5",  // new
};

inline constexpr const char *OpenFile[] =
{
	"nw M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z\nns M2.5 13.5V3.5Q2.5 2.5 3.5 2.5H6.5L8 4.5H11.5Q12.5 4.5 12.5 5.5V7.5M2.5 13.5L4.5 7.5H14.5L12.5 13.5Z",  // open
};

inline mpt::span<const char *const> Find(UINT resource)
{
	switch(resource)
	{
	case IDB_MAINBAR: return mpt::as_span(MainBar);
	case IDB_IMAGELIST: return mpt::as_span(Misc);
	case IDB_PATTERNS: return mpt::as_span(Patterns);
	case IDB_ENVTOOLBAR: return mpt::as_span(Envelope);
	case IDB_SMPTOOLBAR: return mpt::as_span(Sample);
	case IDB_BROWSER: return mpt::as_span(Browser);
	case IDB_NEW_BIG: return mpt::as_span(NewFile);
	case IDB_OPEN_BIG: return mpt::as_span(OpenFile);
	}
	return {};
}

#endif // OPENFMT_QT

// The icons of a resource next to each other, each cx x cy at 100 %. Nothing if there are only pixels for them
inline std::unique_ptr<RawGDIDIB> Load([[maybe_unused]] UINT resource, [[maybe_unused]] int cx, [[maybe_unused]] int cy, [[maybe_unused]] double scaling, [[maybe_unused]] bool dark)
{
#ifdef OPENFMT_QT
	const auto icons = Find(resource);
	if(icons.empty())
		return nullptr;
	cx = mpt::saturate_round<int>(cx * scaling);
	cy = mpt::saturate_round<int>(cy * scaling);
	const int count = static_cast<int>(icons.size());
	auto bitmap = std::make_unique<RawGDIDIB>(cx * count, cy);
	QS_DrawIcons(reinterpret_cast<DWORD *>(bitmap->Pixels().data()), cx, cy, icons.data(), count, dark);
	return bitmap;
#else
	return nullptr;
#endif
}

}  // namespace VectorIcons

OPENMPT_NAMESPACE_END
