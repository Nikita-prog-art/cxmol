#include <mol/paint/draw_list.h>

#include <std/str/fmt.h>

namespace cx {
    namespace {
        constexpr Rect noClip{-1.0e9f, -1.0e9f, 2.0e9f, 2.0e9f};

        void appendLiteral(stl::Buffer& out, stl::StringView text) {
            out.append(text.data(), text.length());
        }

        void appendU64(stl::Buffer& out, u64 value) {
            u8 buffer[20];
            u8* end = static_cast<u8*>(stl::formatU64Base10(value, buffer));

            out.append(buffer, static_cast<size_t>(end - buffer));
        }

        // Fixed two decimals, half away from zero, locale-free.
        void appendFixed2(stl::Buffer& out, f32 value) {
            const double asDouble = static_cast<double>(value);

            if (__builtin_isnan(asDouble)) {
                appendLiteral(out, u8"nan");
                return;
            }
            if (__builtin_isinf(asDouble)) {
                if (asDouble < 0.0) {
                    appendLiteral(out, u8"-inf");
                } else {
                    appendLiteral(out, u8"inf");
                }
                return;
            }
            // Keep the integer arithmetic below inside 64 bits; screen
            // coordinates are far smaller and a bounded dump is more useful
            // than undefined behaviour.
            if (!(asDouble > -1.0e15 && asDouble < 1.0e15)) {
                if (asDouble < 0.0) {
                    appendLiteral(out, u8"-inf");
                } else {
                    appendLiteral(out, u8"inf");
                }
                return;
            }

            const bool negative = asDouble < 0.0;
            const double magnitude = negative ? -asDouble : asDouble;
            const u64 scaled = static_cast<u64>(magnitude * 100.0 + 0.5);

            if (negative && scaled != 0) {
                appendLiteral(out, u8"-");
            }
            appendU64(out, scaled / 100);
            appendLiteral(out, u8".");
            const u8 fraction = static_cast<u8>(scaled % 100);
            const char digits[2] = {
                static_cast<char>('0' + fraction / 10),
                static_cast<char>('0' + fraction % 10),
            };

            out.append(digits, 2);
        }

        void appendColor(stl::Buffer& out, Color color) {
            appendLiteral(out, u8"rgba(");
            appendU64(out, color.r);
            appendLiteral(out, u8",");
            appendU64(out, color.g);
            appendLiteral(out, u8",");
            appendU64(out, color.b);
            appendLiteral(out, u8",");
            appendU64(out, color.a);
            appendLiteral(out, u8")");
        }

        void appendPoint(stl::Buffer& out, Point point) {
            appendFixed2(out, point.x);
            appendLiteral(out, u8" ");
            appendFixed2(out, point.y);
        }

        void appendRect(stl::Buffer& out, Rect rect) {
            appendFixed2(out, rect.x);
            appendLiteral(out, u8" ");
            appendFixed2(out, rect.y);
            appendLiteral(out, u8" ");
            appendFixed2(out, rect.w);
            appendLiteral(out, u8" ");
            appendFixed2(out, rect.h);
        }

        void appendQuotedText(stl::Buffer& out, stl::StringView text) {
            static constexpr u8 hex[] = u8"0123456789abcdef";

            appendLiteral(out, u8"\"");
            for (u8 ch : text) {
                switch (ch) {
                    case u8'"':
                        appendLiteral(out, u8"\\\"");
                        break;
                    case u8'\\':
                        appendLiteral(out, u8"\\\\");
                        break;
                    case u8'\n':
                        appendLiteral(out, u8"\\n");
                        break;
                    case u8'\r':
                        appendLiteral(out, u8"\\r");
                        break;
                    case u8'\t':
                        appendLiteral(out, u8"\\t");
                        break;
                    default:
                        if (ch >= 0x20 && ch < 0x7f) {
                            out.append(&ch, 1);
                        } else {
                            const u8 escaped[4] = {
                                u8'\\',
                                u8'x',
                                hex[(ch >> 4) & 0xf],
                                hex[ch & 0xf],
                            };

                            out.append(escaped, 4);
                        }
                        break;
                }
            }
            appendLiteral(out, u8"\"");
        }
    }

