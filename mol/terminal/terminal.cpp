#include <mol/terminal/terminal.h>

namespace cx {
    using stl::Buffer;
    using stl::StringView;

    namespace {
        constexpr u32 maxHistoryLines = 1000u;
        constexpr u32 maxCsiParams = 32u;

        u32 widthOfCodepoint(u32 cp) noexcept {
            if (cp == 0u) {
                return 0u;
            }
            if (cp < 0x20u || (cp >= 0x7Fu && cp < 0xA0u)) {
                return 0u;
            }
            if ((cp >= 0x0300u && cp <= 0x036Fu) || (cp >= 0x200Bu && cp <= 0x200Fu)
                || (cp >= 0xFE00u && cp <= 0xFE0Fu)) {
                return 0u;
            }
            if ((cp >= 0x1100u && cp <= 0x115Fu) || (cp >= 0x2E80u && cp <= 0xA4CFu)
                || (cp >= 0xAC00u && cp <= 0xD7A3u) || (cp >= 0xF900u && cp <= 0xFAFFu)
                || (cp >= 0xFE10u && cp <= 0xFE19u) || (cp >= 0xFE30u && cp <= 0xFE6Fu)
                || (cp >= 0xFF00u && cp <= 0xFF60u) || (cp >= 0xFFE0u && cp <= 0xFFE6u)
                || (cp >= 0x1F300u && cp <= 0x1FAFFu) || (cp >= 0x20000u && cp <= 0x3FFFD)) {
                return 2u;
            }
            return 1u;
        }

        u32 colorComponent(u32 value) noexcept {
            return value > 255u ? 255u : value;
        }

        u32 rgbFrom(u32 r, u32 g, u32 b) noexcept {
            return (colorComponent(r) << 16) | (colorComponent(g) << 8) | colorComponent(b);
        }

        u32 ansiColor(u32 index) noexcept {
            return terminalIndexedColor(index & 15u);
        }

        u32 indexedColor(i32 index) noexcept {
            if (index < 0) {
                return terminalColorDefault;
            }
            if (index < 16) {
                return ansiColor(static_cast<u32>(index));
            }
            if (index < 232) {
                const u32 cube = static_cast<u32>(index - 16);
                const u32 r = cube / 36u;
                const u32 g = (cube / 6u) % 6u;
                const u32 b = cube % 6u;
                auto component = [](u32 level) { return level == 0u ? 0u : 55u + level * 40u; };
                return rgbFrom(component(r), component(g), component(b));
            }
            if (index < 256) {
                const u32 level = 8u + static_cast<u32>(index - 232) * 10u;
                return rgbFrom(level, level, level);
            }
            return terminalColorDefault;
        }


        StringView viewOf(Buffer const& buffer) noexcept {
            return StringView(static_cast<u8 const*>(buffer.data()), buffer.length());
        }

        void setString(Buffer& out, StringView text) {
            out = Buffer(text);
        }

        void append(Buffer& out, StringView text) {
            if (!text.empty()) {
                out.append(text.data(), text.length());
            }
        }

        void appendU32(Buffer& out, u32 value) {
            u8 digits[16];
            u32 count = 0u;
            do {
                digits[count++] = static_cast<u8>(u8'0' + value % 10u);
                value /= 10u;
            } while (value != 0u);
            while (count > 0u) {
                out.append(&digits[--count], 1u);
            }
        }
    }

    TerminalEmulator::TerminalEmulator() noexcept
        : linePool_(stl::ObjPool::fromMemory())
    {
        resetScreen(screens_[0], rows_, cols_);
        resetScreen(screens_[1], rows_, cols_);
    }

    TerminalEmulator::~TerminalEmulator() noexcept = default;

    TerminalEmulator::Screen& TerminalEmulator::screen() noexcept {
        return screens_[activeScreen_ == 0u ? 0u : 1u];
    }

    TerminalEmulator::Screen const& TerminalEmulator::screen() const noexcept {
        return screens_[activeScreen_ == 0u ? 0u : 1u];
    }

    TerminalCell TerminalEmulator::blankCell() noexcept {
        TerminalCell cell;
        cell.codepoint = static_cast<u32>(' ');
        cell.fg = terminalColorDefault;
        cell.bg = terminalColorDefault;
        cell.flags = 0;
        return cell;
    }

    TerminalCell* TerminalEmulator::cellsOf(TerminalLine* line) noexcept {
        return static_cast<TerminalCell*>(line->cells.mutData());
    }

    TerminalCell const* TerminalEmulator::cellsOf(TerminalLine const* line) noexcept {
        return static_cast<TerminalCell const*>(line->cells.data());
    }

    TerminalLine* TerminalEmulator::allocateLine(u32 width) noexcept {
        TerminalLine* line = nullptr;

        if (!spareLines_.empty()) {
            line = spareLines_.popBack();
            clearLine(line);
        } else {
            line = linePool_.mutPtr()->make<TerminalLine>();
        }

        if (line->cells.length() != static_cast<size_t>(width) * sizeof(TerminalCell)) {
            line->cells.zero(static_cast<size_t>(width) * sizeof(TerminalCell));
        }

        TerminalCell* cells = cellsOf(line);
        const TerminalCell blank = blankCell();

        for (u32 i = 0; i < width; ++i) {
            cells[i] = blank;
        }

        return line;
    }

