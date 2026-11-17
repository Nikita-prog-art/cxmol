#include <mol/text/dwrite/dwrite.h>

#if CX_DWRITE_COMPILED_IN
#include <windows.h>
#include <dwrite.h>

namespace cx {
    bool directWriteAvailable() noexcept {
        IDWriteFactory* factory = nullptr;
        const HRESULT result = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&factory));

        if (FAILED(result) || factory == nullptr) {
            return false;
        }

        factory->Release();

        return true;
    }

    bool directWriteLineMetrics(float size, float& ascent, float& descent, float& lineHeight) noexcept {
        IDWriteFactory* factory = nullptr;

        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&factory))) || factory == nullptr) {
            return false;
        }

        IDWriteTextFormat* format = nullptr;
        IDWriteTextLayout* layout = nullptr;
        bool ok = false;

        if (SUCCEEDED(factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format)) && format != nullptr && SUCCEEDED(factory->CreateTextLayout(L"Hg", 2, format, 1000.0f, 100.0f, &layout)) && layout != nullptr) {
            DWRITE_LINE_METRICS metrics{};
            UINT32 lineCount = 0;

            if (SUCCEEDED(layout->GetLineMetrics(&metrics, 1, &lineCount)) && lineCount == 1u) {
                // DWRITE_LINE_METRICS has height/baseline only.
                ascent = metrics.baseline;
                descent = metrics.height - metrics.baseline;
                lineHeight = metrics.height;
                ok = true;
            }
        }

        if (layout != nullptr) {
            layout->Release();
        }
        if (format != nullptr) {
            format->Release();
        }

        factory->Release();

        return ok;
    }
}
#endif
