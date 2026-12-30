#include <mol/terminal/terminal.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;

namespace {
    StringView viewOf(Buffer const& buffer) noexcept {
        return StringView(static_cast<u8 const*>(buffer.data()), buffer.length());
    }
}

STD_TEST_SUITE(MolTerminal) {

    STD_TEST(TerminalEmulatorHandlesAnsiCursorColorsAndScrollback) {
        cx::TerminalEmulator emulator;
        STD_INSIST(emulator.cols() == 80u);
        STD_INSIST(emulator.rows() == 24u);

        auto lineText = [&](u32 lineIndex) {
            Buffer text;
            const cx::TerminalLine& line = emulator.lineAt(lineIndex);
            const cx::TerminalCell* cells = static_cast<cx::TerminalCell const*>(line.cells.data());
            const u32 count = static_cast<u32>(line.cells.length() / sizeof(cx::TerminalCell));

            for (u32 i = 0; i < count; ++i) {
                if (cells[i].codepoint == 0u || cells[i].codepoint == static_cast<u32>(' ')) {
                    continue;
                }
                if (cells[i].codepoint < 0x80u) {
                    u8 byte = static_cast<u8>(cells[i].codepoint);
                    text.append(&byte, 1u);
                }
            }
            return text;
        };

        emulator.feed(StringView(u8"hello\r\nworld"));
        STD_INSIST(viewOf(lineText(0u)) == StringView(u8"hello"));
        STD_INSIST(viewOf(lineText(1u)) == StringView(u8"world"));
        STD_INSIST(emulator.cursorRow() == 1u && emulator.cursorColumn() == 5u);

        emulator.feed(StringView(u8"\x1b]0;my title\x07"));
        STD_INSIST(emulator.title() == StringView(u8"my title"));
        STD_INSIST(emulator.cursorVisible());
        emulator.feed(StringView(u8"\x1b[?25l"));
        STD_INSIST(!emulator.cursorVisible());
        emulator.feed(StringView(u8"\x1b[?25h\x1b[?2004h"));
        STD_INSIST(emulator.cursorVisible() && emulator.bracketedPaste());

        emulator.feed(StringView(u8"\x1b[2J\x1b[H\x1b[31;1mred\x1b[0m"));
        const cx::TerminalLine& styled = emulator.lineAt(0u);
        const cx::TerminalCell* styledCells = static_cast<cx::TerminalCell const*>(styled.cells.data());
        STD_INSIST(styledCells[0].codepoint == static_cast<u32>('r'));
        STD_INSIST(styledCells[0].fg != cx::terminalColorDefault);
        STD_INSIST((styledCells[0].fg & cx::terminalColorIndexedFlag) != 0u);
        STD_INSIST((styledCells[0].fg & 0xFFu) == 1u);
        STD_INSIST((styledCells[0].flags & cx::TerminalCellBold) != 0u);
        STD_INSIST(styledCells[3].fg == cx::terminalColorDefault);

        emulator.feed(StringView(u8"\x1b[2;3HAB"));
        STD_INSIST(viewOf(lineText(1u)) == StringView(u8"AB"));
        STD_INSIST(emulator.cursorColumn() == 4u);

        emulator.feed(StringView(u8"\x1b[6n"));
        Buffer responses;
        STD_INSIST(emulator.hasResponses());
        emulator.takeResponses(responses);
        STD_INSIST(viewOf(responses).startsWith(StringView(u8"\x1b[2;5R")));
        STD_INSIST(!emulator.hasResponses());

        emulator.feed(StringView(u8"\x1b[2J\x1b[H\x1b[?1049hALT\x1b[?1049l"));
        STD_INSIST(!emulator.alternateScreen());
        STD_INSIST(viewOf(lineText(0u)).empty());

        emulator.feed(StringView(u8"\x1b[2J\x1b[H"));
        emulator.feed(StringView(u8"first\r\nsecond\r\nthird"));
        emulator.resize(20u, 2u);
        STD_INSIST(emulator.cols() == 20u && emulator.rows() == 2u);
        STD_INSIST(emulator.historyCount() >= 1u);
        STD_INSIST(viewOf(lineText(0u)) == StringView(u8"first"));

        emulator.feed(StringView(u8"\x1b[2J\x1b[H"));
        emulator.feed(StringView(u8"\xD1\x84"));
        const cx::TerminalLine& utf8Line = emulator.lineAt(emulator.historyCount());
        const cx::TerminalCell* utf8Cells = static_cast<cx::TerminalCell const*>(utf8Line.cells.data());
        STD_INSIST(utf8Cells[0].codepoint == 0x0444u);
    }

    STD_TEST(TerminalEmulatorResetStartsCleanAtNewGeometry) {
        cx::TerminalEmulator emulator;
        emulator.feed(StringView(u8"first\r\nsecond"));
        emulator.reset(20u, 4u);
        STD_INSIST(emulator.cols() == 20u && emulator.rows() == 4u);
        STD_INSIST(emulator.historyCount() == 0u);
        STD_INSIST(emulator.lineCount() == 4u);
        const cx::TerminalLine& line = emulator.lineAt(0u);
        const cx::TerminalCell* cells = static_cast<cx::TerminalCell const*>(line.cells.data());
        STD_INSIST(cells[0].codepoint == static_cast<u32>(' '));
        emulator.feed(StringView(u8"fresh"));
        const cx::TerminalLine& fresh = emulator.lineAt(0u);
        const cx::TerminalCell* freshCells = static_cast<cx::TerminalCell const*>(fresh.cells.data());
        STD_INSIST(freshCells[0].codepoint == static_cast<u32>('f'));
    }
}