    void TerminalEmulator::releaseLine(TerminalLine* line) noexcept {
        if (line != nullptr) {
            spareLines_.pushBack(line);
        }
    }

    void TerminalEmulator::clearLine(TerminalLine* line) noexcept {
        if (line == nullptr) {
            return;
        }

        TerminalCell* cells = cellsOf(line);
        const u32 count = static_cast<u32>(line->cells.length() / sizeof(TerminalCell));
        const TerminalCell blank = blankCell();

        for (u32 i = 0; i < count; ++i) {
            cells[i] = blank;
        }
    }

    void TerminalEmulator::resizeLine(TerminalLine* line, u32 oldWidth, u32 newWidth) noexcept {
        if (line == nullptr || oldWidth == newWidth) {
            return;
        }

        Buffer next;
        next.zero(static_cast<size_t>(newWidth) * sizeof(TerminalCell));
        TerminalCell* destination = static_cast<TerminalCell*>(next.mutData());
        TerminalCell const* source = cellsOf(line);
        const TerminalCell blank = blankCell();
        const u32 copyCount = oldWidth < newWidth ? oldWidth : newWidth;

        for (u32 i = 0; i < newWidth; ++i) {
            destination[i] = i < copyCount ? source[i] : blank;
        }

        line->cells = static_cast<Buffer&&>(next);
    }

    TerminalLine* TerminalEmulator::takeNewLine() noexcept {
        if (!spareLines_.empty()) {
            TerminalLine* line = spareLines_.popBack();
            clearLine(line);
            return line;
        }

        TerminalLine* line = linePool_.mutPtr()->make<TerminalLine>();
        line->cells.zero(static_cast<size_t>(cols_) * sizeof(TerminalCell));
        TerminalCell* cells = cellsOf(line);
        const TerminalCell blank = blankCell();

        for (u32 i = 0; i < cols_; ++i) {
            cells[i] = blank;
        }

        return line;
    }

    TerminalLine* TerminalEmulator::historyAt(u32 index) const noexcept {
        if (history_.empty() || index >= history_.length()) {
            return nullptr;
        }

        return history_[(historyHead_ + index) % history_.length()];
    }

    void TerminalEmulator::pushHistory(TerminalLine* line, TerminalLine*& recycled) noexcept {
        recycled = nullptr;

        if (history_.length() < maxHistoryLines) {
            history_.pushBack(line);
            return;
        }

        if (history_.empty()) {
            recycled = line;
            return;
        }

        recycled = history_[historyHead_];
        history_.mut(historyHead_) = line;
        historyHead_ = (historyHead_ + 1u) % history_.length();
    }

    void TerminalEmulator::clearHistory() noexcept {
        for (TerminalLine* line : history_) {
            releaseLine(line);
        }

        history_.clear();
        historyHead_ = 0;
    }

    void TerminalEmulator::resetScreen(Screen& target, u32 rowCount, u32 columnCount) noexcept {
        for (TerminalLine* line : target.lines) {
            releaseLine(line);
        }

        target.lines.clear();
        target.lines.grow(rowCount);

        for (u32 row = 0; row < rowCount; ++row) {
            target.lines.pushBack(allocateLine(columnCount));
        }

        target.cursorX = 0;
        target.cursorY = 0;
        target.scrollTop = 0;
        target.scrollBottom = rowCount > 0u ? rowCount - 1u : 0u;
        target.savedX = 0;
        target.savedY = 0;
    }

    void TerminalEmulator::ensureScreen(Screen& target, u32 rowCount, u32 columnCount) noexcept {
        if (target.lines.length() < rowCount) {
            target.lines.grow(rowCount - target.lines.length());

            while (target.lines.length() < rowCount) {
                target.lines.pushBack(allocateLine(columnCount));
            }
        }

        target.scrollTop = 0;
        target.scrollBottom = rowCount > 0u ? rowCount - 1u : 0u;
    }

    void TerminalEmulator::switchScreen(bool alternate) noexcept {
        const u32 wanted = alternate ? 1u : 0u;

        if (wanted == activeScreen_) {
            return;
        }

        if (alternate) {
            savedMainX_ = screens_[0].cursorX;
            savedMainY_ = screens_[0].cursorY;
            activeScreen_ = 1u;
            resetScreen(screens_[1], rows_, cols_);
            wrapPending_ = false;
        } else {
            activeScreen_ = 0u;
            screens_[0].cursorX = savedMainX_;
            screens_[0].cursorY = savedMainY_;

            if (screens_[0].cursorX >= cols_) {
                screens_[0].cursorX = cols_ > 0u ? cols_ - 1u : 0u;
            }
            if (screens_[0].cursorY >= rows_) {
                screens_[0].cursorY = rows_ > 0u ? rows_ - 1u : 0u;
            }
            wrapPending_ = false;
        }
    }

