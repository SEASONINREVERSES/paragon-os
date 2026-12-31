#ifndef APEX_TTF_GDI_H
#define APEX_TTF_GDI_H

#include <stdint.h>
#include <stddef.h>

#ifdef APEX_HOST_BUILD
#include <stdbool.h>
#ifndef BOOLEAN
typedef uint8_t BOOLEAN;
#endif
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef LONG
typedef int32_t LONG;
#endif
#ifndef ULONG
typedef uint32_t ULONG;
#endif
#ifndef SIZE_T
typedef size_t SIZE_T;
#endif
#else
#include "apex_types.h"
#endif

/* SYSCALL64_GDI_FONT_OP (0x101DU) sub-operations */
#define APEX64_FONT_OP_CREATE              0ULL
#define APEX64_FONT_OP_GET_OBJECT          1ULL
#define APEX64_FONT_OP_GET_TEXT_METRICS    2ULL
#define APEX64_FONT_OP_GET_OUTLINE_METRICS 3ULL
#define APEX64_FONT_OP_GET_FONT_DATA       4ULL
#define APEX64_FONT_OP_GET_GLYPH_OUTLINE   5ULL
#define APEX64_FONT_OP_GET_CHAR_ABC        6ULL
#define APEX64_FONT_OP_ENUM_INFO           7ULL
#define APEX64_FONT_OP_GET_TEXT_FACE       8ULL
#define APEX64_FONT_OP_EXT_TEXT_OUT        9ULL
#define APEX64_FONT_OP_GET_CHAR_WIDTH_I    10ULL

/* GGO_* flags for GetGlyphOutlineW */
#define APEX_GGO_METRICS        0x0000U
#define APEX_GGO_BITMAP         0x0001U
#define APEX_GGO_NATIVE         0x0002U
#define APEX_GGO_BEZIER         0x0003U
#define APEX_GGO_GRAY2_BITMAP   0x0004U
#define APEX_GGO_GRAY4_BITMAP   0x0005U
#define APEX_GGO_GRAY8_BITMAP   0x0006U
#define APEX_GGO_GLYPH_INDEX    0x0080U
#define APEX_GGO_UNHINTED       0x0100U

/* ExtTextOutW options */
#define APEX_ETO_OPAQUE         0x0002U
#define APEX_ETO_CLIPPED        0x0004U
#define APEX_ETO_GLYPH_INDEX    0x0010U

/* TextAlign flags */
#define APEX_TA_BASELINE        0x0018U
#define APEX_TA_BOTTOM          0x0008U

#define APEX_GDI_ERROR          0xFFFFFFFFU
#define APEX_TRUETYPE_FONTTYPE  0x0004U

/* Exact Win64 ABI structs (verified against x86_64-w64-mingw32 <windows.h>) */
typedef struct _APEX_GDI_TEXTMETRICW {
    int32_t  tmHeight;
    int32_t  tmAscent;
    int32_t  tmDescent;
    int32_t  tmInternalLeading;
    int32_t  tmExternalLeading;
    int32_t  tmAveCharWidth;
    int32_t  tmMaxCharWidth;
    int32_t  tmWeight;
    int32_t  tmOverhang;
    int32_t  tmDigitizedAspectX;
    int32_t  tmDigitizedAspectY;
    uint16_t tmFirstChar;
    uint16_t tmLastChar;
    uint16_t tmDefaultChar;
    uint16_t tmBreakChar;
    uint8_t  tmItalic;
    uint8_t  tmUnderlined;
    uint8_t  tmStruckOut;
    uint8_t  tmPitchAndFamily;
    uint8_t  tmCharSet;
    uint8_t  _pad[3];
} APEX_GDI_TEXTMETRICW;

typedef struct _APEX_GDI_LOGFONTW {
    int32_t  lfHeight;
    int32_t  lfWidth;
    int32_t  lfEscapement;
    int32_t  lfOrientation;
    int32_t  lfWeight;
    uint8_t  lfItalic;
    uint8_t  lfUnderline;
    uint8_t  lfStrikeOut;
    uint8_t  lfCharSet;
    uint8_t  lfOutPrecision;
    uint8_t  lfClipPrecision;
    uint8_t  lfQuality;
    uint8_t  lfPitchAndFamily;
    uint16_t lfFaceName[32];
} APEX_GDI_LOGFONTW;

typedef struct _APEX_GDI_ENUMLOGFONTEXW {
    APEX_GDI_LOGFONTW elfLogFont;
    uint16_t          elfFullName[64];
    uint16_t          elfStyle[32];
    uint16_t          elfScript[32];
} APEX_GDI_ENUMLOGFONTEXW;

