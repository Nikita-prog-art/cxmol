#include <mol/json/json.h>

#include <std/mem/obj_pool.h>

#include <stdio.h>
#include <string.h>

namespace cx {
    namespace {
        using stl::Buffer;
        using stl::StringView;
        using stl::ObjPool;

        void append(Buffer& out, StringView text) {
            if (!text.empty()) {
                out.append(text.data(), text.length());
            }
        }

        class Parser {
        public:
            Parser(stl::ObjPool* pool, StringView text) noexcept
                : pool_(pool)
                , text_(text)
            {
            }

            JsonValue* parse() noexcept {
                skipSpace();

                JsonValue* value = parseValue(0);

                if (value == nullptr) {
                    return nullptr;
                }

                skipSpace();

                if (pos_ != text_.length()) {
                    return nullptr;
                }

                return value;
            }

        private:
            ObjPool* pool_;
            StringView text_;
            size_t pos_ = 0;

            void skipSpace() noexcept {
                while (pos_ < text_.length()) {
                    const u8 ch = text_[pos_];

                    if (ch != u8' ' && ch != u8'\t' && ch != u8'\r' && ch != u8'\n') {
                        break;
                    }

                    ++pos_;
                }
            }

            bool consume(u8 expected) noexcept {
                if (pos_ < text_.length() && text_[pos_] == expected) {
                    ++pos_;
                    return true;
                }

                return false;
            }

            bool consumeWord(StringView word) noexcept {
                if (text_.length() - pos_ < word.length()) {
                    return false;
                }

                for (size_t i = 0; i < word.length(); ++i) {
                    if (text_[pos_ + i] != word[i]) {
                        return false;
                    }
                }

                pos_ += word.length();
                return true;
            }

            JsonValue* make(JsonKind kind) noexcept {
                JsonValue* value = pool_->make<JsonValue>();
                value->kind = kind;
                return value;
            }

            JsonValue* parseValue(u32 depth) noexcept {
                if (depth > 80u || pos_ >= text_.length()) {
                    return nullptr;
                }

                const u8 ch = text_[pos_];

                if (ch == u8'{') {
                    return parseObject(depth + 1u);
                }
                if (ch == u8'[') {
                    return parseArray(depth + 1u);
                }
                if (ch == u8'"') {
                    StringView string{};

                    if (!parseString(string)) {
                        return nullptr;
                    }

                    JsonValue* value = make(JsonKind::String);
                    value->string = string;
                    return value;
                }
                if (ch == u8't') {
                    if (!consumeWord(StringView(u8"true"))) {
                        return nullptr;
                    }

                    JsonValue* value = make(JsonKind::Bool);
                    value->boolean = true;
                    return value;
                }
                if (ch == u8'f') {
                    if (!consumeWord(StringView(u8"false"))) {
                        return nullptr;
                    }

                    JsonValue* value = make(JsonKind::Bool);
                    value->boolean = false;
                    return value;
                }
                if (ch == u8'n') {
                    if (!consumeWord(StringView(u8"null"))) {
                        return nullptr;
                    }

                    return make(JsonKind::Null);
                }
                if (ch == u8'-' || (ch >= u8'0' && ch <= u8'9')) {
                    return parseNumber();
                }

                return nullptr;
            }