    void TerminalEmulator::reset(u32 cols, u32 rows) noexcept {
        if (cols < 1u) {
            cols = 1u;
        }
        if (rows < 1u) {
            rows = 1u;
        }

        cols_ = cols;
        rows_ = rows;
        activeScreen_ = 0u;
        savedMainX_ = 0u;
        savedMainY_ = 0u;

        clearHistory();
        resetScreen(screens_[0], rows_, cols_);
        resetScreen(screens_[1], rows_, cols_);

        cursorFg_ = terminalColorDefault;
        cursorBg_ = terminalColorDefault;
        cursorFlags_ = 0u;
        cursorVisible_ = true;
        bracketedPaste_ = false;
        applicationCursorKeys_ = false;
        autoWrap_ = true;
        wrapPending_ = false;

        parseState_ = ParseState::Ground;
        paramCount_ = 0u;
        currentParam_ = 0;
        currentParamSet_ = false;
        privateMarker_ = 0u;
        intermediate_ = 0u;
        osc_.reset();
        responses_.reset();
        title_.reset();
        utf8Expected_ = 0u;
        utf8Length_ = 0u;
        for (u8 i = 0u; i < 4u; ++i) {
            utf8Bytes_[i] = 0u;
        }
    }

    void TerminalEmulator::resize(u32 cols, u32 rows) noexcept {
        if (cols < 1u) {
            cols = 1u;
        }
        if (rows < 1u) {
            rows = 1u;
        }
        if (cols == cols_ && rows == rows_) {
            return;
        }

        const u32 oldCols = cols_;
        const u32 oldRows = rows_;

        for (TerminalLine* line : history_) {
            if (line != nullptr) {
                resizeLine(line, oldCols, cols);
            }
        }

        for (u32 screenIndex = 0; screenIndex < 2u; ++screenIndex) {
            Screen& target = screens_[screenIndex];

            for (TerminalLine* line : target.lines) {
                if (line != nullptr) {
                    resizeLine(line, oldCols, cols);
                }
            }
        }

        if (rows < oldRows) {
            const u32 removed = oldRows - rows;

            for (u32 screenIndex = 0; screenIndex < 2u; ++screenIndex) {
                Screen& target = screens_[screenIndex];

                for (u32 i = 0; i < removed && !target.lines.empty(); ++i) {
                    TerminalLine* line = target.lines[0];

                    for (u32 j = 0; j + 1u < target.lines.length(); ++j) {
                        target.lines.mut(j) = target.lines[j + 1u];
                    }
                    target.lines.popBack();

                    if (screenIndex == 0u) {
                        TerminalLine* recycled = nullptr;
                        pushHistory(line, recycled);
                        if (recycled != nullptr) {
                            releaseLine(recycled);
                        }
                    } else {
                        releaseLine(line);
                    }
                }

                if (target.cursorY >= removed) {
                    target.cursorY -= removed;
                } else {
                    target.cursorY = 0;
                }
                if (target.cursorY >= rows) {
                    target.cursorY = rows - 1u;
                }
                target.scrollTop = 0;
                target.scrollBottom = rows - 1u;
            }
        } else if (rows > oldRows) {
            for (u32 screenIndex = 0; screenIndex < 2u; ++screenIndex) {
                Screen& target = screens_[screenIndex];
                target.lines.grow(rows - target.lines.length());

                while (target.lines.length() < rows) {
                    target.lines.pushBack(allocateLine(cols));
                }

                target.scrollTop = 0;
                target.scrollBottom = rows - 1u;
            }
        } else {
            for (u32 screenIndex = 0; screenIndex < 2u; ++screenIndex) {
                screens_[screenIndex].scrollTop = 0;
                screens_[screenIndex].scrollBottom = rows - 1u;
            }
        }

        cols_ = cols;
        rows_ = rows;

        for (u32 screenIndex = 0; screenIndex < 2u; ++screenIndex) {
            Screen& target = screens_[screenIndex];

            if (target.cursorX >= cols_) {
                target.cursorX = cols_ - 1u;
            }
            if (target.cursorY >= rows_) {
                target.cursorY = rows_ - 1u;
            }
        }

        wrapPending_ = false;
    }

    u32 TerminalEmulator::cols() const noexcept {
        return cols_;
    }

    u32 TerminalEmulator::rows() const noexcept {
        return rows_;
    }

    bool TerminalEmulator::cursorVisible() const noexcept {
        return cursorVisible_;
    }

    bool TerminalEmulator::bracketedPaste() const noexcept {
        return bracketedPaste_;
    }

    bool TerminalEmulator::applicationCursorKeys() const noexcept {
        return applicationCursorKeys_;
    }

    bool TerminalEmulator::alternateScreen() const noexcept {
        return activeScreen_ != 0u;
    }

    u32 TerminalEmulator::cursorColumn() const noexcept {
        return screen().cursorX;
    }

    u32 TerminalEmulator::cursorRow() const noexcept {
        return screen().cursorY;
    }

    StringView TerminalEmulator::title() const noexcept {
        return viewOf(title_);
    }

    u32 TerminalEmulator::historyCount() const noexcept {
        return activeScreen_ == 0u ? static_cast<u32>(history_.length()) : 0u;
    }

    u32 TerminalEmulator::lineCount() const noexcept {
        return historyCount() + static_cast<u32>(screen().lines.length());
    }

    TerminalLine const& TerminalEmulator::lineAt(u32 index) const noexcept {
        if (activeScreen_ == 0u && index < history_.length()) {
            TerminalLine* line = historyAt(index);
            if (line != nullptr) {
                return *line;
            }
        }

        const u32 screenIndex = index - historyCount();
        Screen const& target = screen();

        if (target.lines.empty()) {
            static TerminalLine* empty = nullptr;
            if (empty == nullptr) {
                empty = const_cast<TerminalEmulator*>(this)->allocateLine(cols_);
            }
            return *empty;
        }

        if (screenIndex >= target.lines.length()) {
            return *target.lines[target.lines.length() - 1u];
        }

        return *target.lines[screenIndex];
    }

