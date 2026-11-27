#include <mol/text/dwrite/dwrite.h>

#if CX_DWRITE_COMPILED_IN
#include <stdlib.h>

#include <windows.h>
#include <dwrite.h>

// IDWriteFactory3 is what can build a font collection from an in-memory font
// file (IDWriteFontSetBuilder); it ships with Windows 10. When the header is
// missing the backend still shapes and rasterizes and derives the line box from
// DWRITE_FONT_METRICS instead of DWRITE_LINE_METRICS.
#if __has_include(<dwrite_3.h>)
    #include <dwrite_3.h>
    #define CX_DWRITE_HAS_FACTORY3 1
#else
    #define CX_DWRITE_HAS_FACTORY3 0
#endif

// Grayscale antialiasing: IDWriteFactory2 (Windows 8.1+) can analyze a glyph run
// with DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE and returns one coverage byte per
// pixel, which is the preferred path. Without dwrite_1.h/2.h the backend falls
// back to the ClearType 3x1 texture of IDWriteFactory averaged to one coverage
// byte, and only then to the historical 1-bit ALIASED texture.
#if __has_include(<dwrite_1.h>)
    #include <dwrite_1.h>
    #define CX_DWRITE_HAS_ANTIALIAS_MODE 1
#else
    #define CX_DWRITE_HAS_ANTIALIAS_MODE 0
#endif

#if CX_DWRITE_HAS_ANTIALIAS_MODE && __has_include(<dwrite_2.h>)
    #include <dwrite_2.h>
    #define CX_DWRITE_HAS_FACTORY2 1
#else
    #define CX_DWRITE_HAS_FACTORY2 0
#endif

#include <new>

namespace cx {
    namespace {
        constexpr i32 maxPathBytes = 1024;
        constexpr i32 minFontSize = 1;
        constexpr i32 maxFontSize = 512;

        // Distinct (size -> line box) results kept between calls. The UI paints
        // at a handful of sizes, so after warm-up metrics() and shape() never
        // create a text format or layout again.
        constexpr size_t sizeCacheEntries = 8;

        // ------------------------------------------------------------------
        // Small helpers (same policies as the SDL_ttf backend).
        // ------------------------------------------------------------------

        i32 roundToI32(f32 value) noexcept {
            if (value >= 0.0f) {
                return static_cast<i32>(value + 0.5f);
            }

            return static_cast<i32>(value - 0.5f);
        }

        char lowerAscii(char value) noexcept {
            if (value >= 'A' && value <= 'Z') {
                return static_cast<char>(value + 32);
            }

            return value;
        }

        bool equalsAsciiIgnoreCase(stl::StringView view, const char* text) noexcept {
            size_t i = 0;

            for (; i < view.length(); ++i) {
                if (text[i] == '\0') {
                    return false;
                }
                if (lowerAscii(static_cast<char>(view[i])) != lowerAscii(text[i])) {
                    return false;
                }
            }

            return text[i] == '\0';
        }

        bool copyPath(stl::StringView source, char* out, size_t capacity) noexcept {
            if (source.length() + 1 > capacity) {
                return false;
            }

            for (size_t i = 0; i < source.length(); ++i) {
                out[i] = static_cast<char>(source[i]);
            }

            out[source.length()] = '\0';
            return true;
        }

        // Byte length of the UTF-8 sequence at `ptr` and its decoded code point.
        // Malformed or truncated input advances one byte and reports that byte,
        // exactly like mol/text/text.cpp, so shaping is deterministic for
        // arbitrary input and never loops.
        size_t decodeUtf8(const u8* ptr, size_t left, u32& codepoint) noexcept {
            const u32 b0 = ptr[0];

            if (b0 < 0x80) {
                codepoint = b0;
                return 1;
            }

            if ((b0 & 0xE0) == 0xC0 && left >= 2) {
                const u32 b1 = ptr[1];

                if ((b1 & 0xC0) == 0x80) {
                    const u32 value = ((b0 & 0x1F) << 6) | (b1 & 0x3F);

                    if (value >= 0x80) {
                        codepoint = value;
                        return 2;
                    }
                }
            } else if ((b0 & 0xF0) == 0xE0 && left >= 3) {
                const u32 b1 = ptr[1];
                const u32 b2 = ptr[2];

                if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
                    const u32 value = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);

                    if (value >= 0x800 && (value < 0xD800 || value > 0xDFFF)) {
                        codepoint = value;
                        return 3;
                    }
                }
            } else if ((b0 & 0xF8) == 0xF0 && left >= 4) {
                const u32 b1 = ptr[1];
                const u32 b2 = ptr[2];
                const u32 b3 = ptr[3];

                if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
                    const u32 value = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);

