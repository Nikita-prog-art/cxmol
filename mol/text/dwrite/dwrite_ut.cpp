#include <mol/text/dwrite/dwrite.h>

#include <std/tst/ut.h>

#if defined(_WIN32) && __has_include(<dwrite.h>)
#include <windows.h>
#include <dwrite.h>

using namespace stl;

// Environment probe for the M3 DirectWrite backend: it runs inside the cross
// test.exe (executed natively through WSL interop), so the COM/factory/layout
// path is verified on the real platform before the TextBackend lands on top.
STD_TEST_SUITE(TextDWriteEnv) {
    STD_TEST(AvailabilityProbeMatchesTheGuard) {
        STD_INSIST(cx::directWriteAvailable());
    }

    STD_TEST(LineMetricsArePositive) {
        float ascent = 0.0f;
        float descent = 0.0f;
        float height = 0.0f;

        STD_INSIST(cx::directWriteLineMetrics(16.0f, ascent, descent, height));
        STD_INSIST(ascent > 0.0f);
        STD_INSIST(descent >= 0.0f);
        STD_INSIST(height >= ascent + descent);
    }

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

        // Note: Windows ships no DejaVu, so the backend must create its font
        // face from the committed TTF (CreateFontFileReference), not look it up
        // in the system collection.
        // Creating a font face from a family is the API the backend uses; use a
        // family that exists on Windows to prove the path (the backend itself
        // will load the committed DejaVu bytes, not the system collection).
        UINT32 uiIndex = 0;
        BOOL uiExists = FALSE;
        STD_INSIST(SUCCEEDED(collection->FindFamilyName(L"Segoe UI", &uiIndex, &uiExists)));
        STD_INSIST(uiExists != FALSE);

        IDWriteFontFamily* family = nullptr;
        STD_INSIST(SUCCEEDED(collection->GetFontFamily(uiIndex, &family)));
        STD_INSIST(family != nullptr);

        IDWriteFont* font = nullptr;
        STD_INSIST(SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font)));
        STD_INSIST(font != nullptr);

        IDWriteFontFace* face = nullptr;
        STD_INSIST(SUCCEEDED(font->CreateFontFace(&face)));
        STD_INSIST(face != nullptr);

        face->Release();

        // File-based face loading is the production path: the app supplies a
        // Windows-visible TTF (CX_FONT_PATH). A .exe started from WSL cannot
        // read WSL files (CreateFileW error 3), so use a Windows font here.
        IDWriteFontFile* fontFile = nullptr;
        STD_INSIST(SUCCEEDED(factory->CreateFontFileReference(L"C:\\Windows\\Fonts\\segoeui.ttf", nullptr, &fontFile)));

        BOOL fileSupported = FALSE;
        DWRITE_FONT_FILE_TYPE fileType = DWRITE_FONT_FILE_TYPE_UNKNOWN;
        DWRITE_FONT_FACE_TYPE typeOfFace = DWRITE_FONT_FACE_TYPE_UNKNOWN;
        UINT32 faces = 0;
        STD_INSIST(SUCCEEDED(fontFile->Analyze(&fileSupported, &fileType, &typeOfFace, &faces)));
        STD_INSIST(faces >= 1u);

        IDWriteFontFace* fileFace = nullptr;
        STD_INSIST(SUCCEEDED(factory->CreateFontFace(typeOfFace, 1, &fontFile, 0, DWRITE_FONT_SIMULATIONS_NONE, &fileFace)));
        STD_INSIST(fileFace != nullptr);
        fileFace->Release();
        fontFile->Release();
        font->Release();
        family->Release();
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
