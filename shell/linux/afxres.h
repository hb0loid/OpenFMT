/*
 * afxres.h
 * --------
 * Purpose: Numbers of the standard commands, panes and strings that the resources of the tracker and shell/mfc use.
 * Authors: OpenFMT
 */

#pragma once

#ifdef RC_INVOKED
#include <winresrc.h>
#endif

#define IDC_STATIC                     (-1)
#define ID_SEPARATOR                   0
#define AFX_IDC_HSPLITBAR              30980
#define AFX_IDC_VSPLITBAR              30981
#define AFX_IDS_APP_TITLE              0xE000
#define AFX_IDS_IDLEMESSAGE            0xE001
#define ID_FILE_NEW                    0xE100
#define ID_FILE_OPEN                   0xE101
#define ID_FILE_CLOSE                  0xE102
#define ID_FILE_SAVE                   0xE103
#define ID_FILE_SAVE_AS                0xE104
#define ID_EDIT_CLEAR                  0xE120
#define ID_EDIT_CLEAR_ALL              0xE121
#define ID_EDIT_COPY                   0xE122
#define ID_EDIT_CUT                    0xE123
#define ID_EDIT_FIND                   0xE124
#define ID_EDIT_PASTE                  0xE125
#define ID_EDIT_PASTE_SPECIAL          0xE127
#define ID_EDIT_REPEAT                 0xE128
#define ID_EDIT_REPLACE                0xE129
#define ID_EDIT_SELECT_ALL             0xE12A
#define ID_EDIT_UNDO                   0xE12B
#define ID_EDIT_REDO                   0xE12C
#define ID_WINDOW_NEW                  0xE130
#define AFX_IDM_WINDOW_FIRST           0xE130
#define ID_WINDOW_ARRANGE              0xE131
#define ID_WINDOW_CASCADE              0xE132
#define ID_WINDOW_TILE_HORZ            0xE133
#define ID_WINDOW_TILE_VERT            0xE134
#define ID_WINDOW_SPLIT                0xE135
#define AFX_IDM_WINDOW_LAST            0xE13F
#define ID_APP_ABOUT                   0xE140
#define ID_APP_EXIT                    0xE141
#define ID_HELP_INDEX                  0xE142
#define ID_HELP_FINDER                 0xE143
#define ID_HELP_USING                  0xE144
#define ID_CONTEXT_HELP                0xE145
#define ID_HELP                        0xE146
#define ID_NEXT_PANE                   0xE150
#define ID_PREV_PANE                   0xE151
#define ID_INDICATOR_EXT               0xE700
#define ID_INDICATOR_CAPS              0xE701
#define ID_INDICATOR_NUM               0xE702
#define ID_INDICATOR_SCRL              0xE703
#define ID_INDICATOR_OVR               0xE704
#define ID_INDICATOR_REC               0xE705
#define AFX_IDW_TOOLBAR                0xE800
#define ID_VIEW_TOOLBAR                0xE800
#define AFX_IDW_STATUS_BAR             0xE801
#define ID_VIEW_STATUS_BAR             0xE801
#define AFX_IDW_DOCKBAR_TOP            0xE81B
#define AFX_IDW_DOCKBAR_RIGHT          0xE81D
#define AFX_IDW_PANE_FIRST             0xE900
#define AFX_IDW_PANE_LAST              0xE9FF
#define AFX_IDS_SCFIRST                0xEF00
#define AFX_IDS_SCSIZE                 0xEF00
#define AFX_IDS_SCMOVE                 0xEF01
#define AFX_IDS_SCMINIMIZE             0xEF02
#define AFX_IDS_SCMAXIMIZE             0xEF03
#define AFX_IDS_SCNEXTWINDOW           0xEF04
#define AFX_IDS_SCPREVWINDOW           0xEF05
#define AFX_IDS_SCCLOSE                0xEF06
#define AFX_IDS_SCRESTORE              0xEF12
#define AFX_IDS_SCTASKLIST             0xEF13
#define AFX_IDS_MDICHILD               0xEF1F
#define AFX_IDS_UNTITLED               0xF003
#define AFX_IDP_NO_ERROR_AVAILABLE     0xF020
#define AFX_IDP_FAILED_TO_OPEN_DOC     0xF101
#define AFX_IDP_ASK_TO_SAVE            0xF103
#define AFX_IDP_FAILED_TO_CREATE_DOC   0xF104
#define AFX_IDP_INTERNAL_FAILURE       0xF108
#define AFX_IDP_COMMAND_FAILURE        0xF109
#define AFX_IDP_PARSE_INT              0xF110
#define AFX_IDP_PARSE_UINT             0xF117
#define AFX_IDM_FIRST_MDICHILD         0xFF00

// Стороны и рамки панелей
#define CBRS_ALIGN_LEFT                0x1000L
#define CBRS_ALIGN_TOP                 0x2000L
#define CBRS_ALIGN_RIGHT               0x4000L
#define CBRS_ALIGN_BOTTOM              0x8000L
#define CBRS_ALIGN_ANY                 0xF000L
#define CBRS_BORDER_LEFT               0x0100L
#define CBRS_BORDER_TOP                0x0200L
#define CBRS_BORDER_RIGHT              0x0400L
#define CBRS_BORDER_BOTTOM             0x0800L
#define CBRS_BORDER_ANY                0x0F00L
#define CBRS_TOOLTIPS                  0x0010L
#define CBRS_FLYBY                     0x0020L
#define CBRS_BORDER_3D                 0x0080L
#define CBRS_SIZE_DYNAMIC              0x0004L
#define CBRS_SIZE_FIXED                0x0002L
#define CBRS_ALL                       0x0040FFFFL
#define CBRS_LEFT                      (CBRS_ALIGN_LEFT | CBRS_BORDER_RIGHT)
#define CBRS_TOP                       (CBRS_ALIGN_TOP | CBRS_BORDER_BOTTOM)
#define CBRS_RIGHT                     (CBRS_ALIGN_RIGHT | CBRS_BORDER_LEFT)
#define CBRS_BOTTOM                    (CBRS_ALIGN_BOTTOM | CBRS_BORDER_TOP)

#define RT_DLGINIT MAKEINTRESOURCE(240)
#define RT_DIALOG_LAYOUT _T("AFX_DIALOG_LAYOUT")
