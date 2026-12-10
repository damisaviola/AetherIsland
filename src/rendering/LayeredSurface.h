#pragma once

#include <windows.h>

namespace aether::rendering
{
    // Owns a 32-bit premultiplied DIB and presents it through
    // UpdateLayeredWindow. Direct2D draws into the memory DC exposed here.
    class LayeredSurface final
    {
    public:
        LayeredSurface() = default;
        ~LayeredSurface();

        LayeredSurface(const LayeredSurface&) = delete;
        LayeredSurface& operator=(const LayeredSurface&) = delete;
        LayeredSurface(LayeredSurface&&) = delete;
        LayeredSurface& operator=(LayeredSurface&&) = delete;

        bool Resize(int width, int height);
        bool Present(HWND window, int x, int y, int width, int height) const;

        // Capacity of the backing DIB, which is grown on demand and reused
        // across mode transitions so no allocation happens per animation frame.
        [[nodiscard]] int Width() const noexcept
        {
            return width_;
        }

        [[nodiscard]] int Height() const noexcept
        {
            return height_;
        }

        [[nodiscard]] HDC MemoryDc() const noexcept
        {
            return memoryDc_;
        }

    private:
        void Release();

        HDC memoryDc_{ nullptr };
        HBITMAP bitmap_{ nullptr };
        HGDIOBJ previousBitmap_{ nullptr };
        void* pixels_{ nullptr };
        int width_{ 0 };
        int height_{ 0 };
    };
}