    bool TerminalEmulator::hasResponses() const noexcept {
        return !responses_.empty();
    }

    void TerminalEmulator::takeResponses(Buffer& out) noexcept {
        if (!responses_.empty()) {
            out.append(responses_.data(), responses_.length());
            responses_.reset();
        }
    }

    void TerminalEmulator::feed(StringView bytes) noexcept {
        for (size_t i = 0; i < bytes.length(); ++i) {
            processByte(bytes[i]);
        }
    }

    void TerminalEmulator::processByte(u8 byte) noexcept {
        if (parseState_ != ParseState::Ground) {
            if (parseState_ == ParseState::Osc) {
                if (byte == 0x07u) {
                    const StringView oscView = viewOf(osc_);
                    if (oscView.length() >= 2u && (oscView[0] == u8'0' || oscView[0] == u8'2') && oscView[1] == u8';') {
                        setString(title_, StringView(oscView.data() + 2u, oscView.length() - 2u));
                    }
                    osc_.reset();
                    parseState_ = ParseState::Ground;
                } else if (byte == 0x1Bu) {
                    parseState_ = ParseState::OscEscape;
                } else if (osc_.length() < 512u) {
                    osc_.append(&byte, 1u);
                }
                return;
            }
            if (parseState_ == ParseState::OscEscape) {
                if (byte == u8'\\') {
                    const StringView oscView = viewOf(osc_);
                    if (oscView.length() >= 2u && (oscView[0] == u8'0' || oscView[0] == u8'2') && oscView[1] == u8';') {
                        setString(title_, StringView(oscView.data() + 2u, oscView.length() - 2u));
                    }
                    osc_.reset();
                    parseState_ = ParseState::Ground;
                } else {
                    parseState_ = ParseState::Osc;
                    if (osc_.length() < 512u) {
                        osc_.append(&byte, 1u);
                    }
                }
                return;
            }
            if (parseState_ == ParseState::StringIgnore) {
                if (byte == 0x1Bu) {
                    parseState_ = ParseState::StringIgnoreEscape;
                } else if (byte == 0x07u) {
                    parseState_ = ParseState::Ground;
                }
                return;
            }
            if (parseState_ == ParseState::StringIgnoreEscape) {
                parseState_ = byte == u8'\\' ? ParseState::Ground : ParseState::StringIgnore;
                return;
            }
            if (parseState_ == ParseState::Escape) {
                processEscape(byte);
                return;
            }
            if (parseState_ == ParseState::Csi) {
                if (byte >= 0x40u && byte <= 0x7Eu) {
                    processCsi(byte);
                    parseState_ = ParseState::Ground;
                } else if (byte >= u8'0' && byte <= u8'9') {
                    currentParam_ = currentParam_ * 10 + static_cast<i32>(byte - u8'0');
                    currentParamSet_ = true;
                } else if (byte == u8';' || byte == u8':') {
                    if (paramCount_ < maxCsiParams) {
                        params_[paramCount_++] = currentParam_;
                    }
                    currentParam_ = 0;
                    currentParamSet_ = false;
                } else if (byte == u8'?' || byte == u8'>' || byte == u8'!' || byte == u8'=') {
                    privateMarker_ = byte;
                } else if (byte >= 0x20u && byte <= 0x2Fu) {
                    intermediate_ = byte;
                }
                return;
            }
        }

        if (utf8Expected_ > 0u) {
            if ((byte & 0xC0u) == 0x80u) {
                utf8Bytes_[utf8Length_++] = byte;

                if (utf8Length_ == utf8Expected_) {
                    u32 cp = 0;
                    if (utf8Expected_ == 2u) {
                        cp = ((static_cast<u32>(utf8Bytes_[0]) & 0x1Fu) << 6) | (static_cast<u32>(utf8Bytes_[1]) & 0x3Fu);
                    } else if (utf8Expected_ == 3u) {
                        cp = ((static_cast<u32>(utf8Bytes_[0]) & 0x0Fu) << 12)
                            | ((static_cast<u32>(utf8Bytes_[1]) & 0x3Fu) << 6)
                            | (static_cast<u32>(utf8Bytes_[2]) & 0x3Fu);
                    } else {
                        cp = ((static_cast<u32>(utf8Bytes_[0]) & 0x07u) << 18)
                            | ((static_cast<u32>(utf8Bytes_[1]) & 0x3Fu) << 12)
                            | ((static_cast<u32>(utf8Bytes_[2]) & 0x3Fu) << 6)
                            | (static_cast<u32>(utf8Bytes_[3]) & 0x3Fu);
                    }
                    utf8Expected_ = 0u;
                    utf8Length_ = 0u;
                    processCodepoint(cp);
                }
            } else {
                utf8Expected_ = 0u;
                utf8Length_ = 0u;
                processCodepoint(0xFFFDu);
                processByte(byte);
            }
            return;
        }

        if (byte == 0x1Bu) {
            parseState_ = ParseState::Escape;
            return;
        }

        if (byte < 0x80u) {
            processCodepoint(byte);
            return;
        }

        if ((byte & 0xE0u) == 0xC0u) {
            utf8Expected_ = 2u;
        } else if ((byte & 0xF0u) == 0xE0u) {
            utf8Expected_ = 3u;
        } else if ((byte & 0xF8u) == 0xF0u) {
            utf8Expected_ = 4u;
        } else {
            processCodepoint(0xFFFDu);
            return;
        }

        utf8Bytes_[0] = byte;
        utf8Length_ = 1u;
    }

