#pragma once

// The M1 brick set in one include: a Page with a title, focusable Buttons and
// Strings, a static Label, and Row/Scroll/List containers. Every brick takes its
// colors, radii and paddings from the typed `cx::Theme` in theme.h and its
// glyphs from `cx::bricksTextBackend()`.

#include <mol/bricks/button.h>
#include <mol/bricks/flex_box.h>
#include <mol/bricks/label.h>
#include <mol/bricks/list.h>
#include <mol/bricks/markdown.h>
#include <mol/bricks/page.h>
#include <mol/bricks/paragraph.h>
#include <mol/bricks/row.h>
#include <mol/bricks/scroll.h>
#include <mol/bricks/string.h>
#include <mol/bricks/text_area.h>
#include <mol/bricks/theme.h>
