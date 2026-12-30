#pragma once

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    constexpr u32 terminalColorDefault = 0xFFFFFFFFu;

    // ANSI palette entries are stored as an index rather than a fixed RGB
    // value, so the frontend can resolve them through the active color theme's
    // terminal.ansi* tokens. The high bit is free in the 24-bit RGB payload and
    // distinguishes an indexed color from a truecolor RGB value.
    constexpr u32 terminalColorIndexedFlag = 0x80000000u;

    constexpr u32 terminalIndexedColor(u32 index) noexcept {
        return terminalColorIndexedFlag | (index & 0xFFu);
    }

    enum TerminalCellFlag : u8 {
        TerminalCellBold = 1u << 0,
        TerminalCellDim = 1u << 1,
        TerminalCellItalic = 1u << 2,
        TerminalCellUnderline = 1u << 3,
        TerminalCellInverse = 1u << 4,
        TerminalCellStrike = 1u << 5,
    };

    struct TerminalCell {
        u32 codepoint = static_cast<u32>(' ');
        u32 fg = terminalColorDefault;
        u32 bg = terminalColorDefault;
        u8 flags = 0;
    };

    // One row of a terminal screen or scrollback. Cells are stored in a flat
    // Buffer so a resize can preserve the visible prefix without per-cell
    // allocation.
    struct TerminalLine {
        stl::Buffer cells;
    };

    // A small VT-style terminal screen: UTF-8 input, cursor movement and
    // erase/edit commands, SGR colors, main/alternate screens, scrollback and
    // the common OSC title/bracketed-paste modes. It performs no I/O and owns
    // no process, so it can be embedded by any application and tested directly.
    class TerminalEmulator {
    public:
        TerminalEmulator() noexcept;
        ~TerminalEmulator() noexcept;

        TerminalEmulator(TerminalEmulator const&) = delete;
        TerminalEmulator& operator=(TerminalEmulator const&) = delete;

        void feed(stl::StringView bytes) noexcept;
        void resize(u32 cols, u32 rows) noexcept;
        // Discard the screen, scrollback and modes and start a fresh terminal
        // at the requested geometry. Unlike resize(), shrinking during this
        // reset does not move the old (blank) rows into scrollback.
        void reset(u32 cols, u32 rows) noexcept;

        u32 cols() const noexcept;
        u32 rows() const noexcept;
        bool cursorVisible() const noexcept;
        bool bracketedPaste() const noexcept;
        bool applicationCursorKeys() const noexcept;
        bool alternateScreen() const noexcept;
        u32 cursorColumn() const noexcept;
        u32 cursorRow() const noexcept;
        stl::StringView title() const noexcept;

        u32 historyCount() const noexcept;
        u32 lineCount() const noexcept;
        TerminalLine const& lineAt(u32 index) const noexcept;

        bool hasResponses() const noexcept;
        void takeResponses(stl::Buffer& out) noexcept;

    private:
        struct Screen {
            stl::Vector<TerminalLine*> lines;
            u32 cursorX = 0;
            u32 cursorY = 0;
            u32 scrollTop = 0;
            u32 scrollBottom = 0;
            u32 savedX = 0;
            u32 savedY = 0;
        };

        enum class ParseState : u8 {
            Ground,
            Escape,
            Csi,
            Osc,
            OscEscape,
            StringIgnore,
            StringIgnoreEscape,
        };

        stl::ObjPool::Ref linePool_;
        stl::Vector<TerminalLine*> spareLines_;
        stl::Vector<TerminalLine*> history_;
        u32 historyHead_ = 0;
        Screen screens_[2];
        u32 activeScreen_ = 0;
        u32 cols_ = 80;
        u32 rows_ = 24;
        u32 savedMainX_ = 0;
        u32 savedMainY_ = 0;

        u32 cursorFg_ = terminalColorDefault;
        u32 cursorBg_ = terminalColorDefault;
        u8 cursorFlags_ = 0;
        bool cursorVisible_ = true;
        bool bracketedPaste_ = false;
        bool applicationCursorKeys_ = false;
        bool wrapPending_ = false;
        bool autoWrap_ = true;

        ParseState parseState_ = ParseState::Ground;
        i32 params_[32] = {};
        u32 paramCount_ = 0;
        i32 currentParam_ = 0;
        bool currentParamSet_ = false;
        u8 privateMarker_ = 0;
        u8 intermediate_ = 0;
        stl::Buffer osc_;
        stl::Buffer responses_;
        stl::Buffer title_;
        u32 utf8Expected_ = 0;
        u32 utf8Length_ = 0;
        u8 utf8Bytes_[4] = {};

        Screen& screen() noexcept;
        Screen const& screen() const noexcept;
        TerminalLine* allocateLine(u32 width) noexcept;
        void releaseLine(TerminalLine* line) noexcept;
        void clearLine(TerminalLine* line) noexcept;
        static void resizeLine(TerminalLine* line, u32 oldWidth, u32 newWidth) noexcept;
        static TerminalCell* cellsOf(TerminalLine* line) noexcept;
        static TerminalCell const* cellsOf(TerminalLine const* line) noexcept;
        static TerminalCell blankCell() noexcept;

        TerminalLine* historyAt(u32 index) const noexcept;
        TerminalLine* takeNewLine() noexcept;
        void pushHistory(TerminalLine* line, TerminalLine*& recycled) noexcept;
        void clearHistory() noexcept;

        void resetScreen(Screen& target, u32 rows, u32 columns) noexcept;
        void ensureScreen(Screen& target, u32 rows, u32 columns) noexcept;
        void switchScreen(bool alternate) noexcept;

        void processByte(u8 byte) noexcept;
        void processCodepoint(u32 codepoint) noexcept;
        void processEscape(u8 byte) noexcept;
        void processCsi(u8 finalByte) noexcept;
        void processCsiParams() noexcept;
        void handleSgr() noexcept;
        void handleMode(bool set, bool privateMode) noexcept;
        void lineFeed() noexcept;
        void reverseIndex() noexcept;
        void scrollUp(u32 count) noexcept;
        void scrollDown(u32 count) noexcept;
        void insertLines(u32 count) noexcept;
        void deleteLines(u32 count) noexcept;
        void eraseDisplay(i32 mode) noexcept;
        void eraseLine(i32 mode) noexcept;
        void eraseCharacters(u32 count) noexcept;
        void deleteCharacters(u32 count) noexcept;
        void insertCharacters(u32 count) noexcept;
        void carriageReturn() noexcept;
        void tab() noexcept;
        void setCursor(u32 x, u32 y) noexcept;
        u32 clampX(i32 value) const noexcept;
        u32 clampY(i32 value) const noexcept;
        void writeCell(TerminalLine* line, u32 column, TerminalCell cell) noexcept;
        void response(stl::StringView text) noexcept;
        void responseCursor() noexcept;
        void setAnsiColor(i32 index, bool foreground, bool bright) noexcept;
        void setIndexedColor(i32 index, bool foreground) noexcept;
        void setRgbColor(i32 r, i32 g, i32 b, bool foreground) noexcept;
    };
}