    void TerminalEmulator::processEscape(u8 byte) noexcept {
        parseState_ = ParseState::Ground;

        switch (byte) {
            case u8'[':
                parseState_ = ParseState::Csi;
                paramCount_ = 0;
                currentParam_ = 0;
                currentParamSet_ = false;
                privateMarker_ = 0;
                intermediate_ = 0;
                return;
            case u8']':
                osc_.reset();
                parseState_ = ParseState::Osc;
                return;
            case u8'P':
            case u8'^':
            case u8'_':
                parseState_ = ParseState::StringIgnore;
                return;
            case u8'7':
                screen().savedX = screen().cursorX;
                screen().savedY = screen().cursorY;
                return;
            case u8'8':
                screen().cursorX = screen().savedX < cols_ ? screen().savedX : (cols_ > 0u ? cols_ - 1u : 0u);
                screen().cursorY = screen().savedY < rows_ ? screen().savedY : (rows_ > 0u ? rows_ - 1u : 0u);
                wrapPending_ = false;
                return;
            case u8'D':
                lineFeed();
                return;
            case u8'M':
                reverseIndex();
                return;
            case u8'E':
                carriageReturn();
                lineFeed();
                return;
            case u8'c':
                resetScreen(screens_[0], rows_, cols_);
                resetScreen(screens_[1], rows_, cols_);
                clearHistory();
                activeScreen_ = 0u;
                cursorFg_ = terminalColorDefault;
                cursorBg_ = terminalColorDefault;
                cursorFlags_ = 0;
                cursorVisible_ = true;
                bracketedPaste_ = false;
                applicationCursorKeys_ = false;
                autoWrap_ = true;
                title_.reset();
                wrapPending_ = false;
                return;
            default:
                (void)byte;
                return;
        }
    }

    void TerminalEmulator::processCsiParams() noexcept {
        if (currentParamSet_ || paramCount_ > 0u) {
            if (paramCount_ < maxCsiParams) {
                params_[paramCount_++] = currentParam_;
            }
        }
        currentParam_ = 0;
        currentParamSet_ = false;
    }

    void TerminalEmulator::processCsi(u8 finalByte) noexcept {
        processCsiParams();
        auto param = [&](u32 index, i32 fallback) noexcept -> i32 {
            if (index >= paramCount_ || params_[index] == 0) {
                return fallback;
            }
            return params_[index];
        };

        switch (finalByte) {
            case u8'A':
                setCursor(screen().cursorX, clampY(static_cast<i32>(screen().cursorY) - param(0u, 1)));
                break;
            case u8'B':
                setCursor(screen().cursorX, clampY(static_cast<i32>(screen().cursorY) + param(0u, 1)));
                break;
            case u8'C':
                setCursor(static_cast<u32>(param(0u, 1)) + screen().cursorX, screen().cursorY);
                break;
            case u8'D':
                setCursor(screen().cursorX > static_cast<u32>(param(0u, 1)) ? screen().cursorX - static_cast<u32>(param(0u, 1)) : 0u, screen().cursorY);
                break;
            case u8'E':
                setCursor(0u, clampY(static_cast<i32>(screen().cursorY) + param(0u, 1)));
                break;
            case u8'F':
                setCursor(0u, clampY(static_cast<i32>(screen().cursorY) - param(0u, 1)));
                break;
            case u8'G':
                setCursor(static_cast<u32>(param(0u, 1) - 1), screen().cursorY);
                break;
            case u8'`':
                setCursor(static_cast<u32>(param(0u, 1) - 1), screen().cursorY);
                break;
            case u8'd':
                setCursor(screen().cursorX, static_cast<u32>(param(0u, 1) - 1));
                break;
            case u8'H':
            case u8'f':
                setCursor(static_cast<u32>(param(1u, 1) - 1), static_cast<u32>(param(0u, 1) - 1));
                break;
            case u8'J':
                eraseDisplay(paramCount_ == 0u ? 0 : params_[0]);
                break;
            case u8'K':
                eraseLine(paramCount_ == 0u ? 0 : params_[0]);
                break;
            case u8'X':
                eraseCharacters(static_cast<u32>(param(0u, 1)));
                break;
            case u8'P':
                deleteCharacters(static_cast<u32>(param(0u, 1)));
                break;
            case u8'@':
                insertCharacters(static_cast<u32>(param(0u, 1)));
                break;
            case u8'L':
                insertLines(static_cast<u32>(param(0u, 1)));
                break;
            case u8'M':
                deleteLines(static_cast<u32>(param(0u, 1)));
                break;
            case u8'S':
                scrollUp(static_cast<u32>(param(0u, 1)));
                break;
            case u8'T':
                scrollDown(static_cast<u32>(param(0u, 1)));
                break;
            case u8'r': {
                Screen& target = screen();
                u32 top = static_cast<u32>(param(0u, 1) - 1);
                u32 bottom = static_cast<u32>(param(1u, static_cast<i32>(rows_)) - 1);

                if (bottom >= rows_) {
                    bottom = rows_ - 1u;
                }
                if (top < bottom) {
                    target.scrollTop = top;
                    target.scrollBottom = bottom;
                } else {
                    target.scrollTop = 0u;
                    target.scrollBottom = rows_ - 1u;
                }
                setCursor(0u, 0u);
                break;
            }
            case u8'm':
                handleSgr();
                break;
            case u8'h':
            case u8'l':
                handleMode(finalByte == u8'h', privateMarker_ == u8'?');
                break;
            case u8's':
                screen().savedX = screen().cursorX;
                screen().savedY = screen().cursorY;
                break;
            case u8'u':
                screen().cursorX = screen().savedX < cols_ ? screen().savedX : 0u;
                screen().cursorY = screen().savedY < rows_ ? screen().savedY : 0u;
                break;
            case u8'n': {
                const i32 mode = paramCount_ == 0u ? 0 : params_[0];
                if (mode == 6) {
                    responseCursor();
                } else if (mode == 5) {
                    response(StringView(u8"\x1b[0n"));
                }
                break;
            }
            case u8'c':
                if (privateMarker_ == 0u) {
                    response(StringView(u8"\x1b[?1;2c"));
                }
                break;
            case u8'g':
                break;
            default:
                break;
        }
    }