                    if (value >= 0x10000 && value <= 0x10FFFF) {
                        codepoint = value;
                        return 4;
                    }
                }
            }

            codepoint = b0;
            return 1;
        }

        // ------------------------------------------------------------------
        // In-memory font file. Windows has no "DejaVu Sans" family, and a font
        // file reference is resolved by the DirectWrite loader, which cannot
        // read every path this process can (a \\wsl.localhost path opened with
        // CreateFileW fails Analyze with DWRITE_E_FILENOTFOUND). Reading the TTF
        // here and serving it as a stream is deterministic and path-agnostic.
        // ------------------------------------------------------------------
        struct MemoryFontStream final: public IDWriteFontFileStream {
            MemoryFontStream(const u8* data, UINT64 size) noexcept
                : data_(data)
                , size_(size)
            {
            }

            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
                if (object == nullptr) {
                    return E_POINTER;
                }
                if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteFontFileStream)) {
                    *object = this;
                    AddRef();
                    return S_OK;
                }

                *object = nullptr;
                return E_NOINTERFACE;
            }

            ULONG STDMETHODCALLTYPE AddRef() override {
                return ++refs_;
            }

            ULONG STDMETHODCALLTYPE Release() override {
                const ULONG left = --refs_;

                if (left == 0) {
                    delete this;
                }

                return left;
            }

            HRESULT STDMETHODCALLTYPE ReadFileFragment(const void** fragmentStart, UINT64 offset, UINT64 fragmentSize, void** fragmentContext) override {
                if (fragmentStart == nullptr) {
                    return E_POINTER;
                }
                if (offset > size_ || fragmentSize > size_ - offset) {
                    *fragmentStart = nullptr;
                    if (fragmentContext != nullptr) {
                        *fragmentContext = nullptr;
                    }
                    return E_FAIL;
                }

                *fragmentStart = data_ + offset;
                if (fragmentContext != nullptr) {
                    *fragmentContext = nullptr;
                }
                return S_OK;
            }

            void STDMETHODCALLTYPE ReleaseFileFragment(void*) override {
            }

            HRESULT STDMETHODCALLTYPE GetFileSize(UINT64* fileSize) override {
                if (fileSize == nullptr) {
                    return E_POINTER;
                }

                *fileSize = size_;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE GetLastWriteTime(UINT64* lastWriteTime) override {
                if (lastWriteTime == nullptr) {
                    return E_POINTER;
                }

                *lastWriteTime = 0;
                return E_NOTIMPL;
            }

            const u8* data_;
            UINT64 size_;
            ULONG refs_ = 1;
        };

        struct MemoryFontFileLoader final: public IDWriteFontFileLoader {
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
                if (object == nullptr) {
                    return E_POINTER;
                }
                if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteFontFileLoader)) {
                    *object = this;
                    AddRef();
                    return S_OK;
                }

                *object = nullptr;
                return E_NOINTERFACE;
            }

            ULONG STDMETHODCALLTYPE AddRef() override {
                return ++refs_;
            }

            ULONG STDMETHODCALLTYPE Release() override {
                const ULONG left = --refs_;

                if (left == 0) {
                    delete this;
                }

                return left;
            }

            HRESULT STDMETHODCALLTYPE CreateStreamFromKey(const void*, UINT32, IDWriteFontFileStream** stream) override {
                if (stream == nullptr) {
                    return E_POINTER;
                }

                MemoryFontStream* created = new (std::nothrow) MemoryFontStream(data_, size_);

                if (created == nullptr) {
                    *stream = nullptr;
                    return E_OUTOFMEMORY;
                }

                *stream = created;
                return S_OK;
            }

            const u8* data_ = nullptr;
            UINT64 size_ = 0;
            ULONG refs_ = 1;
        };

        // ------------------------------------------------------------------
        // Script analysis: IDWriteTextAnalyzer::AnalyzeScript needs both a text
        // source and a sink. Both are stack objects owned by shape(); DirectWrite
        // only calls them during the AnalyzeScript call.
        // ------------------------------------------------------------------
        struct AnalysisSource final: public IDWriteTextAnalysisSource {
            AnalysisSource(const WCHAR* text, UINT32 length) noexcept
                : text_(text)
                , length_(length)
            {
            }

            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
                if (object == nullptr) {
                    return E_POINTER;
                }
                if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSource)) {
                    *object = this;
                    return S_OK;
                }

                *object = nullptr;
                return E_NOINTERFACE;
            }

            ULONG STDMETHODCALLTYPE AddRef() override {
                return 1;
            }

            ULONG STDMETHODCALLTYPE Release() override {
                return 1;
            }

            HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 position, const WCHAR** text, UINT32* length) override {
                if (text == nullptr || length == nullptr) {
                    return E_POINTER;
                }
                if (position >= length_) {
                    *text = nullptr;
                    *length = 0;
                    return S_OK;
                }

                *text = text_ + position;
                *length = length_ - position;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 position, const WCHAR** text, UINT32* length) override {
                if (text == nullptr || length == nullptr) {
                    return E_POINTER;
                }
                if (position == 0 || position > length_) {
                    *text = nullptr;
                    *length = 0;
                    return S_OK;
                }

                *text = text_;
                *length = position;
                return S_OK;
            }

            DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override {
                return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
            }

            HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32, UINT32* length, const WCHAR** locale) override {
                if (length == nullptr || locale == nullptr) {
                    return E_POINTER;
                }

                *length = length_;
                *locale = L"en-us";
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32, UINT32* length, IDWriteNumberSubstitution** substitution) override {
                if (length == nullptr || substitution == nullptr) {
                    return E_POINTER;
                }

                *length = length_;
                *substitution = nullptr;
                return S_OK;
            }

            const WCHAR* text_;
            UINT32 length_;
        };

        // Records the script runs AnalyzeScript reports. One run per UTF-16 unit
        // is the worst case, so a units-sized array never overflows.
        struct ScriptSink final: public IDWriteTextAnalysisSink {
            ScriptSink(DWRITE_SCRIPT_ANALYSIS* analyses, UINT32* positions, UINT32* lengths, UINT32 capacity) noexcept
                : analyses_(analyses)
                , positions_(positions)
                , lengths_(lengths)
                , capacity_(capacity)
            {
            }

            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** object) override {
                if (object == nullptr) {
                    return E_POINTER;
                }

                *object = nullptr;
                return E_NOINTERFACE;
            }

            ULONG STDMETHODCALLTYPE AddRef() override {
                return 1;
            }

            ULONG STDMETHODCALLTYPE Release() override {
                return 1;
            }

            HRESULT STDMETHODCALLTYPE SetScriptAnalysis(UINT32 position, UINT32 length, const DWRITE_SCRIPT_ANALYSIS* analysis) noexcept override {
                if (analysis == nullptr) {
                    return E_POINTER;
                }
                if (count < capacity_) {
                    analyses_[count] = *analysis;
                    positions_[count] = position;
                    lengths_[count] = length;
                    ++count;
                }

                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE SetLineBreakpoints(UINT32, UINT32, const DWRITE_LINE_BREAKPOINT*) override {
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE SetBidiLevel(UINT32, UINT32, UINT8, UINT8) override {
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE SetNumberSubstitution(UINT32, UINT32, IDWriteNumberSubstitution*) override {
                return S_OK;
            }

            DWRITE_SCRIPT_ANALYSIS* analyses_;
            UINT32* positions_;
            UINT32* lengths_;
            UINT32 capacity_;
            UINT32 count = 0;
        };

        struct Scratch {
            WCHAR* text = nullptr;
            u32* unitByte = nullptr;
            u32* unitCodepoint = nullptr;
            DWRITE_SCRIPT_ANALYSIS* scriptAnalyses = nullptr;
            UINT32* scriptPositions = nullptr;
            UINT32* scriptLengths = nullptr;
            DWRITE_SHAPING_TEXT_PROPERTIES* textProps = nullptr;
            UINT16* clusterMap = nullptr;
            UINT16* glyphIndices = nullptr;
            DWRITE_SHAPING_GLYPH_PROPERTIES* glyphProps = nullptr;
            FLOAT* advances = nullptr;
            DWRITE_GLYPH_OFFSET* offsets = nullptr;
            size_t units = 0;
            size_t glyphs = 0;

            void release() noexcept {
                delete[] text;
                delete[] unitByte;
                delete[] unitCodepoint;
                delete[] scriptAnalyses;
                delete[] scriptPositions;
                delete[] scriptLengths;
                delete[] textProps;
                delete[] clusterMap;
                delete[] glyphIndices;
                delete[] glyphProps;
                delete[] advances;
                delete[] offsets;
                *this = Scratch{};
            }
        };

        struct SizeMetrics {
            f32 size;
            f32 ascent;
            f32 descent;
            f32 lineHeight;
            f32 advance;
            bool valid;
        };
    }

    struct DirectWriteTextBackend::Impl {
        IDWriteFactory* factory = nullptr;
        // Optional grayscale-antialiasing factory; null on Windows 7 and when
        // the QI fails, which sends rasterize() to the ClearType fallback.
        IDWriteFactory2* factory2 = nullptr;
        MemoryFontFileLoader* loader = nullptr;
        IDWriteFontFile* fontFile = nullptr;
        IDWriteFontFace* face = nullptr;
        IDWriteTextAnalyzer* analyzer = nullptr;
        IDWriteFontCollection* collection = nullptr;
        IDWriteFontFamily* fontFamily = nullptr;

        WCHAR familyName[128] = {};
        char path[maxPathBytes] = {};
        u8* fontBytes = nullptr;
        UINT64 fontBytesSize = 0;

        Scratch scratch;
        u8* texture = nullptr;
        size_t textureBytes = 0;

        SizeMetrics sizes[sizeCacheEntries] = {};
        size_t nextSize = 0;

        f32 ascent = 0.0f;
        f32 descent = 0.0f;
        f32 lineHeight = 0.0f;
        f32 mAdvance = 0.0f;
        f32 baseSize = 16.0f;
        f32 stampSize = 16.0f;
        bool stamped = false;
        bool ready = false;

        const char* errorStep = nullptr;
        i32 errorHr = 0;

        ~Impl() noexcept {
            if (collection != nullptr) {
                collection->Release();
            }
            if (fontFamily != nullptr) {
                fontFamily->Release();
            }
            if (analyzer != nullptr) {
                analyzer->Release();
            }
            if (face != nullptr) {
                face->Release();
            }
            if (fontFile != nullptr) {
                fontFile->Release();
            }
            if (factory != nullptr && loader != nullptr) {
                factory->UnregisterFontFileLoader(loader);
            }
            if (loader != nullptr) {
                loader->Release();
            }
            if (factory2 != nullptr) {
                factory2->Release();
            }
            if (factory != nullptr) {
                factory->Release();
            }
            scratch.release();
            delete[] texture;
            delete[] fontBytes;
        }

        void fail(const char* step, long result) noexcept {
            errorStep = step;
            errorHr = static_cast<i32>(result);
        }

        void clearError() noexcept {
            errorStep = nullptr;
            errorHr = 0;
        }

        f32 resolveSize(f32 request) const noexcept {
            if (!(request > 0.0f)) {
                return baseSize;
            }
            if (request < static_cast<f32>(minFontSize)) {
                return static_cast<f32>(minFontSize);
            }
            if (request > static_cast<f32>(maxFontSize)) {
                return static_cast<f32>(maxFontSize);
            }

            return request;
        }

        bool ensureScratch(size_t units) noexcept {
            const size_t glyphs = units * 3 / 2 + 16;

            if (units <= scratch.units && glyphs <= scratch.glyphs) {
                return true;
            }

            const size_t wantUnits = units > scratch.units ? units : scratch.units;
            const size_t wantGlyphs = glyphs > scratch.glyphs ? glyphs : scratch.glyphs;
            WCHAR* text = new (std::nothrow) WCHAR[wantUnits];
            u32* unitByte = new (std::nothrow) u32[wantUnits];
            u32* unitCodepoint = new (std::nothrow) u32[wantUnits];
            DWRITE_SCRIPT_ANALYSIS* scriptAnalyses = new (std::nothrow) DWRITE_SCRIPT_ANALYSIS[wantUnits];
            UINT32* scriptPositions = new (std::nothrow) UINT32[wantUnits];
            UINT32* scriptLengths = new (std::nothrow) UINT32[wantUnits];
            DWRITE_SHAPING_TEXT_PROPERTIES* textProps = new (std::nothrow) DWRITE_SHAPING_TEXT_PROPERTIES[wantUnits];
            UINT16* clusterMap = new (std::nothrow) UINT16[wantGlyphs];
            UINT16* glyphIndices = new (std::nothrow) UINT16[wantGlyphs];
            DWRITE_SHAPING_GLYPH_PROPERTIES* glyphProps = new (std::nothrow) DWRITE_SHAPING_GLYPH_PROPERTIES[wantGlyphs];
            FLOAT* advances = new (std::nothrow) FLOAT[wantGlyphs];
            DWRITE_GLYPH_OFFSET* offsets = new (std::nothrow) DWRITE_GLYPH_OFFSET[wantGlyphs];

            if (text == nullptr || unitByte == nullptr || unitCodepoint == nullptr || scriptAnalyses == nullptr || scriptPositions == nullptr || scriptLengths == nullptr || textProps == nullptr || clusterMap == nullptr || glyphIndices == nullptr || glyphProps == nullptr || advances == nullptr || offsets == nullptr) {
                delete[] text;
                delete[] unitByte;
                delete[] unitCodepoint;
                delete[] scriptAnalyses;
                delete[] scriptPositions;
                delete[] scriptLengths;
                delete[] textProps;
                delete[] clusterMap;
                delete[] glyphIndices;
                delete[] glyphProps;
                delete[] advances;
                delete[] offsets;
                return false;
            }

            scratch.release();
            scratch.text = text;
            scratch.unitByte = unitByte;
            scratch.unitCodepoint = unitCodepoint;
            scratch.scriptAnalyses = scriptAnalyses;
            scratch.scriptPositions = scriptPositions;
            scratch.scriptLengths = scriptLengths;
            scratch.textProps = textProps;
            scratch.clusterMap = clusterMap;
            scratch.glyphIndices = glyphIndices;
            scratch.glyphProps = glyphProps;
            scratch.advances = advances;
            scratch.offsets = offsets;
            scratch.units = wantUnits;
            scratch.glyphs = wantGlyphs;
            return true;
        }

        bool ensureTexture(size_t bytes) noexcept {
            if (bytes <= textureBytes) {
                return true;
            }

            u8* grown = new (std::nothrow) u8[bytes];

            if (grown == nullptr) {
                return false;
            }

            delete[] texture;
            texture = grown;
            textureBytes = bytes;
            return true;
        }

        // UTF-8 -> UTF-16 plus the per-unit byte offset and code point that the
        // shaped glyphs use for byteOffset/codepoint/cluster.
        bool decodeText(stl::StringView text, size_t& units) noexcept {
            units = 0;

            if (!ensureScratch(text.length())) {
                fail("glyph scratch allocation", E_OUTOFMEMORY);
                return false;
            }

            const u8* bytes = text.data();
            const size_t length = text.length();
            size_t offset = 0;
            size_t index = 0;

            while (offset < length) {
                u32 codepoint = 0;
                const size_t decoded = decodeUtf8(bytes + offset, length - offset, codepoint);

                if (codepoint >= 0x10000) {
                    const u32 value = codepoint - 0x10000;

                    scratch.text[index] = static_cast<WCHAR>(0xD800 + (value >> 10));
                    scratch.unitByte[index] = static_cast<u32>(offset);
                    scratch.unitCodepoint[index] = codepoint;
                    ++index;
                    scratch.text[index] = static_cast<WCHAR>(0xDC00 + (value & 0x3FF));
                    scratch.unitByte[index] = static_cast<u32>(offset);
                    scratch.unitCodepoint[index] = codepoint;
                    ++index;
                } else {
                    scratch.text[index] = static_cast<WCHAR>(codepoint);
                    scratch.unitByte[index] = static_cast<u32>(offset);
                    scratch.unitCodepoint[index] = codepoint;
                    ++index;
                }

                offset += decoded;
            }

            units = index;
            return true;
        }

        // Best effort: a font collection lets a text layout use the in-memory
        // face, which is the only way to read DWRITE_LINE_METRICS for it. When
        // IDWriteFactory3 or the font set is unavailable the backend falls back
        // to DWRITE_FONT_METRICS (the same numbers for a font without a line
        // gap, and it needs no allocation).
        void createCollection() noexcept {
#if CX_DWRITE_HAS_FACTORY3
            IDWriteFactory3* factory3 = nullptr;

            if (FAILED(factory->QueryInterface(__uuidof(IDWriteFactory3), reinterpret_cast<void**>(&factory3))) || factory3 == nullptr) {
                return;
            }

            IDWriteFontFaceReference* reference = nullptr;
            IDWriteFontSetBuilder* builder = nullptr;
            IDWriteFontSet* fontSet = nullptr;
            IDWriteFontCollection1* collection1 = nullptr;

            if (SUCCEEDED(factory3->CreateFontFaceReference_(fontFile, 0, DWRITE_FONT_SIMULATIONS_NONE, &reference)) && reference != nullptr && SUCCEEDED(factory3->CreateFontSetBuilder(&builder)) && builder != nullptr && SUCCEEDED(builder->AddFontFaceReference(reference)) && SUCCEEDED(builder->CreateFontSet(&fontSet)) && fontSet != nullptr && SUCCEEDED(factory3->CreateFontCollectionFromFontSet(fontSet, &collection1)) && collection1 != nullptr) {
                collection = collection1;
                collection1 = nullptr;

                IDWriteFontFamily* family = nullptr;

                // The base pointer selects IDWriteFontCollection::GetFontFamily;
                // IDWriteFontCollection1 hides it with a different signature.
                if (collection->GetFontFamilyCount() > 0 && SUCCEEDED(collection->GetFontFamily(0, &family)) && family != nullptr) {
                    fontFamily = family;
                    family = nullptr;

                    IDWriteLocalizedStrings* names = nullptr;

                    if (SUCCEEDED(fontFamily->GetFamilyNames(&names)) && names != nullptr) {
                        names->GetString(0, familyName, static_cast<UINT32>(sizeof(familyName) / sizeof(familyName[0])));
                        names->Release();
                    }
                }
            }

            if (collection1 != nullptr) {
                collection1->Release();
            }
            if (fontSet != nullptr) {
                fontSet->Release();
            }
            if (builder != nullptr) {
                builder->Release();
            }
            if (reference != nullptr) {
                reference->Release();
            }
            factory3->Release();
#endif
        }

        // Creates a text layout for `size` and reads its DWRITE_LINE_METRICS.
        // Returns false when no custom collection is available; the caller then
        // uses the font face metrics.
        bool lineMetricsFromLayout(f32 size, f32& ascentOut, f32& descentOut, f32& heightOut) noexcept {
            if (collection == nullptr || familyName[0] == 0) {
                return false;
            }

            IDWriteTextFormat* format = nullptr;
            IDWriteTextLayout* layout = nullptr;
            bool ok = false;

            if (SUCCEEDED(factory->CreateTextFormat(familyName, collection, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format)) && format != nullptr && SUCCEEDED(factory->CreateTextLayout(L"Hg", 2, format, 100000.0f, 100000.0f, &layout)) && layout != nullptr) {
                // Confirm the layout resolved our collection and not a system
                // fallback: a silently substituted face would return its metrics.
                IDWriteFontCollection* used = nullptr;
                DWRITE_TEXT_RANGE range{};

                if (SUCCEEDED(layout->GetFontCollection(0, &used, &range)) && used == collection) {
                    DWRITE_LINE_METRICS line{};
                    UINT32 lineCount = 0;

                    if (SUCCEEDED(layout->GetLineMetrics(&line, 1, &lineCount)) && lineCount >= 1 && line.height > 0.0f) {
                        ascentOut = line.baseline;
                        descentOut = line.height - line.baseline;
                        heightOut = line.height;
                        ok = true;
                    }
                }

                if (used != nullptr) {
                    used->Release();
                }
            }

            if (layout != nullptr) {
                layout->Release();
            }
            if (format != nullptr) {
                format->Release();
            }

            return ok;
        }

        void lineMetricsFromFace(f32 size, f32& ascentOut, f32& descentOut, f32& heightOut) noexcept {
            DWRITE_FONT_METRICS metrics{};
            face->GetMetrics(&metrics);

            const f32 unitsPerEm = static_cast<f32>(metrics.designUnitsPerEm);
            const f32 scale = unitsPerEm > 0.0f ? size / unitsPerEm : 0.0f;

            ascentOut = static_cast<f32>(metrics.ascent) * scale;
            descentOut = static_cast<f32>(metrics.descent) * scale;

            const f32 lineGap = metrics.lineGap > 0 ? static_cast<f32>(metrics.lineGap) : 0.0f;

            heightOut = (static_cast<f32>(metrics.ascent) + static_cast<f32>(metrics.descent) + lineGap) * scale;
        }

        f32 advanceFromFace(f32 size) noexcept {
            const UINT32 codepoint = static_cast<UINT32>('M');
            UINT16 index = 0;
            DWRITE_GLYPH_METRICS metrics{};
            DWRITE_FONT_METRICS fontMetrics{};
            face->GetMetrics(&fontMetrics);

            if (FAILED(face->GetGlyphIndices(&codepoint, 1, &index)) || FAILED(face->GetDesignGlyphMetrics(&index, 1, &metrics, FALSE))) {
                return 0.0f;
            }

            const f32 unitsPerEm = static_cast<f32>(fontMetrics.designUnitsPerEm);

            if (!(unitsPerEm > 0.0f)) {
                return 0.0f;
            }

            return static_cast<f32>(metrics.advanceWidth) * size / unitsPerEm;
        }

        bool selectSize(f32 size) noexcept {
            if (face == nullptr) {
                return false;
            }

            for (size_t i = 0; i < sizeCacheEntries; ++i) {
                if (sizes[i].valid && sizes[i].size == size) {
                    ascent = sizes[i].ascent;
                    descent = sizes[i].descent;
                    lineHeight = sizes[i].lineHeight;
                    mAdvance = sizes[i].advance;
                    clearError();
                    return true;
                }
            }

            f32 ascentOut = 0.0f;
            f32 descentOut = 0.0f;
            f32 heightOut = 0.0f;
            bool usedLayout = lineMetricsFromLayout(size, ascentOut, descentOut, heightOut);

            usedLayout = usedLayout && heightOut > 0.0f;

            if (!usedLayout) {
                lineMetricsFromFace(size, ascentOut, descentOut, heightOut);
            }

            const f32 advance = advanceFromFace(size);

            SizeMetrics& slot = sizes[nextSize];
            nextSize = (nextSize + 1) % sizeCacheEntries;
            slot.size = size;
            slot.ascent = ascentOut;
            slot.descent = descentOut;
            slot.lineHeight = heightOut;
            slot.advance = advance;
            slot.valid = true;

            ascent = ascentOut;
            descent = descentOut;
            lineHeight = heightOut;
            mAdvance = advance;
            clearError();
            return true;
        }

        bool readFontFile(const WCHAR* widePath) noexcept {
            HANDLE file = CreateFileW(widePath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

            if (file == INVALID_HANDLE_VALUE) {
                fail("CreateFileW", HRESULT_FROM_WIN32(GetLastError()));
                return false;
            }

            LARGE_INTEGER size{};
            bool ok = false;

            if (!GetFileSizeEx(file, &size)) {
                fail("GetFileSizeEx", HRESULT_FROM_WIN32(GetLastError()));
            } else if (size.QuadPart <= 0 || size.QuadPart > (1LL << 30)) {
                fail("GetFileSizeEx", HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
            } else if (static_cast<size_t>(size.QuadPart) > 0xFFFFFFFFu) {
                fail("GetFileSizeEx", HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE));
            } else {
                fontBytes = new (std::nothrow) u8[static_cast<size_t>(size.QuadPart)];

                if (fontBytes == nullptr) {
                    fail("font allocation", E_OUTOFMEMORY);
                } else {
                    DWORD read = 0;

                    if (!ReadFile(file, fontBytes, static_cast<DWORD>(size.QuadPart), &read, nullptr)) {
                        fail("ReadFile", HRESULT_FROM_WIN32(GetLastError()));
                    } else if (read != static_cast<DWORD>(size.QuadPart)) {
                        fail("ReadFile", HRESULT_FROM_WIN32(ERROR_READ_FAULT));
                    } else {
                        fontBytesSize = static_cast<UINT64>(read);
                        ok = true;
                    }
                }
            }

            CloseHandle(file);
            return ok;
        }

        bool init(stl::StringView fontPath, f32 fontSize) noexcept {
            baseSize = resolveSize(fontSize);
            stampSize = baseSize;

            if (!copyPath(fontPath, path, sizeof(path))) {
                fail("font path too long", E_INVALIDARG);
                return false;
            }

            WCHAR widePath[maxPathBytes] = {};

            if (MultiByteToWideChar(CP_UTF8, 0, path, -1, widePath, maxPathBytes) <= 0) {
                fail("MultiByteToWideChar", HRESULT_FROM_WIN32(GetLastError()));
                return false;
            }

            if (!readFontFile(widePath)) {
                return false;
            }

            const HRESULT created = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&factory));

            if (FAILED(created) || factory == nullptr) {
                fail("DWriteCreateFactory", created);
                return false;
            }

#if CX_DWRITE_HAS_FACTORY2
            // Windows 8.1+ only. Failure is not fatal: without it rasterize()
            // averages the ClearType 3x1 texture of the base factory instead.
            if (FAILED(factory->QueryInterface(__uuidof(IDWriteFactory2), reinterpret_cast<void**>(&factory2)))) {
                factory2 = nullptr;
            }
#endif

            loader = new (std::nothrow) MemoryFontFileLoader();

            if (loader == nullptr) {
                fail("font loader allocation", E_OUTOFMEMORY);
                return false;
            }

            loader->data_ = fontBytes;
            loader->size_ = fontBytesSize;

            const HRESULT registered = factory->RegisterFontFileLoader(loader);

            if (FAILED(registered)) {
                fail("RegisterFontFileLoader", registered);
                return false;
            }

            const void* key = loader;
            const HRESULT fileCreated = factory->CreateCustomFontFileReference(&key, static_cast<UINT32>(sizeof(key)), loader, &fontFile);

            if (FAILED(fileCreated) || fontFile == nullptr) {
                fail("CreateCustomFontFileReference", fileCreated);
                return false;
            }

            BOOL supported = FALSE;
            DWRITE_FONT_FILE_TYPE fileType = DWRITE_FONT_FILE_TYPE_UNKNOWN;
            DWRITE_FONT_FACE_TYPE faceType = DWRITE_FONT_FACE_TYPE_UNKNOWN;
            UINT32 faceCount = 0;
            const HRESULT analyzed = fontFile->Analyze(&supported, &fileType, &faceType, &faceCount);

            if (FAILED(analyzed)) {
                fail("Analyze", analyzed);
                return false;
            }
            if (faceCount == 0) {
                fail("Analyze", E_FAIL);
                return false;
            }

            const HRESULT faceCreated = factory->CreateFontFace(faceType, 1, &fontFile, 0, DWRITE_FONT_SIMULATIONS_NONE, &face);

            if (FAILED(faceCreated) || face == nullptr) {
                fail("CreateFontFace", faceCreated);
                return false;
            }

            const HRESULT analyzerCreated = factory->CreateTextAnalyzer(&analyzer);

            if (FAILED(analyzerCreated) || analyzer == nullptr) {
                fail("CreateTextAnalyzer", analyzerCreated);
                return false;
            }

            createCollection();

            if (!selectSize(baseSize)) {
                fail("line metrics", E_FAIL);
                return false;
            }

            clearError();
            ready = true;
            return true;
        }
    };

    namespace {
        // Copies one glyph's A8 coverage into `mask`, clipped to the mask and
        // merged with max(). Padding bytes and pixels outside the mask are never
        // written.
        void blitMask(const u8* pixels, i32 textureWidth, i32 textureHeight, i32 targetX, i32 targetY, u8* mask, i32 width, i32 height, i32 stride) noexcept {
            if (pixels == nullptr || textureWidth <= 0 || textureHeight <= 0) {
                return;
            }

            i32 startX = 0;
            i32 endX = textureWidth;

            if (targetX < 0) {
                startX = -targetX;
            }
            if (targetX + textureWidth > width) {
                endX = width - targetX;
            }
            if (startX >= endX) {
                return;
            }

            i32 startY = 0;
            i32 endY = textureHeight;

            if (targetY < 0) {
                startY = -targetY;
            }
            if (targetY + textureHeight > height) {
                endY = height - targetY;
            }
            if (startY >= endY) {
                return;
            }

            const i32 span = endX - startX;

            for (i32 y = startY; y < endY; ++y) {
                const u8* source = pixels + static_cast<size_t>(y) * static_cast<size_t>(textureWidth) + static_cast<size_t>(startX);
                u8* target = mask + static_cast<size_t>(targetY + y) * static_cast<size_t>(stride) + static_cast<size_t>(targetX + startX);

                for (i32 i = 0; i < span; ++i) {
                    if (source[i] > target[i]) {
                        target[i] = source[i];
                    }
                }
            }
        }

        // A ClearType texture stores three subpixel coverage bytes per pixel;
        // averaging them recovers one grayscale coverage byte. The conversion is
        // in place: a write at index i always lands before the next unread
        // source triple, so no second buffer is needed in the steady state.
        void averageClearType(u8* pixels, size_t count) noexcept {
            for (size_t i = 0; i < count; ++i) {
                const u32 red = pixels[i * 3];
                const u32 green = pixels[i * 3 + 1];
                const u32 blue = pixels[i * 3 + 2];

                pixels[i] = static_cast<u8>((red + green + blue + 1) / 3);
            }
        }
    }

    stl::StringView DirectWriteTextBackend::defaultFontPath() noexcept {
        // CX_DWRITE_FONT first: the cross .exe runs as a Windows process, so a
        // Linux path only works when the process can resolve it. win.sh copies
        // the TTF into the Windows temp directory and exports that path.
        const char* overridePath = getenv("CX_DWRITE_FONT");

        if (overridePath == nullptr || overridePath[0] == '\0') {
            overridePath = getenv("CX_FONT_PATH");
        }

        if (overridePath != nullptr && overridePath[0] != '\0') {
            return stl::StringView(overridePath);
        }

        // __FILE__ is the path the build passed to the compiler, so the default
        // finds the committed asset both from the checkout root and from a
        // linked worktree, without baking a working directory into the source.
        static u8 buffer[maxPathBytes];
        static size_t length = 0;
        static bool built = false;

        if (!built) {
            const char* source = __FILE__;
            size_t end = 0;

            while (source[end] != '\0') {
                ++end;
            }

            size_t cut = end;

            while (cut > 0 && source[cut - 1] != '/') {
                --cut;
            }

            static const char asset[] = "../sdl_ttf/DejaVuSans.ttf";
            constexpr size_t assetLength = sizeof(asset) - 1;

            if (cut + assetLength < sizeof(buffer)) {
                for (size_t i = 0; i < cut; ++i) {
                    buffer[i] = static_cast<u8>(source[i]);
                }
                for (size_t i = 0; i < assetLength; ++i) {
                    buffer[cut + i] = static_cast<u8>(asset[i]);
                }

                length = cut + assetLength;
                buffer[length] = static_cast<u8>(0);
            } else {
                static const char fallback[] = "mol/text/sdl_ttf/DejaVuSans.ttf";

                length = sizeof(fallback) - 1;

                for (size_t i = 0; i < length; ++i) {
                    buffer[i] = static_cast<u8>(fallback[i]);
                }

                buffer[length] = static_cast<u8>(0);
            }

            built = true;
        }

        return stl::StringView(buffer, length);
    }

    bool directWriteAvailable() noexcept {
        static const bool available = []() noexcept -> bool {
            IDWriteFactory* factory = nullptr;
            const HRESULT created = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&factory));

            if (FAILED(created) || factory == nullptr) {
                return false;
            }

            factory->Release();
            return true;
        }();

        return available;
    }

    bool DirectWriteTextBackend::available() noexcept {
        return directWriteAvailable();
    }

    DirectWriteTextBackend::DirectWriteTextBackend(stl::StringView fontPath, f32 fontSize) noexcept
        : impl_(nullptr) {
        if (!available()) {
            return;
        }

        Impl* impl = new (std::nothrow) Impl();

        if (impl == nullptr) {
            return;
        }

        // A failed init keeps the Impl so lastErrorStep()/lastErrorHr() explain
        // why valid() is false; ready stays false and every query is inert.
        impl->init(fontPath, fontSize);
        impl_ = impl;
    }

    DirectWriteTextBackend::~DirectWriteTextBackend() noexcept {
        delete impl_;
    }

    bool DirectWriteTextBackend::valid() const noexcept {
        return impl_ != nullptr && impl_->ready;
    }

    stl::StringView DirectWriteTextBackend::lastErrorStep() const noexcept {
        if (impl_ == nullptr || impl_->errorStep == nullptr) {
            return stl::StringView();
        }

        return stl::StringView(impl_->errorStep);
    }

    i32 DirectWriteTextBackend::lastErrorHr() const noexcept {
        return impl_ == nullptr ? 0 : impl_->errorHr;
    }

    bool DirectWriteTextBackend::match(stl::StringView family) const noexcept {
        if (!valid()) {
            return false;
        }
        if (family.empty()) {
            return true;
        }

        return equalsAsciiIgnoreCase(family, "dejavu sans") || equalsAsciiIgnoreCase(family, "dejavusans") || equalsAsciiIgnoreCase(family, "sans-serif") || equalsAsciiIgnoreCase(family, "sans") || equalsAsciiIgnoreCase(family, "default");
    }

    ShapedText DirectWriteTextBackend::shape(stl::StringView text, TextStyle style, Glyph* glyphs, size_t capacity) const noexcept {
        ShapedText shaped{glyphs, 0, 0.0f, 0.0f, 0.0f, 0, false};

        if (impl_ == nullptr || !impl_->ready) {
            return shaped;
        }

        Impl& impl = *impl_;
        const f32 size = impl.resolveSize(style.size);

        if (!impl.selectSize(size)) {
            return shaped;
        }

        shaped.ascent = impl.ascent;
        shaped.descent = impl.descent;
        impl.stampSize = size;
        impl.stamped = true;

        const size_t length = text.length();

        if (length == 0) {
            return shaped;
        }

        size_t units = 0;

        if (!impl.decodeText(text, units) || units == 0) {
            return shaped;
        }

        AnalysisSource source(impl.scratch.text, static_cast<UINT32>(units));
        ScriptSink sink(impl.scratch.scriptAnalyses, impl.scratch.scriptPositions, impl.scratch.scriptLengths, static_cast<UINT32>(units));

        const HRESULT analyzed = impl.analyzer->AnalyzeScript(&source, 0, static_cast<UINT32>(units), &sink);

        if (FAILED(analyzed) || sink.count == 0) {
            impl.fail("AnalyzeScript", analyzed);
            return shaped;
        }

        f32 pen = 0.0f;
        size_t stored = 0;
        size_t total = 0;

        for (UINT32 run = 0; run < sink.count; ++run) {
            const UINT32 start = sink.positions_[run];
            const UINT32 runLength = sink.lengths_[run];
            const UINT32 maxGlyphs = runLength * 3 / 2 + 16;
            UINT32 glyphCount = 0;

            const HRESULT shapedRun = impl.analyzer->GetGlyphs(impl.scratch.text + start, runLength, impl.face, FALSE, FALSE, &sink.analyses_[run], L"en-us", nullptr, nullptr, nullptr, 0, maxGlyphs, impl.scratch.clusterMap, impl.scratch.textProps, impl.scratch.glyphIndices, impl.scratch.glyphProps, &glyphCount);

            if (FAILED(shapedRun)) {
                impl.fail("GetGlyphs", shapedRun);
                return shaped;
            }

            const HRESULT placed = impl.analyzer->GetGlyphPlacements(impl.scratch.text + start, impl.scratch.clusterMap, impl.scratch.textProps, runLength, impl.scratch.glyphIndices, impl.scratch.glyphProps, glyphCount, impl.face, size, FALSE, FALSE, &sink.analyses_[run], L"en-us", nullptr, nullptr, 0, impl.scratch.advances, impl.scratch.offsets);

            if (FAILED(placed)) {
                impl.fail("GetGlyphPlacements", placed);
                return shaped;
            }

            for (UINT32 glyph = 0; glyph < glyphCount; ++glyph) {
                const UINT32 unit = start + impl.scratch.clusterMap[glyph];
                const u32 byteOffset = unit < units ? impl.scratch.unitByte[unit] : 0;
                const u32 codepoint = unit < units ? impl.scratch.unitCodepoint[unit] : 0;
                const f32 x = pen + impl.scratch.offsets[glyph].advanceOffset;
                const f32 advance = impl.scratch.advances[glyph];

                if (glyphs != nullptr && stored < capacity) {
                    // The analyzer's glyph index is the shaped identity: joined
                    // forms and ligatures are one index each, and rasterize()
                    // loads that index instead of re-mapping the code point.
                    glyphs[stored] = Glyph{codepoint, byteOffset, byteOffset, x, advance, impl.scratch.glyphIndices[glyph]};
                    ++stored;
                }

                pen += advance;
                ++total;
            }
        }

        impl.clearError();

        shaped.width = pen;
        shaped.count = glyphs != nullptr ? stored : 0;
        // One glyph per cluster for the Latin text this backend serves; the
        // value is a bound for callers that size a glyph buffer from it, so the
        // glyph count is the safe number (ligatures produce fewer glyphs).
        shaped.clusters = total;
        shaped.truncated = shaped.count < total;
        return shaped;
    }

    bool DirectWriteTextBackend::rasterize(const ShapedText& shaped, Point origin, u8* mask, i32 width, i32 height, i32 stride) const noexcept {
        if (mask == nullptr || width <= 0 || height <= 0 || stride < width || shaped.glyphs == nullptr || shaped.count == 0) {
            return false;
        }
        if (impl_ == nullptr || !impl_->ready) {
            return false;
        }

        Impl& impl = *impl_;
        const f32 size = impl.stamped ? impl.stampSize : impl.baseSize;

        if (!impl.selectSize(size)) {
            return false;
        }

        // Every pixel of the mask is written by this call; padding bytes are not.
        for (i32 y = 0; y < height; ++y) {
            u8* row = mask + static_cast<size_t>(y) * static_cast<size_t>(stride);

            for (i32 x = 0; x < width; ++x) {
                row[x] = 0;
            }
        }

        const i32 baseX = roundToI32(origin.x);
        const i32 baseY = roundToI32(origin.y);
        const f32 baselineY = origin.y + shaped.ascent;
        bool inked = false;

        for (size_t i = 0; i < shaped.count; ++i) {
            const Glyph& glyph = shaped.glyphs[i];
            UINT32 codepoint = glyph.codepoint;
            UINT16 glyphIndex = 0;

            if (glyph.glyph != noGlyphId) {
                // The analyzer already resolved the shaped form (joined letter,
                // ligature); re-mapping the code point here was B4.
                glyphIndex = static_cast<UINT16>(glyph.glyph);
            } else {
                const HRESULT indexed = impl.face->GetGlyphIndices(&codepoint, 1, &glyphIndex);

                if (FAILED(indexed)) {
                    impl.fail("GetGlyphIndices", indexed);
                    continue;
                }
            }

            FLOAT advance = glyph.advance > 0.0f ? glyph.advance : 0.0f;
            DWRITE_GLYPH_OFFSET offset{0.0f, 0.0f};
            DWRITE_GLYPH_RUN run{};
            run.fontFace = impl.face;
            run.fontEmSize = size;
            run.glyphCount = 1;
            run.glyphIndices = &glyphIndex;
            run.glyphAdvances = &advance;
            run.glyphOffsets = &offset;
            run.isSideways = FALSE;
            run.bidiLevel = 0;

            IDWriteGlyphRunAnalysis* analysis = nullptr;
            DWRITE_TEXTURE_TYPE textureType = DWRITE_TEXTURE_ALIASED_1x1;
            bool clearType = false;
            const f32 penX = origin.x + glyph.x;
            HRESULT created = E_FAIL;

#if CX_DWRITE_HAS_FACTORY2
            if (impl.factory2 != nullptr) {
                // Native grayscale antialiasing (Windows 8.1+): one coverage
                // byte per pixel, so no subpixel fringes have to be averaged.
                // Symmetric rendering with grid fitting off matters for how the
                // result looks: the default DWRITE_RENDERING_MODE_NATURAL snaps
                // stems to the pixel grid, which at UI sizes reads as chunky
                // next to the FreeType/Pango ink the other backends produce.
                // Falls back to the hinted mode when a face rejects it.
                created = impl.factory2->CreateGlyphRunAnalysis(&run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DISABLED, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, penX, baselineY, &analysis);

                if (FAILED(created) || analysis == nullptr) {
                    if (analysis != nullptr) {
                        analysis->Release();
                        analysis = nullptr;
                    }

                    created = impl.factory2->CreateGlyphRunAnalysis(&run, nullptr, DWRITE_RENDERING_MODE_NATURAL, DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DEFAULT, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, penX, baselineY, &analysis);
                }

                if (FAILED(created) && analysis != nullptr) {
                    analysis->Release();
                    analysis = nullptr;
                }
            }
#endif

#if CX_DWRITE_HAS_ANTIALIAS_MODE
            if (FAILED(created) || analysis == nullptr) {
                // Any DirectWrite renders ClearType: its 3x1 texture carries
                // three subpixel coverage bytes per pixel, averaged below.
                created = impl.factory->CreateGlyphRunAnalysis(&run, 1.0f, nullptr, DWRITE_RENDERING_MODE_NATURAL, DWRITE_MEASURING_MODE_NATURAL, penX, baselineY, &analysis);

                if (SUCCEEDED(created) && analysis != nullptr) {
                    textureType = DWRITE_TEXTURE_CLEARTYPE_3x1;
                    clearType = true;
                } else if (analysis != nullptr) {
                    analysis->Release();
                    analysis = nullptr;
                }
            }
#endif

            if (FAILED(created) || analysis == nullptr) {
                // Last resort when no antialiased texture can be produced: the
                // historical 1-bit path. ALIASED + GDI_CLASSIC is the only
                // combination that yields the 1-byte-per-pixel ALIASED_1x1
                // texture; NATURAL measuring is rejected for it.
                created = impl.factory->CreateGlyphRunAnalysis(&run, 1.0f, nullptr, DWRITE_RENDERING_MODE_ALIASED, DWRITE_MEASURING_MODE_GDI_CLASSIC, penX, baselineY, &analysis);
                textureType = DWRITE_TEXTURE_ALIASED_1x1;
                clearType = false;
            }

            if (FAILED(created) || analysis == nullptr) {
                impl.fail("CreateGlyphRunAnalysis", created);
                if (analysis != nullptr) {
                    analysis->Release();
                }
                continue;
            }

            RECT bounds{};

            const HRESULT bounded = analysis->GetAlphaTextureBounds(textureType, &bounds);

            if (FAILED(bounded)) {
                impl.fail("GetAlphaTextureBounds", bounded);
                analysis->Release();
                continue;
            }

            const i32 textureWidth = static_cast<i32>(bounds.right - bounds.left);
            const i32 textureHeight = static_cast<i32>(bounds.bottom - bounds.top);

            if (textureWidth <= 0 || textureHeight <= 0) {
                analysis->Release();
                inked = true;
                continue;
            }

            const size_t pixels = static_cast<size_t>(textureWidth) * static_cast<size_t>(textureHeight);
            const size_t bytes = clearType ? pixels * 3 : pixels;

            if (bytes > 0xFFFFFFFFull || !impl.ensureTexture(bytes)) {
                impl.fail("glyph texture allocation", E_OUTOFMEMORY);
                analysis->Release();
                continue;
            }

            const HRESULT textured = analysis->CreateAlphaTexture(textureType, &bounds, reinterpret_cast<BYTE*>(impl.texture), static_cast<UINT32>(bytes));

            if (FAILED(textured)) {
                impl.fail("CreateAlphaTexture", textured);
                analysis->Release();
                continue;
            }

            if (clearType) {
                averageClearType(impl.texture, pixels);
            }

            // The bounds are absolute device pixels (the analysis origin is
            // included), so the mask column/row is the bound minus the caller's
            // (rounded) origin.
            blitMask(impl.texture, textureWidth, textureHeight, static_cast<i32>(bounds.left) - baseX, static_cast<i32>(bounds.top) - baseY, mask, width, height, stride);
            analysis->Release();
            inked = true;
        }

        if (inked) {
            impl.clearError();
        }

        return inked;
    }

    TextMetrics DirectWriteTextBackend::metrics(TextStyle style) const noexcept {
        TextMetrics result{0.0f, 0.0f, 0.0f, 0.0f};

        if (impl_ == nullptr || !impl_->ready) {
            return result;
        }

        Impl& impl = *impl_;

        if (!impl.selectSize(impl.resolveSize(style.size))) {
            return result;
        }

        result.advance = impl.mAdvance;
        result.ascent = impl.ascent;
        result.descent = impl.descent;
        result.lineHeight = impl.lineHeight;
        return result;
    }
}
#endif