            JsonValue* parseNumber() noexcept {
                const size_t begin = pos_;
                bool negative = false;

                if (consume(u8'-')) {
                    negative = true;
                }

                if (pos_ >= text_.length() || text_[pos_] < u8'0' || text_[pos_] > u8'9') {
                    return nullptr;
                }

                double integer = 0.0;

                while (pos_ < text_.length() && text_[pos_] >= u8'0' && text_[pos_] <= u8'9') {
                    integer = integer * 10.0 + static_cast<double>(text_[pos_] - u8'0');
                    ++pos_;
                }

                double fraction = 0.0;
                double scale = 1.0;

                if (consume(u8'.')) {
                    if (pos_ >= text_.length() || text_[pos_] < u8'0' || text_[pos_] > u8'9') {
                        return nullptr;
                    }

                    while (pos_ < text_.length() && text_[pos_] >= u8'0' && text_[pos_] <= u8'9') {
                        fraction = fraction * 10.0 + static_cast<double>(text_[pos_] - u8'0');
                        scale *= 10.0;
                        ++pos_;
                    }
                }

                double exponent = 0.0;
                bool exponentNegative = false;

                if (pos_ < text_.length() && (text_[pos_] == u8'e' || text_[pos_] == u8'E')) {
                    ++pos_;

                    if (pos_ < text_.length() && (text_[pos_] == u8'+' || text_[pos_] == u8'-')) {
                        exponentNegative = text_[pos_] == u8'-';
                        ++pos_;
                    }

                    if (pos_ >= text_.length() || text_[pos_] < u8'0' || text_[pos_] > u8'9') {
                        return nullptr;
                    }

                    while (pos_ < text_.length() && text_[pos_] >= u8'0' && text_[pos_] <= u8'9') {
                        exponent = exponent * 10.0 + static_cast<double>(text_[pos_] - u8'0');
                        ++pos_;
                    }
                }

                double value = integer + fraction / scale;

                if (exponent != 0.0) {
                    double multiplier = 1.00;

                    if (exponentNegative) {
                        while (exponent > 0.0) {
                            multiplier /= 10.0;
                            exponent -= 1.0;
                        }
                    } else {
                        while (exponent > 0.0) {
                            multiplier *= 10.0;
                            exponent -= 1.0;
                        }
                    }

                    value *= multiplier;
                }

                if (negative) {
                    value = -value;
                }

                if (pos_ == begin) {
                    return nullptr;
                }

                JsonValue* out = make(JsonKind::Number);
                out->number = value;
                return out;
            }

            static i32 hexDigit(u8 ch) noexcept {
                if (ch >= u8'0' && ch <= u8'9') {
                    return ch - u8'0';
                }
                if (ch >= u8'a' && ch <= u8'f') {
                    return 10 + (ch - u8'a');
                }
                if (ch >= u8'A' && ch <= u8'F') {
                    return 10 + (ch - u8'A');
                }
                return -1;
            }

            bool parseHex4(u32& out) noexcept {
                if (text_.length() - pos_ < 4u) {
                    return false;
                }

                u32 value = 0;

                for (u32 i = 0; i < 4u; ++i) {
                    const i32 digit = hexDigit(text_[pos_ + i]);

                    if (digit < 0) {
                        return false;
                    }

                    value = (value << 4) | static_cast<u32>(digit);
                }

                pos_ += 4u;
                out = value;
                return true;
            }

            static void appendUtf8(Buffer& out, u32 codepoint) {
                u8 bytes[4];
                u32 count = 2;

                if (codepoint <= 0x7Fu) {
                    bytes[0] = static_cast<u8>(codepoint);
                    count = 1u;
                } else if (codepoint <= 0x7FFu) {
                    bytes[0] = static_cast<u8>(0xC0u | (codepoint >> 6));
                    bytes[1] = static_cast<u8>(0x80u | (codepoint & 0x3Fu));
                } else if (codepoint <= 0xFFFFu) {
                    bytes[0] = static_cast<u8>(0xE0u | (codepoint >> 12));
                    bytes[1] = static_cast<u8>(0x80u | ((codepoint >> 6) & 0x3Fu));
                    bytes[2] = static_cast<u8>(0x80u | (codepoint & 0x3Fu));
                    count = 3u;
                } else {
                    bytes[0] = static_cast<u8>(0xF0u | (codepoint >> 18));
                    bytes[1] = static_cast<u8>(0x80u | ((codepoint >> 12) & 0x3Fu));
                    bytes[2] = static_cast<u8>(0x80u | ((codepoint >> 6) & 0x3Fu));
                    bytes[3] = static_cast<u8>(0x80u | (codepoint & 0x3Fu));
                    count = 4u;
                }

                out.append(bytes, count);
            }