    void TerminalEmulator::handleSgr() noexcept {
        if (paramCount_ == 0u) {
            cursorFg_ = terminalColorDefault;
            cursorBg_ = terminalColorDefault;
            cursorFlags_ = 0;
            return;
        }

        for (u32 i = 0; i < paramCount_; ++i) {
            const i32 code = params_[i];

            if (code == 0) {
                cursorFg_ = terminalColorDefault;
                cursorBg_ = terminalColorDefault;
                cursorFlags_ = 0;
            } else if (code == 1) {
                cursorFlags_ |= TerminalCellBold;
            } else if (code == 2) {
                cursorFlags_ |= TerminalCellDim;
            } else if (code == 3) {
                cursorFlags_ |= TerminalCellItalic;
            } else if (code == 4) {
                cursorFlags_ |= TerminalCellUnderline;
            } else if (code == 7) {
                cursorFlags_ |= TerminalCellInverse;
            } else if (code == 9) {
                cursorFlags_ |= TerminalCellStrike;
            } else if (code == 22) {
                cursorFlags_ &= static_cast<u8>(~(TerminalCellBold | TerminalCellDim));
            } else if (code == 23) {
                cursorFlags_ &= static_cast<u8>(~TerminalCellItalic);
            } else if (code == 24) {
                cursorFlags_ &= static_cast<u8>(~TerminalCellUnderline);
            } else if (code == 27) {
                cursorFlags_ &= static_cast<u8>(~TerminalCellInverse);
            } else if (code >= 30 && code <= 37) {
                setAnsiColor(code - 30, true, false);
            } else if (code == 39) {
                cursorFg_ = terminalColorDefault;
            } else if (code >= 40 && code <= 47) {
                setAnsiColor(code - 40, false, false);
            } else if (code == 49) {
                cursorBg_ = terminalColorDefault;
            } else if (code >= 90 && code <= 97) {
                setAnsiColor(code - 90, true, true);
            } else if (code >= 100 && code <= 107) {
                setAnsiColor(code - 100, false, true);
            } else if (code == 38 || code == 48) {
                const bool foreground = code == 38;

                if (i + 1u < paramCount_ && params_[i + 1u] == 5) {
                    if (i + 2u < paramCount_) {
                        setIndexedColor(params_[i + 2u], foreground);
                    }
                    i += 2u;
                } else if (i + 1u < paramCount_ && params_[i + 1u] == 2) {
                    if (i + 4u < paramCount_) {
                        setRgbColor(params_[i + 2u], params_[i + 3u], params_[i + 4u], foreground);
                    }
                    i += 4u;
                }
            }
        }
    }

    void TerminalEmulator::handleMode(bool set, bool privateMode) noexcept {
        for (u32 i = 0; i < paramCount_; ++i) {
            const i32 mode = params_[i];

            if (!privateMode) {
                if (mode == 7) {
                    autoWrap_ = set;
                }
                continue;
            }

            if (mode == 25) {
                cursorVisible_ = set;
            } else if (mode == 2004) {
                bracketedPaste_ = set;
            } else if (mode == 1) {
                applicationCursorKeys_ = set;
            } else if (mode == 47 || mode == 1047 || mode == 1049) {
                switchScreen(set);
            }
        }
    }

    void TerminalEmulator::setAnsiColor(i32 index, bool foreground, bool bright) noexcept {
        const u32 value = ansiColor(static_cast<u32>(index) + (bright ? 8u : 0u));

        if (foreground) {
            cursorFg_ = value;
        } else {
            cursorBg_ = value;
        }
    }

    void TerminalEmulator::setIndexedColor(i32 index, bool foreground) noexcept {
        const u32 value = indexedColor(index);

        if (foreground) {
            cursorFg_ = value;
        } else {
            cursorBg_ = value;
        }
    }