    Rect DrawList::effectiveClip() const noexcept {
        if (clips_.empty()) {
            return noClip;
        }

        return clips_.back();
    }

    void DrawList::clear() noexcept {
        commands_.clear();
        clips_.clear();
    }

    void DrawList::rect(Rect r, Color color) {
        DrawCommand command{};

        command.kind = DrawCommandKind::Rect;
        command.rect = r;
        command.color = color;
        command.clip = effectiveClip();
        command.clipped = !clips_.empty();
        commands_.pushBack(command);
    }

    void DrawList::round(Rect r, f32 radius, Color color) {
        DrawCommand command{};

        command.kind = DrawCommandKind::Round;
        command.rect = r;
        command.color = color;
        command.radius = radius;
        command.clip = effectiveClip();
        command.clipped = !clips_.empty();
        commands_.pushBack(command);
    }

    void DrawList::clip(Rect r) {
        DrawCommand command{};

        command.kind = DrawCommandKind::Clip;
        command.rect = r;
        command.clip = effectiveClip();
        command.clipped = !clips_.empty();
        commands_.pushBack(command);

        clips_.pushBack(clips_.empty() ? r : intersect(clips_.back(), r));
    }

    void DrawList::unclip() {
        if (clips_.empty()) {
            return;
        }

        DrawCommand command{};

        command.kind = DrawCommandKind::Unclip;
        command.clip = effectiveClip();
        command.clipped = true;
        commands_.pushBack(command);

        clips_.popBack();
    }

    void DrawList::text(Point origin, stl::StringView value, Color color, TextStyle style) {
        DrawCommand command{};

        command.kind = DrawCommandKind::Text;
        command.point = origin;
        command.text = value;
        command.style = style;
        command.color = color;
        command.clip = effectiveClip();
        command.clipped = !clips_.empty();
        commands_.pushBack(command);
    }

    void DrawList::image(Rect r, ImageHandle image) {
        DrawCommand command{};

        command.kind = DrawCommandKind::Image;
        command.rect = r;
        command.image = image;
        command.clip = effectiveClip();
        command.clipped = !clips_.empty();
        commands_.pushBack(command);
    }

    bool DrawList::empty() const noexcept {
        return commands_.empty();
    }

    size_t DrawList::size() const noexcept {
        return commands_.length();
    }

    size_t DrawList::capacity() const noexcept {
        return commands_.capacity();
    }

    const stl::Vector<DrawCommand>& DrawList::commands() const noexcept {
        return commands_;
    }

    void DrawList::toText(stl::Buffer& out) const {
        appendLiteral(out, u8"drawlist ");
        appendU64(out, commands_.length());
        appendLiteral(out, u8"\n");

        for (const DrawCommand& command : commands_) {
            switch (command.kind) {
                case DrawCommandKind::Rect:
                    appendLiteral(out, u8"rect ");
                    appendRect(out, command.rect);
                    appendLiteral(out, u8" ");
                    appendColor(out, command.color);
                    appendLiteral(out, u8"\n");
                    break;
                case DrawCommandKind::Round:
                    appendLiteral(out, u8"round ");
                    appendRect(out, command.rect);
                    appendLiteral(out, u8" ");
                    appendFixed2(out, command.radius);
                    appendLiteral(out, u8" ");
                    appendColor(out, command.color);
                    appendLiteral(out, u8"\n");
                    break;
                case DrawCommandKind::Clip:
                    appendLiteral(out, u8"clip ");
                    appendRect(out, command.rect);
                    appendLiteral(out, u8"\n");
                    break;
                case DrawCommandKind::Unclip:
                    appendLiteral(out, u8"unclip\n");
                    break;
                case DrawCommandKind::Text:
                    appendLiteral(out, u8"text ");
                    appendPoint(out, command.point);
                    appendLiteral(out, u8" ");
                    appendColor(out, command.color);
                    appendLiteral(out, u8" ");
                    appendQuotedText(out, command.text);
                    appendLiteral(out, u8"\n");
                    break;
                case DrawCommandKind::Image:
                    appendLiteral(out, u8"image ");
                    appendRect(out, command.rect);
                    appendLiteral(out, u8" id=");
                    appendU64(out, command.image.id);
                    appendLiteral(out, u8"\n");
                    break;
            }
        }
    }
}