            bool parseString(StringView& out) noexcept {
                if (!consume(u8'"')) {
                    return false;
                }

                Buffer decoded;

                while (pos_ < text_.length()) {
                    const u8 ch = text_[pos_++];

                    if (ch == u8'"') {
                        out = pool_->intern(StringView(static_cast<u8 const*>(decoded.data()), decoded.length()));
                        return true;
                    }
                    if (ch != u8'\\') {
                        decoded.append(&ch, 1u);
                        continue;
                    }

                    if (pos_ >= text_.length()) {
                        return false;
                    }

                    const u8 escaped = text_[pos_++];

                    switch (escaped) {
                        case u8'"':
                        case u8'\\':
                        case u8'/': {
                            decoded.append(&escaped, 1u);
                            break;
                        }
                        case u8'b': {
                            u8 value = 0x08u;
                            decoded.append(&value, 1u);
                            break;
                        }
                        case u8'f': {
                            u8 value = 0x0Cu;
                            decoded.append(&value, 1u);
                            break;
                        }
                        case u8'n': {
                            u8 value = u8'\n';
                            decoded.append(&value, 1u);
                            break;
                        }
                        case u8'r': {
                            u8 value = u8'\r';
                            decoded.append(&value, 1u);
                            break;
                        }
                        case u8't': {
                            u8 value = u8'\t';
                            decoded.append(&value, 1u);
                            break;
                        }
                        case u8'u': {
                            u32 codepoint = 0;

                            if (!parseHex4(codepoint)) {
                                return false;
                            }

                            if (codepoint >= 0xD800u && codepoint <= 0xDBFFu) {
                                if (text_.length() - pos_ >= 6u && text_[pos_] == u8'\\' && text_[pos_ + 1] == u8'u') {
                                    pos_ += 2u;
                                    u32 low = 0;

                                    if (!parseHex4(low)) {
                                        return false;
                                    }

                                    if (low >= 0xDC00u && low <= 0xDFFFu) {
                                        codepoint = 0x10000u + ((codepoint - 0xD800u) << 10) + (low - 0xDC00u);
                                    } else {
                                        appendUtf8(decoded, 0xFFFDu);
                                    }
                                } else {
                                    codepoint = 0xFFFDu;
                                }
                            } else if (codepoint >= 0xDC00u && codepoint <= 0xDFFFu) {
                                codepoint = 0xFFFDu;
                            }

                            appendUtf8(decoded, codepoint);
                            break;
                        }
                        default:
                            return false;
                    }
                }

                return false;
            }

            JsonValue* parseArray(u32 depth) noexcept {
                if (!consume(u8'[')) {
                    return nullptr;
                }

                JsonValue* array = make(JsonKind::Array);
                skipSpace();

                if (consume(u8']')) {
                    return array;
                }

                for (;;) {
                    skipSpace();

                    JsonValue* item = parseValue(depth);

                    if (item == nullptr) {
                        return nullptr;
                    }

                    array->items.pushBack(item);
                    skipSpace();

                    if (consume(u8']')) {
                        return array;
                    }
                    if (!consume(u8',')) {
                        return nullptr;
                    }
                }
            }

            JsonValue* parseObject(u32 depth) noexcept {
                if (!consume(u8'{')) {
                    return nullptr;
                }

                JsonValue* object = make(JsonKind::Object);
                skipSpace();

                if (consume(u8'}')) {
                    return object;
                }

                for (;;) {
                    skipSpace();

                    StringView key{};

                    if (!parseString(key)) {
                        return nullptr;
                    }

                    skipSpace();

                    if (!consume(u8':')) {
                        return nullptr;
                    }

                    skipSpace();

                    JsonValue* value = parseValue(depth);

                    if (value == nullptr) {
                        return nullptr;
                    }

                    JsonMember* member = pool_->make<JsonMember>();
                    member->key = key;
                    member->value = value;
                    object->members.pushBack(member);
                    skipSpace();

                    if (consume(u8'}')) {
                        return object;
                    }
                    if (!consume(u8',')) {
                        return nullptr;
                    }
                }
            }
        };
    }

    JsonValue* jsonParse(stl::ObjPool* pool, StringView text) noexcept {
        Parser parser(pool, text);
        return parser.parse();
    }

