#include "rendering/LayeredSurface.h"

#include <windows.h>

#include <algorithm>

namespace aether::rendering
{
    LayeredSurface::~LayeredSurface()
    {
        Release();
    }

    bool LayeredSurface::Resize(int width, int height)
    {
        if (width <= 0 || height <= 0)
        {
            return false;
        }

        // Grow-only: transitions shrink and grow the capsule every frame, so
        // reallocating the DIB (and its DC) each time would stutter the
        // animation. Keep the largest size seen and present sub-rects of it.
        if (memoryDc_ != nullptr && width <= width_ && height <= height_)
        {
            return true;
        }

        width = std::max(width, width_);
        height = std::max(height, height_);
        Release();

        BITMAPINFO bitmapInfo{};
        bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmapInfo.bmiHeader.biWidth = width;
        bitmapInfo.bmiHeader.biHeight = -height;
        bitmapInfo.bmiHeader.biPlanes = 1;
        bitmapInfo.bmiHeader.biBitCount = 32;
        bitmapInfo.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        const HDC screenDc = ::GetDC(nullptr);
        if (screenDc == nullptr)
        {
            return false;
        }

        HBITMAP bitmap = ::CreateDIBSection(
            screenDc,
            &bitmapInfo,
            DIB_RGB_COLORS,
            &pixels,
            nullptr,
            0);
        ::ReleaseDC(nullptr, screenDc);

        if (bitmap == nullptr || pixels == nullptr)
        {
            if (bitmap != nullptr)
            {
                ::DeleteObject(bitmap);
            }
            return false;
        }

        HDC memoryDc = ::CreateCompatibleDC(nullptr);
        if (memoryDc == nullptr)
        {
            ::DeleteObject(bitmap);
            return false;
        }

        const HGDIOBJ previousBitmap = ::SelectObject(memoryDc, bitmap);
        if (previousBitmap == nullptr || previousBitmap == HGDI_ERROR)
        {
            ::DeleteDC(memoryDc);
            ::DeleteObject(bitmap);
            return false;
        }

        memoryDc_ = memoryDc;
        bitmap_ = bitmap;
        previousBitmap_ = previousBitmap;
        pixels_ = pixels;
        width_ = width;
        height_ = height;
        return true;
    }

    bool LayeredSurface::Present(HWND window, int x, int y, int width, int height) const
    {
        if (window == nullptr || memoryDc_ == nullptr ||
            width <= 0 || height <= 0 || width > width_ || height > height_)
        {
            return false;
        }

        const HDC screenDc = ::GetDC(nullptr);
        if (screenDc == nullptr)
        {
            return false;
        }

        POINT sourcePoint{ 0, 0 };
        POINT destinationPoint{ x, y };
        SIZE surfaceSize{ width, height };
        BLENDFUNCTION blend{
            AC_SRC_OVER,
            0,
            255,
            AC_SRC_ALPHA
        };

        const BOOL result = ::UpdateLayeredWindow(
            window,
            screenDc,
            &destinationPoint,
            &surfaceSize,
            memoryDc_,
            &sourcePoint,
            0,
            &blend,
            ULW_ALPHA);

        ::ReleaseDC(nullptr, screenDc);
        return result != FALSE;
    }

    void LayeredSurface::Release()
    {
        if (memoryDc_ != nullptr)
        {
            if (previousBitmap_ != nullptr)
            {
                ::SelectObject(memoryDc_, previousBitmap_);
            }
            ::DeleteDC(memoryDc_);
            memoryDc_ = nullptr;
        }

        if (bitmap_ != nullptr)
        {
            ::DeleteObject(bitmap_);
            bitmap_ = nullptr;
        }

        previousBitmap_ = nullptr;
        pixels_ = nullptr;
        width_ = 0;
        height_ = 0;
    }
}
