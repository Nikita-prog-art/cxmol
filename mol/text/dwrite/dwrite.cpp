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
}
#endif
