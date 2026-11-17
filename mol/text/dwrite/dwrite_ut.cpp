#include <std/tst/ut.h>

#if defined(_WIN32) && __has_include(<dwrite.h>)
#include <windows.h>
#include <dwrite.h>

using namespace stl;

// Environment probe for the M3 DirectWrite backend: it runs inside the cross
// test.exe (executed natively through WSL interop), so the COM/factory/layout
// path is verified on the real platform before the TextBackend lands on top.
STD_TEST_SUITE(TextDWriteEnv) {
    STD_TEST(FactoryFormatAndLayoutWork) {
        IDWriteFactory* factory = nullptr;
        const HRESULT created = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&factory));

        STD_INSIST(SUCCEEDED(created));
        STD_INSIST(factory != nullptr);

        IDWriteTextFormat* format = nullptr;
        STD_INSIST(SUCCEEDED(factory->CreateTextFormat(L"DejaVu Sans", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"en-us", &format)));
        STD_INSIST(format != nullptr);

        IDWriteTextLayout* layout = nullptr;
        STD_INSIST(SUCCEEDED(factory->CreateTextLayout(L"Hi", 2, format, 200.0f, 40.0f, &layout)));
        STD_INSIST(layout != nullptr);

        DWRITE_TEXT_METRICS metrics{};
        STD_INSIST(SUCCEEDED(layout->GetMetrics(&metrics)));
        STD_INSIST(metrics.width > 0.0f);
        STD_INSIST(metrics.height > 0.0f);
        STD_INSIST(metrics.lineCount == 1u);

        // The backend resolves the same DejaVu face the other backends load.
        IDWriteFontCollection* collection = nullptr;
        STD_INSIST(SUCCEEDED(factory->GetSystemFontCollection(&collection, FALSE)));
        STD_INSIST(collection != nullptr);

        UINT32 familyIndex = 0;
        BOOL familyExists = FALSE;
        STD_INSIST(SUCCEEDED(collection->FindFamilyName(L"DejaVu Sans", &familyIndex, &familyExists)));
        STD_INSIST(familyExists != FALSE);
        collection->Release();

        // The backend will map clusters to our Glyph byte offsets, so the
        // cluster API is part of the environment contract too.
        DWRITE_CLUSTER_METRICS clusters[8] = {};
        UINT32 clusterCount = 0;
        STD_INSIST(SUCCEEDED(layout->GetClusterMetrics(clusters, 8, &clusterCount)));
        STD_INSIST(clusterCount > 0u);

        layout->Release();
        format->Release();
        factory->Release();
    }
}
#endif