    void TerminalEmulator::setRgbColor(i32 r, i32 g, i32 b, bool foreground) noexcept {
        const u32 value = rgbFrom(static_cast<u32>(r < 0 ? 0 : r), static_cast<u32>(g < 0 ? 0 : g), static_cast<u32>(b < 0 ? 0 : b));

        if (foreground) {
            cursorFg_ = value;
        } else {
            cursorBg_ = value;
        }
    }

    u32 TerminalEmulator::clampX(i32 value) const noexcept {
        if (value < 0) {
            return 0u;
        }
        if (value >= static_cast<i32>(cols_)) {
            return cols_ > 0u ? cols_ - 1u : 0u;
        }
        return static_cast<u32>(value);
    }

    u32 TerminalEmulator::clampY(i32 value) const noexcept {
        Screen const& target = screen();
        i32 low = static_cast<i32>(target.scrollTop);
        i32 high = static_cast<i32>(target.scrollBottom);

        if (high >= static_cast<i32>(rows_)) {
            high = static_cast<i32>(rows_) - 1;
        }
        if (low < 0) {
            low = 0;
        }
        if (value < low) {
            return static_cast<u32>(low);
        }
        if (value > high) {
            return static_cast<u32>(high);
        }
        return static_cast<u32>(value);
    }

    void TerminalEmulator::setCursor(u32 x, u32 y) noexcept {
        wrapPending_ = false;
        screen().cursorX = x < cols_ ? x : (cols_ > 0u ? cols_ - 1u : 0u);
        screen().cursorY = y < rows_ ? y : (rows_ > 0u ? rows_ - 1u : 0u);
    }

    void TerminalEmulator::writeCell(TerminalLine* line, u32 column, TerminalCell cell) noexcept {
        if (line == nullptr || column >= cols_) {
            return;
        }

        cellsOf(line)[column] = cell;
    }

    void TerminalEmulator::processCodepoint(u32 codepoint) noexcept {
        if (codepoint < 0x20u || codepoint == 0x7Fu) {
            switch (codepoint) {
                case u8'\a':
                    break;
                case u8'\b':
                    if (screen().cursorX > 0u) {
                        --screen().cursorX;
                    }
                    wrapPending_ = false;
                    break;
                case u8'\t':
                    tab();
                    break;
                case u8'\n':
                case u8'\v':
                case u8'\f':
                    lineFeed();
                    break;
                case u8'\r':
                    carriageReturn();
                    break;
                default:
                    break;
            }
            return;
        }

        const u32 width = widthOfCodepoint(codepoint);

        if (width == 0u) {
            return;
        }

        Screen& target = screen();

        if (wrapPending_) {
            target.cursorX = 0u;
            lineFeed();
            wrapPending_ = false;
        }

        if (width == 2u && target.cursorX + 1u >= cols_) {
            target.cursorX = 0u;
            lineFeed();
        }

        TerminalCell cell;
        cell.codepoint = codepoint;
        cell.fg = cursorFg_;
        cell.bg = cursorBg_;
        cell.flags = cursorFlags_;
        writeCell(target.lines[target.cursorY], target.cursorX, cell);

        if (width == 2u && target.cursorX + 1u < cols_) {
            TerminalCell continuation = cell;
            continuation.codepoint = 0u;
            writeCell(target.lines[target.cursorY], target.cursorX + 1u, continuation);
        }

        if (target.cursorX + width >= cols_) {
            target.cursorX = cols_ - 1u;

            if (autoWrap_) {
                wrapPending_ = true;
            }
        } else {
            target.cursorX += width;
        }
    }

    void TerminalEmulator::response(StringView text) noexcept {
        responses_.append(text.data(), text.length());
    }

    void TerminalEmulator::responseCursor() noexcept {
        Buffer text;
        append(text, StringView(u8"\x1b["));
        appendU32(text, screen().cursorY + 1u);
        append(text, StringView(u8";"));
        appendU32(text, screen().cursorX + 1u);
        append(text, StringView(u8"R"));
        response(viewOf(text));
    }

    void TerminalEmulator::carriageReturn() noexcept {
        screen().cursorX = 0u;
        wrapPending_ = false;
    }

    void TerminalEmulator::tab() noexcept {
        Screen& target = screen();
        const u32 next = (target.cursorX / 8u + 1u) * 8u;
        target.cursorX = next < cols_ ? next : (cols_ > 0u ? cols_ - 1u : 0u);
        wrapPending_ = false;
    }

    void TerminalEmulator::lineFeed() noexcept {
        Screen& target = screen();
        wrapPending_ = false;

        if (target.cursorY == target.scrollBottom) {
            scrollUp(1u);
        } else if (target.cursorY + 1u < rows_) {
            ++target.cursorY;
        }
    }

    void TerminalEmulator::reverseIndex() noexcept {
        Screen& target = screen();
        wrapPending_ = false;

        if (target.cursorY == target.scrollTop) {
            scrollDown(1u);
        } else if (target.cursorY > 0u) {
            --target.cursorY;
        }
    }

