#ifndef VISUAL_COMMON_H
#define VISUAL_COMMON_H

#include "../../cbase/cbase.h"

// av = Arbor Visual
// Platform independent visual types and functions

typedef struct {
    u8 r, g, b, a;
} av_Color;

typedef struct {
    float r, g, b, a;
} av_Colorf;

#define color_white() (av_Colorf){.r = 1, .g = 1, .b = 1, .a = 1}
#define color_black() (av_Colorf){.r = 0, .g = 0, .b = 0, .a = 1}
#define color_gray() (av_Colorf){.r = 0.5f, .g = 0.5f, .b = 0.5f, .a = 1}
#define color_darkgray() (av_Colorf){.r = 0.25f, .g = 0.25f, .b = 0.25f, .a = 1}
#define color_red() (av_Colorf){.r = 1, .g = 0, .b = 0, .a = 1}
#define color_blue() (av_Colorf){.r = 0, .g = 0, .b = 1, .a = 1}
#define color_green() (av_Colorf){.r = 0, .g = 1, .b = 0, .a = 1}
#define color_yellow() (av_Colorf){.r = 1, .g = 1, .b = 0, .a = 1}
#define color_cyan() (av_Colorf){.r = 0, .g = 1, .b = 1, .a = 1}
#define color_magenta() (av_Colorf){.r = 1, .g = 0, .b = 1, .a = 1}

av_Colorf av_colorf_from_u32(u32 pixels);
bool32 av_colorf_is_zero(av_Colorf *);

typedef struct av_Point {
    float x, y;
} av_Point;

typedef struct {
    float width, height;
} av_Size;

typedef struct {
    float x, y;
} av_Vec2;

typedef struct av_Rect {
    float x, y, width, height;
} av_Rect;

bool32 rect_contains(av_Rect r, int x, int y);
bool32 rect_intersect(av_Rect a, av_Rect b);
av_Rect rect_with_width(av_Rect r, int width);
av_Rect rect_with_height(av_Rect r, int height);
av_Rect rect_translated(av_Rect r, int x, int y);

typedef enum {
    av_TextJustifyCenter,
    av_TextJustifyLeft,
    av_TextJustifyRight,
} av_TextJustify;

typedef enum {
    av_TextAlignInside,
    av_TextAlignAbove,
    av_TextAlignBelow,
    av_TextAlignLeft,
    av_TextAlignRight,
} av_TextAlign;

typedef struct {
    av_TextJustify justify;
    av_TextAlign align;
    float padding; // equal padding on all sides
    av_Colorf color;
    // TODO size
    // TODO font?
} av_TextStyle;

#endif
