#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "ChineseText.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <map>
#include <utility>

namespace {

constexpr int kPad = 2;
constexpr int kMinPixelHeight = 10;
constexpr int kMaxPixelHeight = 128;

// 复用内存 DC、DIB 和字体，避免每帧创建大量 GDI 对象。
struct GdiState {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    void* bits = nullptr;
    int capW = 0;
    int capH = 0;
    std::map<std::pair<int, int>, HFONT> fonts;

    GdiState()
    {
        dc = CreateCompatibleDC(nullptr);
        if (dc) {
            SetBkMode(dc, TRANSPARENT);
            SetTextAlign(dc, TA_LEFT | TA_TOP);
            SetTextColor(dc, RGB(255, 255, 255));
        }
    }

    ~GdiState()
    {
        for (auto& kv : fonts) {
            if (kv.second)
                DeleteObject(kv.second);
        }
        fonts.clear();

        if (dc && oldBmp)
            SelectObject(dc, oldBmp);
        if (bmp)
            DeleteObject(bmp);
        if (dc)
            DeleteDC(dc);
    }

    HFONT fontFor(int pixelHeight, int weight)
    {
        pixelHeight = std::max(kMinPixelHeight,
                               std::min(kMaxPixelHeight, pixelHeight));
        const std::pair<int, int> key(pixelHeight, weight);
        const auto it = fonts.find(key);
        if (it != fonts.end())
            return it->second;

        // 中文 Windows 默认有微软雅黑；没有时退回黑体/宋体。
        static const wchar_t* kFaces[] = {
            L"Microsoft YaHei",
            L"SimHei",
            L"SimSun",
        };

        HFONT font = nullptr;
        for (const wchar_t* face : kFaces) {
            font = CreateFontW(-pixelHeight, 0, 0, 0, weight, FALSE, FALSE,
                               FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, face);
            if (font)
                break;
        }
        fonts.emplace(key, font);
        return font;
    }

    bool ensureSurface(int w, int h)
    {
        if (!dc || w <= 0 || h <= 0)
            return false;
        if (bmp && w <= capW && h <= capH)
            return true;

        const int newW = std::max(w, capW);
        const int newH = std::max(h, capH);

        if (bmp) {
            if (oldBmp)
                SelectObject(dc, oldBmp);
            DeleteObject(bmp);
            bmp = nullptr;
            oldBmp = nullptr;
            bits = nullptr;
        }

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = newW;
        bi.bmiHeader.biHeight = -newH;  // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;

        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp || !bits) {
            bmp = nullptr;
            bits = nullptr;
            capW = 0;
            capH = 0;
            return false;
        }

        oldBmp = SelectObject(dc, bmp);
        capW = newW;
        capH = newH;
        return true;
    }
};

GdiState& state()
{
    static GdiState s;
    return s;
}

void blendMask(cv::Mat& img, const BYTE* bits, int stridePixels,
               int w, int h, const cv::Point& org, const cv::Scalar& color,
               double alphaScale)
{
    if (img.empty() || img.type() != CV_8UC3 || !bits)
        return;

    const int x0 = std::max(0, org.x);
    const int y0 = std::max(0, org.y);
    const int x1 = std::min(img.cols, org.x + w);
    const int y1 = std::min(img.rows, org.y + h);

    for (int y = y0; y < y1; ++y) {
        uchar* dstRow = img.ptr<uchar>(y);
        const BYTE* srcRow =
            bits + static_cast<size_t>(y - org.y) * stridePixels * 4;
        for (int x = x0; x < x1; ++x) {
            const BYTE* p = srcRow + static_cast<size_t>(x - org.x) * 4;
            int a = std::max<int>(p[0], std::max<int>(p[1], p[2]));
            if (a <= 0)
                continue;
            a = static_cast<int>(a * alphaScale + 0.5);
            a = std::max(0, std::min(255, a));
            if (a <= 0)
                continue;

            uchar* d = dstRow + x * 3;
            d[0] = static_cast<uchar>((d[0] * (255 - a) + color[0] * a) / 255);
            d[1] = static_cast<uchar>((d[1] * (255 - a) + color[1] * a) / 255);
            d[2] = static_cast<uchar>((d[2] * (255 - a) + color[2] * a) / 255);
        }
    }
}

}  // namespace

namespace zh {

cv::Size measure(const std::wstring& text, int pixelHeight, int weight)
{
    if (text.empty())
        return cv::Size(0, 0);

    GdiState& s = state();
    if (!s.dc)
        return cv::Size(0, 0);

    HFONT font = s.fontFor(pixelHeight, weight);
    if (!font)
        return cv::Size(0, 0);

    HGDIOBJ old = SelectObject(s.dc, font);
    SIZE sz{};
    const BOOL ok = GetTextExtentPoint32W(
        s.dc, text.c_str(), static_cast<int>(text.size()), &sz);
    SelectObject(s.dc, old);

    if (!ok || sz.cx <= 0 || sz.cy <= 0)
        return cv::Size(0, 0);
    return cv::Size(sz.cx, sz.cy);
}

void draw(cv::Mat& img, const std::wstring& text, const cv::Point& org,
          int pixelHeight, const cv::Scalar& color, int weight, bool shadow)
{
    if (text.empty() || img.empty() || img.type() != CV_8UC3)
        return;

    GdiState& s = state();
    if (!s.dc)
        return;

    const cv::Size textSize = measure(text, pixelHeight, weight);
    if (textSize.width <= 0 || textSize.height <= 0)
        return;

    const int w = textSize.width + kPad * 2;
    const int h = textSize.height + kPad * 2;
    if (!s.ensureSurface(w, h))
        return;

    const int stride = s.capW;
    std::memset(s.bits, 0, static_cast<size_t>(stride) * h * 4);

    HFONT font = s.fontFor(pixelHeight, weight);
    HGDIOBJ oldFont = SelectObject(s.dc, font);
    SetBkMode(s.dc, TRANSPARENT);
    SetTextColor(s.dc, RGB(255, 255, 255));
    SetTextAlign(s.dc, TA_LEFT | TA_TOP);
    TextOutW(s.dc, kPad, kPad, text.c_str(), static_cast<int>(text.size()));
    SelectObject(s.dc, oldFont);

    const BYTE* bits = static_cast<const BYTE*>(s.bits);

    if (shadow) {
        blendMask(img, bits, stride, w, h,
                  cv::Point(org.x - kPad + 2, org.y - kPad + 2),
                  cv::Scalar(0, 0, 0), 0.65);
    }
    blendMask(img, bits, stride, w, h, cv::Point(org.x - kPad, org.y - kPad),
              color, 1.0);
}

int drawFit(cv::Mat& img, const std::wstring& text, const cv::Point& org,
            int maxWidth, int maxPixelHeight, const cv::Scalar& color,
            int weight, bool shadow)
{
    if (text.empty() || maxWidth <= 0)
        return 0;

    int height = std::max(12, maxPixelHeight);
    while (height > 12) {
        const cv::Size sz = measure(text, height, weight);
        if (sz.width <= maxWidth)
            break;
        --height;
    }

    draw(img, text, org, height, color, weight, shadow);
    return height;
}

}  // namespace zh