typedef struct _APEX_GDI_NEWTEXTMETRICW {
    int32_t  tmHeight;
    int32_t  tmAscent;
    int32_t  tmDescent;
    int32_t  tmInternalLeading;
    int32_t  tmExternalLeading;
    int32_t  tmAveCharWidth;
    int32_t  tmMaxCharWidth;
    int32_t  tmWeight;
    int32_t  tmOverhang;
    int32_t  tmDigitizedAspectX;
    int32_t  tmDigitizedAspectY;
    uint16_t tmFirstChar;
    uint16_t tmLastChar;
    uint16_t tmDefaultChar;
    uint16_t tmBreakChar;
    uint8_t  tmItalic;
    uint8_t  tmUnderlined;
    uint8_t  tmStruckOut;
    uint8_t  tmPitchAndFamily;
    uint8_t  tmCharSet;
    uint8_t  _pad[3];
    uint32_t ntmFlags;
    uint32_t ntmSizeEM;
    uint32_t ntmCellHeight;
    uint32_t ntmAvgWidth;
} APEX_GDI_NEWTEXTMETRICW;

typedef struct _APEX_GDI_FONTSIGNATURE {
    uint32_t fsUsb[4];
    uint32_t fsCsb[2];
} APEX_GDI_FONTSIGNATURE;

typedef struct _APEX_GDI_NEWTEXTMETRICEXW {
    APEX_GDI_NEWTEXTMETRICW ntmTm;
    APEX_GDI_FONTSIGNATURE  ntmFontSig;
} APEX_GDI_NEWTEXTMETRICEXW;

typedef struct _APEX_GDI_RECT {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} APEX_GDI_RECT;

typedef struct _APEX_GDI_POINT {
    int32_t x;
    int32_t y;
} APEX_GDI_POINT;

typedef struct _APEX_GDI_OUTLINETEXTMETRICW {
    uint32_t             otmSize;
    APEX_GDI_TEXTMETRICW otmTextMetrics;
    uint8_t              otmFiller;
    uint8_t              otmPanoseNumber[10];
    uint8_t              _pad0;
    uint32_t             otmfsSelection;
    uint32_t             otmfsType;
    int32_t              otmsCharSlopeRise;
    int32_t              otmsCharSlopeRun;
    int32_t              otmItalicAngle;
    uint32_t             otmEMSquare;
    int32_t              otmAscent;
    int32_t              otmDescent;
    uint32_t             otmLineGap;
    uint32_t             otmsCapEmHeight;
    uint32_t             otmsXHeight;
    APEX_GDI_RECT        otmrcFontBox;
    int32_t              otmMacAscent;
    int32_t              otmMacDescent;
    uint32_t             otmMacLineGap;
    uint32_t             otmusMinimumPPEM;
    APEX_GDI_POINT       otmptSubscriptSize;
    APEX_GDI_POINT       otmptSubscriptOffset;
    APEX_GDI_POINT       otmptSuperscriptSize;
    APEX_GDI_POINT       otmptSuperscriptOffset;
    uint32_t             otmsStrikeoutSize;
    int32_t              otmsStrikeoutPosition;
    uint32_t             otmsUnderscoreSize;
    int32_t              otmsUnderscorePosition;
    uint64_t             otmpFamilyName;
    uint64_t             otmpFaceName;
    uint64_t             otmpStyleName;
    uint64_t             otmpFullName;
} APEX_GDI_OUTLINETEXTMETRICW;

typedef struct _APEX_GDI_GLYPHMETRICS {
    uint32_t       gmBlackBoxX;
    uint32_t       gmBlackBoxY;
    APEX_GDI_POINT gmptGlyphOrigin;
    int16_t        gmCellIncX;
    int16_t        gmCellIncY;
} APEX_GDI_GLYPHMETRICS;

typedef struct _APEX_GDI_ABC {
    int32_t  abcA;
    uint32_t abcB;
    int32_t  abcC;
} APEX_GDI_ABC;

_Static_assert(sizeof(APEX_GDI_TEXTMETRICW)        == 60U,  "TEXTMETRICW size");
_Static_assert(sizeof(APEX_GDI_LOGFONTW)           == 92U,  "LOGFONTW size");
_Static_assert(sizeof(APEX_GDI_ENUMLOGFONTEXW)     == 348U, "ENUMLOGFONTEXW size");
_Static_assert(sizeof(APEX_GDI_NEWTEXTMETRICW)     == 76U,  "NEWTEXTMETRICW size");
_Static_assert(sizeof(APEX_GDI_FONTSIGNATURE)      == 24U,  "FONTSIGNATURE size");
_Static_assert(sizeof(APEX_GDI_NEWTEXTMETRICEXW)   == 100U, "NEWTEXTMETRICEXW size");
_Static_assert(sizeof(APEX_GDI_OUTLINETEXTMETRICW) == 232U, "OUTLINETEXTMETRICW size");
_Static_assert(sizeof(APEX_GDI_GLYPHMETRICS)       == 20U,  "GLYPHMETRICS size");
_Static_assert(sizeof(APEX_GDI_ABC)                == 12U,  "ABC size");