    void TerminalEmulator::scrollUp(u32 count) noexcept {
        Screen& target = screen();
        const u32 top = target.scrollTop;
        const u32 bottom = target.scrollBottom;

        if (bottom >= target.lines.length() || top > bottom) {
            return;
        }

        for (u32 step = 0; step < count; ++step) {
            if (top == 0u && bottom + 1u == target.lines.length() && activeScreen_ == 0u) {
                TerminalLine* first = target.lines[0];
                TerminalLine* recycled = nullptr;
                pushHistory(first, recycled);

                for (u32 row = 0; row + 1u < target.lines.length(); ++row) {
                    target.lines.mut(row) = target.lines[row + 1u];
                }

                TerminalLine* fresh = recycled;

                if (fresh == nullptr) {
                    fresh = takeNewLine();
                } else {
                    clearLine(fresh);
                }
                target.lines.mut(target.lines.length() - 1u) = fresh;
            } else if (top <= bottom) {
                TerminalLine* first = target.lines[top];

                for (u32 row = top; row < bottom; ++row) {
                    target.lines.mut(row) = target.lines[row + 1u];
                }

                clearLine(first);
                target.lines.mut(bottom) = first;
            }
        }
    }

    void TerminalEmulator::scrollDown(u32 count) noexcept {
        Screen& target = screen();
        const u32 top = target.scrollTop;
        const u32 bottom = target.scrollBottom;

        if (bottom >= target.lines.length() || top > bottom) {
            return;
        }

        for (u32 step = 0; step < count; ++step) {
            TerminalLine* last = target.lines[bottom];

            for (u32 row = bottom; row > top; --row) {
                target.lines.mut(row) = target.lines[row - 1u];
            }

            clearLine(last);
            target.lines.mut(top) = last;
        }
    }

    void TerminalEmulator::insertLines(u32 count) noexcept {
        Screen& target = screen();

        if (target.cursorY < target.scrollTop || target.cursorY > target.scrollBottom) {
            return;
        }

        const u32 bottom = target.scrollBottom;

        for (u32 step = 0; step < count; ++step) {
            TerminalLine* displaced = target.lines[bottom];

            for (u32 row = bottom; row > target.cursorY; --row) {
                target.lines.mut(row) = target.lines[row - 1u];
            }

            clearLine(displaced);
            target.lines.mut(target.cursorY) = displaced;
        }
    }

    void TerminalEmulator::deleteLines(u32 count) noexcept {
        Screen& target = screen();

        if (target.cursorY < target.scrollTop || target.cursorY > target.scrollBottom) {
            return;
        }

        const u32 bottom = target.scrollBottom;

        for (u32 step = 0; step < count; ++step) {
            TerminalLine* removed = target.lines[target.cursorY];

            for (u32 row = target.cursorY; row < bottom; ++row) {
                target.lines.mut(row) = target.lines[row + 1u];
            }

            clearLine(removed);
            target.lines.mut(bottom) = removed;
        }
    }

    void TerminalEmulator::eraseDisplay(i32 mode) noexcept {
        Screen& target = screen();

        if (mode == 3) {
            clearHistory();
            mode = 2;
        }

        if (mode == 2) {
            for (TerminalLine* line : target.lines) {
                clearLine(line);
            }
            return;
        }

        if (mode == 0) {
            eraseLine(0);
            for (u32 row = target.cursorY + 1u; row < target.lines.length(); ++row) {
                clearLine(target.lines[row]);
            }
        } else if (mode == 1) {
            for (u32 row = 0; row < target.cursorY; ++row) {
                clearLine(target.lines[row]);
            }
            eraseLine(1);
        }
    }

    void TerminalEmulator::eraseLine(i32 mode) noexcept {
        Screen& target = screen();

        if (target.cursorY >= target.lines.length()) {
            return;
        }

        TerminalLine* line = target.lines[target.cursorY];
        TerminalCell* cells = cellsOf(line);
        const u32 start = mode == 1 || mode == 2 ? 0u : target.cursorX;
        const u32 end = mode == 0 || mode == 1 ? target.cursorX + 1u : cols_;

        for (u32 i = start; i < end && i < cols_; ++i) {
            cells[i] = blankCell();
        }
    }

    void TerminalEmulator::eraseCharacters(u32 count) noexcept {
        Screen& target = screen();

        if (target.cursorY >= target.lines.length()) {
            return;
        }

        TerminalLine* line = target.lines[target.cursorY];
        TerminalCell* cells = cellsOf(line);

        for (u32 i = 0; i < count && target.cursorX + i < cols_; ++i) {
            cells[target.cursorX + i] = blankCell();
        }
    }

    void TerminalEmulator::deleteCharacters(u32 count) noexcept {
        Screen& target = screen();

        if (target.cursorY >= target.lines.length()) {
            return;
        }

        TerminalLine* line = target.lines[target.cursorY];
        TerminalCell* cells = cellsOf(line);

        for (u32 i = target.cursorX; i < cols_; ++i) {
            cells[i] = i + count < cols_ ? cells[i + count] : blankCell();
        }
    }

    void TerminalEmulator::insertCharacters(u32 count) noexcept {
        Screen& target = screen();

        if (target.cursorY >= target.lines.length()) {
            return;
        }

        TerminalLine* line = target.lines[target.cursorY];
        TerminalCell* cells = cellsOf(line);

        for (u32 i = cols_; i > target.cursorX; --i) {
            const u32 destination = i - 1u;
            cells[destination] = destination >= target.cursorX + count && destination >= count
                ? cells[destination - count]
                : blankCell();
        }
    }

}