    JsonValue const* jsonMember(JsonValue const* object, StringView key) noexcept {
        if (object == nullptr || object->kind != JsonKind::Object) {
            return nullptr;
        }

        for (JsonMember* member : object->members) {
            if (member->key == key) {
                return member->value;
            }
        }

        return nullptr;
    }

    JsonValue const* jsonAt(JsonValue const* value, size_t index) noexcept {
        if (value == nullptr || value->kind != JsonKind::Array || index >= value->items.length()) {
            return nullptr;
        }

        return value->items[index];
    }

    bool jsonGetString(JsonValue const* value, StringView& out) noexcept {
        if (value == nullptr || value->kind != JsonKind::String) {
            return false;
        }

        out = value->string;
        return true;
    }

    bool jsonGetBool(JsonValue const* value, bool& out) noexcept {
        if (value == nullptr || value->kind != JsonKind::Bool) {
            return false;
        }

        out = value->boolean;
        return true;
    }

    bool jsonGetNumber(JsonValue const* value, double& out) noexcept {
        if (value == nullptr || value->kind != JsonKind::Number) {
            return false;
        }

        out = value->number;
        return true;
    }

    void jsonWriteString(Buffer& out, StringView text) {
        static constexpr u8 hex[] = u8"0123456789abcdef";
        u8 quote = u8'"';
        out.append(&quote, 1u);

        for (u8 ch : text) {
            switch (ch) {
                case u8'"': {
                    u8 escaped[2] = {u8'\\', u8'"'};
                    out.append(escaped, 2u);
                    break;
                }
                case u8'\\': {
                    u8 escaped[2] = {u8'\\', u8'\\'};
                    out.append(escaped, 2u);
                    break;
                }
                case u8'\n': {
                    u8 escaped[2] = {u8'\\', u8'n'};
                    out.append(escaped, 2u);
                    break;
                }
                case u8'\r': {
                    u8 escaped[2] = {u8'\\', u8'r'};
                    out.append(escaped, 2u);
                    break;
                }
                case u8'\t': {
                    u8 escaped[2] = {u8'\\', u8't'};
                    out.append(escaped, 2u);
                    break;
                }
                default: {
                    if (ch < 0x20u) {
                        u8 escaped[6] = {u8'\\', u8'u', u8'0', u8'0', hex[ch >> 4], hex[ch & 0x0Fu]};
                        out.append(escaped, 6u);
                    } else {
                        out.append(&ch, 1u);
                    }
                    break;
                }
            }
        }

        out.append(&quote, 1u);
    }

    void jsonWriteKey(Buffer& out, StringView key) {
        jsonWriteString(out, key);
        u8 colon = u8':';
        out.append(&colon, 1u);
    }

    void jsonWriteValue(Buffer& out, JsonValue const* value) {
        if (value == nullptr) {
            append(out, StringView(u8"null"));
            return;
        }

        switch (value->kind) {
            case JsonKind::Null:
                append(out, StringView(u8"null"));
                break;
            case JsonKind::Bool:
                append(out, value->boolean ? StringView(u8"true") : StringView(u8"false"));
                break;
            case JsonKind::Number: {
                char number[64];
                snprintf(number, sizeof(number), "%.15g", value->number);
                append(out, StringView(reinterpret_cast<u8 const*>(number), strlen(number)));
                break;
            }
            case JsonKind::String:
                jsonWriteString(out, value->string);
                break;
            case JsonKind::Array:
                append(out, StringView(u8"["));
                for (size_t i = 0u; i < value->items.length(); ++i) {
                    if (i > 0u) {
                        append(out, StringView(u8","));
                    }
                    jsonWriteValue(out, value->items[i]);
                }
                append(out, StringView(u8"]"));
                break;
            case JsonKind::Object: {
                append(out, StringView(u8"{"));
                bool first = true;
                for (size_t i = 0u; i < value->members.length(); ++i) {
                    JsonMember const* member = value->members[i];
                    if (member == nullptr) {
                        continue;
                    }
                    if (!first) {
                        append(out, StringView(u8","));
                    }
                    first = false;
                    jsonWriteKey(out, member->key);
                    jsonWriteValue(out, member->value);
                }
                append(out, StringView(u8"}"));
                break;
            }
        }
    }
}