/* Syscall request packets (passed on user stack from stateless GDI32.DLL) */
typedef struct _APEX64_FONT_DATA_REQ {
    uint32_t DwTable;
    uint32_t DwOffset;
    uint64_t PvBuffer;
    uint32_t CjBuffer;
    uint32_t OutBytes;
} APEX64_FONT_DATA_REQ;

typedef struct _APEX64_GLYPH_OUTLINE_REQ {
    uint32_t UChar;
    uint32_t FuFormat;
    uint64_t LpgmPtr;
    uint32_t CjBuffer;
    uint32_t OutBytes;
    uint64_t PvBuffer;
} APEX64_GLYPH_OUTLINE_REQ;

typedef struct _APEX64_OUTLINE_TM_REQ {
    uint32_t CjCopy;
    uint32_t OutBytes;
    uint64_t PotmPtr;
} APEX64_OUTLINE_TM_REQ;

typedef struct _APEX64_CHAR_ABC_REQ {
    uint32_t WFirst;
    uint32_t WLast;
    uint64_t LpAbcPtr;
} APEX64_CHAR_ABC_REQ;

typedef struct _APEX64_ENUM_FONT_ENTRY {
    APEX_GDI_ENUMLOGFONTEXW  Elf;
    APEX_GDI_NEWTEXTMETRICEXW Ntm;
    uint32_t                 FontType;
    uint32_t                 _pad;
} APEX64_ENUM_FONT_ENTRY;

typedef struct _APEX64_EXT_TEXT_OUT_REQ {
    int32_t  X;
    int32_t  Y;
    uint32_t Options;
    uint32_t Count;
    int32_t  Rc[4];
    uint64_t StrPtr;
} APEX64_EXT_TEXT_OUT_REQ;

typedef struct _APEX64_CHAR_WIDTH_I_REQ {
    uint32_t GiFirst;
    uint32_t Cgi;
    uint64_t PgiPtr;
    uint64_t PiWidthsPtr;
} APEX64_CHAR_WIDTH_I_REQ;

/* Kernel TrueType GDI Face IDs */
#define APEX_TTF_FACE_SANS_REGULAR 0U
#define APEX_TTF_FACE_SANS_BOLD    1U
#define APEX_TTF_FACE_MONO_REGULAR 2U
#define APEX_TTF_FACE_COUNT        3U

/* Kernel API (windows/core/ttf_gdi.c) */
void     TtfGdiEnsureLoaded(void);
BOOLEAN  TtfGdiLoadFaceFromMemory(uint32_t face_idx, const uint8_t *data, uint32_t size);
BOOLEAN  TtfGdiHasFace(uint32_t face_idx);
uint32_t TtfGdiMatchFace(const APEX_GDI_LOGFONTW *lf);
int32_t  TtfGdiResolvePixelHeight(int32_t lf_height);

void     TtfGdiFillTextMetrics(uint32_t face_idx, int32_t px_height,
                               APEX_GDI_TEXTMETRICW *tm);
uint32_t TtfGdiFillOutlineTextMetrics(uint32_t face_idx, int32_t px_height,
                                      uint32_t cj_copy, uint8_t *out_buf);
uint32_t TtfGdiGetFontData(uint32_t face_idx, uint32_t dw_table, uint32_t dw_offset,
                           uint8_t *out_buf, uint32_t cj_buf);
uint32_t TtfGdiGetGlyphOutline(uint32_t face_idx, int32_t px_height,
                               uint32_t u_char, uint32_t fu_format,
                               APEX_GDI_GLYPHMETRICS *gm,
                               uint8_t *out_buf, uint32_t cj_buf);
BOOLEAN  TtfGdiGetCharAbc(uint32_t face_idx, int32_t px_height,
                          uint32_t codepoint, APEX_GDI_ABC *abc);
int32_t  TtfGdiGetGlyphAdvance(uint32_t face_idx, int32_t px_height,
                               uint16_t gid);
uint32_t TtfGdiGetEnumCount(void);
BOOLEAN  TtfGdiGetEnumEntry(uint32_t index, APEX64_ENUM_FONT_ENTRY *out_entry);
uint32_t TtfGdiGetFaceNameW(uint32_t face_idx, uint16_t *out_name, uint32_t cap_chars);
int32_t  TtfGdiMeasureTextW(uint32_t face_idx, int32_t px_height,
                            const uint16_t *str, uint32_t count, BOOLEAN is_glyph_index);
void     TtfGdiDrawTextToBuffer(uint32_t *buf, LONG bw, LONG bh, BOOLEAN bottom_up,
                                LONG clip_x0, LONG clip_y0, LONG clip_x1, LONG clip_y1,
                                LONG x, LONG y, uint32_t text_align,
                                uint32_t face_idx, int32_t px_height,
                                const uint16_t *str, uint32_t count,
                                BOOLEAN is_glyph_index,
                                uint32_t fg_argb, uint32_t bg_argb);

#endif /* APEX_TTF_GDI_H */
