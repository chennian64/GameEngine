#include "AssetPacker/Campaign.hpp"
#include "AssetPacker/MapPacker.hpp"
#include "CoreBase/Logger.hpp"
#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/CustomUiRenderer.hpp"
#include "RenderCore/HdArtPack.hpp"
#include "RenderCore/RenderDevice.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/AudioOcclusion.hpp"
#include "SimCore/ReplayAndLockstep.hpp"
#include "WowUi/WowBagWindow.hpp"
#include "WowUi/WowBuffBar.hpp"
#include "WowUi/WowCharacterSheet.hpp"
#include "WowUi/WowDialogueWindow.hpp"
#include "WowUi/WowDungeonFinder.hpp"
#include "WowUi/WowQuestLog.hpp"
#include "WowUi/WowRtsCommandWindow.hpp"
#include "WowUi/WowShopWindow.hpp"
#include "WowUi/WowEnchanterWindow.hpp"
#include "WowUi/WowSpellbook.hpp"
#include "WowUi/WowTalentTree.hpp"
#include "WowUi/WowProgressionWindows.hpp"
#include "WowUi/WowPvpWindow.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#ifdef _WIN32
#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3native.h>
#include <windows.h>
#include <imm.h>
#include <shellapi.h>
#endif
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

#ifdef _WIN32
// Apply the embedded application icon resource (ID 101 in gameclient.rc) to the window title bar & taskbar.
void ApplyEmbeddedWindowIcon(GLFWwindow* window, int iconResourceId) {
    HWND hwnd = window ? glfwGetWin32Window(window) : nullptr;
    if (!hwnd) return;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HICON bigIcon = static_cast<HICON>(LoadImageW(
        inst, MAKEINTRESOURCEW(iconResourceId), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON smallIcon = static_cast<HICON>(LoadImageW(
        inst, MAKEINTRESOURCEW(iconResourceId), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
    if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// Native GDI splash window running on its own UI thread. The main thread blocks for several
// seconds while the ~400 MB HD art pack and map archive load, so a GL/ImGui-only progress bar
// would freeze mid-load; this topmost window keeps animating and repainting independently.
struct NativeBootSplash {
    std::thread thread;
    std::atomic<HWND> hwnd{nullptr};
    std::atomic<int> progressPerMille{20};
    std::atomic<uint64_t> lastUpdateTick{0};
    std::atomic<UINT> dpi{96};
    std::mutex stageMutex;
    std::string stage = "正在启动游戏引擎...";
    float shownProgress = 0.02f;

    ~NativeBootSplash() { stop(); }

    void start() {
        if (thread.joinable()) return;
        thread = std::thread([this]() { run(); });
        for (int i = 0; i < 400 && hwnd.load() == nullptr; ++i) Sleep(5);
        Sleep(60);
    }

    void update(float p, const char* text) {
        const int v = static_cast<int>(std::clamp(p, 0.0f, 1.0f) * 1000.0f + 0.5f);
        progressPerMille.store(v, std::memory_order_relaxed);
        lastUpdateTick.store(static_cast<uint64_t>(GetTickCount64()), std::memory_order_relaxed);
        if (text) {
            std::lock_guard<std::mutex> lk(stageMutex);
            stage = text;
        }
    }

    void stop() {
        if (!thread.joinable()) return;
        HWND h = hwnd.load();
        if (h) PostMessageW(h, WM_CLOSE, 0, 0);
        thread.join();
        hwnd.store(nullptr);
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            auto* self = static_cast<NativeBootSplash*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            if (self) self->hwnd.store(hwnd);
            return TRUE;
        }
        auto* self = reinterpret_cast<NativeBootSplash*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;
            case WM_TIMER:
                if (wp == 1) InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_PAINT:
                if (self) self->paint(hwnd);
                else { PAINTSTRUCT ps; BeginPaint(hwnd, &ps); EndPaint(hwnd, &ps); }
                return 0;
            case WM_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                KillTimer(hwnd, 1);
                if (self) self->hwnd.store(nullptr);
                PostQuitMessage(0);
                return 0;
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    void run() {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &NativeBootSplash::wndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        wc.lpszClassName = L"WceNativeBootSplash";
        wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
        wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        RegisterClassExW(&wc);

        HDC sdc = GetDC(nullptr);
        int sysDpi = GetDeviceCaps(sdc, LOGPIXELSX);
        ReleaseDC(nullptr, sdc);
        if (sysDpi <= 0) sysDpi = 96;
        dpi.store(static_cast<UINT>(sysDpi));
        const float s = static_cast<float>(sysDpi) / 96.0f;
        const int w = static_cast<int>(std::lround(780.0f * s));
        const int h = static_cast<int>(std::lround(440.0f * s));
        RECT wa{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        const int x = wa.left + ((wa.right - wa.left) - w) / 2;
        const int y = wa.top + ((wa.bottom - wa.top) - h) / 2;

        HWND win = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"WceNativeBootSplash",
                                   L"艾泽拉斯英雄殿堂 — 正在加载", WS_POPUP,
                                   x, y, w, h, nullptr, nullptr, hInst, this);
        if (!win) {
            hwnd.store(nullptr);
            return;
        }
        hwnd.store(win);
        SetTimer(win, 1, 30, nullptr);
        ShowWindow(win, SW_SHOWNOACTIVATE);
        UpdateWindow(win);
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    void paint(HWND hwnd) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int W = std::max<int>(rc.right, 1);
        const int H = std::max<int>(rc.bottom, 1);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);
        const float s = static_cast<float>(dpi.load()) / 96.0f;
        const double now = static_cast<double>(GetTickCount64()) * 0.001;

        auto fillRect = [&](int l, int t, int r, int b, COLORREF col) {
            HBRUSH br = CreateSolidBrush(col);
            RECT q{l, t, r, b};
            FillRect(mem, &q, br);
            DeleteObject(br);
        };

        // Deep night-blue vertical gradient backdrop.
        constexpr int kRows = 28;
        for (int i = 0; i < kRows; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(kRows - 1);
            const int r = static_cast<int>(10 + (3 - 10) * u);
            const int g = static_cast<int>(14 + (5 - 14) * u);
            const int b = static_cast<int>(27 + (10 - 27) * u);
            fillRect(0, H * i / kRows, W, H * (i + 1) / kRows, RGB(r, g, b));
        }
        // Soft blue glow behind the emblem/title.
        const int gx = W / 2, gy = static_cast<int>(H * 0.34f);
        for (int i = 6; i >= 1; --i) {
            const float u = static_cast<float>(i) / 6.0f;
            const int rx = static_cast<int>(W * 0.44f * u);
            const int ry = static_cast<int>(H * 0.46f * u);
            HBRUSH br = CreateSolidBrush(RGB(static_cast<int>(13 + 9 * (1.0f - u)),
                                             static_cast<int>(19 + 14 * (1.0f - u)),
                                             static_cast<int>(36 + 28 * (1.0f - u))));
            HGDIOBJ old = SelectObject(mem, br);
            HGDIOBJ oldPen = SelectObject(mem, GetStockObject(NULL_PEN));
            Ellipse(mem, gx - rx, gy - ry, gx + rx, gy + ry);
            SelectObject(mem, oldPen);
            SelectObject(mem, old);
            DeleteObject(br);
        }

        // Diamond emblem + ornament lines.
        auto diamond = [&](int cx, int cy, int rx, int ry, COLORREF fillCol, COLORREF edgeCol) {
            POINT p[4] = {{cx, cy - ry}, {cx + rx, cy}, {cx, cy + ry}, {cx - rx, cy}};
            HBRUSH br = CreateSolidBrush(fillCol);
            HPEN pen = CreatePen(PS_SOLID, std::max(1, static_cast<int>(std::lround(1.4f * s))), edgeCol);
            HGDIOBJ old = SelectObject(mem, br);
            HGDIOBJ oldPen = SelectObject(mem, pen);
            Polygon(mem, p, 4);
            SelectObject(mem, oldPen);
            SelectObject(mem, old);
            DeleteObject(pen);
            DeleteObject(br);
        };
        const int ey = static_cast<int>(H * 0.23f);
        {
            HPEN linePen = CreatePen(PS_SOLID, std::max(1, static_cast<int>(std::lround(1.1f * s))), RGB(176, 138, 66));
            HGDIOBJ oldPen = SelectObject(mem, linePen);
            MoveToEx(mem, gx - static_cast<int>(150 * s), ey, nullptr);
            LineTo(mem, gx - static_cast<int>(54 * s), ey);
            MoveToEx(mem, gx + static_cast<int>(54 * s), ey, nullptr);
            LineTo(mem, gx + static_cast<int>(150 * s), ey);
            SelectObject(mem, oldPen);
            DeleteObject(linePen);
        }
        diamond(gx, ey, static_cast<int>(38 * s), static_cast<int>(44 * s), RGB(202, 164, 84), RGB(236, 204, 124));
        diamond(gx, ey, static_cast<int>(32 * s), static_cast<int>(38 * s), RGB(17, 25, 44), RGB(96, 78, 42));
        diamond(gx, ey, static_cast<int>(20 * s), static_cast<int>(25 * s), RGB(44, 116, 204), RGB(110, 176, 242));
        diamond(gx - static_cast<int>(5 * s), ey - static_cast<int>(7 * s),
                static_cast<int>(8 * s), static_cast<int>(11 * s), RGB(132, 196, 255), RGB(132, 196, 255));

        auto drawText = [&](const std::wstring& text, int left, int top, int width, int height,
                            int pt, int weight, COLORREF col, UINT flags) {
            HFONT font = CreateFontW(-MulDiv(pt, static_cast<int>(dpi.load()), 72), 0, 0, 0, weight,
                                     FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
            HGDIOBJ oldFont = SelectObject(mem, font);
            SetBkMode(mem, TRANSPARENT);
            RECT tr{left, top, left + width, top + height};
            if (flags & DT_CENTER) {
                SetTextColor(mem, RGB(0, 0, 0));
                RECT sh{left + static_cast<int>(2 * s), top + static_cast<int>(2 * s),
                        left + width + static_cast<int>(2 * s), top + height + static_cast<int>(2 * s)};
                DrawTextW(mem, text.c_str(), -1, &sh, flags | DT_NOPREFIX);
            }
            SetTextColor(mem, col);
            DrawTextW(mem, text.c_str(), -1, &tr, flags | DT_NOPREFIX);
            SelectObject(mem, oldFont);
            DeleteObject(font);
        };

        const int titleH = static_cast<int>(54 * s);
        drawText(L"艾泽拉斯英雄殿堂", 0, static_cast<int>(H * 0.365f), W, titleH, 27, FW_BOLD,
                 RGB(248, 222, 150), DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        drawText(L"WCE · 魔兽风格客户端", 0, static_cast<int>(H * 0.365f + 54 * s), W,
                 static_cast<int>(24 * s), 10, FW_NORMAL, RGB(168, 178, 198),
                 DT_CENTER | DT_SINGLELINE | DT_VCENTER);

        // Smoothly chase the real loading target so the bar never looks frozen during long stages.
        // While a long blocking stage (e.g. decoding the 400 MB HD art pack) sends no updates,
        // creep forward at a steady rate toward a soft cap so both the bar and percentage keep moving.
        const float target = static_cast<float>(progressPerMille.load(std::memory_order_relaxed)) / 1000.0f;
        if (shownProgress < target) {
            shownProgress += std::max((target - shownProgress) * 0.10f, 0.004f);
            if (shownProgress > target) shownProgress = target;
        }
        const uint64_t lastTick = lastUpdateTick.load(std::memory_order_relaxed);
        if (target < 0.99f && lastTick != 0 && GetTickCount64() - lastTick > 140ull) {
            const float softCap = std::min(0.96f, target + 0.24f);
            if (shownProgress < softCap) {
                shownProgress = std::min(softCap, shownProgress + 0.0014f);
            }
        }
        shownProgress = std::clamp(shownProgress, 0.0f, 1.0f);

        std::wstring stageW;
        {
            std::lock_guard<std::mutex> lk(stageMutex);
            stageW = Utf8ToWide(stage);
        }
        if (stageW.empty()) stageW = L"正在载入...";

        const int barW = static_cast<int>(W * 0.62f);
        const int barH = std::max(12, static_cast<int>(std::lround(16 * s)));
        const int bx = (W - barW) / 2;
        const int by = static_cast<int>(H * 0.63f);

        drawText(stageW, bx, by - static_cast<int>(26 * s), barW - static_cast<int>(60 * s),
                 static_cast<int>(22 * s), 10, FW_NORMAL, RGB(214, 218, 228),
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        const int pct = static_cast<int>(shownProgress * 100.0f + 0.5f);
        drawText(pct >= 100 ? L"载入完成" : (std::to_wstring(pct) + L"%"),
                 bx + barW - static_cast<int>(90 * s), by - static_cast<int>(26 * s),
                 static_cast<int>(90 * s), static_cast<int>(22 * s), 10, FW_BOLD, RGB(250, 218, 142),
                 DT_RIGHT | DT_SINGLELINE | DT_VCENTER);

        {
            const int pad = 3;
            HBRUSH frameBr = CreateSolidBrush(RGB(8, 10, 16));
            HPEN framePen = CreatePen(PS_SOLID, std::max(1, static_cast<int>(std::lround(1.4f * s))), RGB(184, 146, 70));
            HGDIOBJ oldBr = SelectObject(mem, frameBr);
            HGDIOBJ oldPen = SelectObject(mem, framePen);
            RoundRect(mem, bx - pad, by - pad, bx + barW + pad, by + barH + pad,
                      static_cast<int>(8 * s), static_cast<int>(8 * s));
            SelectObject(mem, oldPen);
            SelectObject(mem, oldBr);
            DeleteObject(framePen);
            DeleteObject(frameBr);
        }
        fillRect(bx, by, bx + barW, by + barH, RGB(12, 15, 23));

        const int innerX = bx + 2, innerY = by + 2;
        const int innerW = barW - 4, innerH = barH - 4;
        const int fillW = static_cast<int>(innerW * shownProgress);
        const double sheenPos = std::fmod(now * 0.55, 1.4) - 0.2;
        for (int x = 0; x < fillW; x += 4) {
            const float u = static_cast<float>(x) / static_cast<float>(std::max(fillW, 1));
            int r, g, b;
            if (u < 0.45f) {
                const float k = u / 0.45f;
                r = static_cast<int>(118 + (238 - 118) * k);
                g = static_cast<int>(76 + (190 - 76) * k);
                b = static_cast<int>(20 + (84 - 20) * k);
            } else if (u < 0.75f) {
                const float k = (u - 0.45f) / 0.30f;
                r = static_cast<int>(238 + (255 - 238) * k);
                g = static_cast<int>(190 + (224 - 190) * k);
                b = static_cast<int>(84 + (132 - 84) * k);
            } else {
                const float k = (u - 0.75f) / 0.25f;
                r = static_cast<int>(255 + (166 - 255) * k);
                g = static_cast<int>(224 + (112 - 224) * k);
                b = static_cast<int>(132 + (32 - 132) * k);
            }
            const float sd = std::fabs(static_cast<float>(u) - static_cast<float>(sheenPos));
            if (sd < 0.12f) {
                const float k = 1.0f - sd / 0.12f;
                r = std::min(255, r + static_cast<int>(70 * k));
                g = std::min(255, g + static_cast<int>(62 * k));
                b = std::min(255, b + static_cast<int>(52 * k));
            }
            const int chunk = std::min(4, fillW - x);
            fillRect(innerX + x, innerY, innerX + x + chunk, innerY + innerH, RGB(r, g, b));
        }
        if (shownProgress > 0.0f && shownProgress < 1.0f) {
            const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(now) * 6.0f);
            const int mx = innerX + fillW;
            fillRect(mx - 1, by + 1, mx + 2, by + barH - 1,
                     RGB(255, 244, static_cast<int>(180 + 40 * pulse)));
        }

        drawText(L"提示：进入游戏后按 F12 可调整 HUD 布局，系统菜单可切换职业与画质。", 0,
                 H - static_cast<int>(38 * s), W, static_cast<int>(22 * s), 8, FW_NORMAL,
                 RGB(136, 144, 160), DT_CENTER | DT_SINGLELINE | DT_VCENTER);

        BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
    }
};
#endif

void SetupChineseFontIfAvailable() {
    ImGuiIO& io = ImGui::GetIO();
    static const ImWchar kSymbolRanges[] = {
        0x2190, 0x21FF, // Arrows (→, ↑, ↓)
        0x25A0, 0x25FF, // Geometric shapes (■, ▲, ◆, ◇, ◎, ◐, ●)
        0x2600, 0x26FF, // Misc symbols (☠, ★, ☆, ⚔)
        0x2700, 0x27BF, // Dingbats (✦, ✕, ✓)
        0
    };
    const char* candidates[] = {
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/simhei.ttf",
        "C:/Windows/Fonts/arial.ttf"
    };
    const bool hasSeguiSym = std::filesystem::exists("C:/Windows/Fonts/seguisym.ttf");
    for (const char* path : candidates) {
        if (std::filesystem::exists(path)) {
            if (hasSeguiSym) {
                io.Fonts->AddFontFromFileTTF(path, 16.5f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
                ImFontConfig symCfg;
                symCfg.MergeMode = true;
                symCfg.PixelSnapH = true;
                io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/seguisym.ttf", 16.5f, &symCfg, kSymbolRanges);
            } else {
                static ImVector<ImWchar> mergedRanges;
                mergedRanges.clear();
                ImFontGlyphRangesBuilder builder;
                builder.AddRanges(io.Fonts->GetGlyphRangesChineseFull());
                builder.AddRanges(kSymbolRanges);
                builder.BuildRanges(&mergedRanges);
                io.Fonts->AddFontFromFileTTF(path, 16.5f, nullptr, mergedRanges.Data);
            }
            return;
        }
    }
}

void ApplyWarcraftTheme() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding    = 6.0f;
    s.ChildRounding     = 4.0f;
    s.FrameRounding     = 3.5f;
    s.PopupRounding     = 5.0f;
    s.ScrollbarRounding = 4.0f;
    s.GrabRounding      = 3.0f;
    s.WindowBorderSize  = 1.2f;
    s.FrameBorderSize   = 1.0f;
    s.WindowPadding     = ImVec2(10.0f, 8.0f);
    s.ItemSpacing       = ImVec2(6.0f, 5.0f);

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text]                 = ImVec4(0.95f, 0.91f, 0.80f, 1.00f);
    c[ImGuiCol_TextDisabled]         = ImVec4(0.58f, 0.54f, 0.45f, 1.00f);
    c[ImGuiCol_WindowBg]             = ImVec4(0.08f, 0.07f, 0.07f, 0.92f);
    c[ImGuiCol_ChildBg]              = ImVec4(0.11f, 0.09f, 0.08f, 0.72f);
    c[ImGuiCol_PopupBg]              = ImVec4(0.06f, 0.07f, 0.11f, 0.95f);
    c[ImGuiCol_Border]               = ImVec4(0.58f, 0.45f, 0.22f, 0.82f);
    c[ImGuiCol_BorderShadow]         = ImVec4(0.00f, 0.00f, 0.00f, 0.55f);
    c[ImGuiCol_FrameBg]              = ImVec4(0.14f, 0.12f, 0.10f, 0.92f);
    c[ImGuiCol_FrameBgHovered]       = ImVec4(0.24f, 0.19f, 0.12f, 0.95f);
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.32f, 0.23f, 0.12f, 1.00f);
    c[ImGuiCol_TitleBg]              = ImVec4(0.16f, 0.11f, 0.07f, 0.96f);
    c[ImGuiCol_TitleBgActive]        = ImVec4(0.28f, 0.18f, 0.08f, 0.98f);
    c[ImGuiCol_Button]               = ImVec4(0.30f, 0.14f, 0.10f, 0.94f);
    c[ImGuiCol_ButtonHovered]        = ImVec4(0.48f, 0.21f, 0.13f, 0.98f);
    c[ImGuiCol_ButtonActive]         = ImVec4(0.62f, 0.30f, 0.14f, 1.00f);
    c[ImGuiCol_Header]               = ImVec4(0.34f, 0.24f, 0.11f, 0.85f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.48f, 0.34f, 0.14f, 0.92f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.58f, 0.42f, 0.16f, 1.00f);
    c[ImGuiCol_CheckMark]            = ImVec4(0.98f, 0.80f, 0.28f, 1.00f);
    c[ImGuiCol_Separator]            = ImVec4(0.54f, 0.41f, 0.19f, 0.68f);
    c[ImGuiCol_Tab]                  = ImVec4(0.19f, 0.14f, 0.09f, 0.92f);
    c[ImGuiCol_TabHovered]           = ImVec4(0.40f, 0.28f, 0.12f, 0.95f);
    c[ImGuiCol_TabActive]            = ImVec4(0.46f, 0.32f, 0.13f, 1.00f);
    c[ImGuiCol_TableHeaderBg]        = ImVec4(0.20f, 0.15f, 0.09f, 0.96f);
    c[ImGuiCol_TableBorderStrong]    = ImVec4(0.52f, 0.40f, 0.18f, 0.78f);
    c[ImGuiCol_TableBorderLight]     = ImVec4(0.32f, 0.25f, 0.14f, 0.50f);
}

// Full-screen startup loading splash drawn through the ImGui backend while heavy assets load.
// The GLFW window starts hidden and is revealed after the first splash frame is presented,
// so Windows never flashes its default blank white client area during startup.
struct BootProgressScreen {
    GLFWwindow* window = nullptr;
    wce::rhi::IRenderDevice* device = nullptr;
    bool windowShown = false;

    void present(float progress, const char* stage) {
        if (!window || !device) return;
        glfwPollEvents();
        int fbW = 1360, fbH = 820;
        glfwGetFramebufferSize(window, &fbW, &fbH);
        fbW = std::max(fbW, 1);
        fbH = std::max(fbH, 1);

        const float clearCol[4] = {0.016f, 0.020f, 0.034f, 1.0f};
        device->beginFrame(fbW, fbH, clearCol);
        device->newFrameImGui();
        ImGui::NewFrame();

        const float W = static_cast<float>(fbW);
        const float H = static_cast<float>(fbH);
        const float p = std::clamp(progress, 0.0f, 1.0f);
        const float t = static_cast<float>(glfwGetTime());

        ImGui::SetNextWindowPos({0.0f, 0.0f}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({W, H}, ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::Begin("##BootLoadingScreen", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Deep night-blue backdrop with a soft central glow.
        dl->AddRectFilledMultiColor({0.0f, 0.0f}, {W, H},
                                    IM_COL32(10, 14, 27, 255), IM_COL32(9, 13, 25, 255),
                                    IM_COL32(3, 5, 10, 255), IM_COL32(3, 5, 10, 255));
        const ImVec2 glowC{W * 0.5f, H * 0.36f};
        for (int i = 5; i >= 1; --i) {
            const float r = H * 0.055f * static_cast<float>(i * i) * 0.72f;
            dl->AddCircleFilled(glowC, r, IM_COL32(70, 104, 168, 7 + (5 - i) * 3), 64);
        }

        // Subtle gold ornament lines + diamond emblem.
        const float emblemY = H * 0.255f;
        auto drawDiamond = [&](float cx, float cy, float rx, float ry, ImU32 col) {
            const ImVec2 pts[4] = {{cx, cy - ry}, {cx + rx, cy}, {cx, cy + ry}, {cx - rx, cy}};
            dl->AddConvexPolyFilled(pts, 4, col);
        };
        dl->AddLine({W * 0.5f - 150.0f, emblemY}, {W * 0.5f - 54.0f, emblemY}, IM_COL32(176, 138, 66, 140), 1.2f);
        dl->AddLine({W * 0.5f + 54.0f, emblemY}, {W * 0.5f + 150.0f, emblemY}, IM_COL32(176, 138, 66, 140), 1.2f);
        drawDiamond(glowC.x, emblemY, 38.0f, 44.0f, IM_COL32(202, 164, 84, 255));
        drawDiamond(glowC.x, emblemY, 32.0f, 38.0f, IM_COL32(17, 25, 44, 255));
        drawDiamond(glowC.x, emblemY, 20.0f, 25.0f, IM_COL32(44, 116, 204, 255));
        drawDiamond(glowC.x - 5.0f, emblemY - 7.0f, 8.0f, 11.0f, IM_COL32(132, 196, 255, 190));

        auto drawCentered = [&](const char* text, float y, float fontSize, ImU32 col, ImU32 shadow) {
            ImFont* font = ImGui::GetFont();
            const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
            const ImVec2 pos{(W - ts.x) * 0.5f, y};
            if (shadow) dl->AddText(font, fontSize, {pos.x + 2.0f, pos.y + 2.0f}, shadow, text);
            dl->AddText(font, fontSize, pos, col, text);
        };

        const float titleSize = std::clamp(H * 0.052f, 30.0f, 52.0f);
        drawCentered("艾泽拉斯英雄殿堂", H * 0.365f, titleSize, IM_COL32(248, 222, 150, 255), IM_COL32(0, 0, 0, 180));
        drawCentered("WCE · 魔兽风格客户端", H * 0.365f + titleSize + 14.0f,
                     std::clamp(H * 0.018f, 13.0f, 18.0f), IM_COL32(168, 178, 198, 220), IM_COL32(0, 0, 0, 160));

        // Progress bar.
        const float barW = std::clamp(W * 0.42f, 360.0f, 760.0f);
        const float barH = std::clamp(H * 0.024f, 16.0f, 22.0f);
        const float bx = (W - barW) * 0.5f;
        const float by = H * 0.64f;

        const float labelSize = std::clamp(H * 0.019f, 14.0f, 18.0f);
        const int pctInt = static_cast<int>(p * 100.0f + 0.5f);
        const std::string pctLabel = std::format("{}%", pctInt);
        ImFont* font = ImGui::GetFont();
        dl->AddText(font, labelSize, {bx, by - labelSize - 10.0f}, IM_COL32(210, 214, 224, 235),
                    stage ? stage : "正在载入...");
        const ImVec2 pctSize = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, pctLabel.c_str());
        dl->AddText(font, labelSize, {bx + barW - pctSize.x, by - labelSize - 10.0f},
                    IM_COL32(250, 218, 142, 255), pctLabel.c_str());

        dl->AddRectFilled({bx - 3.0f, by - 3.0f}, {bx + barW + 3.0f, by + barH + 3.0f}, IM_COL32(8, 10, 16, 235), 4.0f);
        dl->AddRect({bx - 3.0f, by - 3.0f}, {bx + barW + 3.0f, by + barH + 3.0f}, IM_COL32(184, 146, 70, 240), 4.0f, 0, 1.6f);
        dl->AddRectFilled({bx, by}, {bx + barW, by + barH}, IM_COL32(12, 15, 23, 245), 2.0f);

        const float fillW = (barW - 4.0f) * p;
        if (fillW > 1.0f) {
            const float x0 = bx + 2.0f;
            const float x1 = x0 + fillW;
            const float y0 = by + 2.0f;
            const float y1 = by + barH - 2.0f;
            dl->AddRectFilledMultiColor({x0, y0}, {x1, y1},
                                        IM_COL32(118, 76, 20, 255), IM_COL32(238, 190, 84, 255),
                                        IM_COL32(255, 224, 132, 255), IM_COL32(166, 112, 32, 255));
            dl->PushClipRect({x0, y0}, {x1, y1}, true);
            const float sheenX = x0 - 130.0f + std::fmod(t * 260.0f, fillW + 260.0f);
            dl->AddRectFilledMultiColor({sheenX, y0}, {sheenX + 76.0f, y1},
                                        IM_COL32(255, 255, 255, 0), IM_COL32(255, 250, 225, 90),
                                        IM_COL32(255, 250, 225, 25), IM_COL32(255, 255, 255, 0));
            dl->PopClipRect();
        }

        if (p > 0.0f && p < 1.0f) {
            const float mx = bx + 2.0f + fillW;
            const float pulse = 0.55f + 0.45f * std::sin(t * 6.0f);
            dl->AddRectFilled({mx - 1.0f, by + 1.0f}, {mx + 1.5f, by + barH - 1.0f},
                              IM_COL32(255, 244, 200, static_cast<int>(160.0f + 60.0f * pulse)));
        }

        drawCentered("提示：进入游戏后按 F12 可调整 HUD 布局，系统菜单可切换职业与画质。", H - 42.0f,
                     std::clamp(H * 0.016f, 12.0f, 15.0f), IM_COL32(136, 144, 160, 200), 0);

        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        ImGui::Render();
        device->presentFrame(ImGui::GetDrawData());

        if (!windowShown) {
            glfwShowWindow(window);
            glfwFocusWindow(window);
            windowShown = true;
        }
    }
};

ImVec4 WowClassColor(wce::HeroClass hc) {
    using wce::HeroClass;
    switch (hc) {
        case HeroClass::Warrior: return ImVec4(0.78f, 0.61f, 0.43f, 1.0f);
        case HeroClass::Paladin: return ImVec4(0.96f, 0.55f, 0.73f, 1.0f);
        case HeroClass::Hunter:  return ImVec4(0.67f, 0.83f, 0.45f, 1.0f);
        case HeroClass::Rogue:   return ImVec4(1.00f, 0.96f, 0.41f, 1.0f);
        case HeroClass::Priest:  return ImVec4(0.97f, 0.97f, 1.00f, 1.0f);
        case HeroClass::Shaman:  return ImVec4(0.14f, 0.58f, 0.98f, 1.0f);
        case HeroClass::Mage:    return ImVec4(0.41f, 0.80f, 0.94f, 1.0f);
        case HeroClass::Warlock: return ImVec4(0.62f, 0.52f, 0.86f, 1.0f);
        case HeroClass::Druid:   return ImVec4(1.00f, 0.49f, 0.04f, 1.0f);
        default:                 return ImVec4(0.94f, 0.82f, 0.42f, 1.0f);
    }
}

void DrawWowBevelFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding = 5.0f, bool ornateGold = true) {
    dl->AddRectFilled({p0.x - 2, p0.y - 2}, {p1.x + 2, p1.y + 2}, IM_COL32(6, 5, 4, 215), rounding + 2.0f);
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 24, 21, 238), IM_COL32(28, 24, 21, 238),
                                IM_COL32(14, 12, 11, 245), IM_COL32(14, 12, 11, 245));
    dl->AddRect(p0, p1, ornateGold ? IM_COL32(198, 156, 74, 235) : IM_COL32(128, 102, 58, 210), rounding, 0, ornateGold ? 1.8f : 1.2f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f}, IM_COL32(255, 224, 140, 48), std::max(0.0f, rounding - 1.0f), 0, 1.0f);
}

void DrawWowGlossyBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 topCol, ImU32 botCol, const char* text) {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 11, 10, 235), 2.5f);
    if (ratio > 0.002f) {
        float fillX = p0.x + (p1.x - p0.x) * ratio;
        dl->AddRectFilledMultiColor(p0, {fillX, p1.y}, topCol, topCol, botCol, botCol);
        float midY = p0.y + (p1.y - p0.y) * 0.42f;
        dl->AddRectFilled({p0.x + 1.0f, p0.y + 1.0f}, {fillX - 1.0f, midY}, IM_COL32(255, 255, 255, 42), 1.5f);
    }
    dl->AddRect(p0, p1, IM_COL32(150, 118, 58, 215), 2.5f, 0, 1.1f);
    if (text && text[0] != '\0') {
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 tp{p0.x + ((p1.x - p0.x) - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f - 0.5f};
        dl->AddText({tp.x + 1.0f, tp.y + 1.0f}, IM_COL32(0, 0, 0, 230), text);
        dl->AddText(tp, IM_COL32(252, 248, 235, 255), text);
    }
}

void DrawWowGryphonCap(ImDrawList* dl, ImVec2 baseCorner, float h, bool rightSide) {
    // Classic WoW stylized golden gryphon wing & crest end-cap flanking the main action bar
    float dir = rightSide ? 1.0f : -1.0f;
    ImVec2 c{baseCorner.x + dir * 20.0f, baseCorner.y - h * 0.44f};
    // Wing feathers (3 layered bronze/gold arcs)
    for (int f = 0; f < 3; ++f) {
        float fy = c.y - 18.0f + f * 12.0f;
        float reach = 34.0f - f * 5.0f;
        ImVec2 pA{baseCorner.x - dir * 2.0f, fy + 8.0f};
        ImVec2 pB{baseCorner.x + dir * reach, fy - 12.0f + f * 4.0f};
        ImVec2 pC{baseCorner.x + dir * (reach - 8.0f), fy + 10.0f + f * 2.0f};
        dl->AddTriangleFilled(pA, pB, pC, IM_COL32(138, 106, 48, 235));
        dl->AddTriangle(pA, pB, pC, IM_COL32(232, 192, 98, 245), 1.4f);
    }
    // Ornate medallion shield + golden gryphon crest
    dl->AddCircleFilled(c, 19.0f, IM_COL32(24, 19, 15, 245), 24);
    dl->AddCircle(c, 19.0f, IM_COL32(215, 174, 84, 255), 24, 2.4f);
    dl->AddCircle(c, 14.5f, IM_COL32(142, 108, 48, 220), 20, 1.2f);
    // Stylized lion/gryphon inner gem
    dl->AddCircleFilled(c, 7.5f, IM_COL32(188, 142, 46, 255), 16);
    dl->AddCircleFilled({c.x - 2.0f, c.y - 2.0f}, 2.6f, IM_COL32(255, 240, 178, 230), 10);
}

// 按单位阶级绘制不同视觉风格的魔兽外框（首领红金双框 / 精英亮金框 / 稀有银冰框 / 普通铜框）
void DrawWowRankFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding, wce::UnitRank rank, bool isFriendly) {
    if (isFriendly || rank == wce::UnitRank::Normal) {
        DrawWowBevelFrame(dl, p0, p1, rounding, false);
        return;
    }
    dl->PushClipRectFullScreen();
    dl->AddRectFilled({p0.x - 2.0f, p0.y - 2.0f}, {p1.x + 2.0f, p1.y + 2.0f}, IM_COL32(6, 4, 4, 228), rounding + 2.0f);
    if (rank == wce::UnitRank::Boss) {
        dl->AddRectFilledMultiColor(p0, p1,
                                    IM_COL32(44, 15, 14, 244), IM_COL32(36, 13, 14, 244),
                                    IM_COL32(18, 9, 10, 248), IM_COL32(22, 10, 11, 248));
        dl->AddRect({p0.x - 1.0f, p0.y - 1.0f}, {p1.x + 1.0f, p1.y + 1.0f}, IM_COL32(255, 198, 58, 250), rounding + 1.0f, 0, 2.2f);
        dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f}, IM_COL32(224, 52, 42, 220), std::max(0.0f, rounding - 1.0f), 0, 1.4f);
        const ImVec2 rivets[4] = {
            {p0.x + 5.0f, p0.y + 5.0f}, {p1.x - 5.0f, p0.y + 5.0f},
            {p0.x + 5.0f, p1.y - 5.0f}, {p1.x - 5.0f, p1.y - 5.0f}
        };
        for (const auto& rv : rivets) {
            dl->AddCircleFilled(rv, 2.1f, IM_COL32(255, 222, 108, 240), 10);
        }
    } else if (rank == wce::UnitRank::Elite) {
        dl->AddRectFilledMultiColor(p0, p1,
                                    IM_COL32(38, 28, 16, 242), IM_COL32(34, 25, 15, 242),
                                    IM_COL32(17, 13, 10, 246), IM_COL32(17, 13, 10, 246));
        dl->AddRect(p0, p1, IM_COL32(246, 192, 56, 248), rounding, 0, 2.0f);
        dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f}, IM_COL32(255, 232, 132, 95), std::max(0.0f, rounding - 1.0f), 0, 1.1f);
    } else {
        dl->AddRectFilledMultiColor(p0, p1,
                                    IM_COL32(24, 30, 42, 244), IM_COL32(20, 26, 38, 244),
                                    IM_COL32(12, 16, 24, 248), IM_COL32(12, 16, 24, 248));
        dl->AddRect(p0, p1, IM_COL32(202, 226, 252, 248), rounding, 0, 2.0f);
        dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f}, IM_COL32(132, 198, 255, 125), std::max(0.0f, rounding - 1.0f), 0, 1.1f);
    }
    dl->PopClipRect();
}

// 矢量骷髅徽章（不依赖字体字形，确保首领标志在任意尺寸清晰可辨）
void DrawWowVectorSkull(ImDrawList* dl, ImVec2 c, float r, ImU32 boneCol, ImU32 eyeCol) {
    dl->AddCircleFilled({c.x, c.y - r * 0.16f}, r * 0.62f, boneCol, 16);
    dl->AddRectFilled({c.x - r * 0.36f, c.y + r * 0.16f}, {c.x + r * 0.36f, c.y + r * 0.64f}, boneCol, r * 0.18f);
    dl->AddCircleFilled({c.x - r * 0.24f, c.y - r * 0.14f}, r * 0.18f, eyeCol, 10);
    dl->AddCircleFilled({c.x + r * 0.24f, c.y - r * 0.14f}, r * 0.18f, eyeCol, 10);
    dl->AddTriangleFilled({c.x, c.y + r * 0.04f}, {c.x - r * 0.11f, c.y + r * 0.24f}, {c.x + r * 0.11f, c.y + r * 0.24f}, eyeCol);
    dl->AddLine({c.x - r * 0.14f, c.y + r * 0.38f}, {c.x - r * 0.14f, c.y + r * 0.62f}, eyeCol, std::max(1.0f, r * 0.12f));
    dl->AddLine({c.x + r * 0.14f, c.y + r * 0.38f}, {c.x + r * 0.14f, c.y + r * 0.62f}, eyeCol, std::max(1.0f, r * 0.12f));
}

// 4芒星（稀有精英顶部银星徽记）
void DrawWowFourPointStar(ImDrawList* dl, ImVec2 c, float rOuter, float rInner, ImU32 fillCol, ImU32 rimCol) {
    const ImVec2 pts[8] = {
        {c.x, c.y - rOuter},
        {c.x + rInner, c.y - rInner},
        {c.x + rOuter, c.y},
        {c.x + rInner, c.y + rInner},
        {c.x, c.y + rOuter},
        {c.x - rInner, c.y + rInner},
        {c.x - rOuter, c.y},
        {c.x - rInner, c.y - rInner}
    };
    for (int i = 0; i < 8; ++i) {
        dl->AddTriangleFilled(c, pts[i], pts[(i + 1) % 8], fillCol);
    }
    dl->AddPolyline(pts, 8, rimCol, ImDrawFlags_Closed, 1.1f);
}

// 魔兽风格阶级头像框（外层王冠/金龙翼/银龙翼画在头像前景外缘，避免被方形头像遮挡）
// scaleTier: 0 = 姓名板小头像(18-24px), 1 = 悬停卡/焦点框中头像(38-42px), 2 = 目标框大头像(54px)
void DrawWowRankPortrait(ImDrawList* dl, ImVec2 p0, ImVec2 p1, uint64_t texId,
                         wce::UnitRank rank, bool isFriendly, ImU32 fallbackBorderCol,
                         int scaleTier, float animTimeSec) {
    const float w = p1.x - p0.x;
    const ImVec2 c{(p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f};
    const float rounding = (scaleTier == 2) ? 9.0f : (scaleTier == 1 ? 5.0f : 3.0f);
    const wce::UnitRank effRank = isFriendly ? wce::UnitRank::Normal : rank;

    if (scaleTier >= 1) {
        dl->PushClipRectFullScreen();
    }

    // 1. 底层外扩装饰（探出头像框外，不会被头像遮挡）
    if (effRank == wce::UnitRank::Boss) {
        const float pulse = 0.55f + 0.45f * std::sin(animTimeSec * 4.5f);
        if (scaleTier == 2) {
            dl->AddRectFilled({p0.x - 4.0f, p0.y - 4.0f}, {p1.x + 4.0f, p1.y + 4.0f},
                              IM_COL32(220, 44, 34, static_cast<int>(70.0f + 55.0f * pulse)), rounding + 4.0f);
            for (int side = -1; side <= 1; side += 2) {
                const float s = static_cast<float>(side);
                const float edgeX = (side > 0) ? p1.x : p0.x;
                const float reach = (side > 0) ? 15.0f : 11.0f;
                ImVec2 uA{edgeX - s * 2.0f, c.y - 16.0f};
                ImVec2 uB{edgeX + s * reach, c.y - 25.0f};
                ImVec2 uC{edgeX + s * (reach * 0.65f), c.y - 4.0f};
                dl->AddTriangleFilled(uA, uB, uC, IM_COL32(178, 28, 24, 245));
                dl->AddTriangle(uA, uB, uC, IM_COL32(255, 208, 72, 255), 1.5f);

                ImVec2 mA{edgeX - s * 2.0f, c.y - 7.0f};
                ImVec2 mB{edgeX + s * (reach + 3.0f), c.y - 10.0f};
                ImVec2 mC{edgeX + s * (reach * 0.55f), c.y + 8.0f};
                dl->AddTriangleFilled(mA, mB, mC, IM_COL32(236, 174, 42, 245));
                dl->AddTriangle(mA, mB, mC, IM_COL32(255, 232, 130, 255), 1.4f);

                ImVec2 lA{edgeX - s * 2.0f, c.y + 5.0f};
                ImVec2 lB{edgeX + s * (reach * 0.85f), c.y + 6.0f};
                ImVec2 lC{edgeX + s * (reach * 0.35f), c.y + 18.0f};
                dl->AddTriangleFilled(lA, lB, lC, IM_COL32(165, 34, 24, 240));
                dl->AddTriangle(lA, lB, lC, IM_COL32(246, 194, 64, 245), 1.2f);
            }
        } else if (scaleTier == 1) {
            dl->AddRectFilled({p0.x - 2.5f, p0.y - 2.5f}, {p1.x + 2.5f, p1.y + 2.5f},
                              IM_COL32(210, 42, 32, static_cast<int>(65.0f + 45.0f * pulse)), rounding + 2.5f);
            for (int side = -1; side <= 1; side += 2) {
                const float s = static_cast<float>(side);
                const float edgeX = (side > 0) ? p1.x : p0.x;
                ImVec2 wA{edgeX - s * 1.0f, c.y - 10.0f};
                ImVec2 wB{edgeX + s * 8.0f, c.y - 14.0f};
                ImVec2 wC{edgeX + s * 4.5f, c.y + 4.0f};
                dl->AddTriangleFilled(wA, wB, wC, IM_COL32(228, 168, 42, 240));
                dl->AddTriangle(wA, wB, wC, IM_COL32(255, 224, 112, 250), 1.1f);
            }
        } else {
            for (int side = -1; side <= 1; side += 2) {
                const float s = static_cast<float>(side);
                const float edgeX = (side > 0) ? p1.x : p0.x;
                dl->AddTriangleFilled({edgeX, c.y - 6.0f}, {edgeX + s * 5.0f, c.y - 8.5f}, {edgeX + s * 3.0f, c.y + 2.0f},
                                      IM_COL32(242, 184, 52, 245));
            }
        }
    } else if (effRank == wce::UnitRank::Elite) {
        if (scaleTier == 2) {
            ImVec2 dTopA{p1.x - 4.0f, p0.y + 2.0f};
            ImVec2 dTopB{p1.x + 12.0f, p0.y - 7.0f};
            ImVec2 dTopC{p1.x + 9.0f, p0.y + 16.0f};
            dl->AddTriangleFilled(dTopA, dTopB, dTopC, IM_COL32(216, 158, 32, 242));
            dl->AddTriangle(dTopA, dTopB, dTopC, IM_COL32(255, 228, 118, 255), 1.4f);
            dl->AddCircle({c.x + 2.0f, c.y}, w * 0.57f, IM_COL32(248, 198, 56, 235), 28, 2.4f);
            ImVec2 tailA{p1.x - 2.0f, p1.y - 14.0f};
            ImVec2 tailB{p1.x + 11.0f, p1.y - 4.0f};
            ImVec2 tailC{p1.x + 2.0f, p1.y + 6.0f};
            dl->AddTriangleFilled(tailA, tailB, tailC, IM_COL32(226, 168, 38, 240));
            dl->AddTriangle(tailA, tailB, tailC, IM_COL32(255, 224, 108, 250), 1.2f);
        } else if (scaleTier == 1) {
            dl->AddTriangleFilled({p1.x - 1.0f, p0.y + 2.0f}, {p1.x + 7.5f, p0.y - 3.0f}, {p1.x + 5.0f, p0.y + 12.0f},
                                  IM_COL32(236, 182, 46, 240));
        }
    } else if (effRank == wce::UnitRank::RareElite) {
        if (scaleTier == 2) {
            ImVec2 sTopA{p1.x - 4.0f, p0.y + 2.0f};
            ImVec2 sTopB{p1.x + 12.0f, p0.y - 7.0f};
            ImVec2 sTopC{p1.x + 9.0f, p0.y + 16.0f};
            dl->AddTriangleFilled(sTopA, sTopB, sTopC, IM_COL32(142, 182, 220, 242));
            dl->AddTriangle(sTopA, sTopB, sTopC, IM_COL32(232, 246, 255, 255), 1.4f);
            dl->AddCircle({c.x + 2.0f, c.y}, w * 0.57f, IM_COL32(204, 230, 255, 240), 28, 2.4f);
            ImVec2 sTailA{p1.x - 2.0f, p1.y - 14.0f};
            ImVec2 sTailB{p1.x + 11.0f, p1.y - 4.0f};
            ImVec2 sTailC{p1.x + 2.0f, p1.y + 6.0f};
            dl->AddTriangleFilled(sTailA, sTailB, sTailC, IM_COL32(156, 194, 232, 240));
            dl->AddTriangle(sTailA, sTailB, sTailC, IM_COL32(232, 246, 255, 250), 1.2f);
        } else if (scaleTier == 1) {
            dl->AddTriangleFilled({p1.x - 1.0f, p0.y + 2.0f}, {p1.x + 7.5f, p0.y - 3.0f}, {p1.x + 5.0f, p0.y + 12.0f},
                                  IM_COL32(182, 214, 246, 240));
        }
    }

    // 2. 头像底板与图像本体
    const ImU32 bgCol = (effRank == wce::UnitRank::Boss) ? IM_COL32(42, 12, 12, 250)
                      : (effRank == wce::UnitRank::RareElite ? IM_COL32(16, 24, 36, 248) : IM_COL32(24, 16, 13, 248));
    dl->AddRectFilled(p0, p1, bgCol, rounding);
    if (texId) {
        const float inset = (scaleTier == 2) ? 2.0f : 1.0f;
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(texId)),
                            {p0.x + inset, p0.y + inset}, {p1.x - inset, p1.y - inset},
                            {0, 0}, {1, 1}, IM_COL32_WHITE, std::max(1.5f, rounding - 1.5f));
    }

    // 3. 前景阶级边框与顶部王冠/龙徽（绘制在头像上层，绝不被遮挡）
    if (effRank == wce::UnitRank::Boss) {
        const float outerTh = (scaleTier == 2) ? 2.8f : (scaleTier == 1 ? 2.2f : 1.8f);
        dl->AddRect({p0.x - 0.5f, p0.y - 0.5f}, {p1.x + 0.5f, p1.y + 0.5f}, IM_COL32(255, 206, 62, 255), rounding, 0, outerTh);
        dl->AddRect({p0.x + 1.8f, p0.y + 1.8f}, {p1.x - 1.8f, p1.y - 1.8f}, IM_COL32(224, 42, 34, 240), std::max(1.0f, rounding - 1.8f), 0, 1.4f);
        const float cw = (scaleTier == 2) ? 16.0f : (scaleTier == 1 ? 11.5f : 7.5f);
        const float ch = (scaleTier == 2) ? 11.0f : (scaleTier == 1 ? 8.0f : 5.5f);
        const float baseY = p0.y + 1.5f;
        const ImVec2 crownPts[7] = {
            {c.x - cw, baseY},
            {c.x - cw * 1.08f, baseY - ch * 0.85f},
            {c.x - cw * 0.42f, baseY - ch * 0.35f},
            {c.x, baseY - ch * 1.25f},
            {c.x + cw * 0.42f, baseY - ch * 0.35f},
            {c.x + cw * 1.08f, baseY - ch * 0.85f},
            {c.x + cw, baseY}
        };
        dl->AddTriangleFilled(crownPts[0], crownPts[1], crownPts[2], IM_COL32(246, 186, 44, 255));
        dl->AddTriangleFilled(crownPts[0], crownPts[2], crownPts[6], IM_COL32(222, 158, 32, 255));
        dl->AddTriangleFilled(crownPts[2], crownPts[3], crownPts[4], IM_COL32(255, 212, 72, 255));
        dl->AddTriangleFilled(crownPts[2], crownPts[4], crownPts[6], IM_COL32(222, 158, 32, 255));
        dl->AddTriangleFilled(crownPts[4], crownPts[5], crownPts[6], IM_COL32(246, 186, 44, 255));
        dl->AddPolyline(crownPts, 7, IM_COL32(255, 240, 168, 255), ImDrawFlags_Closed, 1.2f);
        const float gemR = (scaleTier == 2) ? 3.2f : (scaleTier == 1 ? 2.4f : 1.7f);
        dl->AddCircleFilled({c.x, baseY - ch * 0.42f}, gemR, IM_COL32(236, 36, 36, 255), 12);
        dl->AddCircle({c.x, baseY - ch * 0.42f}, gemR, IM_COL32(255, 214, 96, 255), 12, 1.0f);
    } else if (effRank == wce::UnitRank::Elite) {
        const float th = (scaleTier == 2) ? 2.6f : (scaleTier == 1 ? 2.0f : 1.7f);
        dl->AddRect(p0, p1, IM_COL32(252, 202, 58, 255), rounding, 0, th);
        if (scaleTier >= 1) {
            dl->AddRect({p0.x + 2.0f, p0.y + 2.0f}, {p1.x - 2.0f, p1.y - 2.0f}, IM_COL32(255, 238, 152, 130), std::max(1.0f, rounding - 2.0f), 0, 1.0f);
        }
        const float dr = (scaleTier == 2) ? 6.5f : (scaleTier == 1 ? 4.8f : 3.4f);
        const ImVec2 dc{c.x, p0.y - 0.5f};
        dl->AddQuadFilled({dc.x, dc.y - dr}, {dc.x + dr * 1.15f, dc.y},
                          {dc.x, dc.y + dr * 0.72f}, {dc.x - dr * 1.15f, dc.y}, IM_COL32(255, 212, 68, 255));
        dl->AddQuad({dc.x, dc.y - dr}, {dc.x + dr * 1.15f, dc.y},
                    {dc.x, dc.y + dr * 0.72f}, {dc.x - dr * 1.15f, dc.y}, IM_COL32(120, 74, 12, 240), 1.1f);
        if (scaleTier >= 1) {
            dl->AddCircleFilled({dc.x, dc.y - dr * 0.12f}, dr * 0.34f, IM_COL32(255, 246, 190, 255), 10);
        }
    } else if (effRank == wce::UnitRank::RareElite) {
        const float th = (scaleTier == 2) ? 2.6f : (scaleTier == 1 ? 2.0f : 1.7f);
        dl->AddRect(p0, p1, IM_COL32(208, 232, 255, 255), rounding, 0, th);
        if (scaleTier >= 1) {
            dl->AddRect({p0.x + 2.0f, p0.y + 2.0f}, {p1.x - 2.0f, p1.y - 2.0f}, IM_COL32(138, 202, 255, 160), std::max(1.0f, rounding - 2.0f), 0, 1.0f);
        }
        const float sr = (scaleTier == 2) ? 7.8f : (scaleTier == 1 ? 5.6f : 4.0f);
        DrawWowFourPointStar(dl, {c.x, p0.y - 0.5f}, sr, sr * 0.36f, IM_COL32(226, 242, 255, 255), IM_COL32(102, 152, 212, 245));
    } else {
        const float th = (scaleTier == 2) ? 1.8f : (scaleTier == 1 ? 1.5f : 1.1f);
        dl->AddRect(p0, p1, fallbackBorderCol, rounding, 0, th);
    }

    if (scaleTier >= 1) {
        dl->PopClipRect();
    }
}


struct HeroClassCardUi {
    std::string id;
    std::string modelKind;
    std::string nameZh;
    std::string roleTag;
    std::string resourceTag;
    std::string armorTag;
    std::string desc;
    wce::HeroClass hc = wce::HeroClass::None;
    ImVec4 color{1.0f, 1.0f, 1.0f, 1.0f};
};

// Class hall cards come from the map (extras.json hero_class_cards); built-in defaults when unauthored.
std::vector<HeroClassCardUi> BuildHeroClassCards(const wce::LoadedWmapMetadata& meta) {
    const std::vector<wce::HeroClassCardDef> defs =
        meta.heroClassCards.empty() ? wce::DefaultHeroClassCards() : meta.heroClassCards;
    std::vector<HeroClassCardUi> out;
    out.reserve(defs.size());
    for (const auto& d : defs) {
        HeroClassCardUi c;
        c.id = d.id;
        c.modelKind = d.modelKind.empty() ? d.id : d.modelKind;
        c.nameZh = d.nameZh;
        c.roleTag = d.roleTag;
        c.resourceTag = d.resourceTag;
        c.armorTag = d.armorTag;
        c.desc = d.desc;
        c.hc = wce::HeroClassFromKey(d.id);
        const wce::Color4 col = wce::ObjectDatabase::ParseHexColor(d.colorHex);
        c.color = ImVec4(col.r, col.g, col.b, 1.0f);
        out.push_back(std::move(c));
    }
    return out;
}

// ---- Client action bar / keybindings / macros (persisted to world_client_settings.json) ----
constexpr int32_t kActionBarSlotCount = 12; // WoW-style 12-slot main bar
constexpr int32_t kActionBarPageCount = 2;  // page 0 = normal, page 1 = stealth / shapeshift
constexpr int32_t kMacroSlotCount = 8;
constexpr const char* kBarMacroPrefix = "macro:";

struct ClientKeyBind {
    int32_t key = 0; // ImGuiKey value, 0 = unbound
    bool ctrl = false;
    bool alt = false;
    bool shift = false;
};

struct ClientMacro {
    std::string name;
    std::string body;
};

// 装备方案：按 EquipSlot 槽位记录物品 id（空串 = 该槽留空），一键切换给当前英雄换装。
constexpr int32_t kGearSlotCount = static_cast<int32_t>(wce::EquipSlot::Count);
struct ClientGearSet {
    std::string name;
    std::array<std::string, kGearSlotCount> items{};
};

struct ClientDisplay {
    int32_t quality = 2;         // 0 低 / 1 中 / 2 高
    bool vsync = true;
    bool fullscreen = false;
    int32_t resW = 1360;
    int32_t resH = 820;
    float mouseSensitivity = 1.0f;
    float cameraFarZ = 420.0f;   // view distance (camera far clip)
    int32_t nameplateFilter = 0; // 0 全部 / 1 仅敌方 / 2 仅友方 / 3 关闭
};

// HUD 拖拽编辑：各面板相对默认锚点的像素偏移（持久化到 world_client_settings.json）
struct ClientHudLayout {
    float playerFrameX = 0.0f, playerFrameY = 0.0f;
    float targetFrameX = 0.0f, targetFrameY = 0.0f;
    float playerBuffX = 0.0f, playerBuffY = 0.0f;
    float partyX = 0.0f, partyY = 0.0f;
    float actionBarX = 0.0f, actionBarY = 0.0f;
    float chatX = 0.0f, chatY = 0.0f;
    float minimapX = 0.0f, minimapY = 0.0f;
};

struct ClientSettings {
    std::array<std::array<std::string, kActionBarSlotCount>, kActionBarPageCount> bar{};
    std::array<ClientKeyBind, kActionBarSlotCount> binds{};
    std::array<ClientMacro, kMacroSlotCount> macros{};
    std::vector<ClientGearSet> gearSets{};
    ClientDisplay display{};
    ClientHudLayout hud{};
    bool barAutoFilled = false;

    void fillDefaultBinds() {
        static const int32_t kDefaultKeys[kActionBarSlotCount] = {
            ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5, ImGuiKey_6,
            ImGuiKey_7, ImGuiKey_8, ImGuiKey_9, ImGuiKey_0, ImGuiKey_Minus, ImGuiKey_Equal};
        for (int32_t i = 0; i < kActionBarSlotCount; ++i) binds[static_cast<std::size_t>(i)].key = kDefaultKeys[i];
    }
    bool barIsEmpty() const {
        for (const auto& page : bar)
            for (const auto& e : page)
                if (!e.empty()) return false;
        return true;
    }
};

std::filesystem::path ClientSettingsPath() {
    return std::filesystem::current_path() / "world_client_settings.json";
}

bool LoadClientSettings(ClientSettings& s, const std::filesystem::path& path) {
    s = ClientSettings{};
    s.fillDefaultBinds();
    std::ifstream in(path);
    if (!in) return false;
    nlohmann::json j;
    try { in >> j; } catch (...) { return false; }
    if (!j.is_object()) return false;
    if (j.contains("action_bar") && j["action_bar"].is_array()) {
        const auto& arr = j["action_bar"];
        for (int32_t p = 0; p < kActionBarPageCount && p < static_cast<int32_t>(arr.size()); ++p) {
            if (!arr[static_cast<std::size_t>(p)].is_array()) continue;
            const auto& page = arr[static_cast<std::size_t>(p)];
            for (int32_t i = 0; i < kActionBarSlotCount && i < static_cast<int32_t>(page.size()); ++i) {
                if (page[static_cast<std::size_t>(i)].is_string())
                    s.bar[static_cast<std::size_t>(p)][static_cast<std::size_t>(i)] = page[static_cast<std::size_t>(i)].get<std::string>();
            }
        }
    }
    if (j.contains("binds") && j["binds"].is_array()) {
        const auto& arr = j["binds"];
        for (int32_t i = 0; i < kActionBarSlotCount && i < static_cast<int32_t>(arr.size()); ++i) {
            const auto& b = arr[static_cast<std::size_t>(i)];
            if (!b.is_object()) continue;
            auto& dst = s.binds[static_cast<std::size_t>(i)];
            dst.key = b.value("key", dst.key);
            dst.ctrl = b.value("ctrl", false);
            dst.alt = b.value("alt", false);
            dst.shift = b.value("shift", false);
        }
    }
    if (j.contains("macros") && j["macros"].is_array()) {
        const auto& arr = j["macros"];
        for (int32_t i = 0; i < kMacroSlotCount && i < static_cast<int32_t>(arr.size()); ++i) {
            const auto& m = arr[static_cast<std::size_t>(i)];
            if (!m.is_object()) continue;
            s.macros[static_cast<std::size_t>(i)].name = m.value("name", std::string{});
            s.macros[static_cast<std::size_t>(i)].body = m.value("body", std::string{});
        }
    }
    if (j.contains("gear_sets") && j["gear_sets"].is_array()) {
        for (const auto& g : j["gear_sets"]) {
            if (!g.is_object()) continue;
            ClientGearSet set;
            set.name = g.value("name", std::string{});
            if (g.contains("items") && g["items"].is_array()) {
                const auto& arr = g["items"];
                for (int32_t i = 0; i < kGearSlotCount && i < static_cast<int32_t>(arr.size()); ++i) {
                    if (arr[static_cast<std::size_t>(i)].is_string())
                        set.items[static_cast<std::size_t>(i)] = arr[static_cast<std::size_t>(i)].get<std::string>();
                }
            }
            if (!set.name.empty()) s.gearSets.push_back(std::move(set));
        }
    }
    if (j.contains("display") && j["display"].is_object()) {
        const auto& d = j["display"];
        s.display.quality = d.value("quality", s.display.quality);
        s.display.vsync = d.value("vsync", s.display.vsync);
        s.display.fullscreen = d.value("fullscreen", s.display.fullscreen);
        s.display.resW = d.value("res_w", s.display.resW);
        s.display.resH = d.value("res_h", s.display.resH);
        s.display.mouseSensitivity = d.value("mouse_sensitivity", s.display.mouseSensitivity);
        s.display.cameraFarZ = d.value("camera_far_z", s.display.cameraFarZ);
        s.display.nameplateFilter = d.value("nameplate_filter", s.display.nameplateFilter);
    }
    if (j.contains("hud_layout") && j["hud_layout"].is_object()) {
        const auto& h = j["hud_layout"];
        auto readPair = [&](const char* key, float& x, float& y) {
            if (!h.contains(key)) return;
            const auto& arr = h[key];
            if (!arr.is_array() || arr.size() < 2) return;
            if (arr[0].is_number() && arr[1].is_number()) {
                x = arr[0].get<float>();
                y = arr[1].get<float>();
            }
        };
        readPair("player_frame", s.hud.playerFrameX, s.hud.playerFrameY);
        readPair("target_frame", s.hud.targetFrameX, s.hud.targetFrameY);
        readPair("player_buff", s.hud.playerBuffX, s.hud.playerBuffY);
        readPair("party", s.hud.partyX, s.hud.partyY);
        readPair("action_bar", s.hud.actionBarX, s.hud.actionBarY);
        readPair("chat", s.hud.chatX, s.hud.chatY);
        readPair("minimap", s.hud.minimapX, s.hud.minimapY);
    }
    s.barAutoFilled = true; // a loaded file is authoritative: never auto-fill over the user's layout
    return true;
}

bool SaveClientSettings(const ClientSettings& s, const std::filesystem::path& path) {
    nlohmann::json j;
    j["action_bar"] = nlohmann::json::array();
    for (int32_t p = 0; p < kActionBarPageCount; ++p) {
        nlohmann::json page = nlohmann::json::array();
        for (int32_t i = 0; i < kActionBarSlotCount; ++i)
            page.push_back(s.bar[static_cast<std::size_t>(p)][static_cast<std::size_t>(i)]);
        j["action_bar"].push_back(std::move(page));
    }
    j["binds"] = nlohmann::json::array();
    for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
        const auto& b = s.binds[static_cast<std::size_t>(i)];
        j["binds"].push_back({{"key", b.key}, {"ctrl", b.ctrl}, {"alt", b.alt}, {"shift", b.shift}});
    }
    j["macros"] = nlohmann::json::array();
    for (int32_t i = 0; i < kMacroSlotCount; ++i) {
        const auto& m = s.macros[static_cast<std::size_t>(i)];
        j["macros"].push_back({{"name", m.name}, {"body", m.body}});
    }
    j["gear_sets"] = nlohmann::json::array();
    for (const auto& g : s.gearSets) {
        nlohmann::json items = nlohmann::json::array();
        for (int32_t i = 0; i < kGearSlotCount; ++i) items.push_back(g.items[static_cast<std::size_t>(i)]);
        j["gear_sets"].push_back({{"name", g.name}, {"items", std::move(items)}});
    }
    j["display"] = {{"quality", s.display.quality},
                    {"vsync", s.display.vsync},
                    {"fullscreen", s.display.fullscreen},
                    {"res_w", s.display.resW},
                    {"res_h", s.display.resH},
                    {"mouse_sensitivity", s.display.mouseSensitivity},
                    {"camera_far_z", s.display.cameraFarZ},
                    {"nameplate_filter", s.display.nameplateFilter}};
    j["hud_layout"] = {{"player_frame", {s.hud.playerFrameX, s.hud.playerFrameY}},
                       {"target_frame", {s.hud.targetFrameX, s.hud.targetFrameY}},
                       {"player_buff", {s.hud.playerBuffX, s.hud.playerBuffY}},
                       {"party", {s.hud.partyX, s.hud.partyY}},
                       {"action_bar", {s.hud.actionBarX, s.hud.actionBarY}},
                       {"chat", {s.hud.chatX, s.hud.chatY}},
                       {"minimap", {s.hud.minimapX, s.hud.minimapY}}};
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << j.dump(2);
    return out.good();
}

std::string KeyBindLabel(const ClientKeyBind& b) {
    if (b.key == 0) return {};
    std::string s;
    if (b.ctrl) s += "Ctrl+";
    if (b.alt) s += "Alt+";
    if (b.shift) s += "Shift+";
    const char* name = ImGui::GetKeyName(static_cast<ImGuiKey>(b.key));
    s += (name && *name) ? name : "?";
    return s;
}

// Normalized ability/macro name match used by macro /cast lookups (case-insensitive, ignores spaces).
std::string LowerNoSpace(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == ' ' || c == '\t') continue;
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    using namespace wce;

    // Strip [--backend <name>] so the positional map / --campaign arguments keep their meaning.
    const rhi::Backend backend = rhi::ResolveBackendFromArgs(argc, argv);
    std::vector<char*> filteredArgv(static_cast<std::size_t>(argc) + 1, nullptr);
    argc = rhi::FilterBackendArgs(argc, argv, filteredArgv.data());
    argv = filteredArgv.data();

#ifdef _WIN32
    NativeBootSplash splash;
    splash.start();
    splash.update(0.02f, "正在启动游戏引擎...");
#endif

    if (!glfwInit()) return 1;
    if (backend == rhi::Backend::OpenGL) {
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    } else {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    }

    // Keep the window hidden until the first startup-progress frame is ready, so Windows
    // never shows a blank white client area while shaders, art packs and maps are loading.
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    GLFWwindow* window = glfwCreateWindow(1360, 820, "艾泽拉斯英雄殿堂 — WCE 魔兽风格客户端", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }
#ifdef _WIN32
    ApplyEmbeddedWindowIcon(window, 101);
#endif
    if (backend == rhi::Backend::OpenGL) {
        glfwMakeContextCurrent(window);
        glfwSwapInterval(1);
    }

    // WoW-style context cursors: crosshair over hostile units, hand over friendly NPCs / loot.
    GLFWcursor* curArrow     = glfwCreateStandardCursor(GLFW_ARROW_CURSOR);
    GLFWcursor* curCrosshair = glfwCreateStandardCursor(GLFW_CROSSHAIR_CURSOR);
    GLFWcursor* curHand      = glfwCreateStandardCursor(GLFW_HAND_CURSOR);
    if (curArrow) glfwSetCursor(window, curArrow);

#ifdef _WIN32
    // 中文输入法会把 WASD 等游戏按键截获为拼音候选（VK_PROCESSKEY），glfwGetKey 读不到按键。
    // 默认解除窗口的 IME 关联；仅当 ImGui 文本框获得焦点时临时恢复，聊天/搜索仍可输入中文。
    HWND gameHwnd = glfwGetWin32Window(window);
    HIMC savedImc = gameHwnd ? ImmAssociateContext(gameHwnd, nullptr) : nullptr;
    bool imeEnabled = false;
#endif

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ApplyWarcraftTheme();
    SetupChineseFontIfAvailable();

    // Creates the selected backend's swapchain and its matching ImGui renderer + GLFW backend.
#ifdef _WIN32
    splash.update(0.03f, "正在初始化窗口与图形设备...");
#endif
    std::unique_ptr<rhi::IRenderDevice> device = rhi::CreateRenderDevice(backend);
    if (!device || !device->init(window, 1360, 820)) {
        if (device) device->shutdown();
        device.reset();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 2;
    }

    BootProgressScreen boot;
    boot.window = window;
    boot.device = device.get();
    auto reportBoot = [&](float p, const char* stage) {
#ifdef _WIN32
        splash.update(p, stage);
#endif
        boot.present(p, stage);
    };
    reportBoot(0.04f, "正在初始化渲染器与着色器...");

    SceneRenderer renderer;
    if (!renderer.initialize(device.get())) {
        device->shutdown();
        device.reset();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 2;
    }
    Logger::Instance().info("客户端", "渲染后端: {}", device->backendLabel());
    reportBoot(0.10f, "渲染器就绪，正在准备地图数据...");

    std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    std::filesystem::path wmapPath;
    bool isHdShowcase = false;
    std::string campaignTitle;
    std::filesystem::path campaignFile;
    CampaignDef activeCampaign;
    bool campaignActive = false;
    int campaignChapter = 0;
    const CampaignMapEntry* campaignEntry = nullptr;
    std::filesystem::path campaignCarryPath;
    bool campaignCarriedHero = false;
    std::string campaignCarryItemsText;
    WmapArchive mapArchive;
    bool mapArchiveLoaded = false;
    if (argc >= 2 && std::string_view(argv[1]) == "--campaign") {
        if (argc < 3) {
            Logger::Instance().error("客户端", "用法: GameClient --campaign <campaign.json> [章节序号]");
            glfwDestroyWindow(window);
            glfwTerminate();
            return 4;
        }
        campaignFile = argv[2];
        std::string campaignErr;
        if (!LoadCampaignJson(activeCampaign, campaignFile, &campaignErr)) {
            Logger::Instance().error("客户端", "载入战役 {} 失败: {}", campaignFile.string(), campaignErr);
            glfwDestroyWindow(window);
            glfwTerminate();
            return 4;
        }
        campaignChapter = activeCampaign.startMapIndex;
        if (argc >= 4) {
            try { campaignChapter = std::stoi(argv[3]); } catch (...) { campaignChapter = activeCampaign.startMapIndex; }
        }
        if (!activeCampaign.allowMapJump && campaignChapter != activeCampaign.startMapIndex) {
            Logger::Instance().warn("战役", "该战役未允许跳章，已回到起始章节 {}", activeCampaign.startMapIndex + 1);
            campaignChapter = activeCampaign.startMapIndex;
        }
        if (campaignChapter < 0 || campaignChapter >= static_cast<int>(activeCampaign.maps.size())) {
            Logger::Instance().error("客户端", "战役 {} 章节序号越界: {}", activeCampaign.name, campaignChapter);
            glfwDestroyWindow(window);
            glfwTerminate();
            return 4;
        }
        const auto& entry = activeCampaign.maps[static_cast<std::size_t>(campaignChapter)];
        campaignEntry = &entry;
        campaignCarryPath = campaignFile.parent_path() / (campaignFile.stem().string() + ".carry.wsave");
        wmapPath = campaignFile.parent_path() / entry.path;
        campaignTitle = std::format("{} — {} ({}/{})", activeCampaign.name, entry.name, campaignChapter + 1, activeCampaign.maps.size());
        glfwSetWindowTitle(window, campaignTitle.c_str());
        campaignActive = true;
    } else if (argc >= 2 && std::string_view(argv[1]) == "--td") {
        wmapPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_bastion_td.wmap";
        auto demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
        MapPacker::PackToWmap(demo, wmapPath);
    } else if (argc >= 2 && std::string_view(argv[1]) != "--hd-demo" && std::string_view(argv[1]) != "--rebuild-demo") {
        wmapPath = argv[1];
    } else {
        isHdShowcase = true;
        wmapPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_hd_showcase.wmap";
        bool forceRebuild = (argc >= 2 && std::string_view(argv[1]) == "--rebuild-demo");
        bool needPack = forceRebuild || !std::filesystem::exists(wmapPath);
        if (!needPack) {
            // Single-load cache check: keep the loaded archive to reuse for Sim, Terrain textures, and WAVs!
            if (mapArchive.loadFromFile(wmapPath, true, nullptr)) {
                auto mf = mapArchive.getTextFile("manifest.json");
                if (!mf || mf->find("\"map_width\": 720") == std::string::npos ||
                    mf->find("\"hd_world_rev\": 7") == std::string::npos) {
                    needPack = true;
                    mapArchive = WmapArchive{};
                } else {
                    mapArchiveLoaded = true;
                }
            } else {
                needPack = true;
            }
        }
        if (needPack) {
            auto hdDemo = MapProject::CreateHdShowcaseDemoMap(schemaDir);
            MapPacker::PackToWmap(hdDemo, wmapPath);
        }
    }

    SimWorld sim;
    LoadedWmapMetadata meta;
    std::string loadErr;
    reportBoot(0.56f, "正在载入地图与单位数据...");
    if (!mapArchiveLoaded) {
        if (!mapArchive.loadFromFile(wmapPath, true, &loadErr)) {
            Logger::Instance().error("客户端", "加载 {} 失败: {}", wmapPath.string(), loadErr);
            renderer.shutdown();
            device->shutdown();
            device.reset();
            ImGui::DestroyContext();
            glfwDestroyWindow(window);
            glfwTerminate();
            return 3;
        }
        mapArchiveLoaded = true;
    }
    if (!MapPacker::LoadWmapIntoSim(mapArchive, sim, &meta, &loadErr)) {
        Logger::Instance().error("客户端", "加载 {} 失败: {}", wmapPath.string(), loadErr);
        renderer.shutdown();
        device->shutdown();
        device.reset();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 3;
    }
    // Mount HD Art Pack according to map-authored dependency (empty = default assets/wce_hd_art.wmap, "none" = disabled).
    {
        const std::filesystem::path defaultHdArtPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "wce_hd_art.wmap";
        if (meta.hdArtPackPath == "none") {
            Logger::Instance().info("客户端", "地图声明禁用高清美术包 (hd_art_pack_path=none)");
        } else {
            std::filesystem::path resolvedHdPath;
            if (meta.hdArtPackPath.empty()) {
                resolvedHdPath = defaultHdArtPath;
            } else {
                const std::filesystem::path raw(meta.hdArtPackPath);
                if (raw.is_absolute() && std::filesystem::exists(raw)) {
                    resolvedHdPath = raw;
                } else if (std::filesystem::exists(wmapPath.parent_path() / raw)) {
                    resolvedHdPath = wmapPath.parent_path() / raw;
                } else if (std::filesystem::exists(std::filesystem::path(WCE_SOURCE_DIR) / raw)) {
                    resolvedHdPath = std::filesystem::path(WCE_SOURCE_DIR) / raw;
                } else {
                    Logger::Instance().warn("客户端", "地图声明的高清美术包不存在 ({})，回退默认高清美术包", meta.hdArtPackPath);
                    resolvedHdPath = defaultHdArtPath;
                }
            }
            if (!resolvedHdPath.empty() && std::filesystem::exists(resolvedHdPath)) {
                reportBoot(0.68f, "正在加载高清美术资源...");
                std::string hdErr;
                if (renderer.loadHdArtPack(resolvedHdPath, &hdErr)) {
                    Logger::Instance().info("客户端", "已加载高清美术包: {}", resolvedHdPath.filename().string());
                } else {
                    Logger::Instance().warn("客户端", "加载高清美术包失败 ({})，回退内置几何体", hdErr);
                }
            }
        }
    }
    sim.startGame();
    if (auto mf = mapArchive.getTextFile("manifest.json")) {
        std::string customMmImage;
        try {
            customMmImage = nlohmann::json::parse(*mf).value("minimap_image", std::string{});
        } catch (...) {}
        std::replace(customMmImage.begin(), customMmImage.end(), '\\', '/');
        if (!customMmImage.empty()) {
            if (auto bytes = mapArchive.getFile(customMmImage)) {
                RgbaImage img;
                if (HdArtPack::DecodeImageFromMemory(*bytes, img) && img.valid()) {
                    renderer.setCustomMinimapBaseRgba(img.pixels, img.width, img.height);
                    Logger::Instance().info("客户端", "已应用自定义小地图底图: {}", customMmImage);
                } else {
                    Logger::Instance().warn("客户端", "自定义小地图底图解码失败: {}", customMmImage);
                }
            }
        }
    }
    reportBoot(0.78f, "世界数据已载入，正在加载地形材质...");
    const std::vector<HeroClassCardUi> heroClassCards = BuildHeroClassCards(meta);
    // P1 5 人联机：本地玩家编号 (单人 = 1；联机大厅填写的 1..5)。所有“我的单位/友方/镜头/选择”判定都以它为准。
    int32_t localPlayerId = 1;
    auto isFriendlyOwner = [&](int32_t owner) -> bool {
        return owner == 0 || owner == localPlayerId || sim.areAllies(localPlayerId, owner);
    };

    // Map-local custom terrain material packs (textures/terrain/<set>/**) live in the .wmap.
    {
        if (!renderer.loadTerrainTexturesFromArchive(mapArchive)) {
            Logger::Instance().warn("客户端", "加载地图自定义地形材质失败");
        }
        reportBoot(0.88f, "正在生成地形与载入画面...");
    }

    // 先推进 1 个初始 Tick 以触发 OnMapInit（发放初始金币/木材等），再清空地图预生成的全部职业英雄，等待玩家在英雄殿堂单选首发职业
    sim.stepTick();
    Vec2 initialHeroSpawnPos{sim.terrain().worldWidth() * 0.5f, sim.terrain().worldHeight() * 0.5f};
    if (!meta.playerSlots.empty()) {
        const auto& slot0 = meta.playerSlots.front();
        const bool inBounds = slot0.startPos.x > 0.0f && slot0.startPos.y > 0.0f &&
                              slot0.startPos.x < sim.terrain().worldWidth() &&
                              slot0.startPos.y < sim.terrain().worldHeight();
        if (slot0.active && inBounds) initialHeroSpawnPos = slot0.startPos;
    }
    if (meta.rules.forceClassHall) {
        std::vector<EntityHandle> preHeroes;
        for (EntityHandle h : sim.allAliveUnits()) {
            if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == localPlayerId) {
                if (!isHdShowcase && preHeroes.empty()) initialHeroSpawnPos = iv->pos;
                preHeroes.push_back(h);
            }
        }
        for (EntityHandle h : preHeroes) sim.removeUnit(h);
    } else {
        // Map-authored heroes are kept: start on the first one instead of the map centre.
        for (EntityHandle h : sim.allAliveUnits()) {
            if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == localPlayerId) {
                initialHeroSpawnPos = iv->pos;
                break;
            }
        }
    }
    // Campaign chapter N>1: restore the carried hero from the previous chapter before the
    // playable-rect clamp and camera setup so the player resumes with level/items intact.
    if (campaignActive && campaignChapter > 0 && campaignEntry) {
        std::ifstream carryIn(campaignCarryPath, std::ios::binary);
        if (carryIn) {
            std::ostringstream oss;
            oss << carryIn.rdbuf();
            const std::string carryText = oss.str();
            if (campaignEntry->carryHeroes) {
                std::string carryErr;
                if (sim.loadRpgStateJson(carryText, 1, &carryErr, campaignEntry->carryItems)) {
                    campaignCarriedHero = true;
                    if (!activeCampaign.carryHeroLevel) {
                        for (EntityHandle h : sim.allAliveUnits()) {
                            auto iv = sim.inspectUnit(h);
                            if (iv && iv->isHero && iv->owner == localPlayerId) sim.resetHeroLevel(h);
                        }
                    }
                    EntityHandle mh = sim.getMainHero(localPlayerId);
                    if (auto iv = sim.inspectUnit(mh); iv && iv->owner == localPlayerId) {
                        initialHeroSpawnPos = iv->pos;
                    }
                } else {
                    Logger::Instance().warn("战役", "读取跨图英雄状态失败: {}", carryErr);
                }
            } else if (campaignEntry->carryItems) {
                // Items travel independently of the hero: keep the saved loadout and apply it
                // after the player picks a fresh hero below.
                campaignCarryItemsText = carryText;
            }
            if (!campaignEntry->carryVariables.empty()) {
                std::string varErr;
                if (!sim.loadCampaignVariablesJson(carryText, campaignEntry->carryVariables, &varErr)) {
                    Logger::Instance().warn("战役", "读取跨图变量失败: {}", varErr);
                }
            }
        } else if (campaignEntry->carryHeroes || campaignEntry->carryItems) {
            Logger::Instance().warn("战役", "未找到跨图存档 {}，本章使用默认英雄", campaignCarryPath.string());
        }
    }
    // Keep the initial hero inside the map-authored playable rectangle.
    if (meta.playableRect.maxX - meta.playableRect.minX > 1.0f &&
        meta.playableRect.maxY - meta.playableRect.minY > 1.0f) {
        initialHeroSpawnPos.x = std::clamp(initialHeroSpawnPos.x,
                                           meta.playableRect.minX + 0.5f, meta.playableRect.maxX - 0.5f);
        initialHeroSpawnPos.y = std::clamp(initialHeroSpawnPos.y,
                                           meta.playableRect.minY + 0.5f, meta.playableRect.maxY - 0.5f);
    }
    // Carried hero starts at this chapter's entry point rather than the previous map coordinate.
    if (campaignCarriedHero) {
        EntityHandle mainH = sim.getMainHero(localPlayerId);
        if (mainH.valid()) sim.setUnitPosition(mainH, initialHeroSpawnPos);
        int offsetIdx = 0;
        for (EntityHandle h : sim.allAliveUnits()) {
            if (h == mainH) continue;
            auto iv = sim.inspectUnit(h);
            if (iv && iv->isHero && iv->owner == localPlayerId) {
                const float dx = static_cast<float>((offsetIdx % 3) - 1) * 2.5f;
                const float dy = -2.5f - static_cast<float>(offsetIdx / 3) * 2.5f;
                sim.setUnitPosition(h, {initialHeroSpawnPos.x + dx, initialHeroSpawnPos.y + dy});
                ++offsetIdx;
            }
        }
    }
    renderer.uploadTerrain(sim.terrain());
    reportBoot(0.92f, "地形已上传，正在准备载入画面...");
    uint64_t loadingImageTex = 0;
    int32_t loadingImageW = 0, loadingImageH = 0;
    if (!meta.loadingScreenImageBytes.empty()) {
        RgbaImage img;
        if (HdArtPack::DecodeImageFromMemory(meta.loadingScreenImageBytes, img) && img.valid()) {
            loadingImageTex = renderer.createUiTexture(img);
            loadingImageW = img.width;
            loadingImageH = img.height;
        } else {
            Logger::Instance().warn("客户端", "载入画面背景图解码失败: {}", meta.loadingScreenImage);
        }
    } else if (meta.minimapSize > 0 && meta.minimapBytes.size() == static_cast<std::size_t>(meta.minimapSize) * static_cast<std::size_t>(meta.minimapSize) * 4u) {
        // No authored loading art: use the offline minimap preview generated by the packer.
        RgbaImage mm;
        mm.width = meta.minimapSize;
        mm.height = meta.minimapSize;
        mm.pixels = meta.minimapBytes;
        loadingImageTex = renderer.createUiTexture(mm);
        loadingImageW = mm.width;
        loadingImageH = mm.height;
    }
    // Campaign-level fallback loading backdrop (used when the map itself has no loading art or minimap).
    bool usingCampaignLoadingImage = false;
    if (loadingImageTex == 0 && campaignActive && !activeCampaign.loadingImage.empty()) {
        std::filesystem::path p(activeCampaign.loadingImage);
        if (p.is_relative() && !campaignFile.empty()) {
            std::filesystem::path rel = campaignFile.parent_path() / p;
            if (std::filesystem::exists(rel)) p = rel;
        }
        bool decoded = false;
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) {
            std::ifstream in(p, std::ios::binary | std::ios::ate);
            if (in.good()) {
                const std::streamsize sz = in.tellg();
                in.seekg(0, std::ios::beg);
                if (sz > 0 && sz < 64 * 1024 * 1024) {
                    std::vector<uint8_t> bytes(static_cast<std::size_t>(sz));
                    if (in.read(reinterpret_cast<char*>(bytes.data()), sz)) {
                        RgbaImage img;
                        if (HdArtPack::DecodeImageFromMemory(bytes, img) && img.valid()) {
                            loadingImageTex = renderer.createUiTexture(img);
                            loadingImageW = img.width;
                            loadingImageH = img.height;
                            decoded = true;
                        }
                    }
                }
            }
        }
        if (!decoded) {
            uint64_t tex = renderer.getHdUiTexture(activeCampaign.loadingImage);
            if (tex != 0) {
                loadingImageTex = tex;
                loadingImageW = 1920;
                loadingImageH = 1080;
            }
        }
        usingCampaignLoadingImage = (loadingImageTex != 0);
    }

    RtsCamera camera;
    float camBoundMinX = 0.0f, camBoundMinY = 0.0f;
    float camBoundMaxX = sim.terrain().worldWidth();
    float camBoundMaxY = sim.terrain().worldHeight();
    if (meta.cameraBounds.maxX > meta.cameraBounds.minX && meta.cameraBounds.maxY > meta.cameraBounds.minY) {
        camBoundMinX = meta.cameraBounds.minX;
        camBoundMinY = meta.cameraBounds.minY;
        camBoundMaxX = meta.cameraBounds.maxX;
        camBoundMaxY = meta.cameraBounds.maxY;
    }
    camera.setWorldBounds(camBoundMinX, camBoundMinY, camBoundMaxX, camBoundMaxY);
    // Default to WoW-style Third-Person over-the-shoulder view (WASD + Space Jump + RMB/LMB camera!)
    camera.target = {initialHeroSpawnPos.x, 0.0f, initialHeroSpawnPos.y};
    camera.thirdPersonDistance = meta.rules.cameraThirdPersonDistance;
    camera.setMode(CameraFollowMode::ThirdPersonFollow);

    std::set<EntityHandle> selectedUnits;
    EntityHandle lockedTarget = kInvalidEntity;
    EntityHandle focusTarget = kInvalidEntity;
    EntityHandle uiMouseoverPrev = kInvalidEntity;
    EntityHandle uiMouseoverThisFrame = kInvalidEntity;
    enum class WorldHoverCursor : uint8_t { None, Enemy, Friendly, Loot };
    WorldHoverCursor worldHoverCursor = WorldHoverCursor::None;
    WorldHoverCursor prevWorldHoverCursor = WorldHoverCursor::None;
    // Client-side action bar / keybinds / macros (persisted to world_client_settings.json)
    ClientSettings clientSettings;
    LoadClientSettings(clientSettings, ClientSettingsPath());
    // Apply the persisted window mode (vsync / fullscreen / resolution) right after the window exists.
    {
        const auto& dsp = clientSettings.display;
        device->setVSync(dsp.vsync);
        if (dsp.fullscreen) {
            if (GLFWmonitor* mon = glfwGetPrimaryMonitor()) {
                if (const GLFWvidmode* mode = glfwGetVideoMode(mon))
                    glfwSetWindowMonitor(window, mon, 0, 0, mode->width, mode->height, mode->refreshRate);
            }
        } else if (dsp.resW >= 640 && dsp.resH >= 480) {
            glfwSetWindowSize(window, dsp.resW, dsp.resH);
        }
    }
    bool clientSettingsDirty = false;
    int32_t actionBarPage = 0;       // active bar page (auto-switches on stealth / shapeshift)
    uint64_t actionBarHeroKey = 0;   // selected hero that currently owns bar[0] contents (0 = none)
    std::unordered_map<uint64_t, std::array<std::string, kActionBarSlotCount>> actionBarByHero{};
    std::unordered_map<uint64_t, std::set<std::string>> knownAbilitiesByHero{};
    bool showMacroPopup = false;
    bool showKeybindPopup = false;
    int32_t keybindCaptureSlot = -1; // bar slot waiting for a key press
    int32_t macroEditIndex = 0;
    int32_t macroSyncedIdx = -1;
    char macroNameBuf[48] = {};
    char macroBodyBuf[512] = {};
    bool showGearSetPopup = false;
    int32_t gearSetSelectedIdx = -1;
    char gearSetNameBuf[48] = {};
    // HUD 拖拽编辑（F12）：编辑模式下叠加一层拖拽手柄，偏移写入 clientSettings.hud
    bool hudEditMode = false;
    struct HudHandleRect {
        const char* label = "";
        ImVec2 pos{0.0f, 0.0f};
        ImVec2 size{0.0f, 0.0f};
        float* dx = nullptr;
        float* dy = nullptr;
    };
    std::vector<HudHandleRect> hudHandleRects;
    bool suppressAutoTarget = false;
    if (campaignCarriedHero) {
        for (EntityHandle h : sim.allAliveUnits()) {
            auto iv = sim.inspectUnit(h);
            if (iv && iv->isHero && iv->owner == localPlayerId) { selectedUnits.insert(h); break; }
        }
    }
    float loadingScreenRemain = (meta.loadingScreenText.empty() && meta.loadingScreenImageBytes.empty() && meta.minimapBytes.empty() && !usingCampaignLoadingImage) ? 0.0f : 2.8f;

    SceneRenderOptions renderOpts;
    renderOpts.showGrid = false;
    renderOpts.showRegions = false;
    renderOpts.enableFogOfWar = meta.rules.enableFogOfWar;
    renderOpts.showColliders = false;
    renderOpts.showSkeletonJoints = false;
    renderOpts.tileset = sim.terrain().environment().tileset;
    renderOpts.cliffType = sim.terrain().environment().cliffType;
    renderOpts.terrainRoughness = sim.terrain().environment().terrainRoughness;
    renderOpts.terrainNormalStrength = sim.terrain().environment().terrainNormalStrength;
    renderOpts.tilesetTextureSets = sim.terrain().environment().tilesetTextureSets;
    // 画质预设：低 = 关 HD/阴影/顿帧/刀光；中 = HD 美术开、后处理关；高 = 全开
    auto applyQualityPreset = [&](int32_t q) {
        const bool low = (q <= 0);
        const bool high = (q >= 2);
        renderOpts.useHdArt = renderer.hasHdArtPack() && !low;
        renderOpts.enableShadows = !low;
        renderOpts.enablePostProcessing = high;
        renderOpts.enableHitStop = !low;
        renderOpts.enableWeaponSwingArcs = !low;
    };
    applyQualityPreset(clientSettings.display.quality);
    camera.farZ = std::clamp(clientSettings.display.cameraFarZ, 150.0f, 900.0f);
    std::vector<SceneRenderOptions::GroundClickMarkerFx> clickMarkers;
    auto spawnClickMarker = [&clickMarkers](Vec2 pos, Color4 col, float radius = 0.95f) {
        SceneRenderOptions::GroundClickMarkerFx m;
        m.pos = pos;
        m.color = col;
        m.radius = radius;
        m.age = 0.0f;
        m.lifetime = 0.55f;
        clickMarkers.push_back(m);
    };

    bool draggingBox = false;
    Vec2 dragStart{0, 0}, dragEnd{0, 0};
    int pendingCastSlot = -1;
    bool pendingAttack = false; // 普通攻击瞄准模式：左键点敌人=锁定攻击，点地面=攻击移动
    bool showTalentPopup = false;
    bool showEquipPopup = false;
    bool showBagPopup = false;
    WowBagWindowState bagWindowState;
    WowCharacterSheetState charSheetState;
    WowDialogueWindowState dialogueWindowState;
    WowDungeonFinderState dungeonFinderState;
    WowQuestLogState questLogState;
    WowRtsCommandState rtsCommandState;
    WowShopWindowState shopWindowState;
    WowEnchanterWindowState enchanterWindowState;
    WowSpellbookState spellbookState;
    WowTalentTreeState talentTreeState;
    bool showReputationPopup = false;
    bool showMountPopup = false;
    bool showGlyphPopup = false;
    WowProgressionWindowState progressionWindowState;
    float uiAnimTimeSec = 0.0f;
    // Cast-bar feedback: client-side pushback / interrupt detection (red flash) for the hero cast bar.
    std::string prevCastAbilityId;
    float prevCastElapsedSec = 0.0f;
    float prevCastTotalSec = 0.0f;
    float castFlashTimer = 0.0f;
    bool showSkillPopup = false;
    bool showShopPopup = false;
    bool showEnchanterPopup = false;
    bool showQuestPopup = false;
    bool showCombatLogPanel = false;
    bool showCombatStatsPanel = false;
    float combatStatsStartSec_ = 0.0f;
    bool showNetLobby = false;
    bool showWorldMap = false;
    bool showRtsPopup = false;
    bool showDungeonPopup = false;
    bool showPvpPopup = false;
    WowPvpWindowState pvpWindowState;
    bool showSystemMenu = false;
    bool showPartyStrip = true;
    bool showClassSelectModal = !campaignCarriedHero && meta.rules.forceClassHall;
    bool isInitialClassPick = !campaignCarriedHero && meta.rules.forceClassHall;
    int selectedClassIdx = 0;
    bool multiHeroMode = false;
    std::vector<int> draftCompanionClasses{1, 0}; // 默认组队草稿：牧师 + 法师
    CompanionStance globalCompanionStance = CompanionStance::FollowAssist;
    bool syncPartyDraftOnOpen = false;
    float camMoveTimer = 0.0f;
    bool wasDirectMoving = false;
    bool autoRunActive = false;
    bool rmbOrbitDragged = false;
    bool lmbOrbitDragged = false;
    enum class CamMouseDragKind : uint8_t { None = 0, LmbOrbit, RmbTurn, MmbOrbit };
    struct WowMouseLookState {
        bool prevLmb = false;
        bool prevRmb = false;
        bool prevMmb = false;
        bool lmbDownWorld = false;
        bool rmbDownWorld = false;
        bool mmbDownWorld = false;
        double lmbDownX = 0.0, lmbDownY = 0.0;
        double rmbDownX = 0.0, rmbDownY = 0.0;
        double mmbDownX = 0.0, mmbDownY = 0.0;
        CamMouseDragKind activeDrag = CamMouseDragKind::None;
        bool cursorLocked = false;
        double lockAnchorX = 0.0, lockAnchorY = 0.0;
        double lastCursorX = 0.0, lastCursorY = 0.0;
        bool skipFirstLockedDelta = false;
        float sensitivity = 1.0f;
    } mouseLook;
    mouseLook.sensitivity = std::clamp(clientSettings.display.mouseSensitivity, 0.35f, 2.50f);
    auto unlockMouseLook = [&]() {
        if (mouseLook.cursorLocked) {
            if (glfwRawMouseMotionSupported()) {
                glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION, GLFW_FALSE);
            }
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            glfwSetCursorPos(window, mouseLook.lockAnchorX, mouseLook.lockAnchorY);
            mouseLook.cursorLocked = false;
        }
        mouseLook.activeDrag = CamMouseDragKind::None;
        mouseLook.skipFirstLockedDelta = false;
    };
    auto lockMouseLook = [&](CamMouseDragKind kind, double anchorX, double anchorY) {
        mouseLook.activeDrag = kind;
        if (!mouseLook.cursorLocked) {
            mouseLook.lockAnchorX = anchorX;
            mouseLook.lockAnchorY = anchorY;
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            if (glfwRawMouseMotionSupported()) {
                glfwSetInputMode(window, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
            }
            glfwGetCursorPos(window, &mouseLook.lastCursorX, &mouseLook.lastCursorY);
            mouseLook.cursorLocked = true;
            mouseLook.skipFirstLockedDelta = true;
        }
    };
    uint32_t lastTerrainRev = sim.terrainRevision();
    std::string pendingBuildProto;
    float simSpeedMult = 1.0f;
    reportBoot(0.95f, "正在初始化音频引擎...");
    AudioEngine audio;
    audio.initialize(true);
    auto playUnitVoiceCue = [&](EntityHandle h, const char* cue) {
        auto iv = sim.inspectUnit(h);
        if (!iv) return;
        const auto* proto = sim.objectDB().getUnitById(ProtoId(iv->protoId));
        if (!proto || proto->voiceSet.empty()) return;
        const std::string clip = std::format("voice.{}.{}", proto->voiceSet, cue);
        if (audio.hasClip(clip)) audio.playSfx(clip, 0.78f);
    };
    // Load WAV clips in priority order (later archives override earlier ones):
    //   1) global HD art pack (wce_hd_art.wmap) audio/bgm/*.wav and imported/*.wav, so shared BGM tracks
    //      like town_peace / battle_epic play even when the map .wmap itself packs no wav files;
    //   2) loose disk fallback assets/audio/bgm/*.wav for tracks not yet registered from the art pack;
    //   3) map .wmap audio/bgm/*.wav and imported/*.wav (map-local custom tracks / overrides win).
    // BGM loops register under the bare track stem id referenced by bgm_zones / RenderSnapshot::activeBgmTrack.
    {
        auto loadWavEntries = [&](const WmapArchive& arch, const std::string& sourceName) {
            int bgmLoaded = 0;
            for (const auto& [vp, entry] : arch.entries()) {
                if (vp.starts_with("imported/") && vp.ends_with(".wav")) {
                    std::string clipId = "custom." + std::filesystem::path(vp).stem().string();
                    audio.loadWavFromMemory(clipId, entry.data);
                } else if (vp.starts_with("audio/bgm/") && vp.ends_with(".wav")) {
                    std::string clipId = std::filesystem::path(vp).stem().string();
                    if (audio.loadWavFromMemory(clipId, entry.data)) {
                        ++bgmLoaded;
                    } else {
                        Logger::Instance().warn("客户端", "BGM WAV 解码失败: {} ({})", vp, sourceName);
                    }
                }
            }
            return bgmLoaded;
        };

        if (renderer.hdArtPack().isLoaded()) {
            const int n = loadWavEntries(renderer.hdArtPack().archive(), "wce_hd_art.wmap");
            if (n > 0) Logger::Instance().info("客户端", "已从高清美术包加载 {} 首 BGM 曲目", n);
        }

        const auto looseBgmDir = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "audio" / "bgm";
        std::error_code bgmEc;
        if (std::filesystem::is_directory(looseBgmDir, bgmEc)) {
            for (const auto& de : std::filesystem::directory_iterator(looseBgmDir, bgmEc)) {
                if (!de.is_regular_file() || de.path().extension() != ".wav") continue;
                const std::string clipId = de.path().stem().string();
                if (!audio.hasClip(clipId)) audio.loadWavClip(clipId, de.path());
            }
        }

        if (mapArchiveLoaded) {
            loadWavEntries(mapArchive, wmapPath.string());
            mapArchive = WmapArchive{}; // Release ~15 MB raw map archive memory once boot is complete
            mapArchiveLoaded = false;
        }
    }
    reportBoot(1.0f, "加载完成，正在进入艾泽拉斯...");
#ifdef _WIN32
    // Dismiss the topmost native overlay; the GLFW window behind it already shows the final progress frame.
    splash.stop();
#endif
    std::string replayBanner;
    bool showSaveLoadWindow = false;
    std::string saveLoadDialogTitle;
    std::string saveLoadDialogBody;
    char chatInputBuf[256] = "";
    // 团队战术：/pull 开怪倒数 + /rc 就位确认（客户端侧）
    float pullCountdownSec = 0.0f;
    bool readyCheckActive = false;
    float readyCheckElapsed = 0.0f;
    bool readyCheckSelfReady = false;
    // 多标签聊天 / 日志历史窗（综合 / 战斗 / 拾取 / 系统）
    struct ChatItemLink {
        std::size_t pos = 0;
        std::size_t len = 0;
        std::string itemId;
    };
    struct ChatLineUi {
        uint8_t cat = 3; // 1 = 战斗, 2 = 拾取, 3 = 系统
        ImU32 color = IM_COL32(220, 214, 190, 240);
        std::string text;
        std::vector<ChatItemLink> links; // 文本中的物品名区间 → 可悬浮预览的物品链接
    };
    std::deque<ChatLineUi> chatLines;
    // 预构建按名称降序排列的物品名查表，避免每条聊天/飘字反复遍历 ObjectDB + stringTable::lookup
    struct CachedChatItemEntry { std::string name; std::string itemId; };
    std::vector<CachedChatItemEntry> cachedChatItems;
    cachedChatItems.reserve(sim.objectDB().items().size());
    for (const auto& ip : sim.objectDB().items()) {
        std::string nm = sim.objectDB().stringTable().lookup(ip.nameKey);
        if (!nm.empty()) cachedChatItems.push_back({std::move(nm), ip.idStr});
    }
    std::sort(cachedChatItems.begin(), cachedChatItems.end(), [](const CachedChatItemEntry& a, const CachedChatItemEntry& b) {
        return a.name.size() > b.name.size();
    });
    // 扫描一行聊天文本里的物品名，生成不重叠的物品链接区间（长名优先）
    auto attachChatItemLinks = [&](ChatLineUi& ln) {
        if (ln.text.empty() || ln.cat == 1) return; // 跳过高频战斗伤害/治疗行
        struct Hit {
            std::size_t pos = 0;
            std::size_t len = 0;
            std::string itemId;
        };
        std::vector<Hit> hits;
        for (const auto& entry : cachedChatItems) {
            std::size_t p = ln.text.find(entry.name);
            while (p != std::string::npos) {
                hits.push_back({p, entry.name.size(), entry.itemId});
                p = ln.text.find(entry.name, p + entry.name.size());
            }
        }
        if (hits.empty()) return;
        std::vector<Hit> chosen;
        for (const auto& h : hits) {
            bool overlap = false;
            for (const auto& c : chosen) {
                if (h.pos < c.pos + c.len && c.pos < h.pos + h.len) {
                    overlap = true;
                    break;
                }
            }
            if (!overlap) chosen.push_back(h);
        }
        std::sort(chosen.begin(), chosen.end(), [](const Hit& a, const Hit& b) { return a.pos < b.pos; });
        for (const auto& h : chosen) ln.links.push_back({h.pos, h.len, h.itemId});
    };
    // 由物品原型构造聊天悬浮预览用的 ItemSlotView（与 NPC 对话预览一致）
    auto buildChatItemPreview = [](const wce::BakedItemProto& ip, const wce::BakedObjectDB& db) -> ItemSlotView {
        ItemSlotView v;
        v.slot = -1;
        v.occupied = true;
        v.itemId = ip.idStr;
        v.displayName = db.stringTable().lookup(ip.nameKey);
        v.itemKind = ip.itemKind;
        v.rarity = ip.rarity;
        v.itemLevel = ip.itemLevel;
        v.equipSlot = ip.equipSlot;
        v.armorClass = ip.armorClass;
        v.handedness = ip.handedness;
        v.weaponType = ip.weaponType;
        v.charges = ip.maxCharges;
        v.weaponMinDmg = ip.weaponMinDmg;
        v.weaponMaxDmg = ip.weaponMaxDmg;
        v.weaponAspd = ip.weaponAttackSpeed;
        v.weaponRangeBonus = ip.weaponRangeBonus;
        v.blockChance = ip.blockChance;
        v.blockValue = ip.blockValue;
        v.bonusHp = ip.bonusHp;
        v.bonusMana = ip.bonusMana;
        v.bonusStr = ip.bonusStr;
        v.bonusAgi = ip.bonusAgi;
        v.bonusInt = ip.bonusInt;
        v.bonusSta = ip.bonusSta;
        v.bonusSpi = ip.bonusSpi;
        v.bonusDamage = ip.bonusDamage;
        v.bonusAttackPower = ip.bonusAttackPower;
        v.bonusSpellDamage = ip.bonusSpellDamage;
        v.bonusArmor = ip.bonusArmor;
        v.bonusSpeedPct = ip.bonusSpeedPct;
        v.bonusAspdPct = ip.bonusAspdPct;
        v.bonusSpellHaste = ip.bonusSpellHaste;
        v.bonusMeleeHaste = ip.bonusMeleeHaste;
        v.bonusRangedHaste = ip.bonusRangedHaste;
        v.bonusHaste = ip.bonusHaste;
        v.bonusWeaponSkillType = ip.bonusWeaponSkillType;
        v.bonusWeaponSkill = ip.bonusWeaponSkill;
        v.grantAbilityId = ip.grantAbilityId;
        v.bonusCrit = ip.bonusCrit;
        v.bonusCritDamage = ip.bonusCritDamage;
        v.bonusDodge = ip.bonusDodge;
        v.bonusHit = ip.bonusHit;
        v.bonusSpellHit = ip.bonusSpellHit;
        v.bonusMagicResist = ip.bonusMagicResist;
        v.healOnUse = ip.healOnUse;
        v.manaOnUse = ip.manaOnUse;
        v.healPctOnUse = ip.healPctOnUse;
        v.manaPctOnUse = ip.manaPctOnUse;
        v.useCooldownSec = ip.useCooldownSec;
        v.goldCost = ip.goldCost;
        v.setId = ip.setIdStr;
        if (!ip.setIdStr.empty()) {
            if (const auto* sp = db.getSetById(wce::ProtoId(ip.setIdStr))) {
                v.setName = db.stringTable().lookup(sp->nameKey);
            }
        }
        v.classRestriction = ip.classRestriction;
        v.bindType = ip.bindType;
        return v;
    };
    uint64_t chatFeedTick = 0;
    int chatTab = 0;
    bool chatAutoScroll = false;
    bool showLootWindow = false;
    auto rpgSavePath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "hero_progress.wsave";
    auto rpgCoopSavePath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "hero_progress_coop.wsave";
    // P1 联机大厅：确定性帧同步会话（UDP），最多 5 人合作（1 主机 + 4 远端）
    // 声明在存读 lambda 之前以便联机分支捕获；读档分片每锁步回合最多发 1 片（3.5KB），避免超过 8192B UDP 接收缓冲。
    std::unique_ptr<LockstepSession> netSession;
    std::deque<SimCommand> netRpgRestoreQueue;
    auto showSaveLoadDialog = [&](const std::string& title, const std::string& body) {
        saveLoadDialogTitle = title;
        saveLoadDialogBody = body;
        showSaveLoadWindow = true;
    };
    auto doSaveRpgWithDialog = [&]() {
        if (netSession) {
            const auto& pids = netSession->participants();
            const std::string partyJson = sim.buildPartySaveJson(pids);
            std::ofstream ofs(rpgCoopSavePath, std::ios::binary);
            ofs << partyJson;
            if (ofs.good()) {
                replayBanner = "已保存联机队伍存档";
                std::string who;
                for (int32_t pid : pids) { if (!who.empty()) who += "、"; who += std::to_string(pid); }
                showSaveLoadDialog("存档成功",
                    std::format("联机队伍进度已成功保存（包含 {} 名玩家的角色）。\n玩家编号：{}\n保存位置：{}\n\n房主读取可一次恢复全队；其他玩家读取同一份文件只会恢复各自自己的角色。",
                                pids.size(), who, rpgCoopSavePath.string()));
            } else {
                replayBanner = "存档失败: 无法写入联机存档文件";
                showSaveLoadDialog("存档失败", "保存联机队伍存档时出错：无法写入文件。\n\n目标文件：" + rpgCoopSavePath.string());
            }
            return;
        }
        std::string err;
        if (sim.saveRpgToFile(rpgSavePath, localPlayerId, &err)) {
            replayBanner = "已保存角色进度";
            const int32_t lv = sim.getHeroLevel(sim.getMainHero(localPlayerId));
            showSaveLoadDialog("存档成功", std::format("角色进度已成功保存。\n\n英雄等级：Lv.{}\n保存位置：{}", lv, rpgSavePath.string()));
        } else {
            replayBanner = "存档失败: " + err;
            showSaveLoadDialog("存档失败", "保存角色进度时出错：\n" + (err.empty() ? std::string("未知错误") : err) +
                                          "\n\n目标文件：" + rpgSavePath.string());
        }
    };
    auto doLoadRpgWithDialog = [&]() {
        if (netSession) {
            std::filesystem::path loadPath = rpgCoopSavePath;
            std::ifstream ifs(loadPath, std::ios::binary);
            if (!ifs) {
                // 联机合档不存在时，回退读取单人存档并只恢复到玩家自己的角色槽位
                loadPath = rpgSavePath;
                ifs.open(loadPath, std::ios::binary);
            }
            if (!ifs) {
                showSaveLoadDialog("读取失败", "找不到联机存档或单人存档。\n\n请先点击「存档」生成联机存档：\n" + rpgCoopSavePath.string());
                return;
            }
            std::ostringstream oss;
            oss << ifs.rdbuf();
            auto blocks = SimWorld::parsePartySaveBlocks(oss.str());
            if (blocks.empty()) {
                showSaveLoadDialog("读取失败", "存档内容为空或格式无法识别。\n\n存档文件：" + loadPath.string());
                return;
            }
            const auto& pids = netSession->participants();
            const int32_t hostPid = pids.empty() ? 1 : pids.front();
            auto isParticipant = [&](int32_t pid) {
                return std::find(pids.begin(), pids.end(), pid) != pids.end();
            };
            std::vector<std::pair<int32_t, std::string>> targets;
            for (auto& [pidInFile, blockJson] : blocks) {
                const int32_t targetPid = (pidInFile == 0) ? localPlayerId : pidInFile;
                if (!isParticipant(targetPid)) continue;
                // 非房主玩家读取合档时只恢复属于自己的角色块，避免覆盖队友英雄
                if (localPlayerId != hostPid && targetPid != localPlayerId) continue;
                targets.emplace_back(targetPid, std::move(blockJson));
            }
            std::sort(targets.begin(), targets.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            if (targets.empty()) {
                showSaveLoadDialog("读取失败",
                    std::format("该存档中没有可恢复给你的角色块（你的玩家编号为 {}，且只有房主可恢复他人角色）。\n\n存档文件：{}",
                                localPlayerId, loadPath.string()));
                return;
            }
            netRpgRestoreQueue.clear();
            std::size_t totalChunks = 0;
            std::string targetNames;
            for (const auto& [targetPid, blockJson] : targets) {
                auto cmds = SimWorld::makeRpgRestoreCommands(targetPid, blockJson);
                totalChunks += cmds.size();
                for (auto& c : cmds) netRpgRestoreQueue.push_back(std::move(c));
                if (!targetNames.empty()) targetNames += "、";
                targetNames += std::to_string(targetPid);
            }
            const double turnSec = static_cast<double>(netSession->turnLengthTicks()) * kFixedDt;
            const double approxSec = static_cast<double>(totalChunks) * turnSec;
            replayBanner = "已下发联机读档指令";
            showSaveLoadDialog("读取指令已下发",
                std::format("存档已分 {} 片进入帧同步队列，所有客户端将在同一模拟帧同步恢复。\n\n恢复的玩家编号：{}\n预计传输耗时：约 {:.1f} 秒\n存档文件：{}\n\n恢复完成后各英雄头顶会出现「存档已读取!」。",
                            totalChunks, targetNames, approxSec, loadPath.string()));
            return;
        }
        std::string err;
        if (sim.loadRpgFromFile(rpgSavePath, localPlayerId, &err)) {
            replayBanner = "已读取角色进度";
            EntityHandle mh = sim.getMainHero(localPlayerId);
            const int32_t lv = sim.getHeroLevel(mh);
            selectedUnits.clear();
            lockedTarget = kInvalidEntity;
            if (auto iv = sim.inspectUnit(mh); iv) {
                selectedUnits.insert(mh);
                camera.target = {iv->pos.x, sim.terrain().sampleHeight(iv->pos.x, iv->pos.y), iv->pos.y};
            }
            showSaveLoadDialog("读取成功", std::format("已成功读取角色进度。\n\n英雄等级：Lv.{}\n存档文件：{}", lv, rpgSavePath.string()));
        } else {
            replayBanner = "读档失败: " + err;
            showSaveLoadDialog("读取失败", "读取角色进度失败：\n" + (err.empty() ? std::string("未知错误") : err) +
                                           "\n\n存档不存在或已损坏时，请先点击「存档」。");
        }
    };
    double accumulator = 0.0;
    char netLocalPort[16] = "25000";
    char netPeerList[512] = "127.0.0.1:25001";
    char netPlayerId[8] = "1";
    int netPartySize = 2;
    bool netPvpMode = false; // false = 合作冒险 (PvE), true = 竞技对抗 (PvP)
    std::array<int32_t, 7> netPvpTeams{0, 1, 2, 1, 2, 1, 2}; // playerId 1..6 -> 1=蓝队, 2=红队
    std::string netMessage;
    bool netTurnCommitted = false;
    auto pushCommand = [&](SimCommand cmd) {
        if (netSession) netSession->queueLocalCommand(std::move(cmd));
        else sim.enqueueCommand(std::move(cmd));
    };
    auto prevTime = std::chrono::steady_clock::now();
    bool campaignTransitionStarted = false;
    std::shared_ptr<const RenderSnapshot> prevSnapPtr = std::make_shared<RenderSnapshot>();
    std::shared_ptr<const RenderSnapshot> currSnapPtr = std::make_shared<RenderSnapshot>();
    uint64_t lastSnapVersion = UINT64_MAX;
    std::vector<AudioOccluder> audioOccluders;
    float clientSettingsSaveDelaySec = 0.0f;

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        hudHandleRects.clear();
        auto now = std::chrono::steady_clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - prevTime).count(), 0.001f, 0.1f);
        prevTime = now;
        uiAnimTimeSec += dt;
        if (loadingScreenRemain > 0.0f) loadingScreenRemain = std::max(0.0f, loadingScreenRemain - dt);

        float panSpeed = meta.rules.cameraPanSpeed * dt;
        const bool uiTyping = ImGui::GetIO().WantTextInput;
        // Resolve Player 1's active hero/unit for direct WoW movement & Spacebar Jump.
        // In multi-hero mode, AI companions stay autonomous; WASD/Jump always drives the main hero (or selected RTS unit).
        auto resolvePlayerControlUnit = [&]() -> EntityHandle {
            if (!selectedUnits.empty()) {
                EntityHandle cand = *selectedUnits.begin();
                if (sim.isUnitAlive(cand) && sim.getUnitOwner(cand) == localPlayerId && !sim.isCompanionHero(cand)) {
                    return cand;
                }
            }
            if (EntityHandle mainH = sim.getMainHero(localPlayerId); mainH.valid()) return mainH;
            for (EntityHandle uh : sim.allAliveUnits()) {
                if (auto iv = sim.inspectUnit(uh); iv && iv->isHero && iv->owner == localPlayerId) {
                    return uh;
                }
            }
            return kInvalidEntity;
        };
        auto findUnitFacingInSnap = [&](EntityHandle h, float fallbackFacing) -> float {
            if (!currSnapPtr) return fallbackFacing;
            for (const auto& u : currSnapPtr->units) {
                if (u.handle == h) return u.facing;
            }
            return fallbackFacing;
        };

        // Classic WoW Mouse-Look & Cursor Lock (evaluated before renderScene for zero-latency camera spin):
        // - Holding LMB/RMB and dragging >=4px (or holding LMB+RMB together) hides & locks the cursor via
        //   GLFW_CURSOR_DISABLED + raw motion for infinite 360-deg turning, then restores cursor on release.
        // - LMB drag orbits freely around the hero without turning the hero; RMB drag turns hero + camera.
        {
            const bool lmbNow = (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS);
            const bool rmbNow = (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS);
            const bool mmbNow = (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS);
            const bool lmbJustPressed  = lmbNow && !mouseLook.prevLmb;
            const bool rmbJustPressed  = rmbNow && !mouseLook.prevRmb;
            const bool mmbJustPressed  = mmbNow && !mouseLook.prevMmb;
            const bool lmbJustReleased = !lmbNow && mouseLook.prevLmb;
            const bool rmbJustReleased = !rmbNow && mouseLook.prevRmb;
            const bool mmbJustReleased = !mmbNow && mouseLook.prevMmb;
            mouseLook.prevLmb = lmbNow;
            mouseLook.prevRmb = rmbNow;
            mouseLook.prevMmb = mmbNow;

            const bool windowFocused = (glfwGetWindowAttrib(window, GLFW_FOCUSED) == GLFW_TRUE);
            const bool blockWorldMouse = !windowFocused || showClassSelectModal || sim.activeCinematic().active ||
                                         sim.activeDialogue().open || showWorldMap || uiTyping;
            const bool uiOwnsMouse = !mouseLook.cursorLocked && ImGui::GetIO().WantCaptureMouse;

            if (blockWorldMouse) {
                unlockMouseLook();
                mouseLook.lmbDownWorld = mouseLook.rmbDownWorld = mouseLook.mmbDownWorld = false;
            } else {
                if (mouseLook.cursorLocked && !camera.isDirectControlMode() &&
                    mouseLook.activeDrag != CamMouseDragKind::MmbOrbit) {
                    unlockMouseLook();
                    mouseLook.lmbDownWorld = mouseLook.rmbDownWorld = false;
                }

                double curX = 0.0, curY = 0.0;
                glfwGetCursorPos(window, &curX, &curY);

                if (lmbJustPressed) {
                    lmbOrbitDragged = false;
                    if (!uiOwnsMouse && camera.isDirectControlMode() &&
                        pendingBuildProto.empty() && pendingCastSlot < 0 && !pendingAttack) {
                        mouseLook.lmbDownWorld = true;
                        mouseLook.lmbDownX = curX;
                        mouseLook.lmbDownY = curY;
                    } else {
                        mouseLook.lmbDownWorld = false;
                    }
                }
                if (rmbJustPressed) {
                    rmbOrbitDragged = false;
                    if (!uiOwnsMouse && camera.isDirectControlMode()) {
                        mouseLook.rmbDownWorld = true;
                        mouseLook.rmbDownX = curX;
                        mouseLook.rmbDownY = curY;
                    } else {
                        mouseLook.rmbDownWorld = false;
                    }
                }
                if (mmbJustPressed) {
                    if (!uiOwnsMouse) {
                        mouseLook.mmbDownWorld = true;
                        mouseLook.mmbDownX = curX;
                        mouseLook.mmbDownY = curY;
                    } else {
                        mouseLook.mmbDownWorld = false;
                    }
                }

                // Dual-mouse run (LMB + RMB held together) engages locked camera steering immediately.
                if (camera.isDirectControlMode() && mouseLook.lmbDownWorld && mouseLook.rmbDownWorld) {
                    rmbOrbitDragged = true;
                    lmbOrbitDragged = true;
                    camera.freeOrbitActive = false;
                    lockMouseLook(CamMouseDragKind::RmbTurn,
                                  mouseLook.cursorLocked ? mouseLook.lockAnchorX : curX,
                                  mouseLook.cursorLocked ? mouseLook.lockAnchorY : curY);
                } else if (camera.isDirectControlMode() && mouseLook.rmbDownWorld &&
                           mouseLook.activeDrag != CamMouseDragKind::RmbTurn) {
                    const double dx = curX - mouseLook.rmbDownX;
                    const double dy = curY - mouseLook.rmbDownY;
                    if (dx * dx + dy * dy >= 16.0) { // >= 4px drag threshold
                        rmbOrbitDragged = true;
                        camera.freeOrbitActive = false;
                        lockMouseLook(CamMouseDragKind::RmbTurn, mouseLook.rmbDownX, mouseLook.rmbDownY);
                    }
                } else if (camera.isDirectControlMode() && mouseLook.lmbDownWorld && !mouseLook.rmbDownWorld &&
                           mouseLook.activeDrag == CamMouseDragKind::None) {
                    const double dx = curX - mouseLook.lmbDownX;
                    const double dy = curY - mouseLook.lmbDownY;
                    if (dx * dx + dy * dy >= 16.0) { // >= 4px drag threshold
                        lmbOrbitDragged = true;
                        camera.freeOrbitActive = true;
                        lockMouseLook(CamMouseDragKind::LmbOrbit, mouseLook.lmbDownX, mouseLook.lmbDownY);
                    }
                } else if (mouseLook.mmbDownWorld && mouseLook.activeDrag == CamMouseDragKind::None) {
                    const double dx = curX - mouseLook.mmbDownX;
                    const double dy = curY - mouseLook.mmbDownY;
                    if (dx * dx + dy * dy >= 9.0) {
                        lockMouseLook(CamMouseDragKind::MmbOrbit, mouseLook.mmbDownX, mouseLook.mmbDownY);
                    }
                }

                if (mouseLook.cursorLocked) {
                    glfwGetCursorPos(window, &curX, &curY);
                    if (mouseLook.skipFirstLockedDelta) {
                        mouseLook.lastCursorX = curX;
                        mouseLook.lastCursorY = curY;
                        mouseLook.skipFirstLockedDelta = false;
                    } else {
                        const double dx = curX - mouseLook.lastCursorX;
                        const double dy = curY - mouseLook.lastCursorY;
                        mouseLook.lastCursorX = curX;
                        mouseLook.lastCursorY = curY;
                        if (std::abs(dx) > 1e-4 || std::abs(dy) > 1e-4) {
                            sim.clearCameraDirective();
                            camera.orbit(-static_cast<float>(dx) * 0.0052f * mouseLook.sensitivity,
                                         static_cast<float>(dy) * 0.0044f * mouseLook.sensitivity);
                        }
                    }
                    if (mouseLook.activeDrag == CamMouseDragKind::RmbTurn && camera.isDirectControlMode()) {
                        camera.freeOrbitActive = false;
                        EntityHandle hTurn = resolvePlayerControlUnit();
                        if (hTurn.valid()) {
                            Vec2 fwd = camera.flatForwardXZ();
                            sim.setUnitFacing(hTurn, std::atan2(fwd.x, fwd.y));
                        }
                    } else if (mouseLook.activeDrag == CamMouseDragKind::LmbOrbit) {
                        camera.freeOrbitActive = true;
                    }
                }

                // Release transitions (preserve lock seamlessly when transitioning between LMB+RMB and single button)
                if (rmbJustReleased) {
                    mouseLook.rmbDownWorld = false;
                    if (mouseLook.cursorLocked && mouseLook.lmbDownWorld && camera.isDirectControlMode()) {
                        mouseLook.activeDrag = CamMouseDragKind::LmbOrbit;
                        lmbOrbitDragged = true;
                    } else if (mouseLook.activeDrag == CamMouseDragKind::RmbTurn) {
                        unlockMouseLook();
                    }
                }
                if (lmbJustReleased) {
                    mouseLook.lmbDownWorld = false;
                    if (mouseLook.cursorLocked && mouseLook.rmbDownWorld && camera.isDirectControlMode()) {
                        mouseLook.activeDrag = CamMouseDragKind::RmbTurn;
                        rmbOrbitDragged = true;
                        camera.freeOrbitActive = false;
                    } else if (mouseLook.activeDrag == CamMouseDragKind::LmbOrbit) {
                        unlockMouseLook();
                    }
                }
                if (mmbJustReleased) {
                    mouseLook.mmbDownWorld = false;
                    if (mouseLook.activeDrag == CamMouseDragKind::MmbOrbit) {
                        unlockMouseLook();
                    }
                }
            }
        }

        bool keyTurning = false;
        if (camera.followMode == CameraFollowMode::FreeRts) {
            wasDirectMoving = false;
            autoRunActive = false;
            if (!uiTyping && !showClassSelectModal) {
                // 自由 RTS 视角：方向键或 WASD 平移镜头
                if (glfwGetKey(window, GLFW_KEY_UP) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) camera.pan(0, panSpeed);
                if (glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) camera.pan(0, -panSpeed);
                if (glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) camera.pan(-panSpeed, 0);
                if (glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) camera.pan(panSpeed, 0);
            }
        } else {
            // World of Warcraft style direct movement:
            // - W/S = Forward / Backpedal (0.60x speed, keeps facing forward)
            // - A/D = Strafe Left / Right (0.95x speed)
            // - Q/E = Smooth keyboard turn Left / Right (rotates hero + camera together)
            // - LMB + RMB held together = Classic WoW dual-mouse run forward!
            // - NumLock / ` = Toggle Auto-Run (cancelled by W or S)
            float moveF = 0.0f, moveR = 0.0f;
            bool manualForwardBack = false;
            if (!uiTyping && !showClassSelectModal) {
                const bool wDown = (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_UP) == GLFW_PRESS);
                const bool sDown = (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_PRESS);
                const bool dDown = (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS);
                const bool aDown = (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS);
                if (wDown) { moveF += 1.0f; manualForwardBack = true; }
                if (sDown) { moveF -= 1.0f; manualForwardBack = true; }
                if (dDown) moveR += 1.0f;
                if (aDown) moveR -= 1.0f;
                if (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS) {
                    camera.orbit(2.2f * dt, 0.0f);
                    camera.freeOrbitActive = false;
                    keyTurning = true;
                }
                if (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS) {
                    camera.orbit(-2.2f * dt, 0.0f);
                    camera.freeOrbitActive = false;
                    keyTurning = true;
                }
            }
            if (!showClassSelectModal && camera.isDirectControlMode() &&
                mouseLook.lmbDownWorld && mouseLook.rmbDownWorld) {
                moveF = 1.0f;
                autoRunActive = false;
                camera.freeOrbitActive = false;
            }
            if (manualForwardBack) autoRunActive = false;
            if (autoRunActive && moveF == 0.0f) moveF = 1.0f;

            EntityHandle hMove = resolvePlayerControlUnit();
            if (keyTurning && hMove.valid() && moveF == 0.0f && moveR == 0.0f && camera.isDirectControlMode()) {
                Vec2 fwd = camera.flatForwardXZ();
                sim.setUnitFacing(hMove, std::atan2(fwd.x, fwd.y));
            }
            camMoveTimer += dt;
            if ((moveF != 0.0f || moveR != 0.0f) && hMove.valid()) {
                if (!camera.autoFollowYaw && !mouseLook.lmbDownWorld) {
                    camera.freeOrbitActive = false;
                }
                if (!wasDirectMoving || camMoveTimer >= 0.03f) {
                    camMoveTimer = 0.0f;
                    Vec2 fwd = camera.flatForwardXZ();
                    Vec2 rgt = camera.flatRightXZ();
                    float lookFace = std::atan2(fwd.x, fwd.y);
                    // During LMB free-orbit (and while camera is smoothly recentering after release),
                    // steer relative to the hero's facing so the camera swings behind the hero smoothly
                    // instead of snapping the hero 180 degrees to face away from the camera.
                    if (camera.freeOrbitActive && camera.followMode == CameraFollowMode::ThirdPersonFollow) {
                        const float heroFace = findUnitFacingInSnap(hMove, lookFace);
                        fwd = {std::sin(heroFace), std::cos(heroFace)};
                        rgt = {-std::cos(heroFace), std::sin(heroFace)};
                        lookFace = heroFace;
                    }
                    Vec2 dir = (fwd * moveF + rgt * moveR).normalized();
                    // Classic WoW speed multipliers: backpedal 60%, pure strafe 95%, forward 100%
                    float spdMult = (moveF < -0.1f) ? 0.60f : ((moveF == 0.0f) ? 0.95f : 1.0f);
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::DirectSteer;
                    cmd.units = {hMove};
                    cmd.targetPos = dir;
                    cmd.slotIndex = static_cast<int32_t>(std::lround(spdMult * 1000.0f));
                    cmd.level = static_cast<int32_t>(std::lround(lookFace * 10000.0f));
                    pushCommand(std::move(cmd));
                }
                wasDirectMoving = true;
            } else if (wasDirectMoving) {
                wasDirectMoving = false;
                if (hMove.valid()) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::DirectSteer;
                    cmd.units = {hMove};
                    cmd.targetPos = {0.0f, 0.0f};
                    cmd.slotIndex = 1000;
                    cmd.level = INT32_MIN;
                    pushCommand(std::move(cmd));
                }
            }
        }

        if (!(showClassSelectModal && isInitialClassPick)) {
            accumulator += dt * simSpeedMult;
            int subSteps = 0;
            if (netSession) {
                // P1 联机：确定性帧同步回合推进（每回合 turnLengthTicks 个固定 tick）
                netSession->pollUdpReceive();
                const double turnSec = static_cast<double>(netSession->turnLengthTicks()) * kFixedDt;
                while (accumulator >= turnSec && subSteps++ < 8) {
                    if (!netTurnCommitted) {
                        if (!netRpgRestoreQueue.empty()) {
                            netSession->queueLocalCommand(std::move(netRpgRestoreQueue.front()));
                            netRpgRestoreQueue.pop_front();
                        }
                        netSession->commitLocalTurn(sim.computeWorldHash());
                        netTurnCommitted = true;
                    }
                    netSession->pollUdpReceive();
                    if (!netSession->executeReadyTurn(sim)) break; // 等待对端或已脱同步
                    netTurnCommitted = false;
                    accumulator -= turnSec;
                }
                if (accumulator > turnSec * 2.0) accumulator = turnSec;
            } else {
                while (accumulator >= kFixedDt && subSteps++ < 8) {
                    sim.stepTick();
                    accumulator -= kFixedDt;
                }
                if (accumulator > kFixedDt) accumulator = kFixedDt;
            }
        }
        if (sim.terrainRevision() != lastTerrainRev) {
            renderer.uploadTerrain(sim.terrain());
            lastTerrainRev = sim.terrainRevision();
            if (sim.dungeonState().active) {
                // Dungeon terrain can be smaller or larger than the authored map: fit camera bounds to the dungeon.
                camera.setWorldBounds(0.0f, 0.0f, sim.terrain().worldWidth(), sim.terrain().worldHeight());
                const Vec2 sp = sim.dungeonState().startSpawnPos;
                camera.target = {sp.x, sim.terrain().sampleHeight(sp.x, sp.y), sp.y};
                camera.resetFollowState();
                selectedUnits.clear();
                if (EntityHandle mainH = sim.getMainHero(localPlayerId); mainH.valid()) {
                    selectedUnits.insert(mainH);
                } else {
                    for (EntityHandle h : sim.allAliveUnits()) {
                        if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == localPlayerId) {
                            selectedUnits.insert(h);
                            break;
                        }
                    }
                }
            } else if (sim.pvpMatchState().active) {
                camera.setWorldBounds(0.0f, 0.0f, sim.terrain().worldWidth(), sim.terrain().worldHeight());
                Vec2 focusPos{sim.terrain().worldWidth() * 0.5f, sim.terrain().worldHeight() * 0.5f};
                EntityHandle myArenaHero = sim.getMainHero(localPlayerId);
                if (!myArenaHero.valid()) {
                    for (const auto& pr : sim.pvpMatchState().players) {
                        if (pr.playerId == localPlayerId && pr.heroHandle.valid()) { myArenaHero = pr.heroHandle; break; }
                    }
                }
                if (myArenaHero.valid()) {
                    if (auto iv = sim.inspectUnit(myArenaHero); iv) focusPos = iv->pos;
                }
                camera.target = {focusPos.x, sim.terrain().sampleHeight(focusPos.x, focusPos.y), focusPos.y};
                camera.resetFollowState();
                selectedUnits.clear();
                lockedTarget = kInvalidEntity;
                if (myArenaHero.valid()) selectedUnits.insert(myArenaHero);
            } else {
                // Exiting dungeon back to the overworld (e.g. 720x720 map): restore full overworld camera bounds
                // and snap camera directly to the local hero's spawn point so it is never trapped in old dungeon bounds.
                camera.setWorldBounds(camBoundMinX, camBoundMinY, camBoundMaxX, camBoundMaxY);
                Vec2 focusPos = sim.resolvePlayerHomePos(localPlayerId);
                EntityHandle mainH = sim.getMainHero(localPlayerId);
                if (mainH.valid()) {
                    if (auto iv = sim.inspectUnit(mainH); iv) focusPos = iv->pos;
                }
                camera.target = {focusPos.x, sim.terrain().sampleHeight(focusPos.x, focusPos.y), focusPos.y};
                camera.resetFollowState();
                if (mainH.valid()) {
                    selectedUnits.clear();
                    selectedUnits.insert(mainH);
                }
            }
        }
        float alpha = static_cast<float>(std::clamp(accumulator / kFixedDt, 0.0, 1.0));

        if (sim.snapshotBuffer().version() != lastSnapVersion) {
            lastSnapVersion = sim.snapshotBuffer().readLatestShared(prevSnapPtr, currSnapPtr);
        }
        const RenderSnapshot& prevSnap = *prevSnapPtr;
        const RenderSnapshot& currSnap = *currSnapPtr;
        if (campaignActive && currSnap.campaignAdvanceRequested && !campaignTransitionStarted) {
            campaignTransitionStarted = true;
            const int nextChapter = campaignChapter + 1;
            if (nextChapter < static_cast<int>(activeCampaign.maps.size())) {
                // Persist hero/inventory/talents and campaign variables for the next chapter.
                if (!campaignCarryPath.empty()) {
                    std::ofstream carryOut(campaignCarryPath, std::ios::binary | std::ios::trunc);
                    if (carryOut) {
                        carryOut << sim.saveRpgStateJson(localPlayerId);
                        if (!carryOut.good()) {
                            Logger::Instance().warn("战役", "跨图存档写入失败 {}", campaignCarryPath.string());
                        }
                    } else {
                        Logger::Instance().warn("战役", "无法写入跨图存档 {}", campaignCarryPath.string());
                    }
                }
                Logger::Instance().info("战役", "进入下一章 {}/{}: {}", nextChapter + 1,
                                        activeCampaign.maps.size(), activeCampaign.maps[static_cast<std::size_t>(nextChapter)].name);
                std::error_code exeEc;
                const auto exePath = std::filesystem::absolute(argv[0], exeEc);
#ifdef _WIN32
                // No shell string: paths with quotes/& would break or inject into cmd.exe.
                const std::wstring params = L"--campaign \"" + campaignFile.wstring() + L"\" " +
                                            std::to_wstring(nextChapter);
                const HINSTANCE launcher = ShellExecuteW(nullptr, L"open", exePath.wstring().c_str(),
                                                         params.c_str(), nullptr, SW_SHOWNORMAL);
                if (reinterpret_cast<intptr_t>(launcher) <= 32) {
                    Logger::Instance().warn("战役", "启动下一章进程失败");
                }
#else
                const std::string cmd = "\"" + exePath.string() + "\" --campaign \"" +
                                        campaignFile.string() + "\" " + std::to_string(nextChapter);
                if (std::system(cmd.c_str()) != 0) Logger::Instance().warn("战役", "启动下一章进程失败");
#endif
            } else {
                Logger::Instance().info("战役", "《{}》全部章节完成", activeCampaign.name);
            }
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
        if (!currSnap.activeBgmTrack.empty()) audio.setBgmTrack(currSnap.activeBgmTrack);
        audio.setAmbientTrack(currSnap.activeAmbientTrack);
        {
            // Spatial looping ambience emitters placed on the map (auto-expire in AudioEngine if not refreshed).
            const Vec3 listenerPos = camera.eyePosition();
            const Vec3 listenerRight{std::cos(camera.yawRad), 0.0f, -std::sin(camera.yawRad)};
            for (const auto& em : sim.terrain().ambientEmitters()) {
                if (!em.enabled || em.clipId.empty()) continue;
                float gainL = 0.0f, gainR = 0.0f;
                const Vec3 srcPos{em.pos.x, sim.terrain().sampleHeight(em.pos.x, em.pos.y) + em.heightOffset, em.pos.y};
                AudioEngine::ComputeSpatialGains(srcPos, listenerPos, listenerRight, em.radius, em.volume, gainL, gainR);
                audio.setLoopingEmitter("amb:" + em.id, em.clipId, gainL, gainR, em.pitch);
            }
        }
        audio.setReverbPreset(currSnap.activeRegionReverb);
        audio.setReverbTuning(currSnap.activeRegionReverbWet, currSnap.activeRegionReverbDecay);
        static uint64_t lastEventTick = UINT64_MAX;
        static const std::vector<VisualEvent> kEmptyVisualEvents;
        const bool hasNewTickEvents = (currSnap.tick != lastEventTick);
        if (hasNewTickEvents) lastEventTick = currSnap.tick;

        renderer.consumeVisualEvents(hasNewTickEvents ? currSnap.events : kEmptyVisualEvents, dt);
        camera.updateShake(dt);
        if (hasNewTickEvents) {
            static float lastMainHeroHpForShake = -1.0f;
            Vec2 shakeRef{camera.target.x, camera.target.z};
            if (EntityHandle mh = sim.getMainHero(localPlayerId); mh.valid()) {
                if (auto iv = sim.inspectUnit(mh); iv) {
                    shakeRef = iv->pos;
                    if (lastMainHeroHpForShake > 0.0f && iv->hp < lastMainHeroHpForShake) {
                        const float lostFrac = (lastMainHeroHpForShake - iv->hp) / std::max(1.0f, iv->maxHp);
                        if (lostFrac >= 0.10f) {
                            camera.addShake(std::clamp(0.24f + lostFrac * 1.1f, 0.24f, 0.55f));
                        }
                    }
                    lastMainHeroHpForShake = iv->hp;
                }
            }
            bool hadMeleeSparkShake = false;
            for (const auto& ev : currSnap.events) {
                if (ev.kind != VisualEventKind::EffectBurst) continue;
                const float dist = Vec2::distance(ev.pos, shakeRef);
                if (dist > 26.0f) continue;
                const float falloff = std::clamp(1.0f - dist / 26.0f, 0.15f, 1.0f);
                if (ev.textOrFx == "melee_crit_spark") {
                    camera.addShake(0.36f * falloff);
                    hadMeleeSparkShake = true;
                } else if (ev.textOrFx == "melee_heavy_spark") {
                    camera.addShake(0.24f * falloff);
                    hadMeleeSparkShake = true;
                } else if (ev.radius >= 3.2f) {
                    camera.addShake(std::clamp(0.18f + (ev.radius - 3.0f) * 0.06f, 0.18f, 0.42f) * falloff);
                }
            }
            if (!hadMeleeSparkShake) {
                for (const auto& ev : currSnap.events) {
                    if (ev.kind != VisualEventKind::FloatingText) continue;
                    const float dist = Vec2::distance(ev.pos, shakeRef);
                    if (dist > 26.0f) continue;
                    const float falloff = std::clamp(1.0f - dist / 26.0f, 0.15f, 1.0f);
                    const std::string_view sv(ev.textOrFx);
                    if (ev.isCrit ||
                        sv.find("暴击") != std::string_view::npos ||
                        sv.find("碾压") != std::string_view::npos ||
                        sv.find("斩杀") != std::string_view::npos) {
                        camera.addShake(0.26f * falloff);
                    }
                }
            }

            Vec3 eye = camera.eyePosition();
            Vec3 right{std::cos(camera.yawRad), 0.0f, -std::sin(camera.yawRad)};
            bool occludersReady = false;
            auto ensureOccluders = [&]() -> const std::vector<AudioOccluder>* {
                if (!occludersReady) {
                    sim.collectAudioOccludersNear({eye.x, eye.z}, 52.0f, audioOccluders);
                    occludersReady = true;
                }
                return &audioOccluders;
            };
            for (const auto& ev : currSnap.events) {
                if (ev.kind == VisualEventKind::SoundCue) {
                    if (ev.is3D) {
                        const Vec3 src{ev.pos.x, ev.height, ev.pos.y};
                        audio.playSfx3D(ev.textOrFx, src, eye, right, ev.maxDistance, ev.volume, ev.pitch,
                                         AudioOcclusionBetween(sim.terrain(), eye, src, ensureOccluders()));
                    } else {
                        audio.playSfx(ev.textOrFx, ev.volume, ev.pitch);
                    }
                } else if (ev.kind == VisualEventKind::EffectBurst) {
                    const bool isMeleeSpark = (ev.textOrFx == "melee_crit_spark" || ev.textOrFx == "melee_heavy_spark");
                    const char* clip = isMeleeSpark ? "sfx.hit"
                                     : ((ev.school == DamageSchool::Frost) ? "sfx.frost"
                                     : ((ev.school == DamageSchool::Fire)  ? "sfx.fire" : "sfx.spell"));
                    const float vol = isMeleeSpark ? ((ev.textOrFx == "melee_crit_spark") ? 0.85f : 0.65f) : 0.7f;
                    const float pitch = (ev.textOrFx == "melee_crit_spark") ? 1.22f
                                      : ((ev.textOrFx == "melee_heavy_spark") ? 1.08f : 1.0f);
                    const Vec3 src{ev.pos.x, ev.height, ev.pos.y};
                    audio.playSfx3D(clip, src, eye, right, 45.0f, vol, pitch,
                                    AudioOcclusionBetween(sim.terrain(), eye, src, ensureOccluders()));
                }
            }
        }
        if (sim.activeCinematic().active) {
            const auto& ac = sim.activeCinematic();
            camera.target = ac.currentTarget;
            camera.distance = ac.currentDistance;
            camera.yawRad = ac.currentYaw;
            camera.pitchRad = ac.currentPitch;
            if (ac.currentFovDeg > 1.0f) camera.fovRad = ac.currentFovDeg * 3.14159265358979323846f / 180.0f;
            camera.rollRad = ac.currentRollDeg * 3.14159265358979323846f / 180.0f;
        } else if (sim.cameraDirective().active) {
            const auto& cd = sim.cameraDirective();
            static uint64_t camCueAppliedVersion = 0;
            static bool camCueAnimating = false;
            static float camCueAge = 0.0f;
            static Vec3 camCueFromTarget{};
            static Vec3 camCueTarget{};
            static float camCueFromDist = 0.0f, camCueFromYaw = 0.0f, camCueFromPitch = 0.0f;
            static float camCueToDist = 0.0f, camCueToYaw = 0.0f, camCueToPitch = 0.0f;
            static float camCueFromFov = 0.0f, camCueToFov = 0.0f;
            static float camCueFromRoll = 0.0f, camCueToRoll = 0.0f;
            static float camCueFromNear = 0.2f, camCueToNear = 0.2f;
            static float camCueFromFar = 260.0f, camCueToFar = 260.0f;
            if (cd.version != camCueAppliedVersion) {
                camCueAppliedVersion = cd.version;
                camCueAnimating = true;
                camCueAge = 0.0f;
                camCueFromTarget = camera.target;
                camCueFromDist = camera.distance;
                camCueFromYaw = camera.yawRad;
                camCueFromPitch = camera.pitchRad;
                camCueFromFov = camera.fovRad;
                camCueFromRoll = camera.rollRad;
                camCueFromNear = camera.nearZ;
                camCueFromFar = camera.farZ;
                camCueToFov = cd.fovDeg > 1.0f ? cd.fovDeg * 3.14159265358979323846f / 180.0f : camCueFromFov;
                camCueToRoll = cd.rollRad;
                camCueToNear = cd.nearZ > 0.0f ? cd.nearZ : camCueFromNear;
                camCueToFar = cd.farZ > 0.0f ? cd.farZ : camCueFromFar;
                if (cd.reset) {
                    camera.followMode = CameraFollowMode::HeroLock;
                    Vec3 defTarget{sim.terrain().worldWidth() * 0.5f, 0.0f, sim.terrain().worldHeight() * 0.5f};
                    for (const auto& u : currSnap.units) {
                        if (u.isHero && u.owner == localPlayerId) { defTarget = {u.pos.x, u.height, u.pos.y}; break; }
                    }
                    camCueTarget = defTarget;
                    camCueToDist = 27.0f;
                    camCueToYaw = 0.0f;
                    camCueToPitch = 0.84f;
                    camCueToRoll = 0.0f;
                    camCueToNear = 0.2f;
                    camCueToFar = 260.0f;
                } else {
                    camCueTarget = cd.target;
                    camCueToDist = cd.distance;
                    camCueToYaw = cd.yawRad;
                    camCueToPitch = cd.pitchRad;
                }
            }
            if (camCueAnimating) {
                camCueAge += dt;
                float dur = std::max(0.01f, cd.durationSec);
                float t = std::clamp(camCueAge / dur, 0.0f, 1.0f);
                float s = t * t * (3.0f - 2.0f * t);
                camera.target = camCueFromTarget + (camCueTarget - camCueFromTarget) * s;
                camera.distance = camCueFromDist + (camCueToDist - camCueFromDist) * s;
                camera.yawRad = camCueFromYaw + (camCueToYaw - camCueFromYaw) * s;
                camera.pitchRad = camCueFromPitch + (camCueToPitch - camCueFromPitch) * s;
                camera.fovRad = camCueFromFov + (camCueToFov - camCueFromFov) * s;
                camera.rollRad = camCueFromRoll + (camCueToRoll - camCueFromRoll) * s;
                camera.nearZ = camCueFromNear + (camCueToNear - camCueFromNear) * s;
                camera.farZ = camCueFromFar + (camCueToFar - camCueFromFar) * s;
                if (t >= 1.0f) {
                    camCueAnimating = false;
                    sim.clearCameraDirective();
                }
            } else {
                // Directive animation already completed -> release lock so hero follow resumes!
                sim.clearCameraDirective();
            }
        } else if (camera.followMode != CameraFollowMode::FreeRts) {
            EntityHandle followH = resolvePlayerControlUnit();
            const UnitSnapshot* followU = nullptr;
            for (const auto& u : currSnap.units) {
                if (followH.valid() && u.handle == followH && u.owner == localPlayerId && !u.isStructure) {
                    followU = &u;
                    break;
                }
                if (!followU && u.isHero && u.owner == localPlayerId && !u.isCompanion) followU = &u;
            }
            if (!followU) {
                for (const auto& u : currSnap.units) {
                    if (u.isHero && u.owner == localPlayerId) { followU = &u; break; }
                }
            }
            if (followU) {
                const bool heroIsMoving = wasDirectMoving || (followU->anim == AnimState::Move);
                const bool userOrbiting = mouseLook.cursorLocked || keyTurning;
                camera.updateFollowHero({followU->pos.x, followU->height + followU->jumpZ, followU->pos.y},
                                        followU->facing, dt, heroIsMoving, userOrbiting);
                camera.resolveSpringArmCollision(sim.terrain(), &currSnap, dt);
                const bool hideHeroNearEye =
                    (camera.followMode == CameraFollowMode::FirstPerson) ||
                    (camera.followMode == CameraFollowMode::ThirdPersonFollow && camera.distance < 1.55f);
                renderOpts.hideUnitInFirstPerson = hideHeroNearEye ? followU->handle : kInvalidEntity;
            } else {
                renderOpts.hideUnitInFirstPerson = kInvalidEntity;
            }
        } else {
            renderOpts.hideUnitInFirstPerson = kInvalidEntity;
        }

        int fbW = 1280, fbH = 720;
        glfwGetFramebufferSize(window, &fbW, &fbH);
        if (fbW <= 0 || fbH <= 0) {
            glfwWaitEventsTimeout(0.05);
            prevTime = std::chrono::steady_clock::now();
            continue;
        }
        {
            const float sceneClear[4] = {0.04f, 0.05f, 0.08f, 1.0f};
            device->beginFrame(fbW, fbH, sceneClear);
        }
        float aspect = static_cast<float>(fbW) / static_cast<float>(fbH);
        const Mat4 frameVp = camera.projMatrix(aspect) * camera.viewMatrix();

        renderOpts.showBuildGhost = !pendingBuildProto.empty();
        if (renderOpts.showBuildGhost) {
            Vec2 wp;
            if (renderer.screenToWorld(ImGui::GetIO().MousePos.x / std::max(fbW, 1),
                                       ImGui::GetIO().MousePos.y / std::max(fbH, 1), camera, aspect, sim.terrain(), wp)) {
                renderOpts.buildGhostPos = wp;
                renderOpts.buildGhostValid = sim.unitRequirementsMet(localPlayerId, pendingBuildProto) &&
                                             sim.canPlaceBuildingAt(wp.x, wp.y);
            }
        }
        // 3D ray-vs-unit capsule pick (vertical cylinder): accurate on large bosses and in crowded packs,
        // where the old nameplate-pixel test mis-picked (boss edges, overlapping monsters).
        // Picks the nearest unit the camera ray actually enters; `fallbackPx` keeps the legacy
        // screen-distance test for slivers the cylinder misses (0 disables the fallback).
        auto isUnitVisibleInFog = [&](const UnitSnapshot& u) -> bool {
            if (isFriendlyOwner(u.owner)) return true;
            if (u.isStealth) return sim.canPlayerSeeUnit(localPlayerId, u.handle);
            if (!renderOpts.enableFogOfWar || currSnap.fogOfWar.empty() ||
                currSnap.mapWidth <= 0 || currSnap.mapHeight <= 0) {
                return true;
            }
            const int tx = std::clamp(static_cast<int>(std::floor(u.pos.x)), 0, currSnap.mapWidth - 1);
            const int ty = std::clamp(static_cast<int>(std::floor(u.pos.y)), 0, currSnap.mapHeight - 1);
            const std::size_t idx = static_cast<std::size_t>(ty * currSnap.mapWidth + tx);
            if (idx >= currSnap.fogOfWar.size()) return true;
            const uint8_t vis = currSnap.fogOfWar[idx];
            if (u.owner == 0 || u.isStructure) return vis >= 120;
            return vis >= 200;
        };
        auto isPosVisibleInFog = [&](Vec2 pos) -> bool {
            if (!renderOpts.enableFogOfWar || currSnap.fogOfWar.empty() ||
                currSnap.mapWidth <= 0 || currSnap.mapHeight <= 0) {
                return true;
            }
            const int tx = std::clamp(static_cast<int>(std::floor(pos.x)), 0, currSnap.mapWidth - 1);
            const int ty = std::clamp(static_cast<int>(std::floor(pos.y)), 0, currSnap.mapHeight - 1);
            const std::size_t idx = static_cast<std::size_t>(ty * currSnap.mapWidth + tx);
            if (idx >= currSnap.fogOfWar.size()) return true;
            return currSnap.fogOfWar[idx] >= 200;
        };

        auto pickUnitUnderCursor = [&](bool wantAllies, bool wantEnemies, float fallbackPx) -> EntityHandle {
            const ImVec2 pickMouse = ImGui::GetIO().MousePos;
            const float ndcX = (pickMouse.x / static_cast<float>(std::max(fbW, 1))) * 2.0f - 1.0f;
            const float ndcY = 1.0f - (pickMouse.y / static_cast<float>(std::max(fbH, 1))) * 2.0f;
            const Vec3 eye = camera.eyePosition();
            const Vec3 fwd = camera.forwardVector();
            const Vec3 right = Vec3::cross(fwd, Vec3{0.0f, 1.0f, 0.0f}).normalized();
            const Vec3 up = Vec3::cross(right, fwd).normalized();
            const float halfH = std::tan(camera.fovRad * 0.5f);
            const float halfW = halfH * aspect;
            const Vec3 dir = (fwd + right * (ndcX * halfW) + up * (ndcY * halfH)).normalized();
            const float a = dir.x * dir.x + dir.z * dir.z;
            EntityHandle best = kInvalidEntity;
            if (a > 1e-6f) {
                float bestT = 1e30f;
                for (const auto& u : currSnap.units) {
                    if (u.hp <= 0.0f || !isUnitVisibleInFog(u)) continue;
                    const bool isAlly = isFriendlyOwner(u.owner);
                    if (isAlly ? !wantAllies : !wantEnemies) continue;
                    const float sc = std::clamp(u.scale, 0.4f, 4.0f);
                    const float baseY = u.height + u.jumpZ;
                    const float cylH = (u.isStructure ? 3.2f : 2.05f) * sc;
                    const float rad = std::max(0.55f, u.radius * 1.7f) *
                                      (u.isStructure ? 2.2f : 1.0f) * std::max(sc, 1.0f);
                    const float ox = eye.x - u.pos.x, oz = eye.z - u.pos.y;
                    const float b = 2.0f * (ox * dir.x + oz * dir.z);
                    const float c = ox * ox + oz * oz - rad * rad;
                    const float disc = b * b - 4.0f * a * c;
                    if (disc < 0.0f) continue;
                    const float sq = std::sqrt(disc);
                    float t = (-b - sq) / (2.0f * a);
                    if (t <= 0.0f) t = (-b + sq) / (2.0f * a);
                    if (t <= 0.0f) continue;
                    const float hitY = eye.y + dir.y * t;
                    if (hitY < baseY || hitY > baseY + cylH) continue;
                    if (t < bestT) { bestT = t; best = u.handle; }
                }
            }
            if (best.valid() || fallbackPx <= 0.0f) return best;
            float bestPx = fallbackPx;
            for (const auto& u : currSnap.units) {
                if (u.hp <= 0.0f || !isUnitVisibleInFog(u)) continue;
                const bool isAlly = isFriendlyOwner(u.owner);
                if (isAlly ? !wantAllies : !wantEnemies) continue;
                Vec2 sn;
                if (!SceneRenderer::ProjectWorldToScreen(frameVp, {u.pos.x, u.height + u.jumpZ + 0.7f, u.pos.y}, sn)) continue;
                const float d = Vec2::distance({sn.x * fbW, sn.y * fbH}, {pickMouse.x, pickMouse.y});
                if (d < bestPx) { bestPx = d; best = u.handle; }
            }
            return best;
        };

        // 技能瞄准指示器：指向性目标高亮 / 范围技能选圈 / 非指向性落点 (Dota 风格操作)
        renderOpts.showAbilityReticle = false;
        renderOpts.showHoverHighlight = false;
        if (pendingCastSlot >= 0 && !selectedUnits.empty()) {
            EntityHandle casterH = *selectedUnits.begin();
            if (auto cvOpt = sim.inspectUnit(casterH);
                cvOpt && pendingCastSlot < static_cast<int>(cvOpt->abilities.size())) {
                const auto& cab = cvOpt->abilities[static_cast<std::size_t>(pendingCastSlot)];
                const AbilityTargetMode tmode = ClassifyAbilityTarget(cab);
                const bool allyPick = (tmode == AbilityTargetMode::AllyTarget);
                if (tmode == AbilityTargetMode::UnitTarget || allyPick) {
                    // 指向性技能：高亮鼠标下的目标单位（敌方 / 友方）
                    EntityHandle hoverTgt = pickUnitUnderCursor(allyPick, !allyPick, 54.0f);
                    renderOpts.abilityInRange = false;
                    if (hoverTgt.valid()) {
                        for (const auto& u : currSnap.units) {
                            if (u.handle != hoverTgt) continue;
                            const bool inRng = Vec2::distance(cvOpt->pos, u.pos) <= cab.castRange + 0.25f;
                            renderOpts.showHoverHighlight = true;
                            renderOpts.hoverWorldPos = {u.pos.x, sim.terrain().sampleHeight(u.pos.x, u.pos.y), u.pos.y};
                            renderOpts.hoverRadius = 0.85f;
                            renderOpts.hoverHighlightColor = inRng ? Color4{1.0f, 0.36f, 0.28f, 0.92f}
                                                                   : Color4{0.62f, 0.62f, 0.68f, 0.80f};
                            renderOpts.showAbilityReticle = true;
                            renderOpts.abilityReticlePos = u.pos;
                            renderOpts.abilityReticleRadius = 0.75f;
                            renderOpts.abilityCasterPos = cvOpt->pos;
                            renderOpts.abilityCastRange = std::max(2.0f, cab.castRange);
                            renderOpts.abilityInRange = inRng;
                            renderOpts.abilityReticleColor = DamageSchoolColor(cab.damageSchool);
                            break;
                        }
                    }
                } else {
                    Vec2 wp;
                    if (renderer.screenToWorld(ImGui::GetIO().MousePos.x / std::max(fbW, 1),
                                               ImGui::GetIO().MousePos.y / std::max(fbH, 1), camera, aspect, sim.terrain(), wp)) {
                        renderOpts.showAbilityReticle = true;
                        renderOpts.abilityReticlePos = wp;
                        renderOpts.abilityReticleRadius = (tmode == AbilityTargetMode::GroundPoint)
                                                              ? 0.9f : std::max(1.2f, cab.aoeRadius);
                        renderOpts.abilityCasterPos = cvOpt->pos;
                        renderOpts.abilityCastRange = std::max(2.0f, cab.castRange);
                        renderOpts.abilityInRange = (Vec2::distance(cvOpt->pos, wp) <= cab.castRange + 0.25f);
                        renderOpts.abilityReticleColor = DamageSchoolColor(cab.damageSchool);
                    }
                }
            }
        }
        // 普通攻击瞄准模式：高亮鼠标下的敌方目标
        if (pendingAttack && !selectedUnits.empty()) {
            EntityHandle hoverTgt = pickUnitUnderCursor(false, true, 54.0f);
            if (hoverTgt.valid()) {
                for (const auto& u : currSnap.units) {
                    if (u.handle != hoverTgt) continue;
                    renderOpts.showHoverHighlight = true;
                    renderOpts.hoverWorldPos = {u.pos.x, sim.terrain().sampleHeight(u.pos.x, u.pos.y), u.pos.y};
                    renderOpts.hoverRadius = 0.85f;
                    renderOpts.hoverHighlightColor = Color4{1.0f, 0.32f, 0.24f, 0.92f};
                    break;
                }
            }
        }
        for (auto it = clickMarkers.begin(); it != clickMarkers.end();) {
            it->age += dt;
            if (it->age >= it->lifetime) it = clickMarkers.erase(it);
            else ++it;
        }
        renderOpts.clickMarkers = clickMarkers;
        if (meta.rules.showMinimap || showWorldMap) {
            renderer.updateMinimap(sim.terrain(), currSnap, camera, renderOpts.enableFogOfWar);
        }
        renderer.renderScene(sim.terrain(), prevSnap, currSnap, alpha, camera, selectedUnits, renderOpts, false, fbW, fbH, dt);
        if (showEquipPopup) {
            EntityHandle preSel = selectedUnits.empty() ? sim.getMainHero(localPlayerId) : *selectedUnits.begin();
            if (auto pv = preSel.valid() ? sim.inspectUnit(preSel) : std::nullopt; pv && pv->isHero) {
                UpdateWowCharacterPreview(charSheetState, *pv, renderer, renderOpts.useHdArt, uiAnimTimeSec);
            }
        }

        if (mouseLook.cursorLocked) {
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouse;
        } else {
            ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
        }
        device->newFrameImGui();
        ImGui::NewFrame();

        ImGuiIO& io = ImGui::GetIO();
#ifdef _WIN32
        if (gameHwnd && io.WantTextInput != imeEnabled) {
            ImmAssociateContext(gameHwnd, io.WantTextInput ? savedImc : nullptr);
            imeEnabled = io.WantTextInput;
        }
#endif

        // 快捷键处理：1~8 技能，F1~F6 物品，R 普攻，T 天赋窗
        EntityHandle primarySel = selectedUnits.empty() ? kInvalidEntity : *selectedUnits.begin();
        auto primaryView = primarySel.valid() ? sim.inspectUnit(primarySel) : std::nullopt;
        // ---- Action bar page (stealth / shapeshift auto paging), default layout and hotkey labels ----
        if (primaryView) {
            const bool stanceActive = [&]() {
                for (const auto& bv : primaryView->buffViews) {
                    if (bv.buffId == "buff.base.stealth" || bv.buffId == "buff.class.bear_form" ||
                        bv.buffId == "buff.class.cat_form") return true;
                }
                return false;
            }();
            const bool stancePageFilled = [&]() {
                for (const auto& e : clientSettings.bar[1]) if (!e.empty()) return true;
                return false;
            }();
            actionBarPage = (stanceActive && stancePageFilled) ? 1 : 0;
            if (!clientSettings.barAutoFilled && clientSettings.barIsEmpty()) {
                for (std::size_t i = 0; i < primaryView->abilities.size() && i < kActionBarSlotCount; ++i)
                    clientSettings.bar[0][i] = primaryView->abilities[i].abilityId;
                clientSettings.barAutoFilled = true;
                clientSettingsDirty = true;
            }
            // Fix empty bar on selected companions: clientSettings.bar holds one static layout (the main
            // hero's ability ids), so selecting another hero with different abilities rendered empty slots
            // even though the companion still knew and cast its own abilities. Keep a per-hero layout so
            // selecting any hero (or switching main hero) always shows that hero's abilities.
            const uint64_t curHeroKey = primarySel.pack();
            if (actionBarHeroKey != curHeroKey) {
                if (actionBarHeroKey != 0) {
                    auto& saved = actionBarByHero[actionBarHeroKey];
                    for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
                        saved[static_cast<std::size_t>(i)] = clientSettings.bar[0][static_cast<std::size_t>(i)];
                    }
                }
                auto cached = actionBarByHero.find(curHeroKey);
                if (cached != actionBarByHero.end()) {
                    for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
                        clientSettings.bar[0][static_cast<std::size_t>(i)] = cached->second[static_cast<std::size_t>(i)];
                    }
                } else {
                    // New hero: seed its bar from its own ability book; entries the hero lacks are blank anyway.
                    bool anyMatch = false;
                    for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
                        const std::string& entry = clientSettings.bar[0][static_cast<std::size_t>(i)];
                        for (const auto& ab : primaryView->abilities) {
                            if (entry == ab.abilityId) { anyMatch = true; break; }
                        }
                        if (anyMatch) break;
                    }
                    if (!anyMatch) {
                        for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
                            auto& dst = clientSettings.bar[0][static_cast<std::size_t>(i)];
                            dst.clear();
                            if (static_cast<std::size_t>(i) < primaryView->abilities.size()) {
                                dst = primaryView->abilities[static_cast<std::size_t>(i)].abilityId;
                            }
                        }
                    }
                }
                actionBarHeroKey = curHeroKey;
            }
            // Auto-slot newly learned active abilities (spellbook, keystone talents, item-granted) into
            // the first empty slot on main bar[0], without overwriting existing slots or re-adding
            // abilities the hero already knew when first selected (preserving manually cleared slots).
            {
                auto itKnown = knownAbilitiesByHero.find(curHeroKey);
                if (itKnown == knownAbilitiesByHero.end()) {
                    auto& known = knownAbilitiesByHero[curHeroKey];
                    for (const auto& ab : primaryView->abilities) known.insert(ab.abilityId);
                } else {
                    auto& known = itKnown->second;
                    std::set<std::string> currentIds;
                    for (const auto& ab : primaryView->abilities) {
                        currentIds.insert(ab.abilityId);
                        if (!known.insert(ab.abilityId).second) continue;
                        if (ab.isPassive) continue;
                        bool alreadyOnBar = false;
                        for (int32_t p = 0; p < kActionBarPageCount && !alreadyOnBar; ++p) {
                            for (int32_t s = 0; s < kActionBarSlotCount; ++s) {
                                if (clientSettings.bar[static_cast<std::size_t>(p)][static_cast<std::size_t>(s)] == ab.abilityId) {
                                    alreadyOnBar = true;
                                    break;
                                }
                            }
                        }
                        if (!alreadyOnBar) {
                            for (int32_t s = 0; s < kActionBarSlotCount; ++s) {
                                if (clientSettings.bar[0][static_cast<std::size_t>(s)].empty()) {
                                    clientSettings.bar[0][static_cast<std::size_t>(s)] = ab.abilityId;
                                    clientSettingsDirty = true;
                                    break;
                                }
                            }
                        }
                    }
                    // Prune removed abilities (e.g. talent reset / unequip weapon) so re-acquiring them re-slots cleanly.
                    for (auto it = known.begin(); it != known.end(); ) {
                        if (currentIds.find(*it) == currentIds.end()) it = known.erase(it);
                        else ++it;
                    }
                }
            }
            // Hotkey badges (spellbook / tooltips) follow the key bound to the ability's action bar slot.
            for (auto& ab : primaryView->abilities) {
                ab.hotkey.clear();
                for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
                    if (clientSettings.bar[static_cast<std::size_t>(actionBarPage)][static_cast<std::size_t>(i)] == ab.abilityId) {
                        ab.hotkey = KeyBindLabel(clientSettings.binds[static_cast<std::size_t>(i)]);
                        break;
                    }
                }
            }
        }
        if (!isInitialClassPick && !primaryView) {
            selectedUnits.clear();
            EntityHandle fallbackHero = sim.getMainHero(localPlayerId);
            if (!fallbackHero.valid()) {
                for (EntityHandle h : sim.allAliveUnits()) {
                    if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == localPlayerId) {
                        fallbackHero = h;
                        break;
                    }
                }
            }
            if (fallbackHero.valid()) {
                if (auto iv = sim.inspectUnit(fallbackHero); iv) {
                    selectedUnits.insert(fallbackHero);
                    primarySel = fallbackHero;
                    primaryView = iv;
                    camera.target = {iv->pos.x, 0.0f, iv->pos.y};
                }
            }
        }

        // Snap camera on large teleports (Hearthstone / -hg / dungeon exit / waygate) even in FreeRts mode.
        static EntityHandle lastTeleportTrackHero = kInvalidEntity;
        static Vec2 lastTeleportTrackPos{0.0f, 0.0f};
        {
            EntityHandle trackH = sim.getMainHero(localPlayerId);
            if (trackH.valid()) {
                if (auto tiv = sim.inspectUnit(trackH); tiv) {
                    if (trackH == lastTeleportTrackHero && Vec2::distanceSq(tiv->pos, lastTeleportTrackPos) > 25.0f * 25.0f) {
                        camera.target = {tiv->pos.x, sim.terrain().sampleHeight(tiv->pos.x, tiv->pos.y), tiv->pos.y};
                        camera.resetFollowState();
                    }
                    lastTeleportTrackHero = trackH;
                    lastTeleportTrackPos = tiv->pos;
                }
            }
        }
        // 附近信息范围：只显示英雄周围的姓名板、掉落铭牌、飘字与日志，过滤远处信息
        const Vec2 nearbyHeroPos = primaryView ? primaryView->pos : Vec2{camera.target.x, camera.target.z};
        constexpr float kNearbyPlateDist = 36.0f;  // 血条/蓝条/等级/头像/增益/施法条/头顶标记
        constexpr float kNearbyTextDist = 30.0f;   // 战斗飘字与综合/战斗/拾取日志
        constexpr float kNearbyLootDist = 24.0f;   // 地面掉落铭牌与可破坏物耐久条
        auto isNearHero = [&](Vec2 pos, float maxDist) {
            return Vec2::distance(pos, nearbyHeroPos) <= maxDist;
        };

        // 聊天/日志历史喂入：把每个 tick 的飘字事件按内容归类进 战斗 / 拾取 / 系统
        if (currSnap.tick != chatFeedTick) {
            chatFeedTick = currSnap.tick;
            for (const auto& cev : currSnap.events) {
                if (cev.kind != VisualEventKind::FloatingText || cev.textOrFx.empty()) continue;
                if (!isNearHero(cev.pos, kNearbyTextDist)) continue;
                ChatLineUi ln;
                const std::string& t = cev.textOrFx;
                // Skip bare numeric combat damage/heal popups from chatLines (CombatLog tracks full combat history)
                {
                    std::size_t idx = (!t.empty() && (t[0] == '+' || t[0] == '-')) ? 1 : 0;
                    bool allDigits = (idx < t.size());
                    for (; idx < t.size() && allDigits; ++idx) {
                        if (t[idx] < '0' || t[idx] > '9') allDigits = false;
                    }
                    if (allDigits) continue;
                }
                if (t.find("掷骰") != std::string::npos) {
                    ln.cat = 2;
                    ln.color = IM_COL32(255, 220, 120, 245);
                } else if (t.find("拾取") != std::string::npos || t.find("获得") != std::string::npos) {
                    ln.cat = 2;
                    ln.color = IM_COL32(150, 224, 150, 245);
                } else if (t.find("暴击") != std::string::npos || t.find("治疗") != std::string::npos ||
                           t.find("伤害") != std::string::npos || t.find("连击") != std::string::npos) {
                    ln.cat = 1;
                    ln.color = IM_COL32(255, 210, 120, 245);
                } else if (t.find("等级上限") != std::string::npos || t.find("不提供经验") != std::string::npos ||
                           t.find("无法获得经验") != std::string::npos) {
                    ln.cat = 3;
                    ln.color = IM_COL32(255, 186, 86, 255);
                } else {
                    ln.cat = 3;
                    ln.color = IM_COL32(216, 210, 186, 235);
                }
                ln.text = t;
                attachChatItemLinks(ln);
                chatLines.push_back(std::move(ln));
                while (chatLines.size() > 240) chatLines.pop_front();
                chatAutoScroll = true;
            }
        }

        if (lockedTarget.valid() && !sim.isUnitAlive(lockedTarget)) {
            lockedTarget = kInvalidEntity;
        }
        if (focusTarget.valid() && !sim.isUnitAlive(focusTarget)) {
            focusTarget = kInvalidEntity;
        }
        if (uiMouseoverPrev.valid() && !sim.isUnitAlive(uiMouseoverPrev)) {
            uiMouseoverPrev = kInvalidEntity;
        }

        // WoW Mouseover Target: UI unit-frame hover (from previous frame) takes priority,
        // otherwise pick the alive 3D unit directly under the cursor when not over UI or cursor-locked.
        EntityHandle activeMouseoverTarget = uiMouseoverPrev;
        uiMouseoverThisFrame = kInvalidEntity;
        if (!activeMouseoverTarget.valid() && !io.WantCaptureMouse && !mouseLook.cursorLocked && !showClassSelectModal) {
            activeMouseoverTarget = pickUnitUnderCursor(true, true, 46.0f);
        }

        // Context cursor: crosshair over hostile units (also over unit frames), hand over friendly NPCs / loot.
        worldHoverCursor = WorldHoverCursor::None;
        if (!mouseLook.cursorLocked && !showClassSelectModal) {
            if (activeMouseoverTarget.valid()) {
                const int32_t moOwner = sim.getUnitOwner(activeMouseoverTarget);
                worldHoverCursor = (isFriendlyOwner(moOwner)) ? WorldHoverCursor::Friendly : WorldHoverCursor::Enemy;
            } else if (!io.WantCaptureMouse) {
                for (const auto& gi : currSnap.groundItems) {
                    Vec2 sn;
                    if (!renderer.worldToScreen({gi.pos.x, gi.height + 1.15f, gi.pos.y}, camera, aspect, sn)) continue;
                    if (std::fabs(io.MousePos.x - sn.x * fbW) <= 70.0f && std::fabs(io.MousePos.y - sn.y * fbH) <= 16.0f) {
                        worldHoverCursor = WorldHoverCursor::Loot;
                        break;
                    }
                }
            }
        }

        // Unified WoW target resolution for Mouseover / Locked Target / Alt-Self-Cast and Action-Bar OOR indicator
        auto resolveEffectiveCastTarget = [&](const AbilityView& ab, bool altSelfCast) -> EntityHandle {
            if (!primarySel.valid()) return kInvalidEntity;
            const AbilityTargetMode tmode = ClassifyAbilityTarget(ab);
            // Ctrl = Focus quick-cast: casts at the focus target regardless of hover / locked target.
            if (io.KeyCtrl && focusTarget.valid() && sim.isUnitAlive(focusTarget) &&
                (tmode == AbilityTargetMode::UnitTarget || tmode == AbilityTargetMode::AllyTarget)) {
                const int32_t fo = sim.getUnitOwner(focusTarget);
                const bool friendlyFocus = isFriendlyOwner(fo);
                if (tmode == AbilityTargetMode::AllyTarget ? friendlyFocus : !friendlyFocus) return focusTarget;
            }
            if (tmode == AbilityTargetMode::AllyTarget) {
                if (altSelfCast) return primarySel;
                if (activeMouseoverTarget.valid() && sim.isUnitAlive(activeMouseoverTarget)) {
                    const int32_t mo = sim.getUnitOwner(activeMouseoverTarget);
                    if (isFriendlyOwner(mo)) return activeMouseoverTarget;
                }
                if (lockedTarget.valid() && sim.isUnitAlive(lockedTarget)) {
                    const int32_t lo = sim.getUnitOwner(lockedTarget);
                    if (isFriendlyOwner(lo)) return lockedTarget;
                }
                return primarySel; // WoW Auto Self-Cast fallback for friendly spells
            }
            if (tmode == AbilityTargetMode::UnitTarget) {
                if (activeMouseoverTarget.valid() && sim.isUnitAlive(activeMouseoverTarget)) {
                    const int32_t mo = sim.getUnitOwner(activeMouseoverTarget);
                    if (!isFriendlyOwner(mo)) return activeMouseoverTarget;
                }
                if (lockedTarget.valid() && sim.isUnitAlive(lockedTarget)) {
                    const int32_t lo = sim.getUnitOwner(lockedTarget);
                    if (!isFriendlyOwner(lo)) return lockedTarget;
                }
            }
            return kInvalidEntity;
        };
        auto isAbilityOutOfRange = [&](const AbilityView& ab) -> bool {
            if (!primaryView || ab.isPassive) return false;
            const AbilityTargetMode tmode = ClassifyAbilityTarget(ab);
            if (tmode != AbilityTargetMode::UnitTarget && tmode != AbilityTargetMode::AllyTarget) return false;
            EntityHandle rangeTgt = resolveEffectiveCastTarget(ab, io.KeyAlt);
            if (!rangeTgt.valid() && tmode == AbilityTargetMode::UnitTarget &&
                primaryView->currentTarget.valid() && sim.isUnitAlive(primaryView->currentTarget)) {
                const int32_t co = sim.getUnitOwner(primaryView->currentTarget);
                if (!isFriendlyOwner(co)) rangeTgt = primaryView->currentTarget;
            }
            if (!rangeTgt.valid() || rangeTgt == primarySel) return false;
            float tx = 0.0f, ty = 0.0f;
            if (!sim.getUnitPos(rangeTgt, tx, ty)) return false;
            const float dist = Vec2::distance(primaryView->pos, {tx, ty});
            if (ab.castRange > 0.1f && dist > ab.castRange + 0.05f) return true;
            if (ab.minRange > 0.01f && dist < ab.minRange - 0.05f) return true;
            return false;
        };
        auto triggerAbilitySlot = [&](int slotIdx, EntityHandle forcedTarget = kInvalidEntity) {
            if (!primaryView || slotIdx < 0 || slotIdx >= static_cast<int>(primaryView->abilities.size())) return;
            pendingAttack = false;
            const auto& ab = primaryView->abilities[static_cast<std::size_t>(slotIdx)];
            const bool needsCpNow = (primaryView->resourceType == ResourceType::Energy &&
                                     ab.comboDelta < 0 && primaryView->comboPoints <= 0) ||
                                    (ab.abilityId == "ability.warlock.soul_fire" && primaryView->soulShards <= 0);
            const AbilityTargetMode tmode = ClassifyAbilityTarget(ab);
            EntityHandle castTgt = needsCpNow ? kInvalidEntity
                                 : (forcedTarget.valid() ? forcedTarget : resolveEffectiveCastTarget(ab, io.KeyAlt));
            Vec2 tgtPos = primaryView->pos;
            bool castDirectlyOnUnit = false;
            if (castTgt.valid() && (tmode == AbilityTargetMode::UnitTarget || tmode == AbilityTargetMode::AllyTarget) &&
                sim.getUnitPos(castTgt, tgtPos.x, tgtPos.y)) {
                castDirectlyOnUnit = true;
            }
            if (!needsCpNow && tmode != AbilityTargetMode::SelfCast && !castDirectlyOnUnit) {
                pendingCastSlot = (pendingCastSlot == slotIdx) ? -1 : slotIdx;
            } else {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.kind = SimCommandKind::CastAbilitySlot;
                cmd.units = {primarySel};
                if (castDirectlyOnUnit) cmd.units.push_back(castTgt);
                cmd.slotIndex = slotIdx;
                cmd.targetPos = castDirectlyOnUnit ? tgtPos : primaryView->pos;
                pushCommand(std::move(cmd));
                if (castDirectlyOnUnit) {
                    spawnClickMarker(tgtPos, DamageSchoolColor(ab.damageSchool), 0.85f);
                }
            }
        };

        // Action bar entry helpers: an entry is either an ability prototype id or "macro:<index>".
        auto barEntryAt = [&](int32_t slot) -> const std::string& {
            const int32_t page = std::clamp(actionBarPage, 0, kActionBarPageCount - 1);
            const int32_t s = std::clamp(slot, 0, kActionBarSlotCount - 1);
            return clientSettings.bar[static_cast<std::size_t>(page)][static_cast<std::size_t>(s)];
        };
        auto abilityIndexOf = [&](std::string_view abilityId) -> int {
            if (!primaryView) return -1;
            for (std::size_t i = 0; i < primaryView->abilities.size(); ++i)
                if (primaryView->abilities[i].abilityId == abilityId) return static_cast<int>(i);
            return -1;
        };
        auto macroIndexFromEntry = [&](std::string_view entry) -> int32_t {
            const std::string_view prefix = kBarMacroPrefix;
            if (entry.size() > prefix.size() && entry.starts_with(prefix)) {
                try { return std::stoi(std::string(entry.substr(prefix.size()))); } catch (...) { return -1; }
            }
            return -1;
        };

        // ---- WoW-style macro runner: /cast [@mouseover,help][@target,help][@player] <ability> ----
        // Also supports /stopcasting, /startattack, /focus, /clearfocus and /use <item>.
        auto runMacro = [&](int32_t macroIdx) {
            if (macroIdx < 0 || macroIdx >= kMacroSlotCount || !primaryView) return;
            const std::string& body = clientSettings.macros[static_cast<std::size_t>(macroIdx)].body;
            if (body.empty()) return;

            auto trimView = [](std::string_view sv) {
                while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
                while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
                return sv;
            };
            // Condition group e.g. "@mouseover,help" -> {satisfied, unit}
            auto evalCondition = [&](std::string_view group) -> std::pair<bool, EntityHandle> {
                EntityHandle unit = lockedTarget;
                bool ok = true;
                std::size_t p = 0;
                while (p <= group.size()) {
                    const std::size_t comma = group.find(',', p);
                    const std::string_view tok = trimView(group.substr(p, comma == std::string_view::npos ? std::string_view::npos : comma - p));
                    if (!tok.empty()) {
                        if (tok.front() == '@') {
                            const std::string_view which = tok.substr(1);
                            if (which == "mouseover") unit = activeMouseoverTarget;
                            else if (which == "target") unit = lockedTarget;
                            else if (which == "player") unit = primarySel;
                            else if (which == "focus") unit = focusTarget;
                            else if (which == "none") unit = kInvalidEntity;
                            else ok = false;
                        } else if (tok == "help" || tok == "harm" || tok == "exists" || tok == "dead") {
                            const bool alive = unit.valid() && sim.isUnitAlive(unit);
                            if (tok == "exists") { if (!alive) ok = false; }
                            else if (tok == "dead") { if (!unit.valid() || alive) ok = false; }
                            else {
                                if (!alive) ok = false;
                                else {
                                    const int32_t o = sim.getUnitOwner(unit);
                                    const bool friendly = isFriendlyOwner(o);
                                    if ((tok == "help") != friendly) ok = false;
                                }
                            }
                        } else {
                            ok = false; // unknown condition token
                        }
                    }
                    if (comma == std::string_view::npos) break;
                    p = comma + 1;
                }
                return {ok, unit};
            };

            std::vector<std::string_view> lines;
            {
                std::string_view rest = body;
                std::size_t start = 0;
                for (std::size_t i = 0; i <= rest.size(); ++i) {
                    if (i == rest.size() || rest[i] == '\n' || rest[i] == ';') {
                        const std::string_view ln = trimView(rest.substr(start, i - start));
                        if (!ln.empty()) lines.push_back(ln);
                        start = i + 1;
                    }
                }
            }
            for (std::string_view line : lines) {
                if (line.empty() || line.front() != '/') continue;
                const std::size_t sp = line.find(' ');
                std::string cmd(line.substr(1, sp == std::string_view::npos ? std::string_view::npos : sp - 1));
                std::transform(cmd.begin(), cmd.end(), cmd.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                const std::string_view rest = (sp == std::string_view::npos) ? std::string_view{} : trimView(line.substr(sp + 1));

                if (cmd == "stopcasting") {
                    SimCommand c;
                    c.tick = sim.currentTick();
                    c.kind = SimCommandKind::StopCasting;
                    c.units = {primarySel};
                    pushCommand(std::move(c));
                } else if (cmd == "startattack") {
                    EntityHandle tgt = lockedTarget.valid() ? lockedTarget : activeMouseoverTarget;
                    if (tgt.valid() && sim.isUnitAlive(tgt)) {
                        SimCommand c;
                        c.tick = sim.currentTick();
                        c.kind = SimCommandKind::AttackTarget;
                        c.units = {tgt, primarySel};
                        pushCommand(std::move(c));
                        lockedTarget = tgt;
                        suppressAutoTarget = false;
                    }
                } else if (cmd == "focus") {
                    EntityHandle tgt = lockedTarget.valid() ? lockedTarget : activeMouseoverTarget;
                    if (tgt.valid() && sim.isUnitAlive(tgt)) {
                        focusTarget = tgt;
                        audio.playSfx("sfx.click", 0.55f);
                    }
                } else if (cmd == "clearfocus") {
                    focusTarget = kInvalidEntity;
                } else if (cmd == "use") {
                    const std::string want = LowerNoSpace(rest);
                    for (const auto& it : primaryView->inventory) {
                        if (!it.occupied) continue;
                        if (LowerNoSpace(it.displayName) == want || LowerNoSpace(it.itemId) == want) {
                            SimCommand c;
                            c.tick = sim.currentTick();
                            c.kind = SimCommandKind::UseItemSlot;
                            c.units = {primarySel};
                            c.slotIndex = it.slot;
                            pushCommand(std::move(c));
                            break;
                        }
                    }
                } else if (cmd == "cast") {
                    std::string_view r = rest;
                    std::vector<std::string_view> conds;
                    while (!r.empty() && r.front() == '[') {
                        const std::size_t close = r.find(']');
                        if (close == std::string_view::npos) break;
                        conds.push_back(r.substr(1, close - 1));
                        r = trimView(r.substr(close + 1));
                    }
                    const std::string want = LowerNoSpace(r);
                    if (want.empty()) continue;
                    int abIdx = -1;
                    for (std::size_t i = 0; i < primaryView->abilities.size(); ++i) {
                        const auto& ab = primaryView->abilities[i];
                        if (LowerNoSpace(ab.displayName) == want || LowerNoSpace(ab.abilityId) == want) {
                            abIdx = static_cast<int>(i);
                            break;
                        }
                    }
                    if (abIdx < 0) continue;
                    EntityHandle condTarget = kInvalidEntity;
                    bool condOk = conds.empty();
                    for (const std::string_view c : conds) {
                        auto [sat, unit] = evalCondition(c);
                        if (sat) { condTarget = unit; condOk = true; break; }
                    }
                    if (!condOk) continue;
                    triggerAbilitySlot(abIdx, condTarget);
                }
            }
        };

        if (!io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_B)) {
                showShopPopup = !showShopPopup;
                if (showShopPopup) shopWindowState.activeShopChosen = false;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_E) && io.KeyShift) {
                showEnchanterPopup = !showEnchanterPopup;
                if (showEnchanterPopup) enchanterWindowState.activeNpcChosen = false;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_I)) showBagPopup = !showBagPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_K)) showSkillPopup = !showSkillPopup;
            // D 键在所有视角下都用于移动/平移镜头，副本统一用 Shift+D（或微菜单按钮）
            if (ImGui::IsKeyPressed(ImGuiKey_D) && io.KeyShift) showDungeonPopup = !showDungeonPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_J) || ImGui::IsKeyPressed(ImGuiKey_F9)) showQuestPopup = !showQuestPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_F10)) showCombatLogPanel = !showCombatLogPanel;
            if (ImGui::IsKeyPressed(ImGuiKey_Z)) showCombatStatsPanel = !showCombatStatsPanel;
            if (ImGui::IsKeyPressed(ImGuiKey_F7)) showMacroPopup = !showMacroPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_F11)) showGearSetPopup = !showGearSetPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_F12)) hudEditMode = !hudEditMode;
            if (ImGui::IsKeyPressed(ImGuiKey_X)) showLootWindow = !showLootWindow;
            if (ImGui::IsKeyPressed(ImGuiKey_F8)) showNetLobby = !showNetLobby;
            if (ImGui::IsKeyPressed(ImGuiKey_M)) showWorldMap = !showWorldMap;
            if (ImGui::IsKeyPressed(ImGuiKey_N)) showRtsPopup = !showRtsPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_U)) showReputationPopup = !showReputationPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_Y)) showMountPopup = !showMountPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_O)) showGlyphPopup = !showGlyphPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_G) && !showClassSelectModal) {
                EntityHandle hMount = resolvePlayerControlUnit();
                if (hMount.valid()) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::ToggleMount;
                    cmd.units = {hMount};
                    pushCommand(std::move(cmd));
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_V)) {
                sim.clearCameraDirective();
                camera.toggleFirstThirdPerson();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_L)) {
                sim.clearCameraDirective();
                camera.cycleMode();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Space) && !showClassSelectModal) {
                EntityHandle hJump = resolvePlayerControlUnit();
                if (hJump.valid()) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::JumpUnit;
                    cmd.units = {hJump};
                    pushCommand(std::move(cmd));
                }
            }
            if ((ImGui::IsKeyPressed(ImGuiKey_NumLock) || ImGui::IsKeyPressed(ImGuiKey_GraveAccent)) &&
                !showClassSelectModal) {
                autoRunActive = !autoRunActive;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_P) && !showClassSelectModal) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.player = localPlayerId;
                cmd.kind = SimCommandKind::SetHeroAutoAI;
                cmd.slotIndex = sim.isHeroAutoAIEnabled(localPlayerId) ? 0 : 1;
                pushCommand(std::move(cmd));
                audio.playSfx("sfx.click", 0.6f);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Home) && primaryView) {
                sim.clearCameraDirective();
                if (camera.followMode == CameraFollowMode::FreeRts) {
                    camera.setMode(CameraFollowMode::HeroLock);
                }
                camera.target = {primaryView->pos.x, 0.0f, primaryView->pos.y};
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                unlockMouseLook();
                showWorldMap = false;
                sim.stopCinematic();
                sim.clearCameraDirective();
                sim.closeDialogue();
                pendingBuildProto.clear();
                pendingCastSlot = -1;
                pendingAttack = false;
                lockedTarget = kInvalidEntity;
                suppressAutoTarget = true;
            }
        }
        if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_H)) {
            if (io.KeyShift) {
                showPvpPopup = !showPvpPopup;
            } else {
                showClassSelectModal = !showClassSelectModal;
                if (showClassSelectModal) syncPartyDraftOnOpen = true;
            }
        }
        if (!io.WantTextInput && !showClassSelectModal && primaryView) {
            if (ImGui::IsKeyPressed(ImGuiKey_T)) showTalentPopup = !showTalentPopup;
            if (ImGui::IsKeyPressed(ImGuiKey_C)) showEquipPopup = !showEquipPopup;
            // 技能统一 1~8（任意视角；支持 Mouseover 悬停施法、Alt 自我施法、锁定目标直释），物品 F1~F6，普攻 R
            // Action bar hotkeys: 12 re-bindable slots (see the keybind panel); macros bound to a slot also fire here.
            for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
                const auto& bind = clientSettings.binds[static_cast<std::size_t>(i)];
                if (bind.key == 0) continue;
                if (!ImGui::IsKeyPressed(static_cast<ImGuiKey>(bind.key))) continue;
                const bool modsMatch = (bind.ctrl == io.KeyCtrl && bind.alt == io.KeyAlt && bind.shift == io.KeyShift);
                // WoW Alt self-cast: Alt + an unmodified slot key still fires that slot (self-cast path).
                const bool altSelfFallback = !bind.ctrl && !bind.alt && !bind.shift &&
                                             io.KeyAlt && !io.KeyCtrl && !io.KeyShift;
                if (!modsMatch && !altSelfFallback) continue;
                const std::string entry = barEntryAt(i);
                if (entry.empty()) continue;
                if (const int32_t macroIdx = macroIndexFromEntry(entry); macroIdx >= 0) {
                    runMacro(macroIdx);
                } else if (const int abIdx = abilityIndexOf(entry); abIdx >= 0) {
                    triggerAbilitySlot(abIdx);
                }
            }
            // WoW 经典 Tab 切目标：优先 110° 镜头前向视野锥 + 无视线遮挡 + 交战中敌对目标，Shift+Tab 反向轮切
            if (ImGui::IsKeyPressed(ImGuiKey_Tab)) {
                struct CandTarget {
                    EntityHandle h;
                    int bucket = 3;
                    float score = 0.0f;
                };
                Vec2 lookFwd = camera.flatForwardXZ();
                if (lookFwd.lengthSq() < 1e-4f) {
                    const float hf = findUnitFacingInSnap(primarySel, 0.0f);
                    lookFwd = {std::sin(hf), std::cos(hf)};
                } else {
                    lookFwd = lookFwd.normalized();
                }
                constexpr float kConeCosHalfAngle = 0.573576f; // cos(55 deg) -> 110-deg forward vision cone
                std::vector<CandTarget> cands;
                for (const auto& u : currSnap.units) {
                    if (isFriendlyOwner(u.owner) || u.hp <= 0.0f) continue;
                    const float d2 = Vec2::distanceSq(primaryView->pos, u.pos);
                    if (d2 > 32.0f * 32.0f) continue;
                    const float dist = std::sqrt(d2);
                    const float dotFwd = (dist > 1e-3f)
                        ? Vec2::dot((u.pos - primaryView->pos) / dist, lookFwd)
                        : 1.0f;
                    const bool inCone = (dotFwd >= kConeCosHalfAngle);
                    const bool hasLos = sim.hasCombatLineOfSight(primaryView->pos, u.pos, MovementType::Ground);
                    const int bucket = (inCone && hasLos && u.inCombat) ? 0
                                     : ((inCone && hasLos) ? 1
                                     : (hasLos ? 2 : 3));
                    const float score = dist + (1.0f - std::clamp(dotFwd, -1.0f, 1.0f)) * 6.5f;
                    cands.push_back({u.handle, bucket, score});
                }
                std::sort(cands.begin(), cands.end(), [](const CandTarget& a, const CandTarget& b) {
                    if (a.bucket != b.bucket) return a.bucket < b.bucket;
                    if (std::abs(a.score - b.score) > 1e-3f) return a.score < b.score;
                    return a.h.index < b.h.index;
                });
                if (!cands.empty()) {
                    int curIdx = -1;
                    for (int ci = 0; ci < static_cast<int>(cands.size()); ++ci) {
                        if (cands[static_cast<std::size_t>(ci)].h == lockedTarget) { curIdx = ci; break; }
                    }
                    const int n = static_cast<int>(cands.size());
                    const int nextIdx = io.KeyShift
                        ? ((curIdx <= 0) ? (n - 1) : (curIdx - 1))
                        : ((curIdx + 1) % n);
                    lockedTarget = cands[static_cast<std::size_t>(nextIdx)].h;
                    suppressAutoTarget = false;
                    pendingAttack = false;
                    audio.playSfx("sfx.click", 0.55f);
                }
            }
            // P0-4: WoW 焦点目标 —— F 将当前目标设为焦点，Shift+F 清除
            if (ImGui::IsKeyPressed(ImGuiKey_F)) {
                if (io.KeyShift) {
                    focusTarget = kInvalidEntity;
                    audio.playSfx("sfx.click", 0.5f);
                } else {
                    EntityHandle wantFocus = kInvalidEntity;
                    if (lockedTarget.valid() && sim.isUnitAlive(lockedTarget)) wantFocus = lockedTarget;
                    else if (primaryView->currentTarget.valid() && sim.isUnitAlive(primaryView->currentTarget)) {
                        wantFocus = primaryView->currentTarget;
                    }
                    if (wantFocus.valid()) {
                        focusTarget = wantFocus;
                        audio.playSfx("sfx.click", 0.6f);
                    }
                }
            }
            // 普通攻击热键统一 [R]
            if (ImGui::IsKeyPressed(ImGuiKey_R)) {
                pendingCastSlot = -1;
                pendingAttack = !pendingAttack;
            }
            const ImGuiKey itemKeys[6] = {ImGuiKey_F1, ImGuiKey_F2, ImGuiKey_F3, ImGuiKey_F4, ImGuiKey_F5, ImGuiKey_F6};
            if (!sim.activeDialogue().open) {
                for (int i = 0; i < 6; ++i) {
                    if (ImGui::IsKeyPressed(itemKeys[i])) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::UseItemSlot;
                        cmd.units = {primarySel};
                        cmd.slotIndex = i;
                        pushCommand(std::move(cmd));
                    }
                }
            }
        }

        if (!io.WantCaptureMouse && !mouseLook.cursorLocked) {
            if (io.MouseWheel != 0.0f) {
                sim.clearCameraDirective();
                camera.zoom(io.MouseWheel);
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if (!pendingBuildProto.empty()) {
                    Vec2 wp;
                    if (renderer.screenToWorld(io.MousePos.x / fbW, io.MousePos.y / fbH, camera, aspect, sim.terrain(), wp)) {
                        auto workers = sim.allPlayerWorkers(localPlayerId);
                        if (!workers.empty()) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::ConstructBuilding;
                            cmd.units = {workers.front()};
                            cmd.protoOrAbilityId = pendingBuildProto;
                            cmd.targetPos = wp;
                            pushCommand(std::move(cmd));
                            audio.playSfx("sfx.click", 0.8f);
                        }
                    }
                    pendingBuildProto.clear();
                } else if (pendingCastSlot >= 0 && primarySel.valid()) {
                    const AbilityTargetMode tmode = (primaryView && pendingCastSlot < static_cast<int>(primaryView->abilities.size()))
                        ? ClassifyAbilityTarget(primaryView->abilities[static_cast<std::size_t>(pendingCastSlot)])
                        : AbilityTargetMode::GroundArea;
                    const Color4 markerCol = (primaryView && pendingCastSlot < static_cast<int>(primaryView->abilities.size()))
                        ? DamageSchoolColor(primaryView->abilities[static_cast<std::size_t>(pendingCastSlot)].damageSchool)
                        : Color4{0.40f, 0.85f, 1.0f, 1.0f};
                    if (tmode == AbilityTargetMode::UnitTarget || tmode == AbilityTargetMode::AllyTarget) {
                        // Dota 风格：指向性技能必须点中目标单位，点空地则取消
                        const bool allyPick = (tmode == AbilityTargetMode::AllyTarget);
                        EntityHandle tgt = kInvalidEntity;
                        float bestPx = 54.0f;
                        for (const auto& u : currSnap.units) {
                            if (u.hp <= 0.0f) continue;
                            if (allyPick ? !isFriendlyOwner(u.owner) : isFriendlyOwner(u.owner)) continue;
                            Vec2 sn;
                            if (!renderer.worldToScreen({u.pos.x, u.height + u.jumpZ + 0.7f, u.pos.y}, camera, aspect, sn)) continue;
                            float d = Vec2::distance({sn.x * fbW, sn.y * fbH}, {io.MousePos.x, io.MousePos.y});
                            if (d < bestPx) { bestPx = d; tgt = u.handle; }
                        }
                        if (tgt.valid()) {
                            lockedTarget = tgt;
                            suppressAutoTarget = false;
                            float tx = 0.0f, ty = 0.0f;
                            if (sim.getUnitPos(tgt, tx, ty)) {
                                SimCommand cmd;
                                cmd.tick = sim.currentTick();
                                cmd.kind = SimCommandKind::CastAbilitySlot;
                                cmd.units = {primarySel, tgt};
                                cmd.slotIndex = pendingCastSlot;
                                cmd.targetPos = {tx, ty};
                                pushCommand(std::move(cmd));
                                spawnClickMarker({tx, ty}, markerCol, 0.85f);
                            }
                        }
                    } else {
                        Vec2 wp;
                        if (renderer.screenToWorld(io.MousePos.x / fbW, io.MousePos.y / fbH, camera, aspect, sim.terrain(), wp)) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::CastAbilitySlot;
                            cmd.units = {primarySel};
                            cmd.slotIndex = pendingCastSlot;
                            cmd.targetPos = wp;
                            pushCommand(std::move(cmd));
                            spawnClickMarker(wp, markerCol, tmode == AbilityTargetMode::GroundPoint ? 0.80f : 0.95f);
                        }
                    }
                    pendingCastSlot = -1;
                } else if (pendingAttack && primarySel.valid()) {
                    // 普通攻击瞄准：左键点敌人=锁定攻击，点地面=攻击移动 (Dota 风格)
                    EntityHandle tgt = kInvalidEntity;
                    float bestPx = 54.0f;
                    for (const auto& u : currSnap.units) {
                        if (isFriendlyOwner(u.owner) || u.hp <= 0.0f) continue;
                        Vec2 sn;
                        if (!renderer.worldToScreen({u.pos.x, u.height + u.jumpZ + 0.7f, u.pos.y}, camera, aspect, sn)) continue;
                        float d = Vec2::distance({sn.x * fbW, sn.y * fbH}, {io.MousePos.x, io.MousePos.y});
                        if (d < bestPx) { bestPx = d; tgt = u.handle; }
                    }
                    if (tgt.valid()) {
                        lockedTarget = tgt;
                        suppressAutoTarget = false;
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::AttackTarget;
                        cmd.units.push_back(tgt); // units[0] = target enemy
                        for (EntityHandle h : selectedUnits) {
                            if (sim.getUnitOwner(h) == localPlayerId) cmd.units.push_back(h);
                        }
                        if (cmd.units.size() >= 2) {
                            pushCommand(std::move(cmd));
                            audio.playSfx("sfx.click", 0.75f);
                            float ex = 0.0f, ey = 0.0f;
                            if (sim.getUnitPos(tgt, ex, ey)) {
                                spawnClickMarker({ex, ey}, Color4{1.0f, 0.30f, 0.24f, 1.0f}, 0.85f);
                            }
                        }
                    } else {
                        Vec2 wp;
                        if (renderer.screenToWorld(io.MousePos.x / fbW, io.MousePos.y / fbH, camera, aspect, sim.terrain(), wp)) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::AttackMoveUnits;
                            for (EntityHandle h : selectedUnits) {
                                if (sim.getUnitOwner(h) == localPlayerId) cmd.units.push_back(h);
                            }
                            cmd.targetPos = wp;
                            if (!cmd.units.empty()) {
                                pushCommand(std::move(cmd));
                                spawnClickMarker(wp, Color4{1.0f, 0.55f, 0.22f, 1.0f});
                            }
                        }
                    }
                    pendingAttack = false;
                } else if (!camera.isDirectControlMode()) {
                    draggingBox = true;
                    dragStart = dragEnd = {io.MousePos.x, io.MousePos.y};
                }
            }
            // LMB free-orbit drag is handled before renderScene() via raw GLFW cursor lock;
            // only treat a clean non-dragged LMB release as a world target pick.
            if (camera.isDirectControlMode() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !lmbOrbitDragged &&
                pendingBuildProto.empty() && pendingCastSlot < 0 && !pendingAttack) {
                EntityHandle bestH = pickUnitUnderCursor(true, true, 48.0f);
                if (bestH.valid() && sim.getUnitOwner(bestH) == localPlayerId) {
                    selectedUnits.clear();
                    selectedUnits.insert(bestH);
                    playUnitVoiceCue(bestH, "ready");
                } else if (bestH.valid()) {
                    lockedTarget = bestH;
                    suppressAutoTarget = false;
                    audio.playSfx("sfx.click", 0.55f);
                } else {
                    lockedTarget = kInvalidEntity;
                    suppressAutoTarget = true;
                }
            }
            if (draggingBox && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                dragEnd = {io.MousePos.x, io.MousePos.y};
            }
            if (draggingBox && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                draggingBox = false;
                float x0 = std::min(dragStart.x, dragEnd.x);
                float y0 = std::min(dragStart.y, dragEnd.y);
                float x1 = std::max(dragStart.x, dragEnd.x);
                float y1 = std::max(dragStart.y, dragEnd.y);
                bool isClick = (x1 - x0 < 8.0f && y1 - y0 < 8.0f);
                EntityHandle bestH = isClick ? pickUnitUnderCursor(true, true, 42.0f) : kInvalidEntity;
                std::set<EntityHandle> boxUnits;
                if (!isClick) {
                    for (const auto& u : currSnap.units) {
                        Vec2 sn;
                        if (!renderer.worldToScreen({u.pos.x, u.height + 0.6f, u.pos.y}, camera, aspect, sn)) continue;
                        const float sx = sn.x * fbW, sy = sn.y * fbH;
                        if (u.owner == localPlayerId && sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) {
                            boxUnits.insert(u.handle);
                        }
                    }
                }
                if (isClick) {
                    if (bestH.valid()) {
                        const int32_t clickedOwner = sim.getUnitOwner(bestH);
                        const bool hasOwnSelected = primarySel.valid() && sim.getUnitOwner(primarySel) == localPlayerId;
                        if (clickedOwner != localPlayerId && hasOwnSelected) {
                            lockedTarget = bestH;
                            suppressAutoTarget = false;
                            audio.playSfx("sfx.click", 0.55f);
                        } else {
                            selectedUnits.clear();
                            selectedUnits.insert(bestH);
                            playUnitVoiceCue(bestH, "ready");
                        }
                    } else {
                        lockedTarget = kInvalidEntity;
                        suppressAutoTarget = true;
                    }
                } else {
                    selectedUnits = std::move(boxUnits);
                }
            }
            const bool triggerRightOrder = camera.isDirectControlMode()
                ? (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !rmbOrbitDragged)
                : ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            if (triggerRightOrder && !selectedUnits.empty()) {
                pendingCastSlot = -1;
                pendingAttack = false;
                playUnitVoiceCue(*selectedUnits.begin(), "yes");
                // First check if right-clicking directly on an Enchanter NPC -> open Enchanter window & walk closer if needed
                EntityHandle clickedEnchNpc = kInvalidEntity;
                {
                    EntityHandle cand = pickUnitUnderCursor(true, true, 48.0f);
                    if (cand.valid()) {
                        const auto enchs = sim.allEnchanterNpcs();
                        for (int ei = 0; ei < static_cast<int>(enchs.size()); ++ei) {
                            if (enchs[static_cast<std::size_t>(ei)] == cand) {
                                clickedEnchNpc = cand;
                                enchanterWindowState.activeNpcIdx = ei;
                                enchanterWindowState.activeNpcChosen = true;
                                break;
                            }
                        }
                    }
                }
                if (clickedEnchNpc.valid()) {
                    showEnchanterPopup = true;
                    audio.playSfx("sfx.click", 0.75f);
                    EntityHandle hHero = resolvePlayerControlUnit();
                    float nx = 0.0f, ny = 0.0f, hx = 0.0f, hy = 0.0f;
                    if (hHero.valid() && sim.getUnitPos(clickedEnchNpc, nx, ny) && sim.getUnitPos(hHero, hx, hy)) {
                        if (Vec2::distance({hx, hy}, {nx, ny}) > 10.5f) {
                            // 走到附魔商人交互范围内的可达点（直接点 NPC 中心常被碰撞占格挡死）
                            sim.approachMerchant(hHero, {nx, ny}, 12.0f);
                        }
                    }
                } else {
                // Next check if right-clicking directly on an enemy unit -> lock single-target focus attack!
                EntityHandle clickedEnemy = pickUnitUnderCursor(false, true, 46.0f);
                if (clickedEnemy.valid()) {
                    lockedTarget = clickedEnemy;
                    suppressAutoTarget = false;
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::AttackTarget;
                    cmd.units.push_back(clickedEnemy); // units[0] = target enemy
                    for (EntityHandle h : selectedUnits) {
                        if (sim.getUnitOwner(h) == localPlayerId && !sim.isCompanionHero(h)) cmd.units.push_back(h);
                    }
                    if (cmd.units.size() < 2) {
                        if (EntityHandle mh = sim.getMainHero(localPlayerId); mh.valid()) cmd.units.push_back(mh);
                    }
                    if (cmd.units.size() >= 2) {
                        pushCommand(std::move(cmd));
                        audio.playSfx("sfx.click", 0.75f);
                        float ex = 0.0f, ey = 0.0f;
                        if (sim.getUnitPos(clickedEnemy, ex, ey)) {
                            spawnClickMarker({ex, ey}, Color4{1.0f, 0.30f, 0.24f, 1.0f}, 0.85f);
                        }
                    }
                } else {
                    // Right-click a ground-loot nameplate -> manual pickup of that item (WoW right-click loot).
                    uint64_t clickedLootId = 0;
                    for (const auto& gi : currSnap.groundItems) {
                        Vec2 sn;
                        if (!renderer.worldToScreen({gi.pos.x, gi.height + 1.15f, gi.pos.y}, camera, aspect, sn)) continue;
                        float sx = sn.x * fbW, sy = sn.y * fbH;
                        const BakedItemProto* itemProto = sim.objectDB().getItemById(ProtoId(gi.itemId));
                        std::string itemDisp = itemProto ? sim.objectDB().stringTable().lookup(itemProto->nameKey) : gi.itemId;
                        std::string lootLbl = std::format("[{}] {}", ItemRarityNameZh(gi.rarity), itemDisp);
                        ImVec2 ts = ImGui::CalcTextSize(lootLbl.c_str());
                        if (io.MousePos.x >= sx - ts.x * 0.5f - 6.0f && io.MousePos.x <= sx + ts.x * 0.5f + 6.0f &&
                            io.MousePos.y >= sy - ts.y * 0.5f - 4.0f && io.MousePos.y <= sy + ts.y * 0.5f + 4.0f) {
                            clickedLootId = gi.id;
                            break;
                        }
                    }
                    if (clickedLootId != 0) {
                        EntityHandle hLoot = resolvePlayerControlUnit();
                        if (hLoot.valid()) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::PickupGroundItem;
                            cmd.units.push_back(hLoot);
                            cmd.protoOrAbilityId = std::to_string(clickedLootId);
                            pushCommand(std::move(cmd));
                            audio.playSfx("sfx.click", 0.75f);
                        }
                    } else {
                    // Check if right-clicking directly on an intact destructible (gate / chest / tree / barrel)
                    std::string clickedDestId;
                    float bestDestDist = 52.0f;
                    for (const auto& in : currSnap.interactables) {
                        if (in.destroyed) continue;
                        bool isDest = (in.kind == 1 || in.kind == 2 || !in.destructibleProtoId.empty());
                        if (!isDest) continue;
                        Vec2 sn;
                        if (!renderer.worldToScreen({in.pos.x, in.height + 0.7f, in.pos.y}, camera, aspect, sn)) continue;
                        float d = Vec2::distance({sn.x * fbW, sn.y * fbH}, {io.MousePos.x, io.MousePos.y});
                        if (d < bestDestDist) {
                            bestDestDist = d;
                            clickedDestId = in.id;
                        }
                    }
                    if (!clickedDestId.empty()) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::AttackInteractable;
                        cmd.protoOrAbilityId = clickedDestId;
                        for (EntityHandle h : selectedUnits) {
                            if (sim.getUnitOwner(h) == localPlayerId && !sim.isCompanionHero(h)) cmd.units.push_back(h);
                        }
                        if (cmd.units.empty()) {
                            if (EntityHandle mh = sim.getMainHero(localPlayerId); mh.valid()) cmd.units.push_back(mh);
                        }
                        if (!cmd.units.empty()) {
                            pushCommand(std::move(cmd));
                            audio.playSfx("sfx.click", 0.75f);
                            for (const auto& in : currSnap.interactables) {
                                if (in.id == clickedDestId) {
                                    spawnClickMarker(in.pos, Color4{1.0f, 0.62f, 0.22f, 1.0f}, 0.9f);
                                    break;
                                }
                            }
                        }
                    } else {
                        Vec2 wp;
                        if (renderer.screenToWorld(io.MousePos.x / fbW, io.MousePos.y / fbH, camera, aspect, sim.terrain(), wp)) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            // Right-click empty ground: smooth Move (allows kiting/repositioning in combat); Shift+Right-Click: Attack-Move
                            cmd.kind = io.KeyShift ? SimCommandKind::AttackMoveUnits : SimCommandKind::MoveUnits;
                            for (EntityHandle h : selectedUnits) {
                                if (sim.getUnitOwner(h) == localPlayerId && !sim.isCompanionHero(h)) cmd.units.push_back(h);
                            }
                            if (cmd.units.empty()) {
                                if (EntityHandle mh = sim.getMainHero(localPlayerId); mh.valid()) cmd.units.push_back(mh);
                            }
                            cmd.targetPos = wp;
                            if (!cmd.units.empty()) {
                                pushCommand(std::move(cmd));
                                spawnClickMarker(wp, io.KeyShift ? Color4{1.0f, 0.55f, 0.22f, 1.0f}
                                                                 : Color4{0.35f, 0.95f, 0.50f, 1.0f});
                            }
                        }
                    }
                    }
                }
                }
            }
        }

        // 世界空间血条、蓝条、等级/阶级标识、地面掉落物铭牌与飘字
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        const int32_t viewerHeroLv = primaryView ? primaryView->unitLevel : 1;
        struct PlacedPlate { float x0, y0, x1, y1; };
        std::vector<PlacedPlate> placedPlates;
        for (const auto& u : currSnap.units) {
            if (!isUnitVisibleInFog(u)) continue;
            if (!isNearHero(u.pos, kNearbyPlateDist)) continue;
            // 姓名板过滤: 0 全部 / 1 仅敌方 / 2 仅友方 / 3 关闭
            const int32_t npFilter = clientSettings.display.nameplateFilter;
            if (npFilter == 3) continue;
            const bool npFriendly = isFriendlyOwner(u.owner);
            if (npFilter == 1 && npFriendly) continue;
            if (npFilter == 2 && !npFriendly) continue;
            Vec2 sn;
            const float plateH = u.isStructure ? 3.2f : (u.isMounted ? (2.15f + u.mountRiderHeight * u.mountScale * 0.45f) : 1.9f);
            if (!renderer.worldToScreen({u.pos.x, u.height + u.jumpZ + plateH, u.pos.y}, camera, aspect, sn)) continue;
            float sx = sn.x * fbW, sy = sn.y * fbH;
            const bool isBoss = (u.unitRank == UnitRank::Boss || u.protoId == "unit.wow.ragnaros");
            const bool isElite = (!isBoss && (u.unitRank == UnitRank::Elite || u.unitRank == UnitRank::RareElite));
            const UnitRank npRank = isBoss ? UnitRank::Boss : u.unitRank;
            float barW = isBoss ? 72.0f : (isElite ? 56.0f : (u.isHero ? 54.0f : (u.isStructure ? 56.0f : 38.0f)));
            const float plateTopOff = u.nameplateBuffs.empty() ? (isBoss ? 40.0f : 36.0f) : 56.0f;
            // P0-4 姓名板防重叠：与已放置板重叠时逐层上移（含上方状态图标行占位）
            for (int guard = 0; guard < 6; ++guard) {
                bool hit = false;
                for (const auto& pp : placedPlates) {
                    if (sx + barW * 0.5f + 2.0f > pp.x0 && sx - barW * 0.5f - 2.0f < pp.x1 &&
                        sy + 8.0f > pp.y0 && sy - plateTopOff < pp.y1) { hit = true; break; }
                }
                if (!hit) break;
                sy -= 34.0f;
            }
            placedPlates.push_back({sx - barW * 0.5f, sy - plateTopOff, sx + barW * 0.5f, sy + 8.0f});
            float hpR = std::clamp(u.hp / std::max(u.maxHp, 1.0f), 0.0f, 1.0f);
            bg->AddRectFilled({sx - barW * 0.5f - 1, sy - 4}, {sx + barW * 0.5f + 1, sy + 3}, IM_COL32(10, 10, 14, 210));
            if (u.handle == lockedTarget) {
                bg->AddRect({sx - barW * 0.5f - 4, sy - 7}, {sx + barW * 0.5f + 4, sy + 6}, IM_COL32(255, 224, 90, 245), 3.0f, 0, 1.8f);
            } else if (u.handle == focusTarget) {
                bg->AddRect({sx - barW * 0.5f - 4, sy - 7}, {sx + barW * 0.5f + 4, sy + 6}, IM_COL32(110, 214, 255, 235), 3.0f, 0, 1.6f);
            }
            if (isBoss) {
                bg->AddRect({sx - barW * 0.5f - 3, sy - 6}, {sx + barW * 0.5f + 3, sy + 5}, IM_COL32(255, 198, 56, 245), 2.5f, 0, 1.8f);
                bg->AddRect({sx - barW * 0.5f - 1.5f, sy - 4.5f}, {sx + barW * 0.5f + 1.5f, sy + 3.5f}, IM_COL32(218, 42, 34, 230), 2.0f, 0, 1.1f);
            } else if (u.unitRank == UnitRank::Elite) {
                bg->AddRect({sx - barW * 0.5f - 2, sy - 5}, {sx + barW * 0.5f + 2, sy + 4}, IM_COL32(246, 192, 56, 235), 2.0f, 0, 1.5f);
            } else if (u.unitRank == UnitRank::RareElite) {
                bg->AddRect({sx - barW * 0.5f - 2, sy - 5}, {sx + barW * 0.5f + 2, sy + 4}, IM_COL32(198, 224, 252, 240), 2.0f, 0, 1.5f);
            }
            ImU32 col = (u.owner == localPlayerId)
                ? (u.isCompanion ? IM_COL32(76, 206, 232, 255) : IM_COL32(60, 220, 95, 255))
                : IM_COL32(235, 65, 65, 255);
            bg->AddRectFilled({sx - barW * 0.5f, sy - 3}, {sx - barW * 0.5f + barW * hpR, sy + 2}, col);
            if (u.owner == localPlayerId && u.isHero && u.isCompanion) {
                std::string aiTag = std::format("[AI] Lv.{}", u.unitLevel);
                ImVec2 ats = ImGui::CalcTextSize(aiTag.c_str());
                bg->AddText({sx - ats.x * 0.5f + 1.0f, sy - 19.0f}, IM_COL32(0, 0, 0, 220), aiTag.c_str());
                bg->AddText({sx - ats.x * 0.5f, sy - 20.0f}, IM_COL32(120, 228, 255, 245), aiTag.c_str());
            }
            if (!u.isStructure && !isFriendlyOwner(u.owner)) {
                int32_t diff = u.unitLevel - viewerHeroLv;
                ImU32 lvCol = (diff <= -5) ? IM_COL32(176, 176, 176, 245)
                            : (diff < 0)  ? IM_COL32(112, 228, 126, 245)
                            : (diff >= 3) ? IM_COL32(255, 68, 58, 255)
                            : (diff >= 1) ? IM_COL32(255, 168, 56, 255)
                                          : IM_COL32(255, 230, 92, 255);
                std::string tag = isBoss ? std::format("☠Lv.{}", u.unitLevel)
                                : (u.unitRank == UnitRank::Elite ? std::format("★Lv.{}+", u.unitLevel)
                                : (u.unitRank == UnitRank::RareElite ? std::format("✦Lv.{}+", u.unitLevel)
                                                                     : std::format("Lv.{}", u.unitLevel)));
                // WoW-style level tag backed by rank-decorated monster portrait thumbnail on the left
                const float npIconSz = isBoss ? 24.0f : (isElite ? 22.0f : 18.0f);
                const ImVec2 tts = ImGui::CalcTextSize(tag.c_str());
                const float tagX = sx - tts.x * 0.5f + 4.0f;
                auto npPortTex = renderer.getHdUiTexture("ui/portraits/" + u.modelKind + ".png");
                if (!npPortTex) npPortTex = renderer.getHdUiTexture("ui/icons/units/" + u.modelKind + ".png");
                const float iconX = tagX - npIconSz - 5.0f;
                const ImVec2 npP0{iconX, sy - 4.0f - npIconSz};
                const ImVec2 npP1{iconX + npIconSz, sy - 4.0f};
                DrawWowRankPortrait(bg, npP0, npP1, npPortTex, npRank, false, lvCol, 0, uiAnimTimeSec);
                bg->AddText({tagX + 1.0f, sy - 19.0f}, IM_COL32(0, 0, 0, 225), tag.c_str());
                bg->AddText({tagX, sy - 20.0f}, isBoss ? IM_COL32(255, 218, 96, 255) : lvCol, tag.c_str());
                // P0-4 姓名板控场状态标记（晕/变/定/隐/免）
                std::string ccTag;
                if (u.isStunned) ccTag += "晕 ";
                if (u.isPolymorphed) ccTag += "变 ";
                if (u.isRooted) ccTag += "定 ";
                if (u.isStealth) ccTag += "隐 ";
                if (u.isInvulnerable) ccTag += "免 ";
                if (!ccTag.empty()) {
                    ImVec2 cts = ImGui::CalcTextSize(ccTag.c_str());
                    const float ccY = isBoss ? (sy - 38.0f) : (sy - 34.0f);
                    bg->AddText({sx - cts.x * 0.5f + 1.0f, ccY + 1.0f}, IM_COL32(0, 0, 0, 220), ccTag.c_str());
                    bg->AddText({sx - cts.x * 0.5f, ccY}, IM_COL32(150, 210, 255, 240), ccTag.c_str());
                }
            }
            if (!u.nameplateBuffs.empty()) {
                DrawWowNameplateBuffIcons(bg, u.nameplateBuffs, sx, sy - 52.0f, renderer, 5);
            }
            if (u.maxMana > 1.0f) {
                float mpR = std::clamp(u.mana / u.maxMana, 0.0f, 1.0f);
                bg->AddRectFilled({sx - barW * 0.5f - 1, sy + 3}, {sx + barW * 0.5f + 1, sy + 7}, IM_COL32(10, 10, 14, 200));
                bg->AddRectFilled({sx - barW * 0.5f, sy + 4}, {sx - barW * 0.5f + barW * mpR, sy + 6}, IM_COL32(50, 160, 255, 255));
            }
            // P0-4 姓名板施法条（可打断=金，不可打断=银灰）
            if (u.castProgress > 0.0f) {
                const float cbY = sy + (u.maxMana > 1.0f ? 9.0f : 8.0f);
                bg->AddRectFilled({sx - barW * 0.5f - 1, cbY - 1}, {sx + barW * 0.5f + 1, cbY + 5}, IM_COL32(10, 10, 14, 215));
                const ImU32 cCol = u.castInterruptible ? IM_COL32(240, 176, 44, 240) : IM_COL32(150, 158, 172, 235);
                bg->AddRectFilled({sx - barW * 0.5f, cbY}, {sx - barW * 0.5f + barW * std::clamp(u.castProgress, 0.0f, 1.0f), cbY + 4}, cCol);
                if (!u.castAbilityName.empty()) {
                    ImVec2 cts = ImGui::CalcTextSize(u.castAbilityName.c_str());
                    if (cts.x < barW + 46.0f) {
                        bg->AddText({sx - cts.x * 0.5f, cbY + 6.0f}, IM_COL32(255, 230, 180, 220), u.castAbilityName.c_str());
                    }
                }
            }
        }
        // 可破坏物世界空间耐久条与名称（右键可直接攻击摧毁）
        for (const auto& in : currSnap.interactables) {
            if (in.destroyed) continue;
            if (!isNearHero(in.pos, kNearbyLootDist)) continue;
            bool isDest = (in.kind == 1 || in.kind == 2 || !in.destructibleProtoId.empty());
            if (!isDest) continue;
            Vec2 sn;
            if (!renderer.worldToScreen({in.pos.x, in.height + 1.85f, in.pos.y}, camera, aspect, sn)) continue;
            float sx = sn.x * fbW, sy = sn.y * fbH;
            float barW = 44.0f;
            float hpR = std::clamp(in.hp / std::max(in.maxHp, 1.0f), 0.0f, 1.0f);
            bg->AddRectFilled({sx - barW * 0.5f - 1, sy - 4}, {sx + barW * 0.5f + 1, sy + 3}, IM_COL32(10, 10, 14, 210));
            bg->AddRectFilled({sx - barW * 0.5f, sy - 3}, {sx - barW * 0.5f + barW * hpR, sy + 2}, IM_COL32(235, 175, 45, 255));
        }
        // 地面掉落物魔兽品质铭牌（显示宝箱内装备/药水名称，走近自动拾取）
        for (const auto& gi : currSnap.groundItems) {
            if (!isPosVisibleInFog(gi.pos)) continue;
            if (!isNearHero(gi.pos, kNearbyLootDist)) continue;
            Vec2 sn;
            if (!renderer.worldToScreen({gi.pos.x, gi.height + 1.15f, gi.pos.y}, camera, aspect, sn)) continue;
            float sx = sn.x * fbW, sy = sn.y * fbH;
            Color4 rc = ItemRarityColor(gi.rarity);
            ImU32 rCol = IM_COL32(static_cast<int>(rc.r * 255), static_cast<int>(rc.g * 255), static_cast<int>(rc.b * 255), 255);
            const BakedItemProto* itemProto = sim.objectDB().getItemById(ProtoId(gi.itemId));
            std::string itemDisp = itemProto ? sim.objectDB().stringTable().lookup(itemProto->nameKey) : gi.itemId;
            std::string lootLbl = std::format("[{}] {}", ItemRarityNameZh(gi.rarity), itemDisp);
            ImVec2 ts = ImGui::CalcTextSize(lootLbl.c_str());
            ImVec2 p0{sx - ts.x * 0.5f - 5.0f, sy - ts.y * 0.5f - 2.0f};
            ImVec2 p1{sx + ts.x * 0.5f + 5.0f, sy + ts.y * 0.5f + 2.0f};
            bg->AddRectFilled(p0, p1, IM_COL32(12, 10, 9, 205), 3.0f);
            bg->AddRect(p0, p1, rCol, 3.0f, 0, 1.1f);
            bg->AddText({sx - ts.x * 0.5f, sy - ts.y * 0.5f}, rCol, lootLbl.c_str());
        }
        for (const auto& ft : renderer.floatingTexts()) {
            if (!isNearHero({ft.worldPos.x, ft.worldPos.z}, kNearbyTextDist)) continue;
            Vec2 sn;
            if (!renderer.worldToScreen(ft.worldPos, camera, aspect, sn)) continue;
            const float normAge = std::clamp(ft.age / std::max(0.05f, ft.lifetime), 0.0f, 1.0f);
            // Smooth fade-out only during the final 30% of lifetime so numbers remain crisp at peak
            const float alphaFt = (normAge < 0.70f)
                ? std::clamp(ft.age / 0.05f, 0.35f, 1.0f)
                : std::clamp((1.0f - normAge) / 0.30f, 0.0f, 1.0f);

            // WoW pop-and-bounce scale curve: crits punch briefly above 2x then settle cleanly at 2.0x normal font size
            float dynScale = ft.baseScale;
            if (ft.isCrit) {
                if (ft.age < 0.08f) {
                    const float u = ft.age / 0.08f;
                    dynScale = ft.baseScale * (0.62f + 0.54f * std::sin(u * 1.5707963f)); // 1.24x -> 2.32x punch peak
                } else if (ft.age < 0.22f) {
                    const float u = (ft.age - 0.08f) / 0.14f;
                    dynScale = ft.baseScale * (1.16f - 0.16f * (u * u * (3.0f - 2.0f * u))); // ease to 2.00x
                } else {
                    dynScale = ft.baseScale; // steady 2.00x (2x normal size)
                }
            } else {
                if (ft.age < 0.09f) {
                    const float u = ft.age / 0.09f;
                    dynScale = ft.baseScale * (0.78f + 0.30f * std::sin(u * 1.5707963f));
                } else if (ft.age < 0.20f) {
                    const float u = (ft.age - 0.09f) / 0.11f;
                    dynScale = ft.baseScale * (1.08f - 0.08f * u);
                }
            }

            ImFont* font = ImGui::GetFont();
            const float fontSize = std::clamp(ImGui::GetFontSize() * dynScale, 11.0f, 68.0f);
            const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, ft.text.c_str());
            const ImVec2 pos{sn.x * fbW - ts.x * 0.5f, sn.y * fbH - ts.y * 0.5f};
            const int a255 = static_cast<int>(alphaFt * 255.0f);
            const ImU32 shadowCol = IM_COL32(8, 6, 8, static_cast<int>(alphaFt * (ft.isCrit ? 248.0f : 210.0f)));
            const ImU32 col = IM_COL32(static_cast<int>(ft.color.r * 255.0f),
                                       static_cast<int>(ft.color.g * 255.0f),
                                       static_cast<int>(ft.color.b * 255.0f), a255);
            const float outline = ft.isCrit ? 2.0f : 1.15f;
            bg->AddText(font, fontSize, {pos.x + outline, pos.y + outline}, shadowCol, ft.text.c_str());
            if (ft.isCrit) {
                bg->AddText(font, fontSize, {pos.x - outline, pos.y - outline}, shadowCol, ft.text.c_str());
                bg->AddText(font, fontSize, {pos.x + outline, pos.y - outline}, shadowCol, ft.text.c_str());
                bg->AddText(font, fontSize, {pos.x - outline, pos.y + outline}, shadowCol, ft.text.c_str());
            }
            bg->AddText(font, fontSize, pos, col, ft.text.c_str());
        }
        if (draggingBox) {
            bg->AddRect({std::min(dragStart.x, dragEnd.x), std::min(dragStart.y, dragEnd.y)},
                        {std::max(dragStart.x, dragEnd.x), std::max(dragStart.y, dragEnd.y)},
                        IM_COL32(80, 255, 120, 230), 0.0f, 0, 1.5f);
        }

        // 载入画面（地图属性 loading_screen_text）：开局淡出覆盖层
        if (loadingScreenRemain > 0.0f) {
            float la = std::clamp(loadingScreenRemain / 0.6f, 0.0f, 1.0f);
            ImGui::SetNextWindowPos({0.0f, 0.0f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({static_cast<float>(fbW), static_cast<float>(fbH)}, ImGuiCond_Always);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.025f, 0.035f, la));
            ImGui::Begin("##LoadingScreen", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoInputs);
            if (loadingImageTex && loadingImageW > 0 && loadingImageH > 0) {
                const float sc = std::min(static_cast<float>(fbW) / static_cast<float>(loadingImageW),
                                          static_cast<float>(fbH) / static_cast<float>(loadingImageH));
                const ImVec2 sz{static_cast<float>(loadingImageW) * sc, static_cast<float>(loadingImageH) * sc};
                const ImVec2 p0{(static_cast<float>(fbW) - sz.x) * 0.5f, (static_cast<float>(fbH) - sz.y) * 0.5f};
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(loadingImageTex)), p0,
                             ImVec2{p0.x + sz.x, p0.y + sz.y});
                dl->AddRectFilled({0.0f, 0.0f}, {static_cast<float>(fbW), static_cast<float>(fbH)},
                                  IM_COL32(0, 0, 0, static_cast<int>(110.0f * la)));
            }
            ImGui::Dummy({0.0f, static_cast<float>(fbH) * 0.32f});
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.82f, 0.45f, la));
            ImGui::SetWindowFontScale(2.0f);
            float titleW = ImGui::CalcTextSize(meta.name.c_str()).x;
            ImGui::SetCursorPosX((static_cast<float>(fbW) - titleW) * 0.5f);
            ImGui::TextUnformatted(meta.name.c_str());
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopStyleColor();
            ImGui::Dummy({0.0f, 18.0f});
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.86f, 0.88f, 0.92f, la));
            const std::string& loadText = meta.loadingScreenText;
            std::size_t lineStart = 0;
            while (lineStart <= loadText.size()) {
                std::size_t lineEnd = loadText.find('\n', lineStart);
                std::string line = loadText.substr(lineStart, lineEnd == std::string::npos ? std::string::npos : lineEnd - lineStart);
                float lw = ImGui::CalcTextSize(line.c_str()).x;
                ImGui::SetCursorPosX((static_cast<float>(fbW) - lw) * 0.5f);
                ImGui::TextUnformatted(line.c_str());
                if (lineEnd == std::string::npos) break;
                lineStart = lineEnd + 1;
            }
            ImGui::PopStyleColor();
            // 载入进度条：与启动画面一致的青铜金框风格（2.8 秒内推进到 100%，随覆盖层一起淡出）
            {
                const float W = static_cast<float>(fbW);
                const float H = static_cast<float>(fbH);
                const float elapsed = std::clamp(2.8f - loadingScreenRemain, 0.0f, 2.8f);
                float prog = std::clamp(elapsed / 1.9f, 0.0f, 1.0f);
                prog = 1.0f - (1.0f - prog) * (1.0f - prog);
                const float barW = std::clamp(W * 0.42f, 300.0f, 640.0f);
                const float barH = 16.0f;
                const float bx = (W - barW) * 0.5f;
                const float by = std::min(H * 0.74f, H - 88.0f);
                const int a = static_cast<int>(la * 255.0f);
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled({bx - 2.0f, by - 2.0f}, {bx + barW + 2.0f, by + barH + 2.0f},
                                  IM_COL32(6, 8, 12, static_cast<int>(a * 0.88f)), 4.0f);
                dl->AddRect({bx - 2.0f, by - 2.0f}, {bx + barW + 2.0f, by + barH + 2.0f},
                            IM_COL32(184, 146, 70, a), 4.0f, 0, 1.4f);
                dl->AddRectFilled({bx, by}, {bx + barW, by + barH}, IM_COL32(10, 13, 20, a), 2.0f);
                const float fillW = (barW - 4.0f) * prog;
                if (fillW > 1.0f) {
                    const float x0 = bx + 2.0f;
                    const float x1 = x0 + fillW;
                    const float y0 = by + 2.0f;
                    const float y1 = by + barH - 2.0f;
                    dl->AddRectFilledMultiColor({x0, y0}, {x1, y1},
                                                IM_COL32(118, 76, 20, a), IM_COL32(238, 190, 84, a),
                                                IM_COL32(255, 224, 132, a), IM_COL32(166, 112, 32, a));
                    const float t = static_cast<float>(glfwGetTime());
                    dl->PushClipRect({x0, y0}, {x1, y1}, true);
                    const float sheenX = x0 - 100.0f + std::fmod(t * 220.0f, fillW + 200.0f);
                    dl->AddRectFilledMultiColor({sheenX, y0}, {sheenX + 64.0f, y1},
                                                IM_COL32(255, 255, 255, 0), IM_COL32(255, 250, 225, static_cast<int>(90 * la)),
                                                IM_COL32(255, 250, 225, static_cast<int>(25 * la)), IM_COL32(255, 255, 255, 0));
                    dl->PopClipRect();
                }
                const int pct = static_cast<int>(prog * 100.0f + 0.5f);
                const std::string label = pct >= 100 ? "载入完成" : std::format("正在载入  {}%", pct);
                ImFont* font = ImGui::GetFont();
                const float fs = 15.0f;
                const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, label.c_str());
                dl->AddText(font, fs, {(W - ts.x) * 0.5f, by + barH + 10.0f},
                            IM_COL32(248, 222, 150, a), label.c_str());
            }
            ImGui::End();
            ImGui::PopStyleColor();
        }

        // 脚本 HUD 中央提示（Engine.ShowHudMessage）
        {
            const auto& hud = sim.hudMessage();
            if (hud.active && !hud.text.empty()) {
                float elapsed = static_cast<float>(sim.currentTick() - hud.startTick) / 30.0f;
                if (elapsed < hud.durationSec) {
                    float alpha = std::clamp(elapsed / 0.18f, 0.0f, 1.0f);
                    alpha = std::min(alpha, std::clamp((hud.durationSec - elapsed) / 0.5f, 0.0f, 1.0f));
                    ImGui::SetNextWindowPos({static_cast<float>(fbW) * 0.5f, static_cast<float>(fbH) * 0.18f},
                                            ImGuiCond_Always, {0.5f, 0.0f});
                    ImGui::Begin("##ScriptHudMessage", nullptr,
                                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground |
                                 ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.92f, 0.55f, alpha));
                    ImGui::SetWindowFontScale(1.55f);
                    ImGui::TextUnformatted(hud.text.c_str());
                    ImGui::SetWindowFontScale(1.0f);
                    ImGui::PopStyleColor();
                    ImGui::End();
                }
            }
        }

        // 脚本排行榜（Engine.SetLeaderboard）
        {
            const auto& lb = sim.leaderboard();
            if (lb.visible) {
                ImGui::SetNextWindowPos({static_cast<float>(fbW) - 286.0f, 112.0f}, ImGuiCond_Always);
                ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.07f, 0.09f, 0.86f));
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.55f, 0.44f, 0.22f, 1.0f));
                ImGui::Begin("##ScriptLeaderboard", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoFocusOnAppearing);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.85f, 0.45f, 1.0f));
                ImGui::TextUnformatted(lb.title.c_str());
                ImGui::PopStyleColor();
                ImGui::Separator();
                for (std::size_t i = 0; i < lb.rows.size(); ++i) {
                    ImGui::TextColored(i == 0 ? ImVec4(1.0f, 0.9f, 0.4f, 1.0f) : ImVec4(0.86f, 0.88f, 0.92f, 1.0f),
                                       "%zu. %s", i + 1, lb.rows[i].first.c_str());
                    ImGui::SameLine(212.0f);
                    ImGui::TextColored(ImVec4(0.65f, 0.9f, 1.0f, 1.0f), "%d", lb.rows[i].second);
                }
                ImGui::End();
                ImGui::PopStyleColor(2);
            }
        }

        // 地图胜利条件横幅（由 map.json victory_condition / Lua Engine.DeclareVictory 驱动）
        if (sim.mapOutcome() != MapOutcome::Ongoing) {
            const bool won = sim.mapOutcome() == MapOutcome::Victory;
            const float resW = 460.0f;
            ImGui::SetNextWindowPos({(static_cast<float>(fbW) - resW) * 0.5f, static_cast<float>(fbH) * 0.34f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({resW, 0.0f}, ImGuiCond_Always);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, won ? ImVec4(0.07f, 0.12f, 0.08f, 0.94f) : ImVec4(0.14f, 0.06f, 0.06f, 0.94f));
            ImGui::PushStyleColor(ImGuiCol_Border, won ? ImVec4(0.95f, 0.80f, 0.30f, 1.0f) : ImVec4(0.85f, 0.28f, 0.24f, 1.0f));
            ImGui::Begin("##MapOutcomeBanner", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing);
            ImGui::PushStyleColor(ImGuiCol_Text, won ? ImVec4(1.0f, 0.90f, 0.45f, 1.0f) : ImVec4(1.0f, 0.45f, 0.40f, 1.0f));
            ImGui::SetWindowFontScale(1.6f);
            ImGui::TextUnformatted(won ? "胜  利" : "失  败");
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopStyleColor();
            ImGui::Separator();
            if (!sim.outcomeReason().empty()) {
                ImGui::TextColored(ImVec4(0.88f, 0.90f, 0.94f, 1.0f), "%s", sim.outcomeReason().c_str());
            }
            ImGui::End();
            ImGui::PopStyleColor(2);
        }

        // 顶部居中：大秘境副本进度 / 施法选点提示横幅
        if (sim.dungeonState().active || pendingCastSlot >= 0 || pendingAttack || sim.isHeroAutoAIEnabled(localPlayerId)) {
            const float topW = 420.0f;
            ImGui::SetNextWindowPos({(static_cast<float>(fbW) - topW) * 0.5f, 12.0f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({topW, 0.0f}, ImGuiCond_Always);
            ImGui::Begin("##WowTopBanner", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
            ImDrawList* bdl = ImGui::GetWindowDrawList();
            ImVec2 bp0 = ImGui::GetWindowPos();
            ImVec2 bp1 = {bp0.x + ImGui::GetWindowWidth(), bp0.y + ImGui::GetWindowHeight()};
            DrawWowBevelFrame(bdl, bp0, bp1, 6.0f, true);
            if (sim.isHeroAutoAIEnabled(localPlayerId)) {
                ImGui::TextColored(ImVec4(0.42f, 0.94f, 0.56f, 1.0f), "自动AI挂机中：自动刷怪 / 副本 / 技能天赋 / 装备");
            }
            if (sim.dungeonState().active) {
                const auto& ds = sim.dungeonState();
                ImGui::TextColored(ds.completed ? ImVec4(0.35f, 1.0f, 0.45f, 1.0f) : ImVec4(1.0f, 0.72f, 0.24f, 1.0f),
                                   "副本进度: %s  击杀 %d/%d%s", ds.displayName.c_str(),
                                   ds.killedMonsters, ds.totalMonsters, ds.completed ? " [已通关]" : "");
                if (ds.timed) {
                    const float rem = ds.remainingSec();
                    std::string keyTag;
                    if (ds.completed) {
                        keyTag = (ds.keystoneLevelAfter > ds.keystoneLevelBefore)
                            ? std::format("钥石 +{} → +{}", ds.keystoneLevelBefore, ds.keystoneLevelAfter)
                            : std::format("钥石维持 +{}", ds.keystoneLevelAfter);
                    } else if (ds.timedOut) {
                        keyTag = "超时·通关不升级";
                    } else {
                        keyTag = std::format("钥石 +{}", ds.keystoneLevelBefore > 0 ? ds.keystoneLevelBefore : ds.level);
                    }
                    ImGui::TextColored(ds.timedOut ? ImVec4(1.0f, 0.38f, 0.30f, 1.0f) : ImVec4(0.62f, 0.90f, 1.0f, 1.0f),
                                       "钥石限时: %02d:%02d · 死亡扣时 %ds · 敌方部队 %d/%d (%s)",
                                       static_cast<int>(rem) / 60, static_cast<int>(rem) % 60, ds.deathPenaltySec,
                                       ds.killedMonsters, ds.enemyForcesRequired, keyTag.c_str());
                } else if (!ds.completed) {
                    ImGui::TextColored(ImVec4(0.70f, 0.82f, 0.95f, 1.0f), "击杀关底首领即可通关 · 敌方部队 %d/%d",
                                       ds.killedMonsters, ds.enemyForcesRequired);
                }
                if (ds.returnPortalSpawned) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("返回艾泽拉斯##topExitDungeon")) {
                        SimCommand sc;
                        sc.tick = sim.currentTick() + 1;
                        sc.kind = SimCommandKind::ExitDungeon;
                        pushCommand(std::move(sc));
                    }
                }
            }
            if (pendingCastSlot >= 0) {
                std::string castHint = "✦ 选择目标中：左键释放技能 · 右键取消";
                bool hintOk = true;
                if (primaryView && pendingCastSlot < static_cast<int>(primaryView->abilities.size())) {
                    const auto& pab = primaryView->abilities[static_cast<std::size_t>(pendingCastSlot)];
                    const AbilityTargetMode pmode = ClassifyAbilityTarget(pab);
                    if (pmode == AbilityTargetMode::UnitTarget || pmode == AbilityTargetMode::AllyTarget) {
                        castHint = std::format("✦ 指向性技能 [{}]：左键点击{}释放 · 右键取消", pab.displayName,
                                               pmode == AbilityTargetMode::AllyTarget ? "友方目标" : "敌方目标");
                        hintOk = renderOpts.showHoverHighlight && renderOpts.abilityInRange;
                    } else if (pmode == AbilityTargetMode::GroundPoint) {
                        castHint = std::format("✦ 非指向性技能 [{}] (射程 {:.1f}码)：左键选择目标区域释放 · 右键取消",
                                               pab.displayName, pab.castRange);
                        hintOk = renderOpts.abilityInRange;
                    } else {
                        castHint = std::format("✦ 范围技能 [{}] (范围 {:.1f}码 / 射程 {:.1f}码)：左键选择范围释放 · 右键取消",
                                               pab.displayName, pab.aoeRadius, pab.castRange);
                        hintOk = renderOpts.abilityInRange;
                    }
                }
                ImGui::TextColored(hintOk ? ImVec4(0.35f, 0.94f, 1.0f, 1.0f)
                                          : ImVec4(1.0f, 0.42f, 0.34f, 1.0f),
                                   "%s", castHint.c_str());
            }
            if (pendingAttack) {
                ImGui::TextColored(ImVec4(1.0f, 0.62f, 0.36f, 1.0f),
                                   "⚔ 普通攻击模式：左键点击敌人锁定攻击 · 点击地面攻击移动 · 右键取消");
            }
            ImGui::End();
        }

        // 左上角：魔兽世界经典玩家头像框体 (Player Unit Frame) + 目标/首领框体 (Target Unit Frame)
        float partyStripY = 114.0f;
        if (primaryView) {
            const auto& v = *primaryView;
            const auto* upProto = sim.objectDB().getUnitById(ProtoId(v.protoId));
            std::string_view pModelKind = upProto ? std::string_view(upProto->modelKind) : std::string_view("hero");
            uint64_t portraitTex = 0;
            if (upProto && !upProto->artIcon.empty()) portraitTex = renderer.getHdUiTexture(upProto->artIcon);
            if (!portraitTex) portraitTex = renderer.getHdPortraitTexture(pModelKind);

            const float pfX = 16.0f + clientSettings.hud.playerFrameX;
            const float pfY = 14.0f + clientSettings.hud.playerFrameY;
            const float pfW = 304.0f, pfH = 92.0f;
            ImGui::SetNextWindowPos({pfX, pfY}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({pfW, pfH}, ImGuiCond_Always);
            ImGui::Begin("##WowPlayerFrame", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
            if (hudEditMode) hudHandleRects.push_back({"玩家框体", ImGui::GetWindowPos(), ImGui::GetWindowSize(),
                                                        &clientSettings.hud.playerFrameX, &clientSettings.hud.playerFrameY});
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 wp0 = ImGui::GetWindowPos();
            ImVec2 wp1 = {wp0.x + pfW, wp0.y + pfH};
            DrawWowBevelFrame(dl, wp0, wp1, 8.0f, true);

            // 左侧高清头像 + 青铜金圈 + 战斗红光脉冲 + 等级徽章
            ImVec2 portP0{wp0.x + 10.0f, wp0.y + 11.0f};
            ImVec2 portP1{portP0.x + 66.0f, portP0.y + 66.0f};
            if (v.inCombat) {
                float cPulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 6.0f);
                dl->AddRect({wp0.x - 1.5f, wp0.y - 1.5f}, {wp1.x + 1.5f, wp1.y + 1.5f},
                            IM_COL32(238, 48, 42, static_cast<int>(130.0f + 115.0f * cPulse)), 9.0f, 0, 2.4f);
            }
            dl->AddRectFilled(portP0, portP1, IM_COL32(18, 15, 13, 255), 8.0f);
            if (portraitTex) {
                dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(portraitTex)),
                                    portP0, portP1, {0, 0}, {1, 1}, IM_COL32_WHITE, 7.0f);
            }
            dl->AddRect(portP0, portP1, v.inCombat ? IM_COL32(255, 68, 54, 255) : IM_COL32(215, 172, 78, 255), 8.0f, 0, 2.2f);
            if (v.isHero) {
                ImVec2 lvC{portP0.x + 6.0f, portP1.y - 4.0f};
                dl->AddCircleFilled(lvC, 12.0f, IM_COL32(20, 16, 12, 250), 20);
                dl->AddCircle(lvC, 12.0f, v.inCombat ? IM_COL32(255, 76, 58, 255) : IM_COL32(226, 184, 86, 255), 20, 1.8f);
                std::string lvStr = std::format("{}", v.heroLevel);
                ImVec2 lts = ImGui::CalcTextSize(lvStr.c_str());
                dl->AddText({lvC.x - lts.x * 0.5f, lvC.y - lts.y * 0.5f}, IM_COL32(255, 226, 110, 255), lvStr.c_str());
            }

            // 右侧姓名条 + 战斗/脱战徽章 + 生命条 + 能量/法力条 + 简明战斗属性
            float barX0 = portP1.x + 10.0f;
            float barX1 = wp1.x - 10.0f;
            ImVec4 clsCol = v.isHero ? WowClassColor(v.heroClass) : ImVec4(0.95f, 0.85f, 0.55f, 1.0f);
            std::string titleStr = v.isHero
                ? std::format("{} · {}", v.displayName, HeroClassNameZh(v.heroClass))
                : v.displayName;
            dl->AddText({barX0 + 1.0f, wp0.y + 9.0f}, IM_COL32(0, 0, 0, 220), titleStr.c_str());
            dl->AddText({barX0, wp0.y + 8.0f}, ImGui::ColorConvertFloat4ToU32(clsCol), titleStr.c_str());
            {
                std::string stateTag = v.inCombat ? std::format("⚔战斗 {:.0f}s", v.combatRemainSec) : std::string("脱战");
                if (v.foodRemainSec > 0.01f) stateTag += std::format(" 🍗{:.0f}s", v.foodRemainSec);
                if (v.drinkRemainSec > 0.01f) stateTag += std::format(" 💧{:.0f}s", v.drinkRemainSec);
                ImVec2 sts = ImGui::CalcTextSize(stateTag.c_str());
                ImVec2 sp0{barX1 - sts.x - 10.0f, wp0.y + 7.0f};
                ImVec2 sp1{barX1, wp0.y + 24.0f};
                dl->AddRectFilled(sp0, sp1, v.inCombat ? IM_COL32(158, 26, 22, 230) : IM_COL32(24, 72, 42, 210), 4.0f);
                dl->AddRect(sp0, sp1, v.inCombat ? IM_COL32(255, 110, 88, 235) : IM_COL32(92, 204, 128, 190), 4.0f, 0, 1.0f);
                dl->AddText({sp0.x + 5.0f, sp0.y + 1.0f},
                            v.inCombat ? IM_COL32(255, 224, 180, 255) : IM_COL32(168, 245, 185, 245), stateTag.c_str());
            }

            float hpR = v.hp / std::max(v.maxHp, 1.0f);
            std::string hpTxt = std::format("{:.0f} / {:.0f}", v.hp, v.maxHp);
            DrawWowGlossyBar(dl, {barX0, wp0.y + 30.0f}, {barX1, wp0.y + 49.0f}, hpR,
                             IM_COL32(46, 198, 72, 255), IM_COL32(20, 118, 38, 255), hpTxt.c_str());

            if (v.maxMana > 0.0f) {
                Color4 rc = ResourceTypeColor(v.resourceType);
                ImU32 topC = IM_COL32(static_cast<int>(std::min(rc.r * 255.0f + 25.0f, 255.0f)),
                                      static_cast<int>(std::min(rc.g * 255.0f + 25.0f, 255.0f)),
                                      static_cast<int>(std::min(rc.b * 255.0f + 25.0f, 255.0f)), 255);
                ImU32 botC = IM_COL32(static_cast<int>(rc.r * 165.0f),
                                      static_cast<int>(rc.g * 165.0f),
                                      static_cast<int>(rc.b * 165.0f), 255);
                std::string resTxt;
                if (v.manaFsrLocked) {
                    resTxt = std::format("{} {:.0f}/{:.0f} [5s锁蓝 {:.1f}s]", ResourceTypeNameZh(v.resourceType), v.mana, v.maxMana, v.manaFsrRemainSec);
                } else if (v.resourceType == ResourceType::Rage) {
                    if (!v.inCombat && v.mana > 0.5f) {
                        resTxt = std::format("怒气 {:.0f}/{:.0f} (-3.0/s 衰减)", v.mana, v.maxMana);
                    } else if (v.inCombat) {
                        resTxt = std::format("怒气 {:.0f}/{:.0f} (普攻+14/受击+8)", v.mana, v.maxMana);
                    } else {
                        resTxt = std::format("怒气 {:.0f}/{:.0f} (战斗蓄怒)", v.mana, v.maxMana);
                    }
                } else {
                    resTxt = std::format("{} {:.0f}/{:.0f} (+{:.1f}/s)", ResourceTypeNameZh(v.resourceType), v.mana, v.maxMana, v.manaRegen);
                }
                DrawWowGlossyBar(dl, {barX0, wp0.y + 52.0f}, {barX1, wp0.y + 68.0f},
                                 v.mana / std::max(v.maxMana, 1.0f), topC, botC, resTxt.c_str());
            }

            // 盗贼连击点光珠 / 猎人活跃战宠摘要 / 通用战斗摘要行
            if (v.resourceType == ResourceType::Energy && v.maxComboPoints > 0) {
                static constexpr ImU32 kCpCols[5] = {
                    IM_COL32(250, 204, 21, 255),
                    IM_COL32(245, 158, 11, 255),
                    IM_COL32(249, 115, 22, 255),
                    IM_COL32(239,  68, 68, 255),
                    IM_COL32(255,  36, 52, 255)
                };
                const bool fullCp = (v.comboPoints >= v.maxComboPoints);
                const float pulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 7.0f);
                std::string cpLbl = std::format("连击 {}/{}", v.comboPoints, v.maxComboPoints);
                dl->AddText({barX0, wp0.y + 72.0f},
                            fullCp ? IM_COL32(255, 218, 86, 255) : IM_COL32(232, 204, 140, 240), cpLbl.c_str());
                const float orbStartX = barX0 + 68.0f;
                for (int cp = 0; cp < v.maxComboPoints; ++cp) {
                    ImVec2 pc{orbStartX + cp * 18.0f, wp0.y + 79.0f};
                    bool lit = cp < v.comboPoints;
                    ImU32 fillC = lit ? kCpCols[std::min(cp, 4)] : IM_COL32(28, 22, 20, 235);
                    if (lit && fullCp) {
                        dl->AddCircleFilled(pc, 7.8f, IM_COL32(255, 196, 52, static_cast<int>(70.0f + 90.0f * pulse)), 16);
                    }
                    dl->AddCircleFilled(pc, 5.8f, fillC, 16);
                    if (lit) {
                        dl->AddCircleFilled({pc.x - 1.8f, pc.y - 1.8f}, 1.9f, IM_COL32(255, 248, 215, 225), 10);
                    }
                    dl->AddCircle(pc, 5.8f, lit ? IM_COL32(255, 216, 102, 255) : IM_COL32(138, 108, 56, 205), 16, 1.3f);
                }
            } else if (v.heroClass == HeroClass::Warlock && v.maxSoulShards > 0) {
                const float pulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 6.5f);
                const bool fullSs = (v.soulShards >= v.maxSoulShards);
                dl->AddText({barX0, wp0.y + 72.0f},
                            fullSs ? IM_COL32(218, 150, 255, 255) : IM_COL32(170, 136, 214, 240),
                            std::format("灵魂碎片 {}/{}", v.soulShards, v.maxSoulShards).c_str());
                const float orbStartX = barX0 + 96.0f;
                for (int ss = 0; ss < v.maxSoulShards; ++ss) {
                    ImVec2 pc{orbStartX + ss * 18.0f, wp0.y + 79.0f};
                    bool lit = ss < v.soulShards;
                    if (lit && fullSs) {
                        dl->AddCircleFilled(pc, 7.8f, IM_COL32(196, 108, 255, static_cast<int>(70.0f + 90.0f * pulse)), 16);
                    }
                    dl->AddCircleFilled(pc, 5.8f, lit ? IM_COL32(168, 78, 236, 255) : IM_COL32(24, 18, 34, 235), 16);
                    if (lit) {
                        dl->AddCircleFilled({pc.x - 1.8f, pc.y - 1.8f}, 1.9f, IM_COL32(242, 222, 255, 230), 10);
                    }
                    dl->AddCircle(pc, 5.8f, lit ? IM_COL32(214, 156, 255, 255) : IM_COL32(92, 72, 122, 205), 16, 1.3f);
                }
            } else if (v.resourceType == ResourceType::Focus && !v.activePets.empty()) {
                const auto& pet = v.activePets.front();
                const std::string petTime = pet.permanent ? std::string("常驻") : std::format("{:.0f}s", pet.remainingSec);
                std::string petLine = std::format("战宠:{:.0f}/{:.0f} ({}){}",
                                                  pet.hp, pet.maxHp, petTime,
                                                  pet.hasBestialWrath ? " [狂野]" : (v.activePets.size() > 1 ? std::format(" ×{}", v.activePets.size()) : ""));
                dl->AddText({barX0, wp0.y + 72.0f},
                            pet.hasBestialWrath ? IM_COL32(255, 178, 66, 255) : IM_COL32(138, 236, 162, 245),
                            petLine.c_str());
            } else {
                std::string statLine = std::format("DPS {:.0f} · 法伤{:.0f}/疗{:.0f} · 暴{:.0f}%",
                                                   v.expectedDps, v.spellDamage, v.healingPower, v.critChance * 100.0f);
                dl->AddText({barX0, wp0.y + 72.0f}, IM_COL32(205, 192, 162, 230), statLine.c_str());
            }
            if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
                uiMouseoverThisFrame = primarySel;
            }
            ImGui::End();

            // 玩家 Buff/Debuff 图标条：始终绑定本地玩家自己的主控英雄，减益在上、增益在下分组显示
            {
                EntityHandle playerHeroH = sim.getMainHero(localPlayerId);
                if (!playerHeroH.valid() || !sim.isUnitAlive(playerHeroH)) {
                    playerHeroH = (v.owner == localPlayerId) ? v.handle : kInvalidEntity;
                }
                auto playerViewOpt = playerHeroH.valid() ? sim.inspectUnit(playerHeroH) : std::nullopt;
                const float pbfX = pfX + clientSettings.hud.playerBuffX;
                const float pbfY = pfY + pfH + 4.0f + clientSettings.hud.playerBuffY;
                float buffBarH = 0.0f;
                if (playerViewOpt && !playerViewOpt->buffViews.empty()) {
                    WowBuffStripOptions pOpts;
                    pOpts.maxPerRow = 10;
                    std::vector<uint64_t> cancelIds;
                    buffBarH = DrawWowBuffGroups("##WowPlayerBuffBar", {pbfX, pbfY}, playerViewOpt->buffViews,
                                                 renderer, pOpts, true, cancelIds);
                    for (uint64_t instId : cancelIds) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.player = localPlayerId;
                        cmd.kind = SimCommandKind::CancelBuff;
                        cmd.units = {playerViewOpt->handle};
                        cmd.slotIndex = static_cast<int32_t>(static_cast<uint32_t>(instId));
                        cmd.level = static_cast<int32_t>(static_cast<uint32_t>(instId >> 32));
                        pushCommand(std::move(cmd));
                    }
                }
                if (hudEditMode) {
                    const float handleH = buffBarH > 0.0f ? buffBarH : 32.0f;
                    hudHandleRects.push_back({"玩家增益/减益", {pbfX, pbfY}, {304.0f, handleH},
                                              &clientSettings.hud.playerBuffX, &clientSettings.hud.playerBuffY});
                }
                partyStripY = std::max(114.0f, pbfY - 14.0f + buffBarH + (buffBarH > 0.0f ? 8.0f : 0.0f));
            }

            // 目标框体优先级：玩家显式锁定目标 (左键/Tab) -> 英雄当前交战目标 -> 未按 Esc 抑制时回退最近敌怪/首领
            EntityHandle targetH = kInvalidEntity;
            if (lockedTarget.valid() && sim.isUnitAlive(lockedTarget)) {
                targetH = lockedTarget;
            } else if (v.currentTarget.valid() && sim.isUnitAlive(v.currentTarget)) {
                targetH = v.currentTarget;
            } else if (!suppressAutoTarget) {
                float bestTargetDist = 28.0f;
                for (const auto& u : currSnap.units) {
                    if ((u.owner == 2 || u.owner == 7) && u.hp > 0.0f) {
                        float d = Vec2::distance(v.pos, u.pos);
                        const bool isBoss = (u.unitRank == UnitRank::Boss || u.protoId == "unit.wow.ragnaros");
                        if (isBoss && d < 36.0f) { targetH = u.handle; break; }
                        if (d < bestTargetDist) { bestTargetDist = d; targetH = u.handle; }
                    }
                }
            }
            const bool isExplicitLocked = (targetH.valid() && targetH == lockedTarget);
            if (targetH.valid()) {
                if (auto tvOpt = sim.inspectUnit(targetH)) {
                    const auto& tv = *tvOpt;
                    const TargetThreatInfo tThreat = sim.getThreatInfoForTarget(targetH, primarySel);
                    // Build concise active CC DR status tag (e.g. "递减: 昏迷50% · 定身免疫14s")
                    std::string drSummary;
                    for (std::size_t ci = 1; ci < static_cast<std::size_t>(DrCategory::Count); ++ci) {
                        const int32_t stg = tv.drStages[ci];
                        if (stg <= 0) continue;
                        const char* nm = DrCategoryNameZh(static_cast<DrCategory>(ci));
                        std::string item = (stg >= 3)
                            ? std::format("{}免疫({:.0f}s)", nm, tv.drResetRemainSec[ci])
                            : std::format("{}{}%", nm, (stg == 1) ? 50 : 25);
                        if (!drSummary.empty()) drSummary += " · ";
                        drSummary += item;
                    }
                    const bool showThreatBar = tThreat.hasThreat;
                    const bool showDrLine = !drSummary.empty();
                    const float tfX = pfX + pfW + 14.0f + clientSettings.hud.targetFrameX;
                    const float tfY = pfY + clientSettings.hud.targetFrameY;
                    const float tfW = 302.0f;
                    const float tfH = 88.0f + (showThreatBar ? 20.0f : 0.0f) + (showDrLine ? 16.0f : 0.0f) + 22.0f;
                    ImGui::SetNextWindowPos({tfX, tfY}, ImGuiCond_Always);
                    ImGui::SetNextWindowSize({tfW, tfH}, ImGuiCond_Always);
                    ImGui::Begin("##WowTargetFrame", nullptr,
                                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
                    if (hudEditMode) hudHandleRects.push_back({"目标框体", ImGui::GetWindowPos(), ImGui::GetWindowSize(),
                                                                &clientSettings.hud.targetFrameX, &clientSettings.hud.targetFrameY});
                    ImDrawList* tdl = ImGui::GetWindowDrawList();
                    ImVec2 tp0 = ImGui::GetWindowPos();
                    ImVec2 tp1 = {tp0.x + tfW, tp0.y + tfH};
                    const bool isFriendlyTarget = isFriendlyOwner(tv.owner);
                    const bool isBoss = (!isFriendlyTarget && (tv.unitRank == UnitRank::Boss || tv.protoId == "unit.wow.ragnaros"));
                    const bool isElite = (!isFriendlyTarget && !isBoss && tv.unitRank == UnitRank::Elite);
                    const bool isRare = (!isFriendlyTarget && !isBoss && tv.unitRank == UnitRank::RareElite);
                    const UnitRank targetRank = isBoss ? UnitRank::Boss
                                              : (isElite ? UnitRank::Elite
                                              : (isRare ? UnitRank::RareElite : UnitRank::Normal));
                    const int32_t lvDiff = tv.unitLevel - v.unitLevel;

                    DrawWowRankFrame(tdl, tp0, tp1, 7.0f, targetRank, isFriendlyTarget);
                    if (showThreatBar && (tThreat.viewerIsAggroTarget || tThreat.threatPercent >= tThreat.otThresholdPercent - 5.0f)) {
                        float aggroPulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 7.0f);
                        tdl->AddRect(tp0, tp1, IM_COL32(255, 56, 42, static_cast<int>(135.0f + 115.0f * aggroPulse)), 7.0f, 0, 2.2f);
                    }
                    ImU32 nameBg = isFriendlyTarget ? IM_COL32(24, 92, 52, 225)
                                 : (isBoss ? IM_COL32(142, 20, 22, 238)
                                 : (isElite ? IM_COL32(126, 68, 16, 228)
                                 : (isRare ? IM_COL32(46, 72, 112, 232) : IM_COL32(108, 26, 24, 215))));
                    const ImVec2 nameRect0{tp0.x + 8.0f, tp0.y + 8.0f};
                    const ImVec2 nameRect1{tp1.x - 74.0f, tp0.y + 27.0f};
                    tdl->AddRectFilled(nameRect0, nameRect1, nameBg, 3.0f);
                    std::string rankPrefix = isBoss ? "☠ " : (isElite ? "★ " : (isRare ? "✦ " : ""));
                    std::string rankSuffix = isFriendlyTarget ? (tv.isCompanion ? " [队友]" : " [友方]")
                                           : (isBoss ? " [首领]" : (isElite ? " [精英]" : (isRare ? " [稀有]" : "")));
                    std::string lockSuffix = isExplicitLocked ? " [锁定]" : "";
                    std::string tName = std::format("{}{}{}{}", rankPrefix, tv.displayName, rankSuffix, lockSuffix);
                    ImU32 nameTxtCol = isFriendlyTarget ? IM_COL32(175, 248, 195, 255)
                                     : (isBoss ? IM_COL32(255, 224, 110, 255)
                                     : (isElite ? IM_COL32(255, 232, 168, 255)
                                     : (isRare ? IM_COL32(218, 240, 255, 255) : IM_COL32(255, 236, 200, 255))));
                    tdl->PushClipRect(nameRect0, nameRect1, true);
                    tdl->AddText({tp0.x + 13.0f, tp0.y + 10.0f}, nameTxtCol, tName.c_str());
                    tdl->PopClipRect();

                    float tHpR = tv.hp / std::max(tv.maxHp, 1.0f);
                    std::string tHpStr = std::format("{:.0f} / {:.0f} ({:.0f}%)", tv.hp, tv.maxHp, tHpR * 100.0f);
                    DrawWowGlossyBar(tdl, {tp0.x + 8.0f, tp0.y + 31.0f}, {tp1.x - 74.0f, tp0.y + 50.0f}, tHpR,
                                     isFriendlyTarget ? IM_COL32(46, 198, 72, 255) : IM_COL32(215, 52, 42, 255),
                                     isFriendlyTarget ? IM_COL32(20, 118, 38, 255) : IM_COL32(128, 22, 18, 255),
                                     tHpStr.c_str());
                    std::string tSub = isBoss
                        ? std::format("Lv.{} · 护甲 {:.0f} · 伤害 {:.0f}~{:.0f}", tv.unitLevel, tv.armor, tv.minDamage, tv.maxDamage)
                        : std::format("护甲 {:.0f} · 伤害 {:.0f}~{:.0f}", tv.armor, tv.minDamage, tv.maxDamage);
                    tdl->AddText({tp0.x + 10.0f, tp0.y + 54.0f}, IM_COL32(220, 198, 170, 225), tSub.c_str());
                    const bool inDungeonNow = (sim.getDungeonLevel() > 0);
                    if (!isFriendlyTarget) {
                        if (lvDiff <= -5) {
                            tdl->AddText({tp0.x + 10.0f, tp0.y + 69.0f}, IM_COL32(176, 176, 176, 250),
                                         inDungeonNow ? "灰名目标 · 副本内击杀仍按层数倍率给经验"
                                                      : "灰名怪物（低5级以上）：击杀无经验");
                        } else if (lvDiff < 0) {
                            const int pct = static_cast<int>(std::lround(SimWorld::ComputeMonsterExpMultiplier(v.unitLevel, tv.unitLevel) * 100.0f));
                            tdl->AddText({tp0.x + 10.0f, tp0.y + 69.0f}, IM_COL32(110, 232, 132, 245),
                                         std::format("绿色目标 · 低于我方{}级：经验 {}%", -lvDiff,
                                                     inDungeonNow ? 100 : pct).c_str());
                        } else if (lvDiff == 0) {
                            tdl->AddText({tp0.x + 10.0f, tp0.y + 69.0f}, IM_COL32(255, 230, 92, 245),
                                         "黄色同级目标：击杀获得 100% 经验");
                        } else if (lvDiff < 3) {
                            tdl->AddText({tp0.x + 10.0f, tp0.y + 69.0f}, IM_COL32(255, 168, 56, 245),
                                         std::format("▲ 高出 {} 级（橙色）：100% 经验", lvDiff).c_str());
                        } else {
                            tdl->AddText({tp0.x + 10.0f, tp0.y + 69.0f}, IM_COL32(255, 86, 72, 245),
                                         std::format("▲ 高出 {} 级（红色）：碾压与压制，100% 经验", lvDiff).c_str());
                        }
                    }
                    float extraRowY = tp0.y + 86.0f;
                    if (showThreatBar) {
                        ImVec2 th0{tp0.x + 8.0f, extraRowY};
                        ImVec2 th1{tp1.x - 8.0f, extraRowY + 15.0f};
                        const float fillRatio = std::clamp(tThreat.threatPercent / std::max(100.0f, tThreat.otThresholdPercent), 0.0f, 1.0f);
                        const bool isRed = tThreat.viewerIsAggroTarget || tThreat.threatPercent >= tThreat.otThresholdPercent - 5.0f;
                        const bool isWarn = !isRed && tThreat.threatPercent >= 80.0f;
                        ImU32 thTop = isRed ? IM_COL32(226, 48, 38, 250) : (isWarn ? IM_COL32(236, 152, 32, 245) : IM_COL32(46, 172, 88, 240));
                        ImU32 thBot = isRed ? IM_COL32(138, 22, 18, 252) : (isWarn ? IM_COL32(154, 84, 14, 248) : IM_COL32(24, 96, 48, 248));
                        std::string thTxt = tThreat.viewerIsAggroTarget
                            ? std::format("仇恨 {:.0f}% [主仇恨] · OT阈值 {:.0f}%", tThreat.threatPercent, tThreat.otThresholdPercent)
                            : std::format("仇恨 {:.0f}% / OT {:.0f}% · 目标:{}", tThreat.threatPercent, tThreat.otThresholdPercent, tThreat.topTargetName);
                        DrawWowGlossyBar(tdl, th0, th1, fillRatio, thTop, thBot, thTxt.c_str());
                        // Subtle white 100% baseline tick marker inside the threat bar
                        const float baseTickX = th0.x + (th1.x - th0.x) * (100.0f / std::max(100.0f, tThreat.otThresholdPercent));
                        tdl->AddLine({baseTickX, th0.y + 1.0f}, {baseTickX, th1.y - 1.0f}, IM_COL32(255, 255, 255, 180), 1.3f);
                        extraRowY += 19.0f;
                    }
                    if (showDrLine) {
                        std::string drTxt = "控场递减: " + drSummary;
                        tdl->AddText({tp0.x + 10.0f, extraRowY}, IM_COL32(168, 212, 255, 240), drTxt.c_str());
                    }

                    // 目标右侧头像 + 魔兽经典龙纹阶级框（首领鎏金双翼 / 精英金龙环 / 稀有银龙环）+ 等级差配色徽章
                    const auto* tProto = sim.objectDB().getUnitById(ProtoId(tv.protoId));
                    const std::string tMk = !tv.modelKind.empty() ? tv.modelKind
                        : (tProto ? tProto->modelKind : std::string("ogre"));
                    uint64_t tPortTex = 0;
                    if (!tv.artIcon.empty()) tPortTex = renderer.getHdUiTexture(tv.artIcon);
                    if (!tPortTex && tProto && !tProto->artIcon.empty()) tPortTex = renderer.getHdUiTexture(tProto->artIcon);
                    if (!tPortTex) tPortTex = renderer.getHdUiTexture("ui/portraits/" + tMk + ".png");
                    if (!tPortTex) tPortTex = renderer.getHdUiTexture("ui/icons/units/" + tMk + ".png");
                    if (!tPortTex) tPortTex = renderer.getHdPortraitTexture(tMk);
                    ImVec2 tPort0{tp1.x - 64.0f, tp0.y + 11.0f};
                    ImVec2 tPort1{tp1.x - 10.0f, tp0.y + 65.0f};
                    ImU32 lvBadgeCol = (lvDiff <= -5) ? IM_COL32(176, 176, 176, 255)
                                     : (lvDiff < 0)  ? IM_COL32(112, 228, 126, 255)
                                     : (lvDiff == 0) ? IM_COL32(255, 230, 92, 255)
                                     : (lvDiff < 3)  ? IM_COL32(255, 168, 56, 255)
                                                     : IM_COL32(255, 68, 58, 255);
                    ImU32 portBd = isFriendlyTarget ? IM_COL32(90, 220, 125, 255) : lvBadgeCol;
                    DrawWowRankPortrait(tdl, tPort0, tPort1, tPortTex, targetRank, isFriendlyTarget, portBd, 2, uiAnimTimeSec);

                    // 目标右下角魔兽阶级/等级徽章（首领恒显红金矢量骷髅 / 精英金环+ / 稀有银环+ / 普通等级）
                    tdl->PushClipRectFullScreen();
                    ImVec2 tLvC{tPort1.x - 2.0f, tPort1.y - 1.0f};
                    if (isBoss) {
                        tdl->AddCircleFilled(tLvC, 14.5f, IM_COL32(72, 12, 12, 252), 22);
                        tdl->AddCircle(tLvC, 14.5f, IM_COL32(255, 206, 64, 255), 22, 2.2f);
                        tdl->AddCircle(tLvC, 12.2f, IM_COL32(224, 46, 36, 230), 20, 1.1f);
                        DrawWowVectorSkull(tdl, tLvC, 9.6f, IM_COL32(255, 240, 200, 255), IM_COL32(46, 8, 8, 255));
                    } else if (isElite || isRare) {
                        const ImU32 badgeBg = isRare ? IM_COL32(18, 28, 42, 252) : IM_COL32(30, 20, 10, 252);
                        const ImU32 badgeRim = isRare ? IM_COL32(204, 230, 255, 255) : IM_COL32(250, 200, 56, 255);
                        tdl->AddCircleFilled(tLvC, 14.0f, badgeBg, 22);
                        tdl->AddCircle(tLvC, 14.0f, badgeRim, 22, 2.1f);
                        std::string tLvStr = std::format("{}+", tv.unitLevel);
                        ImVec2 tlts = ImGui::CalcTextSize(tLvStr.c_str());
                        tdl->AddText({tLvC.x - tlts.x * 0.5f + 1.0f, tLvC.y - tlts.y * 0.5f + 1.0f}, IM_COL32(0, 0, 0, 230), tLvStr.c_str());
                        tdl->AddText({tLvC.x - tlts.x * 0.5f, tLvC.y - tlts.y * 0.5f}, isRare ? IM_COL32(224, 242, 255, 255) : lvBadgeCol, tLvStr.c_str());
                    } else {
                        tdl->AddCircleFilled(tLvC, 13.0f, IM_COL32(18, 13, 12, 252), 20);
                        tdl->AddCircle(tLvC, 13.0f, portBd, 20, 1.9f);
                        std::string tLvStr = std::format("{}", tv.unitLevel);
                        ImVec2 tlts = ImGui::CalcTextSize(tLvStr.c_str());
                        tdl->AddText({tLvC.x - tlts.x * 0.5f + 1.0f, tLvC.y - tlts.y * 0.5f + 1.0f}, IM_COL32(0, 0, 0, 230), tLvStr.c_str());
                        tdl->AddText({tLvC.x - tlts.x * 0.5f, tLvC.y - tlts.y * 0.5f}, portBd, tLvStr.c_str());
                    }
                    tdl->PopClipRect();

                    // 魔兽经典目标框体 5 颗连击点红宝石弧（仅盗贼/能量职业激活，紧贴目标框体右侧外缘）
                    if (v.resourceType == ResourceType::Energy && v.maxComboPoints > 0) {
                        ImDrawList* fdl = ImGui::GetForegroundDrawList();
                        static constexpr ImU32 kTargetCpCols[5] = {
                            IM_COL32(250, 204, 21, 255),
                            IM_COL32(245, 158, 11, 255),
                            IM_COL32(249, 115, 22, 255),
                            IM_COL32(239,  68, 68, 255),
                            IM_COL32(255,  32, 48, 255)
                        };
                        const bool fullCp = (v.comboPoints >= v.maxComboPoints);
                        const float cpPulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 7.5f);
                        const int maxCp = std::min(5, v.maxComboPoints);
                        for (int cp = 0; cp < maxCp; ++cp) {
                            // Vertical subtle curve along right edge of Target Frame
                            float frac = (maxCp > 1) ? (static_cast<float>(cp) / static_cast<float>(maxCp - 1)) : 0.5f;
                            float curveX = std::sin(frac * 3.14159f) * 6.0f;
                            ImVec2 gemC{tp1.x + 17.0f + curveX, tp0.y + 12.0f + frac * (tfH - 24.0f)};
                            bool lit = cp < v.comboPoints;
                            if (lit) {
                                float glowR = fullCp ? (9.8f + 1.5f * cpPulse) : 8.5f;
                                fdl->AddCircleFilled(gemC, glowR,
                                                     IM_COL32(255, fullCp ? 188 : 70, 40, static_cast<int>(75.0f + 85.0f * cpPulse)), 18);
                            }
                            fdl->AddCircleFilled(gemC, 6.8f, IM_COL32(20, 14, 12, 245), 18);
                            fdl->AddCircleFilled(gemC, 5.4f, lit ? kTargetCpCols[cp] : IM_COL32(46, 36, 32, 225), 18);
                            if (lit) {
                                fdl->AddCircleFilled({gemC.x - 1.8f, gemC.y - 1.8f}, 1.8f, IM_COL32(255, 250, 225, 235), 10);
                            }
                            fdl->AddCircle(gemC, 6.8f, lit ? IM_COL32(255, 214, 96, 255) : IM_COL32(142, 112, 58, 215), 18, 1.5f);
                        }
                    }
                    // 团队目标标记（骷髅 / 叉 / 月亮 / 方块）：点击切换，同一符号只会标记一个单位
                    {
                        static constexpr const char* kMarkerGlyphs[5] = {"", "☠", "✕", "◐", "■"};
                        static constexpr ImU32 kMarkerCols[5] = {
                            IM_COL32(120, 110, 92, 200), IM_COL32(255, 92, 78, 255), IM_COL32(120, 190, 255, 255),
                            IM_COL32(196, 160, 255, 255), IM_COL32(255, 214, 96, 255)};
                        const uint8_t curMarker = tv.marker;
                        for (int mi = 1; mi <= 4; ++mi) {
                            ImGui::SetCursorScreenPos({tp0.x + 8.0f + static_cast<float>(mi - 1) * 22.0f, tp0.y + tfH - 20.0f});
                            ImGui::PushID(700 + mi);
                            const bool isCur = (curMarker == mi);
                            if (ImGui::InvisibleButton("##markerBtn", ImVec2(19.0f, 17.0f))) {
                                sim.setUnitMarker(targetH, isCur ? uint8_t{0} : static_cast<uint8_t>(mi));
                                audio.playSfx("sfx.click", 0.5f);
                            }
                            ImVec2 mb0 = ImGui::GetItemRectMin();
                            ImVec2 mb1 = ImGui::GetItemRectMax();
                            const bool mhov = ImGui::IsItemHovered();
                            tdl->AddRectFilled(mb0, mb1, isCur ? IM_COL32(64, 52, 22, 235) : IM_COL32(22, 18, 14, 205), 3.0f);
                            tdl->AddRect(mb0, mb1, isCur ? kMarkerCols[mi] : (mhov ? IM_COL32(214, 180, 92, 235) : IM_COL32(96, 82, 52, 185)),
                                         3.0f, 0, isCur ? 1.8f : 1.0f);
                            ImVec2 gsz = ImGui::CalcTextSize(kMarkerGlyphs[mi]);
                            tdl->AddText({mb0.x + (19.0f - gsz.x) * 0.5f, mb0.y - 0.5f},
                                         isCur ? kMarkerCols[mi] : IM_COL32(196, 180, 140, 220), kMarkerGlyphs[mi]);
                            if (mhov) ImGui::SetTooltip("目标标记：%s（点击%s）", kMarkerGlyphs[mi], isCur ? "清除" : "设置");
                            ImGui::PopID();
                        }
                    }
                    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
                        uiMouseoverThisFrame = targetH;
                    }
                    ImGui::End();

                    // 目标施法条 (紧贴 TargetFrame 下方：可打断金框 / 不可打断银盾灰框)
                    if (tv.isCasting && tv.castTotalSec > 0.01f) {
                        const float tcbW = tfW;
                        const float tcbH = 26.0f;
                        ImGui::SetNextWindowPos({tfX, tfY + tfH + 4.0f}, ImGuiCond_Always);
                        ImGui::SetNextWindowSize({tcbW, tcbH}, ImGuiCond_Always);
                        ImGui::Begin("##WowTargetCastBar", nullptr,
                                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs);
                        ImDrawList* tcdl = ImGui::GetWindowDrawList();
                        ImVec2 cp0 = ImGui::GetWindowPos();
                        ImVec2 cp1{cp0.x + tcbW, cp0.y + tcbH};
                        DrawWowBevelFrame(tcdl, cp0, cp1, 4.0f, tv.castInterruptible);
                        const float icSz = 18.0f;
                        ImVec2 ic0{cp0.x + 4.0f, cp0.y + 4.0f};
                        ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                        tcdl->AddRectFilled(ic0, ic1, IM_COL32(16, 13, 11, 245), 2.5f);
                        auto tCastTex = renderer.getHdAbilityIconTexture(tv.castAbilityId, "");
                        if (tCastTex) {
                            tcdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tCastTex)),
                                                  {ic0.x + 1.0f, ic0.y + 1.0f}, {ic1.x - 1.0f, ic1.y - 1.0f},
                                                  {0, 0}, {1, 1}, IM_COL32_WHITE, 2.0f);
                        }
                        ImU32 icBd = tv.castInterruptible ? IM_COL32(255, 206, 72, 255) : IM_COL32(178, 186, 198, 245);
                        tcdl->AddRect(ic0, ic1, icBd, 2.5f, 0, 1.4f);

                        float tProg = std::clamp(tv.castElapsedSec / std::max(0.01f, tv.castTotalSec), 0.0f, 1.0f);
                        float tRem = std::max(0.0f, tv.castTotalSec - tv.castElapsedSec);
                        std::string tcbTxt = std::format("{} {} {:.1f}s",
                                                         tv.castInterruptible ? "[可打断]" : "[免疫打断]",
                                                         tv.castAbilityName, tRem);
                        ImVec2 barP0{ic1.x + 5.0f, cp0.y + 4.0f};
                        ImVec2 barP1{cp1.x - 5.0f, cp1.y - 4.0f};
                        ImU32 barTop = tv.castInterruptible ? IM_COL32(248, 178, 42, 255) : IM_COL32(146, 154, 168, 245);
                        ImU32 barBot = tv.castInterruptible ? IM_COL32(178, 96, 16, 255)  : IM_COL32(84, 90, 102, 245);
                        DrawWowGlossyBar(tcdl, barP0, barP1, tProg, barTop, barBot, tcbTxt.c_str());
                        if (!tv.castInterruptible) {
                            tcdl->AddRect(cp0, cp1, IM_COL32(182, 192, 208, 225), 4.0f, 0, 1.6f);
                        }
                        ImGui::End();
                    }
                    // 目标 Buff/Debuff 图标条：减益与增益分组，按目标框体位置联动
                    if (!tv.buffViews.empty()) {
                        const float tBuffY = tfY + tfH + 4.0f + ((tv.isCasting && tv.castTotalSec > 0.01f) ? 30.0f : 0.0f);
                        WowBuffStripOptions tOpts;
                        tOpts.maxPerRow = 8;
                        std::vector<uint64_t> unusedCancel;
                        DrawWowBuffGroups("##WowTargetBuffBar", {tfX, tBuffY}, tv.buffViews, renderer, tOpts, false, unusedCancel);
                    }
                    // P0-4: 目标的目标（ToT）迷你框，紧贴目标框体右侧
                    if (tv.targetOfTarget.valid() && tv.targetOfTargetMaxHp > 0.0f) {
                        const float totX = tfX + tfW + 10.0f;
                        const float totY = tfY + 78.0f;
                        const float totW = 152.0f, totH = 44.0f;
                        ImGui::SetNextWindowPos({totX, totY}, ImGuiCond_Always);
                        ImGui::SetNextWindowSize({totW, totH}, ImGuiCond_Always);
                        ImGui::Begin("##WowTargetOfTarget", nullptr,
                                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs);
                        ImDrawList* ttdl = ImGui::GetWindowDrawList();
                        ImVec2 tt0 = ImGui::GetWindowPos();
                        ImVec2 tt1{tt0.x + totW, tt0.y + totH};
                        DrawWowBevelFrame(ttdl, tt0, tt1, 5.0f, false);
                        const bool totHostile = !isFriendlyOwner(tv.targetOfTargetOwner);
                        std::string totName = std::format("→ 目标的目标 Lv.{} {}", tv.targetOfTargetLevel, tv.targetOfTargetName);
                        ttdl->AddText({tt0.x + 8.0f, tt0.y + 5.0f},
                                      totHostile ? IM_COL32(255, 176, 150, 255) : IM_COL32(150, 236, 170, 255), totName.c_str());
                        const float totHpR = std::clamp(tv.targetOfTargetHp / std::max(tv.targetOfTargetMaxHp, 1.0f), 0.0f, 1.0f);
                        std::string totHpStr = std::format("{:.0f} / {:.0f}", tv.targetOfTargetHp, tv.targetOfTargetMaxHp);
                        DrawWowGlossyBar(ttdl, {tt0.x + 7.0f, tt0.y + 23.0f}, {tt1.x - 7.0f, tt0.y + 39.0f}, totHpR,
                                         totHostile ? IM_COL32(215, 52, 42, 255) : IM_COL32(56, 196, 92, 255),
                                         totHostile ? IM_COL32(126, 22, 18, 255) : IM_COL32(24, 104, 48, 255), totHpStr.c_str());
                        ImGui::End();
                    }
                }
            }
            // P0-4: 焦点框体（F 设焦点 / Shift+F 清除），固定显示在目标框右侧
            if (focusTarget.valid() && sim.isUnitAlive(focusTarget)) {
                if (auto fvOpt = sim.inspectUnit(focusTarget)) {
                    const auto& fv = *fvOpt;
                    const float ffX = pfX + pfW + 14.0f + 312.0f + clientSettings.hud.targetFrameX;
                    const float ffY = pfY + clientSettings.hud.targetFrameY;
                    const float ffW = 214.0f;
                    const bool fCasting = fv.isCasting && fv.castTotalSec > 0.01f;
                    const float ffH = 56.0f + (fCasting ? 22.0f : 0.0f);
                    ImGui::SetNextWindowPos({ffX, ffY}, ImGuiCond_Always);
                    ImGui::SetNextWindowSize({ffW, ffH}, ImGuiCond_Always);
                    ImGui::Begin("##WowFocusFrame", nullptr,
                                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
                    ImDrawList* fdl = ImGui::GetWindowDrawList();
                    ImVec2 fp0 = ImGui::GetWindowPos();
                    ImVec2 fp1{fp0.x + ffW, fp0.y + ffH};
                    const bool fHostile = !isFriendlyOwner(fv.owner);
                    const bool fIsBoss = (fHostile && (fv.unitRank == UnitRank::Boss || fv.protoId == "unit.wow.ragnaros"));
                    const UnitRank fRank = !fHostile ? UnitRank::Normal : (fIsBoss ? UnitRank::Boss : fv.unitRank);
                    DrawWowRankFrame(fdl, fp0, fp1, 6.0f, fRank, !fHostile);

                    const char* fRankPrefix = (fRank == UnitRank::Boss) ? "☠ "
                                            : (fRank == UnitRank::Elite ? "★ "
                                            : (fRank == UnitRank::RareElite ? "✦ " : ""));
                    const char* fLvPlus = (fRank == UnitRank::Elite || fRank == UnitRank::RareElite) ? "+" : "";
                    std::string fName = std::format("◎ {}Lv.{}{} {}", fRankPrefix, fv.unitLevel, fLvPlus, fv.displayName);
                    const ImU32 fNameCol = !fHostile ? IM_COL32(150, 236, 170, 255)
                                         : (fRank == UnitRank::Boss ? IM_COL32(255, 224, 110, 255)
                                         : (fRank == UnitRank::RareElite ? IM_COL32(214, 238, 255, 255)
                                                                         : IM_COL32(255, 214, 150, 255)));
                    fdl->PushClipRect({fp0.x + 7.0f, fp0.y + 4.0f}, {fp1.x - 52.0f, fp0.y + 24.0f}, true);
                    fdl->AddText({fp0.x + 9.0f, fp0.y + 7.0f}, fNameCol, fName.c_str());
                    fdl->PopClipRect();

                    const float fHpR = std::clamp(fv.hp / std::max(fv.maxHp, 1.0f), 0.0f, 1.0f);
                    std::string fHpStr = std::format("{:.0f} / {:.0f}", fv.hp, fv.maxHp);
                    DrawWowGlossyBar(fdl, {fp0.x + 8.0f, fp0.y + 27.0f}, {fp1.x - 52.0f, fp0.y + 44.0f}, fHpR,
                                     fHostile ? IM_COL32(215, 52, 42, 255) : IM_COL32(56, 196, 92, 255),
                                     fHostile ? IM_COL32(126, 22, 18, 255) : IM_COL32(24, 104, 48, 255), fHpStr.c_str());
                    if (fCasting) {
                        const float fProg = std::clamp(fv.castElapsedSec / std::max(0.01f, fv.castTotalSec), 0.0f, 1.0f);
                        DrawWowGlossyBar(fdl, {fp0.x + 8.0f, fp0.y + 48.0f}, {fp1.x - 8.0f, fp0.y + 64.0f}, fProg,
                                         fv.castInterruptible ? IM_COL32(248, 178, 42, 255) : IM_COL32(146, 154, 168, 245),
                                         fv.castInterruptible ? IM_COL32(178, 96, 16, 255) : IM_COL32(84, 90, 102, 245),
                                         fv.castAbilityName.c_str());
                    }

                    // 焦点右侧头像（与目标框统一：首领王冠双翼+骷髅 / 精英金龙 / 稀有银星）
                    const auto* fProto = sim.objectDB().getUnitById(ProtoId(fv.protoId));
                    const std::string fMk = !fv.modelKind.empty() ? fv.modelKind
                        : (fProto ? fProto->modelKind : std::string("ogre"));
                    uint64_t fPortTex = 0;
                    if (!fv.artIcon.empty()) fPortTex = renderer.getHdUiTexture(fv.artIcon);
                    if (!fPortTex && fProto && !fProto->artIcon.empty()) fPortTex = renderer.getHdUiTexture(fProto->artIcon);
                    if (!fPortTex) fPortTex = renderer.getHdUiTexture("ui/portraits/" + fMk + ".png");
                    if (!fPortTex) fPortTex = renderer.getHdUiTexture("ui/icons/units/" + fMk + ".png");
                    if (!fPortTex) fPortTex = renderer.getHdPortraitTexture(fMk);
                    const ImVec2 fPort0{fp1.x - 45.0f, fp0.y + 9.0f};
                    const ImVec2 fPort1{fp1.x - 7.0f, fp0.y + 47.0f};
                    const ImU32 fPortFallback = !fHostile ? IM_COL32(90, 220, 125, 255) : IM_COL32(215, 168, 72, 235);
                    DrawWowRankPortrait(fdl, fPort0, fPort1, fPortTex, fRank, !fHostile, fPortFallback, 1, uiAnimTimeSec);
                    if (fRank == UnitRank::Boss) {
                        fdl->PushClipRectFullScreen();
                        const ImVec2 fSkC{fPort1.x - 1.0f, fPort1.y - 1.0f};
                        fdl->AddCircleFilled(fSkC, 8.0f, IM_COL32(72, 12, 12, 252), 16);
                        fdl->AddCircle(fSkC, 8.0f, IM_COL32(255, 206, 64, 255), 16, 1.6f);
                        DrawWowVectorSkull(fdl, fSkC, 5.2f, IM_COL32(255, 240, 200, 255), IM_COL32(46, 8, 8, 255));
                        fdl->PopClipRect();
                    } else if (fRank == UnitRank::Elite || fRank == UnitRank::RareElite) {
                        fdl->PushClipRectFullScreen();
                        const ImVec2 fPlC{fPort1.x - 1.0f, fPort1.y - 1.0f};
                        const bool isRareF = (fRank == UnitRank::RareElite);
                        fdl->AddCircleFilled(fPlC, 7.2f, isRareF ? IM_COL32(18, 28, 42, 252) : IM_COL32(30, 20, 10, 252), 14);
                        fdl->AddCircle(fPlC, 7.2f, isRareF ? IM_COL32(204, 230, 255, 255) : IM_COL32(250, 200, 56, 255), 14, 1.5f);
                        ImVec2 psz = ImGui::CalcTextSize("+");
                        fdl->AddText({fPlC.x - psz.x * 0.5f, fPlC.y - psz.y * 0.5f - 0.5f},
                                     isRareF ? IM_COL32(224, 242, 255, 255) : IM_COL32(255, 224, 96, 255), "+");
                        fdl->PopClipRect();
                    }
                    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
                        uiMouseoverThisFrame = focusTarget;
                    }
                    ImGui::End();
                    if (!fv.buffViews.empty()) {
                        const float fBuffY = ffY + ffH + 4.0f + (fCasting ? 14.0f : 0.0f);
                        WowBuffStripOptions fOpts;
                        fOpts.iconSize = 24.0f;
                        fOpts.maxPerRow = 5;
                        std::vector<uint64_t> unusedCancel;
                        DrawWowBuffGroups("##WowFocusBuffBar", {ffX, fBuffY}, fv.buffViews, renderer, fOpts, false, unusedCancel);
                    }
                }
            }
        }

        // 鼠标悬停敌方怪物：魔兽风格阶级头像+等级颜色+经验收益提示卡
        if (activeMouseoverTarget.valid() && sim.isUnitAlive(activeMouseoverTarget) && !isInitialClassPick) {
            auto hvOpt = sim.inspectUnit(activeMouseoverTarget);
            const auto* hpProto = hvOpt ? sim.objectDB().getUnitById(ProtoId(hvOpt->protoId)) : nullptr;
            if (hvOpt && (!hpProto || !hpProto->isStructure) && !isFriendlyOwner(hvOpt->owner)) {
                const auto& hv = *hvOpt;
                const bool hIsBoss = (hv.unitRank == UnitRank::Boss || hv.protoId == "unit.wow.ragnaros");
                const UnitRank hRank = hIsBoss ? UnitRank::Boss : hv.unitRank;
                const int32_t hDiff = hv.unitLevel - (primaryView ? primaryView->unitLevel : 1);
                ImU32 hLvCol = (hDiff <= -5) ? IM_COL32(180, 180, 180, 255)
                             : (hDiff < 0)  ? IM_COL32(112, 228, 126, 255)
                             : (hDiff == 0) ? IM_COL32(255, 230, 92, 255)
                             : (hDiff < 3)  ? IM_COL32(255, 168, 56, 255)
                                            : IM_COL32(255, 68, 58, 255);
                std::string hMk = hv.modelKind;
                uint64_t hTex = 0;
                if (!hv.artIcon.empty()) hTex = renderer.getHdUiTexture(hv.artIcon);
                if (!hTex) hTex = renderer.getHdUiTexture("ui/portraits/" + hMk + ".png");
                if (!hTex) hTex = renderer.getHdUiTexture("ui/icons/units/" + hMk + ".png");
                if (!hTex) hTex = renderer.getHdPortraitTexture(hMk);
                ImVec2 mp = io.MousePos;
                const float hcW = 272.0f, hcH = 64.0f;
                const float hcX = std::clamp(mp.x + 20.0f, 8.0f, std::max(8.0f, static_cast<float>(fbW) - hcW - 12.0f));
                const float hcY = std::clamp(mp.y + 20.0f, 8.0f, std::max(8.0f, static_cast<float>(fbH) - hcH - 12.0f));
                ImGui::SetNextWindowPos({hcX, hcY}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({hcW, hcH}, ImGuiCond_Always);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 7.0f));
                ImGui::Begin("##WowMonsterHoverCard", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs);
                ImDrawList* hdl = ImGui::GetWindowDrawList();
                ImVec2 hp0 = ImGui::GetWindowPos();
                ImVec2 hp1{hp0.x + hcW, hp0.y + hcH};
                DrawWowRankFrame(hdl, hp0, hp1, 6.0f, hRank, false);
                const ImVec2 hPort0{hp0.x + 10.0f, hp0.y + 11.0f};
                const ImVec2 hPort1{hp0.x + 52.0f, hp0.y + 53.0f};
                DrawWowRankPortrait(hdl, hPort0, hPort1, hTex, hRank, false, hLvCol, 1, uiAnimTimeSec);
                if (hRank == UnitRank::Boss) {
                    hdl->PushClipRectFullScreen();
                    const ImVec2 hSkC{hPort1.x - 1.0f, hPort1.y - 1.0f};
                    hdl->AddCircleFilled(hSkC, 8.5f, IM_COL32(72, 12, 12, 252), 16);
                    hdl->AddCircle(hSkC, 8.5f, IM_COL32(255, 206, 64, 255), 16, 1.6f);
                    DrawWowVectorSkull(hdl, hSkC, 5.6f, IM_COL32(255, 240, 200, 255), IM_COL32(46, 8, 8, 255));
                    hdl->PopClipRect();
                } else if (hRank == UnitRank::Elite || hRank == UnitRank::RareElite) {
                    hdl->PushClipRectFullScreen();
                    const ImVec2 hPlC{hPort1.x - 1.0f, hPort1.y - 1.0f};
                    const bool isRareH = (hRank == UnitRank::RareElite);
                    hdl->AddCircleFilled(hPlC, 7.5f, isRareH ? IM_COL32(18, 28, 42, 252) : IM_COL32(30, 20, 10, 252), 14);
                    hdl->AddCircle(hPlC, 7.5f, isRareH ? IM_COL32(204, 230, 255, 255) : IM_COL32(250, 200, 56, 255), 14, 1.5f);
                    ImVec2 psz = ImGui::CalcTextSize("+");
                    hdl->AddText({hPlC.x - psz.x * 0.5f, hPlC.y - psz.y * 0.5f - 0.5f},
                                 isRareH ? IM_COL32(224, 242, 255, 255) : IM_COL32(255, 224, 96, 255), "+");
                    hdl->PopClipRect();
                }
                const char* hRankPrefix = (hRank == UnitRank::Boss) ? "☠ "
                                        : (hRank == UnitRank::Elite ? "★ "
                                        : (hRank == UnitRank::RareElite ? "✦ " : ""));
                const char* hRankSuffix = (hRank == UnitRank::Boss) ? " [首领]"
                                        : (hRank == UnitRank::Elite ? " [精英]"
                                        : (hRank == UnitRank::RareElite ? " [稀有]" : ""));
                const ImU32 hNameCol = (hRank == UnitRank::Boss) ? IM_COL32(255, 224, 110, 255)
                                     : (hRank == UnitRank::Elite ? IM_COL32(255, 232, 168, 255)
                                     : (hRank == UnitRank::RareElite ? IM_COL32(218, 240, 255, 255)
                                                                     : IM_COL32(255, 236, 205, 255)));
                std::string hName = std::format("{}{}{}", hRankPrefix, hv.displayName, hRankSuffix);
                hdl->PushClipRect({hp0.x + 60.0f, hp0.y + 6.0f}, {hp1.x - 8.0f, hp0.y + 27.0f}, true);
                hdl->AddText({hp0.x + 62.0f, hp0.y + 8.0f}, hNameCol, hName.c_str());
                hdl->PopClipRect();
                const char* hLvPlus = (hRank == UnitRank::Elite || hRank == UnitRank::RareElite) ? "+" : "";
                hdl->AddText({hp0.x + 62.0f, hp0.y + 26.0f}, hLvCol,
                             std::format("Lv.{}{} ({})", hv.unitLevel, hLvPlus,
                                         hDiff <= -5 ? "灰名·无经验" : hDiff < 0 ? "绿色·递减" :
                                         hDiff == 0 ? "黄色·100%" : hDiff < 3 ? "橙色" : "红色·碾压").c_str());
                hdl->AddText({hp0.x + 62.0f, hp0.y + 43.0f}, IM_COL32(218, 198, 172, 225),
                             std::format("生命 {:.0f} / {:.0f}", hv.hp, hv.maxHp).c_str());
                ImGui::End();
                ImGui::PopStyleVar(1);
            }
        }

        // 左侧小队快捷框（主英雄 + 最多 4 名 AI 辅助英雄，支持一键组队、切主控、切辅助姿态与查看队友属性）
        if (showPartyStrip && !isInitialClassPick) {
            const auto partyHeroes = sim.getPartyHeroes(localPlayerId);
            const int32_t compCount = sim.countCompanionHeroes(localPlayerId);
            ImGui::SetNextWindowPos({16.0f + clientSettings.hud.partyX, partyStripY + clientSettings.hud.partyY}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({192.0f, 0.0f}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(7.0f, 6.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 3.0f));
            ImGui::Begin("##WowPartyFrames", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
            if (hudEditMode) hudHandleRects.push_back({"小队框体", ImGui::GetWindowPos(), ImGui::GetWindowSize(),
                                                        &clientSettings.hud.partyX, &clientSettings.hud.partyY});
            ImDrawList* pdl = ImGui::GetWindowDrawList();
            ImVec2 pp0 = ImGui::GetWindowPos();
            ImVec2 pp1 = {pp0.x + ImGui::GetWindowWidth(), pp0.y + ImGui::GetWindowHeight()};
            DrawWowBevelFrame(pdl, pp0, pp1, 6.0f, false);

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.56f, 0.36f, 0.09f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.74f, 0.49f, 0.13f, 1.0f));
            std::string hallBtn = (compCount > 0)
                ? std::format("✦ 组队管理 ({}/5) [H]##hallbtn", static_cast<int>(partyHeroes.size()))
                : std::string("✦ 职业 / 组队 [H]##hallbtn");
            if (ImGui::Button(hallBtn.c_str(), ImVec2(-1.0f, 24.0f))) {
                showClassSelectModal = true;
                syncPartyDraftOnOpen = true;
            }
            ImGui::PopStyleColor(2);
            {
                const bool autoAiOn = sim.isHeroAutoAIEnabled(localPlayerId);
                if (autoAiOn) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.42f, 0.22f, 0.96f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.58f, 0.30f, 1.0f));
                }
                if (ImGui::Button(autoAiOn ? "主英雄自动AI: 开 [P]##heroautoai" : "主英雄自动AI: 关 [P]##heroautoai",
                                  ImVec2(-1.0f, 22.0f))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::SetHeroAutoAI;
                    cmd.slotIndex = autoAiOn ? 0 : 1;
                    pushCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.6f);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("控制主英雄全自动挂机（辅助英雄始终由AI自动施法与协助战斗）");
                if (autoAiOn) ImGui::PopStyleColor(2);
            }

            if (compCount > 0) {
                auto stanceBtn = [&](const char* lbl, CompanionStance st, float bw) {
                    const bool active = (globalCompanionStance == st);
                    if (active) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.45f, 0.62f, 0.96f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.58f, 0.78f, 1.0f));
                    } else {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.14f, 0.13f, 0.92f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.28f, 0.24f, 0.18f, 0.95f));
                    }
                    if (ImGui::Button(lbl, ImVec2(bw, 20.0f))) {
                        globalCompanionStance = st;
                        SimCommand scmd;
                        scmd.tick = sim.currentTick();
                        scmd.player = localPlayerId;
                        scmd.kind = SimCommandKind::SetCompanionStance;
                        scmd.slotIndex = static_cast<int32_t>(st);
                        pushCommand(std::move(scmd));
                        audio.playSfx("sfx.click", 0.55f);
                    }
                    ImGui::PopStyleColor(2);
                };
                stanceBtn("跟随##cst0", CompanionStance::FollowAssist, 56.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("辅助AI：跟随主英雄队形并集火协助/自动治疗");
                ImGui::SameLine();
                stanceBtn("主动##cst1", CompanionStance::Aggressive, 56.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("辅助AI：主动索敌开怪并自动施法支援");
                ImGui::SameLine();
                stanceBtn("待命##cst2", CompanionStance::Hold, 56.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("辅助AI：原地待命，仅在射程内反击与治疗");

                // 一键将主英雄背包中适合辅助的升级装备转交并自动穿戴（按 sim tick 缓存计数）
                const EntityHandle mainHeroH = sim.getMainHero(localPlayerId);
                static uint64_t sDistCacheTick = UINT64_MAX;
                static EntityHandle sDistCacheHero = kInvalidEntity;
                static int32_t sDistCacheCnt = 0;
                if (currSnap.tick != sDistCacheTick || mainHeroH != sDistCacheHero) {
                    sDistCacheTick = currSnap.tick;
                    sDistCacheHero = mainHeroH;
                    sDistCacheCnt = mainHeroH.valid() ? sim.countDistributableCompanionUpgrades(mainHeroH, true) : 0;
                }
                const int32_t distCnt = sDistCacheCnt;
                ImGui::BeginDisabled(distCnt <= 0);
                ImGui::PushStyleColor(ImGuiCol_Button, distCnt > 0
                                          ? ImVec4(0.12f, 0.44f, 0.58f, 0.96f)
                                          : ImVec4(0.16f, 0.17f, 0.18f, 0.85f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.60f, 0.78f, 1.0f));
                std::string quickDistLbl = distCnt > 0
                    ? std::format("✦ 给辅助配装 ({}件)##pdist", distCnt)
                    : "✦ 给辅助配装 (无)##pdist";
                if (ImGui::Button(quickDistLbl.c_str(), ImVec2(-1.0f, 21.0f))) {
                    SimCommand dcmd;
                    dcmd.tick = sim.currentTick();
                    dcmd.player = localPlayerId;
                    dcmd.kind = SimCommandKind::DistributeGearToCompanions;
                    dcmd.units = {mainHeroH};
                    dcmd.slotIndex = 0; // protect main hero upgrades
                    pushCommand(std::move(dcmd));
                    audio.playSfx("sfx.levelup", 0.75f);
                }
                ImGui::PopStyleColor(2);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("一键将主英雄背包中适合辅助的升级装备转交给最匹配队友并自动穿戴\n（自动保留主英雄自身升级装；背包 [I] 内可 Shift+左键单独转交）");
                }
            }

            int heroRowIdx = 0;
            for (EntityHandle h : partyHeroes) {
                auto iv = sim.inspectUnit(h);
                if (!iv || !iv->isHero || iv->owner != localPlayerId) continue;
                const bool isSel = selectedUnits.contains(h);
                const bool isLockedTgt = (lockedTarget == h);
                const bool isComp = iv->isCompanion;
                const float hpRatio = iv->hp / std::max(iv->maxHp, 1.0f);
                const float mpRatio = iv->maxMana > 1.0f ? (iv->mana / iv->maxMana) : 0.0f;
                const float rowW = isComp ? 128.0f : 178.0f;
                ImVec2 rowP0 = ImGui::GetCursorScreenPos();
                int debuffCount = 0;
                for (const auto& bv : iv->buffViews) if (bv.isHarmful) ++debuffCount;
                ImVec2 rowSz{rowW, debuffCount > 0 ? 42.0f : 28.0f};
                ImGui::PushID(500 + heroRowIdx++);
                if (ImGui::InvisibleButton("##partyrow", rowSz)) {
                    if (io.KeyCtrl) {
                        // Ctrl+左键：切换选中单位以查看队友装备/天赋（兼容原有检查流）
                        selectedUnits.clear();
                        selectedUnits.insert(h);
                        if (camera.followMode == CameraFollowMode::FreeRts) {
                            camera.target = {iv->pos.x, 0.0f, iv->pos.y};
                        }
                    } else {
                        // WoW 默认左键点击队友框：设为当前施法/治疗目标，保持主英雄操作权与镜头不跳走
                        lockedTarget = h;
                        suppressAutoTarget = false;
                        audio.playSfx("sfx.click", 0.55f);
                    }
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    // 右键队友框：切换选中查看装备与天赋
                    selectedUnits.clear();
                    selectedUnits.insert(h);
                    audio.playSfx("sfx.click", 0.55f);
                }
                bool hov = ImGui::IsItemHovered();
                if (hov) uiMouseoverThisFrame = h;
                const CompanionRole cRole = CompanionRoleForClass(iv->heroClass);
                if (hov) {
                    std::string debuffInfo;
                    for (const auto& bv : iv->buffViews) {
                        if (!bv.isHarmful) continue;
                        debuffInfo += std::format("\n[减益] {} ({:.0f}s{})", bv.name, bv.remainingSec,
                                                  bv.stacks > 1 ? std::format(" ×{}", bv.stacks) : "");
                    }
                    if (isComp) {
                        ImGui::SetTooltip("%s (AI辅助 · %s) Lv.%d\n生命: %.0f/%.0f · 蓝/能: %.0f/%.0f\n左键: 设为施法/治疗目标 · 悬停按技能: Mouseover施法\n右键 / Ctrl+左键: 查看装备与天赋%s",
                                          HeroClassNameZh(iv->heroClass), CompanionRoleDescZh(cRole),
                                          iv->heroLevel, iv->hp, iv->maxHp, iv->mana, iv->maxMana, debuffInfo.c_str());
                    } else {
                        ImGui::SetTooltip("%s (主英雄) Lv.%d\n生命: %.0f/%.0f · 蓝/能: %.0f/%.0f\n左键: 设为施法目标 · 悬停按技能: Mouseover施法\n右键 / Ctrl+左键: 切回主控面板%s",
                                          HeroClassNameZh(iv->heroClass),
                                          iv->heroLevel, iv->hp, iv->maxHp, iv->mana, iv->maxMana, debuffInfo.c_str());
                    }
                }
                ImVec2 rowP1{rowP0.x + rowSz.x, rowP0.y + rowSz.y};
                pdl->AddRectFilled(rowP0, rowP1,
                                   isLockedTgt ? IM_COL32(34, 72, 52, 238)
                                         : (isSel ? IM_COL32(62, 46, 20, 235)
                                                  : (hov ? IM_COL32(36, 52, 58, 228) : IM_COL32(20, 17, 15, 205))),
                                   3.5f);
                const float hpBarW = (rowSz.x - 4.0f) * std::clamp(hpRatio, 0.0f, 1.0f);
                const ImU32 hpCol = isComp ? IM_COL32(72, 202, 230, 235) : IM_COL32(52, 206, 82, 235);
                pdl->AddRectFilled({rowP0.x + 2.0f, rowP1.y - 7.5f}, {rowP0.x + 2.0f + hpBarW, rowP1.y - 4.5f}, hpCol, 1.2f);
                if (iv->maxMana > 1.0f) {
                    const float mpBarW = (rowSz.x - 4.0f) * std::clamp(mpRatio, 0.0f, 1.0f);
                    pdl->AddRectFilled({rowP0.x + 2.0f, rowP1.y - 3.5f}, {rowP0.x + 2.0f + mpBarW, rowP1.y - 1.5f}, IM_COL32(60, 155, 250, 230), 1.0f);
                }
                pdl->AddRect(rowP0, rowP1,
                             isLockedTgt ? IM_COL32(110, 245, 148, 255)
                                   : (hov ? IM_COL32(118, 232, 255, 245)
                                          : (isSel ? IM_COL32(246, 202, 92, 255)
                                                   : (isComp ? IM_COL32(72, 138, 162, 180) : IM_COL32(165, 132, 62, 200)))),
                             3.5f, 0, (isLockedTgt || hov || isSel) ? 1.8f : 1.0f);
                ImVec4 cc = WowClassColor(iv->heroClass);
                std::string roleBadge = isComp ? std::format("[{}]", CompanionRoleTagZh(cRole)) : std::string("[主]");
                const ImU32 badgeCol = !isComp ? IM_COL32(255, 214, 88, 255)
                                     : (cRole == CompanionRole::Tank      ? IM_COL32(255, 156, 78, 255)
                                     : (cRole == CompanionRole::Healer    ? IM_COL32(118, 244, 154, 255)
                                     : (cRole == CompanionRole::RangedDps ? IM_COL32(110, 224, 255, 255)
                                                                          : IM_COL32(246, 216, 108, 255))));
                pdl->AddText({rowP0.x + 4.0f, rowP0.y + 2.0f}, badgeCol, roleBadge.c_str());
                std::string pLbl = std::format("{} Lv.{}", HeroClassNameZh(iv->heroClass), iv->heroLevel);
                pdl->AddText({rowP0.x + 33.0f, rowP0.y + 2.0f}, ImGui::ColorConvertFloat4ToU32(cc), pLbl.c_str());

                if (isComp) {
                    ImGui::SameLine(0.0f, 3.0f);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.34f, 0.12f, 0.92f));
                    if (ImGui::Button("主##mkmain", ImVec2(22.0f, 28.0f))) {
                        SimCommand mcmd;
                        mcmd.tick = sim.currentTick();
                        mcmd.player = localPlayerId;
                        mcmd.kind = SimCommandKind::SetMainHero;
                        mcmd.units = {h};
                        pushCommand(std::move(mcmd));
                        selectedUnits.clear();
                        selectedUnits.insert(h);
                        camera.target = {iv->pos.x, 0.0f, iv->pos.y};
                        audio.playSfx("sfx.click", 0.65f);
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("切换为主英雄（原主英雄转为AI辅助）");
                    ImGui::PopStyleColor();
                    ImGui::SameLine(0.0f, 2.0f);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.48f, 0.16f, 0.14f, 0.92f));
                    if (ImGui::Button("×##kickc", ImVec2(22.0f, 28.0f))) {
                        SimCommand dcmd;
                        dcmd.tick = sim.currentTick();
                        dcmd.player = localPlayerId;
                        dcmd.kind = SimCommandKind::DismissCompanion;
                        dcmd.units = {h};
                        pushCommand(std::move(dcmd));
                        if (selectedUnits.contains(h)) {
                            selectedUnits.clear();
                            if (EntityHandle mh = sim.getMainHero(localPlayerId); mh.valid()) selectedUnits.insert(mh);
                        }
                        audio.playSfx("sfx.click", 0.6f);
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("遣散该辅助英雄");
                    ImGui::PopStyleColor();
                }
                if (debuffCount > 0) {
                    int di = 0;
                    for (const auto& bv : iv->buffViews) {
                        if (!bv.isHarmful || di >= 8) continue;
                        ImVec2 dp{rowP0.x + 4.0f + static_cast<float>(di) * 17.0f, rowP1.y - 16.5f};
                        bool hasB = true;
                        pdl->AddRectFilled(dp, {dp.x + 14.0f, dp.y + 14.0f}, IM_COL32(12, 10, 10, 235), 2.0f);
                        auto dtex = bv.icon.empty() ? 0u : renderer.getHdUiTexture(bv.icon);
                        if (dtex) {
                            pdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(dtex)),
                                                 {dp.x + 1.0f, dp.y + 1.0f}, {dp.x + 13.0f, dp.y + 13.0f},
                                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 1.5f);
                        }
                        pdl->AddRect(dp, {dp.x + 14.0f, dp.y + 14.0f}, WowBuffBorderColor(bv, hasB), 2.0f, 0, 1.2f);
                        ++di;
                    }
                }
                ImGui::PopID();
            }
            ImGui::End();
            ImGui::PopStyleVar(2);
        }

        // 底部居中：魔兽世界经典主动作条 (MainMenuBar：狮鹫翼饰 + 20格紫色经验条 + 6格大技能图标 + 6格物品格 + 8键微型菜单)
        if (primaryView) {
            const auto& v = *primaryView;
            std::string_view clsKey = HeroClassKey(v.heroClass);

            const float padX       = 12.0f;
            const float skillSz    = 40.0f;
            const float skillGap   = 4.0f;
            const float atkSz      = 46.0f;
            const float atkGap     = 8.0f;
            const float itemSz     = 34.0f;
            const float itemGap    = 4.0f;
            const float mbW        = 44.0f;
            const float mbH        = 26.0f;
            const float mbGap      = 4.0f;
            const float atkOff     = padX;
            const float skillOff   = atkOff + atkSz + atkGap;
            const float skillSpan  = static_cast<float>(kActionBarSlotCount) * skillSz + static_cast<float>(kActionBarSlotCount - 1) * skillGap;
            const float div1Off    = skillOff + skillSpan + 10.0f;
            const float invOff     = div1Off + 10.0f;
            const float invSpan    = 6.0f * itemSz + 5.0f * itemGap;
            const float div2Off    = invOff + invSpan + 10.0f;
            const float mmOff      = div2Off + 10.0f;
            const float mmSpan     = 5.0f * mbW + 4.0f * mbGap;
            const float barW       = mmOff + mmSpan + padX;
            const float barH       = 122.0f;
            const float chatClearX = 288.0f;
            const float centeredX  = (static_cast<float>(fbW) - barW) * 0.5f;
            const float maxBarX    = std::max(40.0f, static_cast<float>(fbW) - barW - 42.0f);
            const float barX       = std::clamp(std::max(chatClearX, centeredX), 40.0f, maxBarX) + clientSettings.hud.actionBarX;
            const float barY       = static_cast<float>(fbH) - barH - 12.0f + clientSettings.hud.actionBarY;

            // 先在背景层绘制左右狮鹫雕饰端盖，使其紧贴主动作条两侧而不遮挡内部按钮
            ImDrawList* fgBg = ImGui::GetBackgroundDrawList();
            DrawWowGryphonCap(fgBg, {barX, barY + barH}, barH, false);
            DrawWowGryphonCap(fgBg, {barX + barW, barY + barH}, barH, true);

            ImGui::SetNextWindowPos({barX, barY}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({barW, barH}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 7.0f));
            ImGui::Begin("##WowActionBar", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
            if (hudEditMode) hudHandleRects.push_back({"动作条", ImGui::GetWindowPos(), ImGui::GetWindowSize(),
                                                        &clientSettings.hud.actionBarX, &clientSettings.hud.actionBarY});
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 wp0 = ImGui::GetWindowPos();
            ImVec2 wp1 = {wp0.x + barW, wp0.y + barH};
            DrawWowBevelFrame(dl, wp0, wp1, 6.0f, true);

            // 1. 顶部 20 格经典紫色经验条
            ImVec2 xp0{wp0.x + 10.0f, wp0.y + 7.0f};
            ImVec2 xp1{wp1.x - 10.0f, wp0.y + 21.0f};
            const bool openWorldXpCapped = v.isHero && v.heroLevel >= sim.openWorldHeroMaxLevel() &&
                                           v.heroLevel < sim.heroMaxLevel() && sim.getDungeonLevel() == 0;
            float xpRatio = v.isHero ? (openWorldXpCapped ? 1.0f
                                                         : static_cast<float>(v.heroExp) / static_cast<float>(std::max(v.expToNext, 1))) : 0.0f;
            std::string xpTxt = v.displayName;
            if (v.isHero) {
                if (v.heroLevel >= sim.heroMaxLevel()) {
                    xpTxt = std::format("Lv.{} (满级)   ·   剩余技能点: {}   天赋点: {}",
                                        v.heroLevel, v.skillPoints, v.talentPoints);
                } else if (openWorldXpCapped) {
                    xpTxt = std::format("Lv.{} 野外经验已封顶(不再获得经验) · 进入副本升至{}级", v.heroLevel, sim.heroMaxLevel());
                } else {
                    xpTxt = std::format("Lv.{}   经验 {} / {}   ·   剩余技能点: {}   天赋点: {}",
                                        v.heroLevel, v.heroExp, v.expToNext, v.skillPoints, v.talentPoints);
                }
            }
            DrawWowGlossyBar(dl, xp0, xp1, xpRatio,
                             openWorldXpCapped ? IM_COL32(224, 142, 38, 255) : IM_COL32(158, 52, 212, 255),
                             openWorldXpCapped ? IM_COL32(150, 82, 18, 255) : IM_COL32(94, 24, 146, 255), xpTxt.c_str());
            if (openWorldXpCapped) {
                const std::string banner = std::format("⚠ 已达到野外等级上限 Lv.{}：野外击杀不再获得经验与掉落！请进入随机副本升级至 Lv.{}（点击动作条[副本]或按 Shift+D）",
                                                       sim.openWorldHeroMaxLevel(), sim.heroMaxLevel());
                ImVec2 bsz = ImGui::CalcTextSize(banner.c_str());
                const float bx0 = (static_cast<float>(fbW) - bsz.x) * 0.5f - 12.0f;
                const float by0 = barY - 34.0f;
                ImDrawList* fgd = ImGui::GetForegroundDrawList();
                fgd->AddRectFilled({bx0, by0}, {bx0 + bsz.x + 24.0f, by0 + 26.0f}, IM_COL32(36, 22, 6, 228), 6.0f);
                fgd->AddRect({bx0, by0}, {bx0 + bsz.x + 24.0f, by0 + 26.0f}, IM_COL32(242, 178, 54, 240), 6.0f, 0, 1.4f);
                fgd->AddText({bx0 + 12.0f, by0 + 6.0f}, IM_COL32(255, 222, 122, 255), banner.c_str());
            }
            for (int seg = 1; seg < 20; ++seg) {
                float sx = xp0.x + (xp1.x - xp0.x) * (static_cast<float>(seg) / 20.0f);
                dl->AddLine({sx, xp0.y + 1.0f}, {sx, xp1.y - 1.0f}, IM_COL32(18, 12, 24, 155), 1.0f);
            }

            // 2. 普通攻击按钮 (Dota/WoW 风格攻击指令：左键点敌人锁定攻击，点地面攻击移动)
            {
                ImGui::SetCursorScreenPos({wp0.x + atkOff, wp0.y + 48.0f});
                ImGui::PushID(90);
                ImVec2 a0 = ImGui::GetCursorScreenPos();
                ImVec2 a1{a0.x + atkSz, a0.y + atkSz};
                if (ImGui::InvisibleButton("##atkSlot", ImVec2(atkSz, atkSz))) {
                    pendingCastSlot = -1;
                    pendingAttack = !pendingAttack;
                }
                bool hov = ImGui::IsItemHovered();
                dl->AddRectFilled(a0, a1, IM_COL32(22, 15, 13, 245), 4.0f);
                auto atkTex = renderer.getHdCommandIconTexture("attack");
                if (atkTex) {
                    dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(atkTex)),
                                        {a0.x + 2, a0.y + 2}, {a1.x - 2, a1.y - 2}, {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                } else {
                    dl->AddRectFilledMultiColor({a0.x + 2, a0.y + 2}, {a1.x - 2, a1.y - 2},
                                                IM_COL32(158, 52, 34, 235), IM_COL32(158, 52, 34, 235),
                                                IM_COL32(72, 22, 15, 245), IM_COL32(72, 22, 15, 245));
                    dl->AddText({a0.x + 13.0f, a0.y + 17.0f}, IM_COL32(255, 240, 220, 255), "攻击");
                }
                const char* atkHk = "R";
                ImVec2 hts = ImGui::CalcTextSize(atkHk);
                dl->AddText({a1.x - hts.x - 3.0f, a0.y + 2.0f}, IM_COL32(0, 0, 0, 245), atkHk);
                dl->AddText({a1.x - hts.x - 4.0f, a0.y + 1.0f}, IM_COL32(255, 236, 170, 255), atkHk);
                ImU32 bCol = pendingAttack ? IM_COL32(255, 96, 64, 255)
                           : (hov ? IM_COL32(255, 218, 108, 255) : IM_COL32(168, 134, 66, 235));
                dl->AddRect(a0, a1, bCol, 4.0f, 0, (pendingAttack || hov) ? 2.2f : 1.5f);
                if (hov) {
                    ImGui::SetTooltip("普通攻击 [%s]\n左键点击敌人：锁定目标普攻\n左键点击地面：攻击移动（沿途迎敌）\n右键 / Esc 取消", atkHk);
                }
                ImGui::PopID();
            }

            // 3. 主技能格：12 格可编排动作条（法术书/宏窗口拖拽上栏、槽位间拖拽换位、右键清空）
            struct BarSlotDrag {
                int32_t page;
                int32_t slot;
            };
            ImGui::SetCursorScreenPos({wp0.x + skillOff, wp0.y + 51.0f});
            for (int i = 0; i < kActionBarSlotCount; ++i) {
                if (i > 0) ImGui::SameLine(0.0f, skillGap);
                ImGui::PushID(100 + i);
                ImVec2 s0 = ImGui::GetCursorScreenPos();
                ImVec2 s1{s0.x + skillSz, s0.y + skillSz};
                const std::string slotEntry = barEntryAt(i);
                const int32_t slotMacroIdx = macroIndexFromEntry(slotEntry);
                const int slotAbIdx = (slotMacroIdx >= 0) ? -1 : abilityIndexOf(slotEntry);
                const bool hasAb = slotAbIdx >= 0;
                const bool hasMacro = slotMacroIdx >= 0;
                const bool hasSlot = hasAb || hasMacro;
                const std::string hkStr = KeyBindLabel(clientSettings.binds[static_cast<std::size_t>(i)]);
                if (ImGui::InvisibleButton("##abSlot", ImVec2(skillSz, skillSz))) {
                    if (hasMacro) runMacro(slotMacroIdx);
                    else if (hasAb) triggerAbilitySlot(slotAbIdx);
                }
                bool hov = ImGui::IsItemHovered();
                // 拖拽源：槽位之间互相换位
                if (hasSlot && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    const BarSlotDrag drag{actionBarPage, i};
                    ImGui::SetDragDropPayload("WCE_BARSLOT", &drag, sizeof(drag));
                    ImGui::Text("拖到动作条其它槽位（当前 %d 号位）", i + 1);
                    ImGui::EndDragDropSource();
                }
                // 拖放目标：法术书技能 / 宏窗口宏 / 其它槽位
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("WCE_ABILITY")) {
                        std::string id(static_cast<const char*>(pl->Data), static_cast<std::size_t>(pl->DataSize));
                        if (!id.empty()) {
                            clientSettings.bar[static_cast<std::size_t>(actionBarPage)][static_cast<std::size_t>(i)] = id;
                            clientSettingsDirty = true;
                        }
                    }
                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("WCE_MACRO")) {
                        if (pl->DataSize == sizeof(int32_t)) {
                            clientSettings.bar[static_cast<std::size_t>(actionBarPage)][static_cast<std::size_t>(i)] =
                                std::string(kBarMacroPrefix) + std::to_string(*static_cast<const int32_t*>(pl->Data));
                            clientSettingsDirty = true;
                        }
                    }
                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("WCE_BARSLOT")) {
                        if (pl->DataSize == sizeof(BarSlotDrag)) {
                            const BarSlotDrag src = *static_cast<const BarSlotDrag*>(pl->Data);
                            const int32_t sp = std::clamp(src.page, 0, kActionBarPageCount - 1);
                            const int32_t ss = std::clamp(src.slot, 0, kActionBarSlotCount - 1);
                            if (!(sp == actionBarPage && ss == i)) {
                                std::swap(clientSettings.bar[static_cast<std::size_t>(sp)][static_cast<std::size_t>(ss)],
                                          clientSettings.bar[static_cast<std::size_t>(actionBarPage)][static_cast<std::size_t>(i)]);
                                clientSettingsDirty = true;
                            }
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                dl->AddRectFilled(s0, s1, IM_COL32(16, 14, 13, 245), 4.0f);
                if (hasAb) {
                    const auto& ab = v.abilities[static_cast<std::size_t>(slotAbIdx)];
                    Color4 sc = DamageSchoolColor(ab.damageSchool);
                    auto abTex = renderer.getHdAbilityIconTexture(ab.abilityId, clsKey);
                    if (abTex) {
                        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(abTex)),
                                            {s0.x + 2, s0.y + 2}, {s1.x - 2, s1.y - 2}, {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                    } else {
                        ImU32 scTop = IM_COL32(static_cast<int>(sc.r * 170), static_cast<int>(sc.g * 170), static_cast<int>(sc.b * 170), 235);
                        ImU32 scBot = IM_COL32(static_cast<int>(sc.r * 75), static_cast<int>(sc.g * 75), static_cast<int>(sc.b * 75), 245);
                        dl->AddRectFilledMultiColor({s0.x + 2, s0.y + 2}, {s1.x - 2, s1.y - 2}, scTop, scTop, scBot, scBot);
                        std::string shortNm = ab.displayName.substr(0, std::min<std::size_t>(ab.displayName.size(), 6));
                        dl->AddText({s0.x + 5.0f, s0.y + 18.0f}, IM_COL32(255, 245, 220, 255), shortNm.c_str());
                    }
                    const bool isFinisher = (v.resourceType == ResourceType::Energy && ab.comboDelta < 0);
                    const bool isBuilder  = (v.resourceType == ResourceType::Energy && ab.comboDelta > 0);
                    const bool finisherLocked = isFinisher && (v.comboPoints <= 0);
                    const bool finisherFullReady = isFinisher && (v.comboPoints >= v.maxComboPoints) &&
                                                   (ab.cooldownSec <= 0.05f) && (v.mana + 0.1f >= ab.manaCost);
                    // 法力/能量不足蓝色遮罩 或 0星终结技暗灰禁用遮罩
                    if (finisherLocked) {
                        dl->AddRectFilled({s0.x + 2, s0.y + 2}, {s1.x - 2, s1.y - 2}, IM_COL32(10, 8, 12, 165), 3.0f);
                    } else if (v.maxMana > 0.0f && ab.manaCost > v.mana + 0.1f) {
                        dl->AddRectFilled({s0.x + 2, s0.y + 2}, {s1.x - 2, s1.y - 2}, IM_COL32(25, 55, 165, 115), 3.0f);
                    }
                    // 冷却进度遮罩与倒计时数字（支持学派锁定暗红遮罩 + GCD 全局转圈扫描 + 施法队列高亮）
                    const float lockSec = ab.schoolLockoutSec;
                    const float gcdSec = ab.triggersGcd ? v.gcdRemainSec : 0.0f;
                    const bool isSchoolLocked = (lockSec > 0.03f);
                    const bool isQueuedSlot = (v.queuedSlotIndex == slotAbIdx);
                    if (isSchoolLocked) {
                        dl->AddRectFilled({s0.x + 2, s0.y + 2}, {s1.x - 2, s1.y - 2}, IM_COL32(128, 16, 22, 168), 3.0f);
                        std::string lkTxt = std::format("锁{:.1f}", lockSec);
                        ImVec2 lts = ImGui::CalcTextSize(lkTxt.c_str());
                        dl->AddText({s0.x + (skillSz - lts.x) * 0.5f + 1, s0.y + (skillSz - lts.y) * 0.5f + 1}, IM_COL32(0, 0, 0, 245), lkTxt.c_str());
                        dl->AddText({s0.x + (skillSz - lts.x) * 0.5f, s0.y + (skillSz - lts.y) * 0.5f}, IM_COL32(255, 118, 110, 255), lkTxt.c_str());
                    } else if (ab.cooldownSec > 0.05f && ab.cooldownSec >= gcdSec) {
                        float cdRatio = std::clamp(ab.cooldownSec / std::max(ab.maxCooldownSec, 0.1f), 0.0f, 1.0f);
                        float cutY = s0.y + 2.0f + (skillSz - 4.0f) * (1.0f - cdRatio);
                        dl->AddRectFilled({s0.x + 2, cutY}, {s1.x - 2, s1.y - 2}, IM_COL32(5, 5, 8, 175), 2.0f);
                        std::string cdTxt = std::format("{:.1f}", ab.cooldownSec);
                        ImVec2 cts = ImGui::CalcTextSize(cdTxt.c_str());
                        dl->AddText({s0.x + (skillSz - cts.x) * 0.5f + 1, s0.y + (skillSz - cts.y) * 0.5f + 1}, IM_COL32(0, 0, 0, 240), cdTxt.c_str());
                        dl->AddText({s0.x + (skillSz - cts.x) * 0.5f, s0.y + (skillSz - cts.y) * 0.5f}, IM_COL32(255, 220, 72, 255), cdTxt.c_str());
                    } else if (gcdSec > 0.03f) {
                        float gcdRatio = std::clamp(gcdSec / std::max(v.gcdTotalSec, 0.1f), 0.0f, 1.0f);
                        float cutY = s0.y + 2.0f + (skillSz - 4.0f) * (1.0f - gcdRatio);
                        dl->AddRectFilled({s0.x + 2, cutY}, {s1.x - 2, s1.y - 2}, IM_COL32(18, 22, 34, 132), 2.0f);
                        dl->AddLine({s0.x + 2, cutY}, {s1.x - 2, cutY}, IM_COL32(232, 242, 255, 200), 1.4f);
                    }
                    if (isQueuedSlot) {
                        float qPulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 12.0f);
                        dl->AddRect({s0.x + 1.5f, s0.y + 1.5f}, {s1.x - 1.5f, s1.y - 1.5f},
                                    IM_COL32(82, 242, 255, static_cast<int>(155.0f + 95.0f * qPulse)), 3.5f, 0, 2.0f);
                    }
                    // 右上角快捷键徽标（WoW 经典超距红字提示 + 边框微红反馈）
                    const bool isOutOfRange = isAbilityOutOfRange(ab);
                    if (isOutOfRange && !isSchoolLocked) {
                        dl->AddRectFilled({s0.x + 2, s0.y + 2}, {s1.x - 2, s1.y - 2}, IM_COL32(145, 22, 18, 68), 3.0f);
                    }
                    const char* hk = hkStr.c_str();
                    ImVec2 hts = ImGui::CalcTextSize(hk);
                    dl->AddText({s1.x - hts.x - 3.0f, s0.y + 2.0f}, IM_COL32(0, 0, 0, 245), hk);
                    dl->AddText({s1.x - hts.x - 4.0f, s0.y + 1.0f},
                                isOutOfRange ? IM_COL32(255, 66, 56, 255) : IM_COL32(255, 236, 170, 255), hk);

                    // 边框高亮（学派锁定红 / 施法选点青光 / 超距红 / 5星终结技金红脉冲 / 悬停金光 / 0星终结暗灰 / 常规青铜）
                    if (finisherFullReady) {
                        float fPulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 8.0f);
                        dl->AddRect({s0.x - 1.5f, s0.y - 1.5f}, {s1.x + 1.5f, s1.y + 1.5f},
                                    IM_COL32(255, static_cast<int>(185 + 65 * fPulse), 46, static_cast<int>(165 + 90 * fPulse)),
                                    5.0f, 0, 2.6f);
                    }
                    ImU32 bCol = isSchoolLocked ? IM_COL32(248, 62, 58, 255)
                               : ((pendingCastSlot == slotAbIdx || isQueuedSlot) ? IM_COL32(60, 235, 255, 255)
                               : (isOutOfRange ? IM_COL32(235, 62, 54, 245)
                               : (finisherFullReady ? IM_COL32(255, 218, 72, 255)
                               : (finisherLocked ? IM_COL32(95, 82, 72, 185)
                               : (hov ? IM_COL32(255, 218, 108, 255) : IM_COL32(168, 134, 66, 235))))));
                    dl->AddRect(s0, s1, bCol, 4.0f, 0, (pendingCastSlot == slotAbIdx || hov || finisherFullReady || isOutOfRange) ? 2.2f : 1.5f);

                    // 右下角连击点徽标 (+1★ / +2★ / 终结 / 需★)
                    if (isBuilder || isFinisher) {
                        std::string cpTag = isBuilder ? std::format("+{}★", ab.comboDelta)
                                                      : (finisherLocked ? std::string("需★") : std::string("终结"));
                        ImVec2 cts = ImGui::CalcTextSize(cpTag.c_str());
                        ImU32 tagCol = isBuilder ? IM_COL32(255, 224, 96, 255)
                                                 : (finisherLocked ? IM_COL32(175, 145, 135, 220) : IM_COL32(255, 118, 86, 255));
                        dl->AddRectFilled({s1.x - cts.x - 5.0f, s1.y - 15.0f}, {s1.x - 1.0f, s1.y - 1.0f}, IM_COL32(12, 9, 8, 210), 2.0f);
                        dl->AddText({s1.x - cts.x - 3.0f, s1.y - 15.5f}, tagCol, cpTag.c_str());
                    }

                    // 魔兽世界风格悬浮技能提示框
                    if (hov) {
                        DrawWowAbilityTooltip(ab, v, sim.objectDB(), renderer, hk, true);
                    }
                    // 右键技能槽或点击左上角金色 '+' 徽标直接升级技能！
                    if (ab.canUpgrade) {
                        dl->AddRectFilled({s0.x + 2.0f, s0.y + 2.0f}, {s0.x + 16.0f, s0.y + 16.0f}, IM_COL32(238, 178, 28, 245), 3.0f);
                        dl->AddText({s0.x + 5.0f, s0.y + 0.5f}, IM_COL32(18, 12, 6, 255), "+");
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::UpgradeAbility;
                            cmd.units = {primarySel};
                            cmd.protoOrAbilityId = ab.abilityId;
                            pushCommand(std::move(cmd));
                            audio.playSfx("sfx.levelup", 0.75f);
                        }
                    } else if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                        // 右键清空不可升级的技能槽位（WoW 拖出动作条的等价操作）
                        clientSettings.bar[static_cast<std::size_t>(actionBarPage)][static_cast<std::size_t>(i)].clear();
                        clientSettingsDirty = true;
                        audio.playSfx("sfx.click", 0.4f);
                    }
                    // 左下角等级小标
                    std::string abLvStr = std::format("{}", ab.level);
                    dl->AddText({s0.x + 4.0f, s1.y - 15.0f}, IM_COL32(0, 0, 0, 235), abLvStr.c_str());
                    dl->AddText({s0.x + 3.0f, s1.y - 16.0f}, IM_COL32(255, 225, 110, 255), abLvStr.c_str());
                } else if (hasMacro) {
                    const auto& mc = clientSettings.macros[static_cast<std::size_t>(std::clamp(slotMacroIdx, 0, kMacroSlotCount - 1))];
                    const std::string mLabel = mc.name.empty() ? (std::string("宏") + std::to_string(slotMacroIdx + 1)) : mc.name;
                    dl->AddRectFilledMultiColor({s0.x + 2, s0.y + 2}, {s1.x - 2, s1.y - 2},
                                                IM_COL32(96, 74, 30, 235), IM_COL32(96, 74, 30, 235),
                                                IM_COL32(48, 34, 14, 245), IM_COL32(48, 34, 14, 245));
                    std::string shortNm = mLabel.substr(0, std::min<std::size_t>(mLabel.size(), 6));
                    dl->AddText({s0.x + 4.0f, s0.y + 14.0f}, IM_COL32(255, 240, 200, 255), shortNm.c_str());
                    if (!hkStr.empty()) {
                        ImVec2 hts = ImGui::CalcTextSize(hkStr.c_str());
                        dl->AddText({s1.x - hts.x - 4.0f, s0.y + 1.0f}, IM_COL32(255, 236, 170, 255), hkStr.c_str());
                    }
                    dl->AddRect(s0, s1, hov ? IM_COL32(255, 218, 108, 255) : IM_COL32(168, 134, 66, 235), 4.0f, 0, hov ? 2.0f : 1.4f);
                    if (hov) {
                        ImGui::SetTooltip("宏：%s\n%s\n左键执行 · 右键清空 · 拖拽换位", mLabel.c_str(),
                                          mc.body.empty() ? "(空)" : mc.body.c_str());
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                        clientSettings.bar[static_cast<std::size_t>(actionBarPage)][static_cast<std::size_t>(i)].clear();
                        clientSettingsDirty = true;
                        audio.playSfx("sfx.click", 0.4f);
                    }
                } else {
                    dl->AddRect(s0, s1, IM_COL32(90, 74, 44, 155), 4.0f, 0, 1.2f);
                    if (!hkStr.empty()) {
                        ImVec2 hts = ImGui::CalcTextSize(hkStr.c_str());
                        dl->AddText({s1.x - hts.x - 3.0f, s0.y + 2.0f}, IM_COL32(120, 110, 92, 170), hkStr.c_str());
                    }
                    if (hov) ImGui::SetTooltip("空动作条槽位 %d\n从法术书 [K] 或宏窗口 [F7] 拖拽技能/宏到此", i + 1);
                }
                ImGui::PopID();
            }

            // 分隔金柱
            float div1X = wp0.x + div1Off;
            dl->AddLine({div1X, wp0.y + 28.0f}, {div1X, wp1.y - 8.0f}, IM_COL32(182, 144, 68, 210), 1.8f);

            // 4. 6格魔兽风格背包/消耗品格 ([1]~[6]，左键使用/穿戴，右键丢弃)
            float invStartX = wp0.x + invOff;
            ImGui::SetCursorScreenPos({invStartX, wp0.y + 54.0f});
            for (int i = 0; i < 6; ++i) {
                if (i > 0) ImGui::SameLine(0.0f, 4.0f);
                ImGui::PushID(200 + i);
                ImVec2 b0 = ImGui::GetCursorScreenPos();
                ImVec2 b1{b0.x + itemSz, b0.y + itemSz};
                bool occ = v.isHero && i < static_cast<int>(v.inventory.size()) && v.inventory[static_cast<std::size_t>(i)].occupied;
                if (ImGui::InvisibleButton("##invSlot", ImVec2(itemSz, itemSz)) && occ) {
                    const auto& sl = v.inventory[static_cast<std::size_t>(i)];
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = (sl.equipSlot != EquipSlot::None) ? SimCommandKind::EquipFromInv : SimCommandKind::UseItemSlot;
                    cmd.units = {primarySel};
                    cmd.slotIndex = i;
                    pushCommand(std::move(cmd));
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && occ) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::DropItemSlot;
                    cmd.units = {primarySel};
                    cmd.slotIndex = i;
                    pushCommand(std::move(cmd));
                }
                bool hov = ImGui::IsItemHovered();
                dl->AddRectFilled(b0, b1, IM_COL32(16, 14, 13, 240), 3.5f);
                if (occ) {
                    const auto& sl = v.inventory[static_cast<std::size_t>(i)];
                    Color4 rc = ItemRarityColor(sl.rarity);
                    ImU32 rCol = IM_COL32(static_cast<int>(rc.r * 255), static_cast<int>(rc.g * 255), static_cast<int>(rc.b * 255), 255);
                    auto itTex = renderer.getHdItemIconTexture(sl.itemId);
                    if (itTex) {
                        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(itTex)),
                                            {b0.x + 2, b0.y + 2}, {b1.x - 2, b1.y - 2}, {0, 0}, {1, 1}, IM_COL32_WHITE, 2.5f);
                    } else {
                        dl->AddRectFilled({b0.x + 2, b0.y + 2}, {b1.x - 2, b1.y - 2},
                                          IM_COL32(static_cast<int>(rc.r * 95), static_cast<int>(rc.g * 95), static_cast<int>(rc.b * 95), 220), 2.5f);
                        std::string sh = sl.displayName.substr(0, std::min<std::size_t>(sl.displayName.size(), 6));
                        dl->AddText({b0.x + 4.0f, b0.y + 11.0f}, IM_COL32(255, 245, 220, 255), sh.c_str());
                    }
                    dl->AddRect(b0, b1, hov ? IM_COL32(255, 228, 120, 255) : rCol, 3.5f, 0, hov ? 2.0f : 1.5f);
                    if (sl.charges > 0) {
                        std::string chStr = std::format("{}", sl.charges);
                        ImVec2 cts = ImGui::CalcTextSize(chStr.c_str());
                        dl->AddText({b1.x - cts.x - 2.0f, b1.y - cts.y - 1.0f}, IM_COL32(0, 0, 0, 240), chStr.c_str());
                        dl->AddText({b1.x - cts.x - 3.0f, b1.y - cts.y - 2.0f}, IM_COL32(255, 255, 255, 255), chStr.c_str());
                    }
                    if (hov) {
                        DrawWowItemTooltip(sl, v, sim.objectDB(), renderer, i, true, i + 1);
                    }
                } else {
                    dl->AddRect(b0, b1, IM_COL32(86, 70, 42, 150), 3.5f, 0, 1.1f);
                }
                std::string kStr = std::format("F{}", i + 1);
                dl->AddText({b0.x + 3.0f, b0.y + 1.0f}, IM_COL32(215, 198, 155, 210), kStr.c_str());
                ImGui::PopID();
            }

            // 分隔金柱
            float div2X = wp0.x + div2Off;
            dl->AddLine({div2X, wp0.y + 28.0f}, {div2X, wp1.y - 8.0f}, IM_COL32(182, 144, 68, 210), 1.8f);

            // 5. 右侧经典微型功能菜单 (Micro Menu Bar：3x5 紧凑按钮，整合角色/技能/天赋/背包/声望/坐骑/雕文等)
            float mmX = wp0.x + mmOff;
            ImGui::SetCursorScreenPos({mmX, wp0.y + 28.0f});
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(mbGap, 4.0f));
            if (ImGui::Button("角色##mm", ImVec2(mbW, mbH))) showEquipPopup = !showEquipPopup;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("完整人物属性 / 装备 / 套装 / 附魔 [C]");
            ImGui::SameLine();
            std::string skLbl = v.skillPoints > 0 ? std::string("技能*##mm") : std::string("技能##mm");
            if (v.skillPoints > 0) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.44f, 0.08f, 0.96f));
            if (ImGui::Button(skLbl.c_str(), ImVec2(mbW, mbH))) showSkillPopup = !showSkillPopup;
            if (v.skillPoints > 0) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("法术与技能升级 [K] (剩余技能点: %d)", v.skillPoints);
            ImGui::SameLine();
            std::string talLbl = v.talentPoints > 0 ? std::string("天赋*##mm") : std::string("天赋##mm");
            if (v.talentPoints > 0) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.42f, 0.08f, 0.96f));
            if (ImGui::Button(talLbl.c_str(), ImVec2(mbW, mbH))) showTalentPopup = !showTalentPopup;
            if (v.talentPoints > 0) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("可视化英雄天赋树 [T] (可用点数: %d)", v.talentPoints);
            ImGui::SameLine();
            if (ImGui::Button("背包##mm", ImVec2(mbW, mbH))) showBagPopup = !showBagPopup;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("60格可扩展背包 [I] (%d/%d 格, Lv.%d)", v.bagUsed, v.bagCapacity, v.bagLevel);
            ImGui::SameLine();
            if (showReputationPopup) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.48f, 0.72f, 0.96f));
            if (ImGui::Button("声望##mm", ImVec2(mbW, mbH))) showReputationPopup = !showReputationPopup;
            if (showReputationPopup) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("阵营声望 / 声望阶层 / 商店折扣 [U]");

            ImGui::SetCursorScreenPos({mmX, wp0.y + 28.0f + mbH + 4.0f});
            if (ImGui::Button("商店##mm", ImVec2(mbW, mbH))) {
                showShopPopup = !showShopPopup;
                if (showShopPopup) shopWindowState.activeShopChosen = false;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("中立 NPC 商店 [B]");
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.38f, 0.16f, 0.46f, 0.95f));
            if (ImGui::Button("副本##mm", ImVec2(mbW, mbH))) showDungeonPopup = !showDungeonPopup;
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("随机副本 / 大秘境 Mythic+ [Shift+D]");
            ImGui::SameLine();
            if (ImGui::Button("任务##mm", ImVec2(mbW, mbH))) showQuestPopup = !showQuestPopup;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("任务日志 [J] | 科技 [N] | 职业 [H]");
            ImGui::SameLine();
            if (ImGui::Button("系统##mm", ImVec2(mbW, mbH))) showSystemMenu = !showSystemMenu;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("第一/三人称切换 [V] / 寻路显示 / 存档 / 科技");
            ImGui::SameLine();
            if (showMountPopup) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.56f, 0.34f, 0.96f));
            if (ImGui::Button("坐骑##mm", ImVec2(mbW, mbH))) showMountPopup = !showMountPopup;
            if (showMountPopup) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("坐骑收藏 / 召唤坐骑 [Y]（快速上下马 [G]）");

            // P1 第三行：炉石 / 脱战进食饮水 / 联机大厅 / 雕文与符文
            ImGui::SetCursorScreenPos({mmX, wp0.y + 28.0f + (mbH + 4.0f) * 2.0f});
            {
                const float hcd = sim.hearthstoneCooldownSec(localPlayerId);
                std::string hsLbl = (hcd > 0.01f) ? std::format("炉石{:.0f}s##mm", hcd) : std::string("炉石##mm");
                ImGui::BeginDisabled(hcd > 0.01f);
                if (ImGui::Button(hsLbl.c_str(), ImVec2(mbW, mbH))) {
                    SimCommand hc;
                    hc.tick = sim.currentTick() + 1;
                    hc.kind = SimCommandKind::UseHearthstone;
                    hc.player = localPlayerId;
                    pushCommand(std::move(hc));
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("炉石：脱战读条 10s 传送回主城（副本内直接出本），冷却 5 分钟 [-hs 聊天命令]");
            }
            ImGui::SameLine();
            if (ImGui::Button("进食##mm", ImVec2(mbW, mbH)) && primarySel.valid()) {
                SimCommand fc;
                fc.tick = sim.currentTick() + 1;
                fc.kind = SimCommandKind::UseFood;
                fc.units = {primarySel};
                pushCommand(std::move(fc));
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("脱战进食：15s 内每秒回复 6% 生命；受击/移动/进入战斗打断 [-eat]");
            ImGui::SameLine();
            if (ImGui::Button("饮水##mm", ImVec2(mbW, mbH)) && primarySel.valid()) {
                SimCommand dc;
                dc.tick = sim.currentTick() + 1;
                dc.kind = SimCommandKind::UseDrink;
                dc.units = {primarySel};
                pushCommand(std::move(dc));
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("脱战饮水：15s 内每秒回复 6% 法力；受击/移动/进入战斗打断 [-drink]");
            ImGui::SameLine();
            if (ImGui::Button("联机##mm", ImVec2(mbW, mbH))) showNetLobby = !showNetLobby;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("确定性帧同步联机大厅 [F8]（UDP 主机/加入）");
            ImGui::SameLine();
            if (showGlyphPopup) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.54f, 0.34f, 0.72f, 0.96f));
            if (ImGui::Button("雕文##mm", ImVec2(mbW, mbH))) showGlyphPopup = !showGlyphPopup;
            if (showGlyphPopup) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("雕文铭刻与装备符文镶嵌 [O]");
            ImGui::PopStyleVar();

            ImGui::End();
            ImGui::PopStyleVar();

            // P0-6: 猎人宠物控制条（攻击 / 跟随 / 停留）—— 位于主动作条左上方
            if (!v.activePets.empty()) {
                const float petW = 252.0f, petH = 32.0f;
                const float petX = barX + 10.0f;
                const bool comboAbove = (v.resourceType == ResourceType::Energy && v.maxComboPoints > 0);
                const bool shardAbove = (v.heroClass == HeroClass::Warlock && v.maxSoulShards > 0);
                const float petY = barY - petH - ((comboAbove || shardAbove) ? 46.0f : 6.0f);
                ImGui::SetNextWindowPos({petX, petY}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({petW, petH}, ImGuiCond_Always);
                ImGui::Begin("##WowPetBar", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
                ImDrawList* pbdl = ImGui::GetWindowDrawList();
                ImVec2 pb0 = ImGui::GetWindowPos();
                ImVec2 pb1{pb0.x + petW, pb0.y + petH};
                DrawWowBevelFrame(pbdl, pb0, pb1, 5.0f, false);
                const auto& pet = v.activePets.front();
                pbdl->AddText({pb0.x + 8.0f, pb0.y + 8.0f}, IM_COL32(150, 236, 170, 245), pet.displayName.c_str());
                static constexpr const char* kPetBtnLabels[3] = {"⚔ 攻击", "➜ 跟随", "■ 停留"};
                for (int pi = 0; pi < 3; ++pi) {
                    ImGui::SetCursorPos({66.0f + pi * 60.0f, 5.0f});
                    ImGui::PushID(pi);
                    if (ImGui::Button(kPetBtnLabels[pi], ImVec2(58.0f, 22.0f))) {
                        SimCommand pcmd;
                        pcmd.tick = sim.currentTick();
                        pcmd.kind = SimCommandKind::PetCommand;
                        pcmd.player = localPlayerId;
                        pcmd.units = {pet.handle};
                        pcmd.slotIndex = pi;
                        pushCommand(std::move(pcmd));
                        audio.playSfx("sfx.click", 0.55f);
                    }
                    ImGui::PopID();
                }
                ImGui::End();
            }

            // 6.5 魔兽世界风格独立 5 星盗贼连击点槽（悬于主动作条正上方居中，满星金色脉冲）
            const bool hasComboBar = (v.resourceType == ResourceType::Energy && v.maxComboPoints > 0);
            if (hasComboBar) {
                const float cpW = 304.0f;
                const float cpH = 34.0f;
                const float cpX = barX + (barW - cpW) * 0.5f;
                const float cpY = barY - cpH - 6.0f;
                ImGui::SetNextWindowPos({cpX, cpY}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({cpW, cpH}, ImGuiCond_Always);
                ImGui::Begin("##WowComboPointBar", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs);
                ImDrawList* cpdl = ImGui::GetWindowDrawList();
                ImVec2 cp0 = ImGui::GetWindowPos();
                ImVec2 cp1{cp0.x + cpW, cp0.y + cpH};
                const bool fullCp = (v.comboPoints >= v.maxComboPoints);
                const float pulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 7.5f);
                if (fullCp) {
                    cpdl->AddRect({cp0.x - 2.0f, cp0.y - 2.0f}, {cp1.x + 2.0f, cp1.y + 2.0f},
                                  IM_COL32(255, 198, 52, static_cast<int>(130.0f + 115.0f * pulse)), 7.0f, 0, 2.4f);
                }
                DrawWowBevelFrame(cpdl, cp0, cp1, 5.0f, true);

                // Left title
                cpdl->AddText({cp0.x + 11.0f, cp0.y + 9.0f}, IM_COL32(0, 0, 0, 225), "连击点");
                cpdl->AddText({cp0.x + 10.0f, cp0.y + 8.0f},
                              fullCp ? IM_COL32(255, 224, 92, 255) : IM_COL32(236, 198, 108, 245), "连击点");

                // Center 5 faceted WoW combo segments (Gold -> Amber -> Orange -> Crimson -> Blazing Ruby)
                static constexpr ImU32 kSegTop[5] = {
                    IM_COL32(255, 224,  72, 255),
                    IM_COL32(255, 186,  42, 255),
                    IM_COL32(255, 134,  32, 255),
                    IM_COL32(252,  76,  52, 255),
                    IM_COL32(255,  38,  54, 255)
                };
                static constexpr ImU32 kSegBot[5] = {
                    IM_COL32(188, 136,  14, 255),
                    IM_COL32(186,  98,  10, 255),
                    IM_COL32(178,  58,  12, 255),
                    IM_COL32(162,  24,  20, 255),
                    IM_COL32(168,  12,  26, 255)
                };
                const int maxCp = std::min(5, v.maxComboPoints);
                const float segW = 28.0f;
                const float segH = 16.0f;
                const float segGap = 6.0f;
                const float segStartX = cp0.x + 68.0f;
                const float segY0 = cp0.y + (cpH - segH) * 0.5f;
                for (int ci = 0; ci < maxCp; ++ci) {
                    ImVec2 g0{segStartX + ci * (segW + segGap), segY0};
                    ImVec2 g1{g0.x + segW, g0.y + segH};
                    bool lit = ci < v.comboPoints;
                    cpdl->AddRectFilled(g0, g1, IM_COL32(20, 15, 14, 245), 3.0f);
                    if (lit) {
                        cpdl->AddRectFilledMultiColor({g0.x + 1.5f, g0.y + 1.5f}, {g1.x - 1.5f, g1.y - 1.5f},
                                                      kSegTop[ci], kSegTop[ci], kSegBot[ci], kSegBot[ci]);
                        // Top specular sheen
                        cpdl->AddRectFilled({g0.x + 2.0f, g0.y + 2.0f}, {g1.x - 2.0f, g0.y + segH * 0.44f},
                                            IM_COL32(255, 252, 232, fullCp ? static_cast<int>(65 + 45 * pulse) : 65), 2.0f);
                    }
                    ImU32 rimCol = lit ? (fullCp ? IM_COL32(255, 232, 118, 255) : IM_COL32(246, 198, 92, 255))
                                       : IM_COL32(118, 94, 52, 195);
                    cpdl->AddRect(g0, g1, rimCol, 3.0f, 0, lit ? 1.6f : 1.1f);
                }

                // Right counter / full-star callout
                std::string cpRight = fullCp ? std::string("满星爆发!")
                                             : std::format("{} / {} ★", v.comboPoints, v.maxComboPoints);
                ImVec2 rsz = ImGui::CalcTextSize(cpRight.c_str());
                float rx = cp1.x - rsz.x - 10.0f;
                cpdl->AddText({rx + 1.0f, cp0.y + 9.0f}, IM_COL32(0, 0, 0, 235), cpRight.c_str());
                cpdl->AddText({rx, cp0.y + 8.0f},
                              fullCp ? IM_COL32(255, 224, 86, 255)
                                     : (v.comboPoints > 0 ? IM_COL32(255, 168, 86, 255) : IM_COL32(165, 152, 130, 220)),
                              cpRight.c_str());
                ImGui::End();
            }

            // 6.6 术士灵魂碎片槽（悬于主动作条正上方居中，满片紫色脉冲）
            const bool hasSoulShardBar = (v.heroClass == HeroClass::Warlock && v.maxSoulShards > 0);
            if (hasSoulShardBar) {
                const float ssW = 304.0f;
                const float ssH = 34.0f;
                const float ssX = barX + (barW - ssW) * 0.5f;
                const float ssY = barY - ssH - 6.0f;
                ImGui::SetNextWindowPos({ssX, ssY}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({ssW, ssH}, ImGuiCond_Always);
                ImGui::Begin("##WowSoulShardBar", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs);
                ImDrawList* ssdl = ImGui::GetWindowDrawList();
                ImVec2 ss0 = ImGui::GetWindowPos();
                ImVec2 ss1{ss0.x + ssW, ss0.y + ssH};
                const bool fullSs = (v.soulShards >= v.maxSoulShards);
                const float pulse = 0.55f + 0.45f * std::sin(uiAnimTimeSec * 6.5f);
                if (fullSs) {
                    ssdl->AddRect({ss0.x - 2.0f, ss0.y - 2.0f}, {ss1.x + 2.0f, ss1.y + 2.0f},
                                  IM_COL32(196, 108, 255, static_cast<int>(130.0f + 115.0f * pulse)), 7.0f, 0, 2.4f);
                }
                DrawWowBevelFrame(ssdl, ss0, ss1, 5.0f, true);
                ssdl->AddText({ss0.x + 11.0f, ss0.y + 9.0f}, IM_COL32(0, 0, 0, 225), "灵魂碎片");
                ssdl->AddText({ss0.x + 10.0f, ss0.y + 8.0f},
                              fullSs ? IM_COL32(228, 176, 255, 255) : IM_COL32(190, 146, 236, 245), "灵魂碎片");
                const int maxSs = std::min(5, v.maxSoulShards);
                const float segW = 28.0f;
                const float segH = 16.0f;
                const float segGap = 6.0f;
                const float segStartX = ss0.x + 76.0f;
                const float segY0 = ss0.y + (ssH - segH) * 0.5f;
                for (int si = 0; si < maxSs; ++si) {
                    ImVec2 g0{segStartX + si * (segW + segGap), segY0};
                    ImVec2 g1{g0.x + segW, g0.y + segH};
                    bool lit = si < v.soulShards;
                    ssdl->AddRectFilled(g0, g1, IM_COL32(18, 12, 26, 245), 3.0f);
                    if (lit) {
                        ssdl->AddRectFilledMultiColor({g0.x + 1.5f, g0.y + 1.5f}, {g1.x - 1.5f, g1.y - 1.5f},
                                                      IM_COL32(206, 128, 255, 255), IM_COL32(190, 108, 250, 255),
                                                      IM_COL32(104, 36, 168, 255), IM_COL32(112, 40, 176, 255));
                        ssdl->AddRectFilled({g0.x + 2.0f, g0.y + 2.0f}, {g1.x - 2.0f, g0.y + segH * 0.44f},
                                            IM_COL32(248, 232, 255, fullSs ? static_cast<int>(65 + 45 * pulse) : 65), 2.0f);
                    }
                    ImU32 rimCol = lit ? (fullSs ? IM_COL32(238, 192, 255, 255) : IM_COL32(198, 148, 246, 255))
                                       : IM_COL32(92, 72, 122, 195);
                    ssdl->AddRect(g0, g1, rimCol, 3.0f, 0, lit ? 1.6f : 1.1f);
                }
                std::string ssRight = fullSs ? std::string("灵魂充盈!")
                                             : std::format("{} / {}", v.soulShards, v.maxSoulShards);
                ImVec2 rsz = ImGui::CalcTextSize(ssRight.c_str());
                float rx = ss1.x - rsz.x - 10.0f;
                ssdl->AddText({rx + 1.0f, ss0.y + 9.0f}, IM_COL32(0, 0, 0, 235), ssRight.c_str());
                ssdl->AddText({rx, ss0.y + 8.0f},
                              fullSs ? IM_COL32(232, 184, 255, 255)
                                     : (v.soulShards > 0 ? IM_COL32(198, 152, 250, 255) : IM_COL32(140, 128, 156, 220)),
                              ssRight.c_str());
                ImGui::End();
            }

            // 7. 魔兽经典青铜金框施法吟唱进度条 (Cast Bar，悬于主动作条正上方居中)
            {
                // Pushback = the same cast's elapsed time rolls back; interrupt = the cast vanishes early.
                const bool castingNow = v.isCasting && v.castTotalSec > 0.01f;
                if (castingNow) {
                    if (v.castAbilityId == prevCastAbilityId && v.castElapsedSec + 0.02f < prevCastElapsedSec) {
                        castFlashTimer = 0.32f;
                    }
                    prevCastAbilityId = v.castAbilityId;
                    prevCastElapsedSec = v.castElapsedSec;
                    prevCastTotalSec = v.castTotalSec;
                } else {
                    if (!prevCastAbilityId.empty() && prevCastElapsedSec < prevCastTotalSec - 0.12f) {
                        castFlashTimer = 0.45f;
                    }
                    prevCastAbilityId.clear();
                    prevCastElapsedSec = 0.0f;
                    prevCastTotalSec = 0.0f;
                }
                castFlashTimer = std::max(0.0f, castFlashTimer - dt);
            }
            if (v.isCasting && v.castTotalSec > 0.01f) {
                const float cbW = 336.0f;
                const float cbH = 34.0f;
                const float cbX = barX + (barW - cbW) * 0.5f;
                const float cbY = barY - ((v.abilities.size() > 6) ? 104.0f : (hasComboBar ? 88.0f : 48.0f));
                ImGui::SetNextWindowPos({cbX, cbY}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({cbW, cbH}, ImGuiCond_Always);
                ImGui::Begin("##WowCastBar", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs);
                ImDrawList* cdl = ImGui::GetWindowDrawList();
                ImVec2 cp0 = ImGui::GetWindowPos();
                ImVec2 cp1{cp0.x + cbW, cp0.y + cbH};
                DrawWowBevelFrame(cdl, cp0, cp1, 5.0f, true);
                const float icSz = 26.0f;
                ImVec2 ic0{cp0.x + 5.0f, cp0.y + 4.0f};
                ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                cdl->AddRectFilled(ic0, ic1, IM_COL32(14, 12, 10, 245), 3.0f);
                auto castTex = renderer.getHdAbilityIconTexture(v.castAbilityId, clsKey);
                if (castTex) {
                    cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(castTex)),
                                         {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                         {0, 0}, {1, 1}, IM_COL32_WHITE, 2.5f);
                }
                cdl->AddRect(ic0, ic1, IM_COL32(252, 206, 78, 255), 3.0f, 0, 1.4f);

                float prog = std::clamp(v.castElapsedSec / std::max(0.01f, v.castTotalSec), 0.0f, 1.0f);
                std::string cbTxt = std::format("{}   {:.2f} / {:.2f}s", v.castAbilityName, v.castElapsedSec, v.castTotalSec);
                ImVec2 barP0{ic1.x + 6.0f, cp0.y + 6.0f};
                ImVec2 barP1{cp1.x - 6.0f, cp1.y - 6.0f};
                const bool castFlashRed = castFlashTimer > 0.0f;
                DrawWowGlossyBar(cdl, barP0, barP1, prog,
                                 castFlashRed ? IM_COL32(236, 66, 52, 255) : IM_COL32(252, 186, 44, 255),
                                 castFlashRed ? IM_COL32(158, 26, 22, 255) : IM_COL32(194, 108, 18, 255),
                                 cbTxt.c_str());
                // 300ms 施法队列安全区（最后 300ms 内按键会被缓存，类似 WoW 的延迟安全区）
                const float queueFrac = std::clamp(0.30f / std::max(0.01f, v.castTotalSec), 0.0f, 0.4f);
                const float safeX = barP1.x - (barP1.x - barP0.x) * queueFrac;
                cdl->AddRectFilled({safeX, barP0.y}, barP1, IM_COL32(120, 255, 190, 40));
                cdl->AddLine({safeX, barP0.y}, {safeX, barP1.y}, IM_COL32(150, 255, 205, 130), 1.0f);
                // 流光前沿火花竖线
                float sparkX = barP0.x + (barP1.x - barP0.x) * prog;
                cdl->AddLine({sparkX, barP0.y - 1.0f}, {sparkX, barP1.y + 1.0f}, IM_COL32(255, 248, 205, 245), 2.4f);
                ImGui::End();
            } else if (castFlashTimer > 0.0f) {
                // 施法被打断：原位置红条闪一下
                const float cbW = 336.0f;
                const float cbH = 34.0f;
                const float cbX = barX + (barW - cbW) * 0.5f;
                const float cbY = barY - ((v.abilities.size() > 6) ? 104.0f : (hasComboBar ? 88.0f : 48.0f));
                ImDrawList* cdl = ImGui::GetForegroundDrawList();
                const float fade = std::clamp(castFlashTimer / 0.45f, 0.0f, 1.0f);
                const ImU32 a = static_cast<ImU32>(fade * 255.0f);
                cdl->AddRectFilled({cbX, cbY}, {cbX + cbW, cbY + cbH}, IM_COL32(96, 14, 12, static_cast<int>(a * 0.78f)), 5.0f);
                cdl->AddRect({cbX, cbY}, {cbX + cbW, cbY + cbH}, IM_COL32(240, 74, 60, static_cast<int>(a)), 5.0f, 0, 1.6f);
                const char* brokenLbl = "施法被打断!";
                const ImVec2 bts = ImGui::CalcTextSize(brokenLbl);
                cdl->AddText({cbX + (cbW - bts.x) * 0.5f, cbY + (cbH - bts.y) * 0.5f}, IM_COL32(255, 226, 220, static_cast<int>(a)), brokenLbl);
            }

            // 魔兽世界风格 [C] 角色纸娃娃查看器（离屏3D旋转模型 + 8槽位高清图标 + 六系抗性折叠属性栏 + WoW悬停Tooltip）
            if (showEquipPopup && v.isHero) {
                DrawWowCharacterSheetWindow(&showEquipPopup, charSheetState, v, primarySel,
                                            sim, renderer, audio, renderOpts.useHdArt, uiAnimTimeSec);
            }

            // 魔兽世界风格 [K] 双页典籍法术书与技能升级对比视图
            if (showSkillPopup && v.isHero) {
                DrawWowSpellbookWindow(&showSkillPopup, spellbookState, v, primarySel, pendingCastSlot,
                                       sim, renderer, audio, uiAnimTimeSec);
            }

            // 魔兽世界风格 [I] 青铜金框典藏 60 格可扩展大背包（部位/品质筛选、一键出售垃圾、绿色升级箭头与双卡对比）
            if (showBagPopup && v.isHero) {
                DrawWowBagWindow(&showBagPopup, bagWindowState, v, primarySel,
                                 sim, renderer, audio, uiAnimTimeSec);
            }

            // 魔兽世界风格 [T] 图标化职业专精与通用天赋树查看器
            if (showTalentPopup && v.isHero) {
                DrawWowTalentTreeWindow(&showTalentPopup, talentTreeState, v, primarySel,
                                        sim, renderer, audio, uiAnimTimeSec);
            }
        }

        // 魔兽世界风格 [B] 青铜金框 NPC 商店（高清图标、双卡对比、补货倒计时与一键出售垃圾）
        if (showShopPopup) {
            const UnitInspectorView* heroPtr = (primaryView && primaryView->isHero) ? &(*primaryView) : nullptr;
            DrawWowShopWindow(&showShopPopup, shopWindowState, heroPtr, heroPtr ? primarySel : kInvalidEntity,
                              sim, renderer, audio, uiAnimTimeSec, &showEnchanterPopup);
        }

        // v44: [Shift+E] 附魔商人（装备分解 → 附魔/宝石材料；材料附魔与宝石镶嵌）
        if (showEnchanterPopup) {
            const UnitInspectorView* heroPtr = (primaryView && primaryView->isHero) ? &(*primaryView) : nullptr;
            DrawWowEnchanterWindow(&showEnchanterPopup, enchanterWindowState, heroPtr, heroPtr ? primarySel : kInvalidEntity,
                                   sim, renderer, audio, uiAnimTimeSec);
        }

        // v37: [U] 声望 / [Y] 坐骑收藏 / [O] 雕文与符文
        {
            progressionWindowState.player = localPlayerId;
            const UnitInspectorView* progHero = (primaryView && primaryView->isHero) ? &(*primaryView) : nullptr;
            EntityHandle progHeroH = progHero ? primarySel : sim.getMainHero(localPlayerId);
            if (showReputationPopup) {
                DrawWowReputationWindow(&showReputationPopup, progressionWindowState, sim, renderer, audio, uiAnimTimeSec);
            }
            if (showMountPopup) {
                DrawWowMountCollectionWindow(&showMountPopup, progressionWindowState, progHeroH, sim, renderer, audio, uiAnimTimeSec);
            }
            if (showGlyphPopup) {
                DrawWowGlyphRuneWindow(&showGlyphPopup, progressionWindowState, progHeroH, sim, renderer, audio, uiAnimTimeSec);
            }
        }

        // 自定义 FDF HUD 画布控件覆盖层（支持真实可点击按钮回调！）& 剧情黑边字幕 & NPC头顶 !/? 标记
        for (const auto& u : currSnap.units) {
            if (!isUnitVisibleInFog(u)) continue;
            if (!isNearHero(u.pos, kNearbyPlateDist)) continue;
            const bool isEnchTag = (u.protoId == "unit.npc.enchanter");
            if (u.questMarker == 0 && u.castProgress <= 0.01f && u.marker == 0 && !isEnchTag) continue;
            Vec2 sn;
            if (renderer.worldToScreen({u.pos.x, u.height + 2.2f, u.pos.y}, camera, aspect, sn)) {
                float sx = sn.x * fbW, sy = sn.y * fbH;
                if (isEnchTag) {
                    const char* et = "✦ 附魔商人";
                    const ImVec2 ets = ImGui::CalcTextSize(et);
                    bg->AddText({sx - ets.x * 0.5f + 1.0f, sy - 21.0f}, IM_COL32(0, 0, 0, 235), et);
                    bg->AddText({sx - ets.x * 0.5f, sy - 22.0f}, IM_COL32(216, 162, 255, 255), et);
                }
                if (u.questMarker == 1) bg->AddText({sx - 4.0f, sy - 18.0f}, IM_COL32(255, 230, 40, 255), "!");
                else if (u.questMarker == 2) bg->AddText({sx - 4.0f, sy - 18.0f}, IM_COL32(255, 210, 30, 255), "?");
                // 团队目标标记（骷髅 / 叉 / 月亮 / 方块）：悬于单位头顶
                if (u.marker >= 1 && u.marker <= 4) {
                    static constexpr const char* kMarkerGlyphs[5] = {"", "☠", "✕", "◐", "■"};
                    static constexpr ImU32 kMarkerCols[5] = {
                        IM_COL32(255, 255, 255, 255), IM_COL32(255, 92, 78, 255), IM_COL32(120, 190, 255, 255),
                        IM_COL32(196, 160, 255, 255), IM_COL32(255, 214, 96, 255)};
                    const char* gl = kMarkerGlyphs[u.marker];
                    const ImVec2 gs = ImGui::CalcTextSize(gl);
                    bg->AddText({sx - gs.x * 0.5f + 1.0f, sy - 33.0f}, IM_COL32(0, 0, 0, 230), gl);
                    bg->AddText({sx - gs.x * 0.5f, sy - 34.0f}, kMarkerCols[u.marker], gl);
                }
                if (u.castProgress > 0.01f) {
                    bg->AddRectFilled({sx - 24, sy - 6}, {sx - 24 + 48 * u.castProgress, sy - 1}, IM_COL32(255, 200, 40, 240));
                }
            }
        }
        {
            const ImVec2 uiOrigin{0.0f, 0.0f};
            const ImVec2 uiSize{static_cast<float>(fbW), static_cast<float>(fbH)};
            const float cnvW = std::max(1.0f, uiSize.x);
            const float cnvH = std::max(1.0f, uiSize.y);
            auto dynamicBar = [&](const std::string& bindTarget, const CustomUiWidgetDef&) -> float {
                if (bindTarget.empty() || bindTarget == "none") return -1.0f;
                if (bindTarget == "hero_hp" || bindTarget == "hero_mana") {
                    const UnitSnapshot* heroU = nullptr;
                    for (const auto& u : currSnap.units) {
                        if (u.isHero && u.owner == localPlayerId && !u.isCompanion) { heroU = &u; break; }
                        if (!heroU && u.isHero && u.owner == localPlayerId) heroU = &u;
                    }
                    if (!heroU) {
                        EntityHandle mh = sim.getMainHero(localPlayerId);
                        if (mh.valid()) {
                            for (const auto& u : currSnap.units) {
                                if (u.handle == mh) { heroU = &u; break; }
                            }
                        }
                    }
                    if (heroU) {
                        if (bindTarget == "hero_hp" && heroU->maxHp > 0.0f)
                            return std::clamp(heroU->hp / heroU->maxHp, 0.0f, 1.0f);
                        if (bindTarget == "hero_mana" && heroU->maxMana > 0.0f)
                            return std::clamp(heroU->mana / heroU->maxMana, 0.0f, 1.0f);
                    }
                    return -1.0f;
                }
                return -1.0f;
            };
            auto resolveIcon = [&](const std::string& path) -> uint64_t {
                uint64_t tex = renderer.getHdUiTexture(path);
                if (!tex) tex = renderer.getHdPortraitTexture(path);
                return tex;
            };
            DrawCustomUiWidgets(bg, uiOrigin, uiSize, sim.customUiWidgets(), resolveIcon, dynamicBar);

            // Transparent hit targets aligned with DrawCustomUiWidgets rects (visuals drawn once above).
            for (const auto& w : sim.customUiWidgets()) {
                if (!w.visible || w.kind != "button") continue;
                const ImVec2 off = ComputeCustomUiWidgetAnchorOffset(w, uiSize);
                const float x0 = w.normX * cnvW + off.x;
                const float y0 = w.normY * cnvH + off.y;
                const float wPx = std::max(2.0f, w.normW * cnvW);
                const float hPx = std::max(2.0f, w.normH * cnvH);
                ImGui::SetNextWindowPos({x0, y0}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({wPx, hPx}, ImGuiCond_Always);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
                ImGui::Begin(("##uibtn_" + w.id).c_str(), nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.12f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.2f));
                if (ImGui::Button(("##click_" + w.id).c_str(), ImVec2(wPx, hPx))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::ClickUiButton;
                    cmd.protoOrAbilityId = w.id;
                    pushCommand(std::move(cmd));
                    if (w.id == "ui.btn_recall") sim.submitPlayerChat(1, "-hg");
                    audio.playSfx("sfx.click", 0.8f);
                }
                ImGui::PopStyleColor(3);
                ImGui::End();
                ImGui::PopStyleVar(2);
            }
        }

        // 左下角魔兽风格半透明聊天与指令框（支持 -hg / -save / -load / -day / -night 及单人调试秘籍 -cheat）
        {
            const float chatW = 300.0f;
            const float chatH = 196.0f;
            ImGui::SetNextWindowPos({14.0f + clientSettings.hud.chatX, static_cast<float>(fbH) - chatH - 14.0f + clientSettings.hud.chatY}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({chatW, chatH}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.05f, 0.05f, 0.06f, 0.72f));
            ImGui::Begin("##WowChatCmd", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar);
            if (hudEditMode) hudHandleRects.push_back({"聊天窗口", ImGui::GetWindowPos(), ImGui::GetWindowSize(),
                                                        &clientSettings.hud.chatX, &clientSettings.hud.chatY});
            static constexpr const char* kChatTabs[4] = {"综合", "战斗", "拾取", "系统"};
            for (int ti = 0; ti < 4; ++ti) {
                if (ti > 0) ImGui::SameLine(0.0f, 2.0f);
                if (chatTab == ti) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.46f, 0.32f, 0.13f, 1.0f));
                else ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.12f, 0.10f, 0.85f));
                if (ImGui::Button(kChatTabs[ti], ImVec2(56.0f, 20.0f))) {
                    chatTab = ti;
                    chatAutoScroll = true;
                }
                ImGui::PopStyleColor();
            }
            if (!replayBanner.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.42f, 0.95f, 0.55f, 0.95f), "· %s", replayBanner.c_str());
            }
            ImGui::BeginChild("##ChatHistory", ImVec2(0.0f, chatH - 70.0f), false, ImGuiWindowFlags_HorizontalScrollbar);
            for (const auto& ln : chatLines) {
                if (chatTab != 0 && ln.cat != chatTab) continue;
                if (ln.links.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(ln.color));
                    ImGui::TextUnformatted(ln.text.c_str());
                    ImGui::PopStyleColor();
                    continue;
                }
                // 带物品链接的行：普通文本区间 + 可悬浮/点击的物品名链接
                bool firstSeg = true;
                std::size_t cursor = 0;
                auto emitPlain = [&](std::size_t from, std::size_t to) {
                    if (to <= from) return;
                    if (!firstSeg) ImGui::SameLine(0.0f, 0.0f);
                    firstSeg = false;
                    const std::string seg = ln.text.substr(from, to - from);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(ln.color));
                    ImGui::TextUnformatted(seg.c_str());
                    ImGui::PopStyleColor();
                };
                for (const auto& lk : ln.links) {
                    if (lk.pos < cursor || lk.pos + lk.len > ln.text.size()) continue;
                    emitPlain(cursor, lk.pos);
                    if (!firstSeg) ImGui::SameLine(0.0f, 0.0f);
                    firstSeg = false;
                    const std::string linkTxt = ln.text.substr(lk.pos, lk.len);
                    const wce::BakedItemProto* ip = sim.objectDB().getItemById(wce::ProtoId(lk.itemId));
                    ImVec4 linkCol{0.92f, 0.93f, 0.95f, 1.0f};
                    if (ip) {
                        const wce::Color4 c = wce::ItemRarityColor(ip->rarity);
                        linkCol = ImVec4(c.r, c.g, c.b, 1.0f);
                    }
                    ImGui::PushStyleColor(ImGuiCol_TextLink, linkCol);
                    const bool linkClicked = ImGui::TextLink(linkTxt.c_str());
                    ImGui::PopStyleColor();
                    if (ip && ImGui::IsItemHovered()) {
                        static const UnitInspectorView kFallbackHero{};
                        const ItemSlotView iv = buildChatItemPreview(*ip, sim.objectDB());
                        DrawWowItemTooltip(iv, primaryView ? *primaryView : kFallbackHero, sim.objectDB(), renderer, -1,
                                            primaryView.has_value(), 0);
                    }
                    if (linkClicked && ip) {
                        replayBanner = std::format("物品链接: {}（{}）", sim.objectDB().stringTable().lookup(ip->nameKey),
                                                   wce::ItemRarityNameZh(ip->rarity));
                    }
                    cursor = lk.pos + lk.len;
                }
                emitPlain(cursor, ln.text.size());
            }
            if (chatAutoScroll) {
                ImGui::SetScrollHereY(1.0f);
                chatAutoScroll = false;
            }
            ImGui::EndChild();
            ImGui::SetNextItemWidth(chatW - 18.0f);
            if (ImGui::InputTextWithHint("##ChatCmd", "输入 -hg / -cheat / -gold / -set 回车", chatInputBuf, sizeof(chatInputBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
                std::string msg = chatInputBuf;
                chatInputBuf[0] = '\0';
                if (!msg.empty()) {
                    ChatLineUi ln;
                    ln.cat = (msg.starts_with("/")) ? 3 : 0; // 玩家发言归入综合，斜杠指令归入系统
                    ln.color = msg.starts_with("/") ? IM_COL32(180, 200, 235, 240) : IM_COL32(240, 232, 208, 240);
                    ln.text = msg.starts_with("/") ? msg : ("[玩家] " + msg);
                    attachChatItemLinks(ln);
                    chatLines.push_back(std::move(ln));
                    while (chatLines.size() > 240) chatLines.pop_front();
                    chatAutoScroll = true;
                }
                if (msg == "-save") {
                    doSaveRpgWithDialog();
                } else if (msg == "-load") {
                    doLoadRpgWithDialog();
                } else if (msg.starts_with("/pull")) {
                    int secs = 5;
                    try { secs = std::stoi(msg.substr(5)); } catch (...) {}
                    pullCountdownSec = static_cast<float>(std::clamp(secs, 1, 30));
                    replayBanner = std::format("开怪倒数 {} 秒", std::clamp(secs, 1, 30));
                    audio.playSfx("sfx.click", 0.6f);
                } else if (msg == "/rc" || msg == "/readycheck" || (msg == "/ready" && !sim.pvpMatchState().active)) {
                    readyCheckActive = true;
                    readyCheckElapsed = 0.0f;
                    readyCheckSelfReady = false;
                    replayBanner = "就位确认：请点击「就绪」";
                    audio.playSfx("sfx.click", 0.6f);
                } else if (msg == "-ready" || (msg == "/ready" && sim.pvpMatchState().active)) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::ReadyPvpMatch;
                    pushCommand(std::move(cmd));
                    replayBanner = "竞技场已就绪";
                    audio.playSfx("sfx.click", 0.6f);
                } else if (msg == "-leavearena" || msg == "/leavearena") {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::LeavePvpMatch;
                    pushCommand(std::move(cmd));
                    replayBanner = "正在离开竞技场...";
                    audio.playSfx("sfx.click", 0.6f);
                } else if (msg == "-duel" || msg == "/duel") {
                    EntityHandle myHero = resolvePlayerControlUnit();
                    bool sentDirect = false;
                    if (myHero.valid() && lockedTarget.valid() && lockedTarget != myHero) {
                        if (auto tiv = sim.inspectUnit(lockedTarget);
                            tiv && tiv->isHero && tiv->owner != localPlayerId && sim.isParticipantOwner(tiv->owner)) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.player = localPlayerId;
                            cmd.kind = SimCommandKind::RequestDuel;
                            cmd.units = {myHero, lockedTarget};
                            pushCommand(std::move(cmd));
                            replayBanner = "已向目标发起 1v1 决斗邀请";
                            audio.playSfx("sfx.click", 0.6f);
                            sentDirect = true;
                        }
                    }
                    if (!sentDirect) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.player = localPlayerId;
                        cmd.kind = SimCommandKind::PlayerChat;
                        cmd.protoOrAbilityId = msg;
                        pushCommand(std::move(cmd));
                    }
                } else if (msg == "-accept" || msg == "/accept" || msg == "-decline" || msg == "/decline") {
                    const bool acc = (msg == "-accept" || msg == "/accept");
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::RespondDuel;
                    cmd.slotIndex = acc ? 1 : 0;
                    pushCommand(std::move(cmd));
                    replayBanner = acc ? "已接受决斗邀请" : "已拒绝决斗邀请";
                    audio.playSfx("sfx.click", 0.6f);
                } else if (msg == "-forfeit" || msg == "/forfeit" || msg == "-yield" || msg == "/yield") {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::ForfeitDuel;
                    pushCommand(std::move(cmd));
                    replayBanner = "已发出决斗认输指令";
                    audio.playSfx("sfx.click", 0.6f);
                } else if (msg == "-trinket" || msg == "/trinket") {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::CastPvpTrinket;
                    if (EntityHandle myHero = resolvePlayerControlUnit(); myHero.valid()) cmd.units = {myHero};
                    pushCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.6f);
                } else if (!msg.empty()) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::PlayerChat;
                    cmd.protoOrAbilityId = msg;
                    pushCommand(std::move(cmd));
                }
            }
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }

        // 魔兽世界风格青铜羊皮纸 NPC 多分支对话框（立绘徽章、条件高亮、任务接取/交付与物品赏金预览）
        DrawWowDialogueWindow(dialogueWindowState, sim, renderer, audio, uiAnimTimeSec);
        if (sim.activeCinematic().active) {
            const auto& ac = sim.activeCinematic();
            bg->AddRectFilled({0, 0}, {static_cast<float>(fbW), 48.0f}, IM_COL32(0, 0, 0, 220));
            if (ac.subtitleVisible) {
                bg->AddRectFilled({0, static_cast<float>(fbH) - 72.0f}, {static_cast<float>(fbW), static_cast<float>(fbH)}, IM_COL32(0, 0, 0, 230));
                std::string sub = std::format("【{}】 {}   (按 ESC 跳过剧情)", ac.speaker, ac.subtitle);
                bg->AddText({32.0f, static_cast<float>(fbH) - 48.0f}, IM_COL32(255, 235, 160, 255), sub.c_str());
            }
        }

        // 右上角魔兽世界经典小地图簇（区域名横幅 + 昼夜时钟 + 青铜金框小地图 + 金木人口资源条 + 折叠系统工具）
        {
            const float mmSz = 172.0f;
            const float clusterW = mmSz + 22.0f;
            const float clusterX = static_cast<float>(fbW) - clusterW - 14.0f + clientSettings.hud.minimapX;
            const float clusterY = 12.0f + clientSettings.hud.minimapY;
            ImGui::SetNextWindowPos({clusterX, clusterY}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({clusterW, 0.0f}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
            ImGui::Begin("##WowMinimapCluster", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
            if (hudEditMode) hudHandleRects.push_back({"小地图", ImGui::GetWindowPos(), ImGui::GetWindowSize(),
                                                        &clientSettings.hud.minimapX, &clientSettings.hud.minimapY});
            ImDrawList* wdl = ImGui::GetWindowDrawList();
            ImVec2 wp0 = ImGui::GetWindowPos();
            ImVec2 wp1 = {wp0.x + ImGui::GetWindowWidth(), wp0.y + ImGui::GetWindowHeight()};
            DrawWowBevelFrame(wdl, wp0, wp1, 6.0f, true);

            // 顶部区域名与昼夜时钟
            const char* zoneName = sim.pvpMatchState().active
                ? sim.pvpMatchState().displayName.c_str()
                : (sim.dungeonState().active
                       ? sim.dungeonState().displayName.c_str()
                       : (meta.name.empty() ? "艾泽拉斯高清战场" : "艾泽拉斯圣殿战场"));
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "%s", zoneName);
            ImGui::SameLine();
            std::string clk = std::format("{:02d}:00{}", static_cast<int>(currSnap.timeOfDay), currSnap.isNight ? "夜" : "昼");
            float clkW = ImGui::CalcTextSize(clk.c_str()).x;
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), clusterW - clkW - 12.0f));
            ImGui::TextColored(currSnap.isNight ? ImVec4(0.55f, 0.74f, 1.0f, 1.0f) : ImVec4(1.0f, 0.90f, 0.48f, 1.0f), "%s", clk.c_str());

            // 交互式小地图 + 金属内框 + 北向 N 标（受地图属性 show_minimap 控制）
            if (meta.rules.showMinimap) {
                ImVec2 mmPos = ImGui::GetCursorScreenPos();
                ImGui::Image(static_cast<ImTextureID>(renderer.minimapTextureId()), ImVec2(mmSz, mmSz));
                wdl->AddRect({mmPos.x - 1.5f, mmPos.y - 1.5f}, {mmPos.x + mmSz + 1.5f, mmPos.y + mmSz + 1.5f},
                             IM_COL32(204, 162, 74, 240), 3.0f, 0, 2.0f);
                ImVec2 nCenter{mmPos.x + mmSz * 0.5f, mmPos.y + 1.0f};
                wdl->AddCircleFilled(nCenter, 9.0f, IM_COL32(22, 18, 14, 240), 16);
                wdl->AddCircle(nCenter, 9.0f, IM_COL32(212, 170, 78, 255), 16, 1.4f);
                wdl->AddText({nCenter.x - 4.0f, nCenter.y - 8.0f}, IM_COL32(255, 224, 120, 255), "N");
                if (ImGui::IsItemHovered() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    sim.clearCameraDirective();
                    if (camera.followMode == CameraFollowMode::HeroLock) {
                        camera.setMode(CameraFollowMode::FreeRts);
                    }
                    float u = std::clamp((io.MousePos.x - mmPos.x) / mmSz, 0.0f, 1.0f);
                    float v = std::clamp((io.MousePos.y - mmPos.y) / mmSz, 0.0f, 1.0f);
                    camera.target.x = u * sim.terrain().worldWidth();
                    camera.target.z = v * sim.terrain().worldHeight();
                }
            }

            // 资源条：金 / 木 / 人口 / 积分
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.22f, 1.0f), "金:%d", sim.getGold(localPlayerId));
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(0.42f, 0.90f, 0.46f, 1.0f), "木:%d", sim.getLumber(localPlayerId));
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(0.56f, 0.84f, 1.0f, 1.0f), "口:%d/%d", sim.getFoodUsed(localPlayerId), sim.getFoodCap(localPlayerId));
            ImGui::TextColored(ImVec4(0.86f, 0.80f, 0.66f, 0.95f), "积分:%d  存活:%zu", sim.getScore(localPlayerId), sim.aliveUnitCount());

            // 快捷系统/镜头/倍速按钮行（支持第一/三人称直接切换 [V] 与四视角循环 [L]）
            std::string camModeStr = std::format("{}[L]", CameraFollowModeNameZh(camera.followMode));
            if (ImGui::SmallButton(camModeStr.c_str())) {
                sim.clearCameraDirective();
                camera.cycleMode();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("1/3人称[V]")) {
                sim.clearCameraDirective();
                camera.toggleFirstThirdPerson();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("{:.0f}x", simSpeedMult).c_str())) {
                simSpeedMult = (simSpeedMult < 1.5f) ? 2.0f : (simSpeedMult < 3.0f ? 4.0f : 1.0f);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(showSystemMenu ? "系统▲" : "系统▼")) {
                showSystemMenu = !showSystemMenu;
            }
            ImGui::PushStyleColor(ImGuiCol_Button, sim.pvpMatchState().active ? ImVec4(0.72f, 0.28f, 0.16f, 0.96f)
                                                                              : ImVec4(0.46f, 0.18f, 0.16f, 0.92f));
            if (ImGui::Button("⚔ 竞技场 / PvP [Shift+H]", ImVec2(-1.0f, 22.0f))) {
                showPvpPopup = !showPvpPopup;
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::PopStyleColor();

            // 阵亡英雄买活快捷条
            for (int di = 0; di < static_cast<int>(sim.deadHeroes().size()); ++di) {
                const auto& dh = sim.deadHeroes()[static_cast<std::size_t>(di)];
                if (dh.owner != localPlayerId) continue;
                // ReviveHero 的 slotIndex 是本玩家阵亡英雄中的序号（不是全局 deadHeroes_ 下标）
                int32_t ownerIdx = 0;
                for (int j = 0; j < di; ++j) {
                    if (sim.deadHeroes()[static_cast<std::size_t>(j)].owner == localPlayerId) ++ownerIdx;
                }
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.36f, 0.08f, 1.0f));
                std::string revBtn = std::format("买活 {} ({}金/{:.0f}s)##crev{}",
                                                 HeroClassNameZh(dh.heroClass), dh.buyoutGoldCost,
                                                 dh.reviveRemainingTicks / 30.0f, di);
                if (ImGui::Button(revBtn.c_str(), ImVec2(-1.0f, 24.0f))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::ReviveHero;
                    cmd.slotIndex = ownerIdx;
                    pushCommand(std::move(cmd));
                }
                ImGui::PopStyleColor();
            }
            ImGui::End();
            ImGui::PopStyleVar();

            // 阵亡复活倒计时横幅（顶部居中）：野外/副本英雄阵亡后显示 10 秒祭坛复活倒计时与买活按钮
            {
                bool hasDeadHeroLocal = false;
                for (const auto& dx : sim.deadHeroes()) {
                    if (dx.owner == localPlayerId) { hasDeadHeroLocal = true; break; }
                }
                if (hasDeadHeroLocal) {
                    const float dcW = 420.0f;
                    ImGui::SetNextWindowPos({(static_cast<float>(fbW) - dcW) * 0.5f, 52.0f}, ImGuiCond_Always);
                    ImGui::SetNextWindowSize({dcW, 0.0f}, ImGuiCond_Always);
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 9.0f));
                    ImGui::Begin("##WowDeathCountdownBanner", nullptr,
                                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
                    ImDrawList* dcdl = ImGui::GetWindowDrawList();
                    ImVec2 dp0 = ImGui::GetWindowPos();
                    ImVec2 dp1{dp0.x + ImGui::GetWindowWidth(), dp0.y + ImGui::GetWindowHeight()};
                    dcdl->AddRectFilled(dp0, dp1, IM_COL32(20, 10, 8, 228), 6.0f);
                    dcdl->AddRect(dp0, dp1, IM_COL32(224, 86, 44, 245), 6.0f, 0, 1.8f);
                    ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.32f, 1.0f), "英雄阵亡 · 祭坛复活倒计时");
                    for (int di = 0; di < static_cast<int>(sim.deadHeroes().size()); ++di) {
                        const auto& dh = sim.deadHeroes()[static_cast<std::size_t>(di)];
                        if (dh.owner != localPlayerId) continue;
                        int32_t ownerIdx = 0;
                        for (int j = 0; j < di; ++j) {
                            if (sim.deadHeroes()[static_cast<std::size_t>(j)].owner == localPlayerId) ++ownerIdx;
                        }
                        const float remainSec = dh.reviveRemainingTicks / 30.0f;
                        const float frac = std::clamp(remainSec / 10.0f, 0.0f, 1.0f);
                        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.42f, 1.0f), "%s  %.1f 秒后自动复活",
                                           HeroClassNameZh(dh.heroClass), remainSec);
                        ImGui::SameLine();
                        const bool canBuyout = sim.getGold(localPlayerId) >= dh.buyoutGoldCost;
                        ImGui::BeginDisabled(!canBuyout);
                        if (ImGui::SmallButton(std::format("立即买活 {}金##dcbuy{}", dh.buyoutGoldCost, di).c_str())) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.player = localPlayerId;
                            cmd.kind = SimCommandKind::ReviveHero;
                            cmd.slotIndex = ownerIdx;
                            pushCommand(std::move(cmd));
                        }
                        ImGui::EndDisabled();
                        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.90f, 0.42f, 0.18f, 1.0f));
                        ImGui::ProgressBar(frac, ImVec2(-1.0f, 6.0f), "");
                        ImGui::PopStyleColor();
                    }
                    ImGui::End();
                    ImGui::PopStyleVar();
                }
            }

            // 显眼的顶部视角直切条（紧贴小地图左侧：英雄跟随 / 自由RTS / 第三人称 / 第一人称 [V] 一键切换）
            {
                const float camBarW = 324.0f;
                const float camBarH = 34.0f;
                const float camBarX = clusterX - camBarW - 10.0f;
                const float camBarY = clusterY;
                ImGui::SetNextWindowPos({camBarX, camBarY}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({camBarW, camBarH}, ImGuiCond_Always);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 5.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 0.0f));
                ImGui::Begin("##WowCameraModeBar", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
                ImDrawList* vdl = ImGui::GetWindowDrawList();
                ImVec2 vp0 = ImGui::GetWindowPos();
                ImVec2 vp1{vp0.x + camBarW, vp0.y + camBarH};
                DrawWowBevelFrame(vdl, vp0, vp1, 5.0f, true);
                auto camBtn = [&](const char* lbl, CameraFollowMode m, float bw) {
                    bool active = (camera.followMode == m);
                    if (active) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.74f, 0.50f, 0.12f, 0.98f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.60f, 0.16f, 1.0f));
                    } else {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.14f, 0.12f, 0.92f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.25f, 0.16f, 0.96f));
                    }
                    if (ImGui::Button(lbl, ImVec2(bw, 24.0f))) {
                        sim.clearCameraDirective();
                        camera.setMode(m);
                        audio.playSfx("sfx.click", 0.55f);
                    }
                    ImGui::PopStyleColor(2);
                };
                camBtn("英雄跟随", CameraFollowMode::HeroLock, 72.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("俯视自动跟随英雄移动 (空格键 Space 快速回中)");
                ImGui::SameLine();
                camBtn("自由RTS", CameraFollowMode::FreeRts, 68.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("自由俯视镜头 (方向键 / 小地图自由拖屏)");
                ImGui::SameLine();
                camBtn("第三人称", CameraFollowMode::ThirdPersonFollow, 74.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("魔兽肩后第三人称 (WASD/方向键移动 · 1~8 技能 · 右键拖拽转视角)");
                ImGui::SameLine();
                camBtn("第一人称[V]", CameraFollowMode::FirstPerson, 86.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("第一人称视角 (WASD/方向键移动 · 1~8 技能 · 右键拖拽转视角 · V 切换)");
                ImGui::End();
                ImGui::PopStyleVar(2);
            }

            // 折叠式系统与渲染调试面板（不遮挡主画面）
            if (showSystemMenu) {
                ImGui::SetNextWindowPos({clusterX - 210.0f, clusterY + 42.0f}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({202.0f, 0.0f}, ImGuiCond_Always);
                ImGui::Begin("系统与视图设置", &showSystemMenu, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
                ImGui::SeparatorText("统计面板");
                ImGui::Checkbox("伤害/治疗/仇恨统计 [Z]", &showCombatStatsPanel);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("查看队伍伤害、承伤、治疗、护盾与仇恨统计 (快捷键 Z)");
                ImGui::Separator();
                bool isFirstPerson = (camera.followMode == CameraFollowMode::FirstPerson);
                if (ImGui::Checkbox("第一人称视角 [V]", &isFirstPerson)) {
                    sim.clearCameraDirective();
                    camera.setMode(isFirstPerson ? CameraFollowMode::FirstPerson : CameraFollowMode::ThirdPersonFollow);
                }
                bool isHeroLock = (camera.followMode == CameraFollowMode::HeroLock);
                if (ImGui::Checkbox("俯视跟随英雄 [Home]", &isHeroLock)) {
                    sim.clearCameraDirective();
                    camera.setMode(isHeroLock ? CameraFollowMode::HeroLock : CameraFollowMode::FreeRts);
                }
                ImGui::Checkbox("镜头防穿模弹簧臂", &camera.springArmCollision);
                ImGui::Checkbox("移动时镜头平滑回正", &camera.autoFollowYaw);
                ImGui::Checkbox("战斗震屏反馈 (暴击/重击)", &camera.enableCameraShake);
                ImGui::Checkbox("近战视觉顿帧 (Hit-stop)", &renderOpts.enableHitStop);
                ImGui::Checkbox("近战武器刀光 (Swing Arc)", &renderOpts.enableWeaponSwingArcs);
                ImGui::Separator();
                {
                    // 显示 / 画质设置（全部持久化到 world_client_settings.json）
                    static constexpr const char* kQualityNames[3] = {"低 (关HD/阴影/顿帧)", "中 (HD，关后处理)", "高 (全特效)"};
                    int q = std::clamp(clientSettings.display.quality, 0, 2);
                    if (ImGui::Combo("画质预设", &q, kQualityNames, 3)) {
                        clientSettings.display.quality = q;
                        applyQualityPreset(q);
                        clientSettingsDirty = true;
                    }
                    static constexpr int kResList[5][2] = {{1280, 720}, {1360, 820}, {1600, 900}, {1920, 1080}, {2560, 1440}};
                    static constexpr const char* kResNames[5] = {"1280×720", "1360×820", "1600×900", "1920×1080", "2560×1440"};
                    int resIdx = 1;
                    for (int ri = 0; ri < 5; ++ri) {
                        if (kResList[ri][0] == clientSettings.display.resW && kResList[ri][1] == clientSettings.display.resH) resIdx = ri;
                    }
                    if (ImGui::Combo("分辨率", &resIdx, kResNames, 5)) {
                        clientSettings.display.resW = kResList[resIdx][0];
                        clientSettings.display.resH = kResList[resIdx][1];
                        if (!clientSettings.display.fullscreen)
                            glfwSetWindowSize(window, clientSettings.display.resW, clientSettings.display.resH);
                        clientSettingsDirty = true;
                    }
                    if (ImGui::Checkbox("垂直同步", &clientSettings.display.vsync)) {
                        device->setVSync(clientSettings.display.vsync);
                        clientSettingsDirty = true;
                    }
                    if (ImGui::Checkbox("全屏", &clientSettings.display.fullscreen)) {
                        if (GLFWmonitor* mon = glfwGetPrimaryMonitor()) {
                            if (const GLFWvidmode* vmode = glfwGetVideoMode(mon)) {
                                if (clientSettings.display.fullscreen)
                                    glfwSetWindowMonitor(window, mon, 0, 0, vmode->width, vmode->height, vmode->refreshRate);
                                else
                                    glfwSetWindowMonitor(window, nullptr, 60, 60, clientSettings.display.resW,
                                                         clientSettings.display.resH, 0);
                            }
                        }
                        clientSettingsDirty = true;
                    }
                    if (ImGui::SliderFloat("视野距离", &clientSettings.display.cameraFarZ, 150.0f, 900.0f, "%.0f")) {
                        camera.farZ = std::clamp(clientSettings.display.cameraFarZ, 150.0f, 900.0f);
                        clientSettingsDirty = true;
                    }
                    static constexpr const char* kPlateModes[4] = {"姓名板: 全部", "姓名板: 仅敌方", "姓名板: 仅友方", "姓名板: 关闭"};
                    int pm = std::clamp(clientSettings.display.nameplateFilter, 0, 3);
                    if (ImGui::Combo("姓名板过滤", &pm, kPlateModes, 4)) {
                        clientSettings.display.nameplateFilter = pm;
                        clientSettingsDirty = true;
                    }
                    if (ImGui::SliderFloat("镜头灵敏度", &mouseLook.sensitivity, 0.35f, 2.50f, "%.2fx")) {
                        clientSettings.display.mouseSensitivity = mouseLook.sensitivity;
                        clientSettingsDirty = true;
                    }
                    ImGui::Separator();
                }
                if (renderer.hasHdArtPack()) {
                    ImGui::Checkbox("高清美术 (HD)", &renderOpts.useHdArt);
                }
                ImGui::Checkbox("战争迷雾", &renderOpts.enableFogOfWar);
                ImGui::Checkbox("怪物寻路路径 (NavPath)", &renderOpts.showMonsterPaths);
                ImGui::Checkbox("碰撞体线框", &renderOpts.showColliders);
                ImGui::Checkbox("骨骼关节", &renderOpts.showSkeletonJoints);
                ImGui::Checkbox("左侧小队列表", &showPartyStrip);
                ImGui::Separator();
                {
                    float mv = audio.masterVolume();
                    if (ImGui::SliderFloat("主音量", &mv, 0.0f, 1.0f, "%.2f")) audio.setMasterVolume(mv);
                    float sv = audio.sfxVolume();
                    if (ImGui::SliderFloat("音效音量", &sv, 0.0f, 1.0f, "%.2f")) audio.setSfxVolume(sv);
                    float bv = audio.bgmVolume();
                    if (ImGui::SliderFloat("音乐音量", &bv, 0.0f, 1.0f, "%.2f")) audio.setBgmVolume(bv);
                    bool muted = audio.isMuted();
                    if (ImGui::Checkbox("静音", &muted)) audio.setMuted(muted);
                }
                ImGui::Separator();
                if (ImGui::Button("⚔ 竞技场与决斗 [Shift+H]", ImVec2(-1, 24))) showPvpPopup = !showPvpPopup;
                if (ImGui::Button("声望阵营 [U]", ImVec2(-1, 24))) showReputationPopup = !showReputationPopup;
                if (ImGui::Button("坐骑收藏 [Y]", ImVec2(-1, 24))) showMountPopup = !showMountPopup;
                if (ImGui::Button("雕文与符文 [O]", ImVec2(-1, 24))) showGlyphPopup = !showGlyphPopup;
                if (ImGui::Button("✦ 附魔商人 [Shift+E]", ImVec2(-1, 24))) {
                    showEnchanterPopup = !showEnchanterPopup;
                    if (showEnchanterPopup) enchanterWindowState.activeNpcChosen = false;
                }
                if (ImGui::Button("基地建造与科技 [N]", ImVec2(-1, 24))) showRtsPopup = !showRtsPopup;
                if (ImGui::Button("动作条键位设置", ImVec2(-1, 24))) showKeybindPopup = true;
                if (ImGui::Button("宏命令 [F7]", ImVec2(-1, 24))) showMacroPopup = true;
                if (ImGui::Button("装备方案 [F11]", ImVec2(-1, 24))) showGearSetPopup = true;
                if (ImGui::Button(hudEditMode ? "完成 HUD 布局编辑 [F12]" : "HUD 布局编辑 [F12]", ImVec2(-1, 24))) {
                    hudEditMode = !hudEditMode;
                }
                if (ImGui::Button("重置 HUD 布局", ImVec2(-1, 24))) {
                    clientSettings.hud = ClientHudLayout{};
                    clientSettingsDirty = true;
                }
                ImGui::Separator();
                if (ImGui::Button("全员炫技 VFX", ImVec2(-1, 24))) {
                    for (EntityHandle h : sim.allAliveUnits()) {
                        if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == localPlayerId && !iv->abilities.empty()) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::CastAbilitySlot;
                            cmd.units = {h};
                            cmd.slotIndex = 0;
                            cmd.targetPos = iv->pos + Vec2{-3.0f, 0.0f};
                            pushCommand(std::move(cmd));
                        }
                    }
                }
                if (ImGui::Button("长老对话", ImVec2(88, 24)) && !sim.dialogues().empty()) {
                    sim.openDialogue(primarySel, sim.dialogues()[0].id);
                }
                ImGui::SameLine();
                if (ImGui::Button("剧情演出", ImVec2(88, 24)) && !sim.cinematics().empty()) {
                    sim.playCinematic(sim.cinematics()[0].id);
                }
                if (ImGui::Button("存档", ImVec2(56, 24))) {
                    doSaveRpgWithDialog();
                }
                ImGui::SameLine();
                if (ImGui::Button("读档", ImVec2(56, 24))) {
                    doLoadRpgWithDialog();
                }
                ImGui::SameLine();
                bool bgmOn = audio.isBgmEnabled();
                if (ImGui::Button(bgmOn ? "静音" : "音乐", ImVec2(56, 24))) audio.setBgmEnabled(!bgmOn);
                if (ImGui::Button("保存录像 (.wrep)", ImVec2(-1, 24))) {
                    auto repPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "client_replay.wrep";
                    if (ReplayFile::SaveToFile(repPath, sim.recordedReplay(), "Azeroth Showcase")) {
                        replayBanner = "已保存录像 client_replay.wrep";
                    }
                }
                ImGui::End();
            }
        }

        // ---- 动作条键位设置（捕获新按键 + Ctrl/Alt/Shift 组合键）与宏命令行窗口 ----
        if (keybindCaptureSlot >= 0) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                keybindCaptureSlot = -1;
            } else {
                for (int32_t k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
                    if (k == ImGuiKey_ReservedForModCtrl || k == ImGuiKey_ReservedForModShift ||
                        k == ImGuiKey_ReservedForModAlt || k == ImGuiKey_ReservedForModSuper ||
                        k == ImGuiKey_LeftCtrl || k == ImGuiKey_RightCtrl || k == ImGuiKey_LeftShift ||
                        k == ImGuiKey_RightShift || k == ImGuiKey_LeftAlt || k == ImGuiKey_RightAlt ||
                        k == ImGuiKey_LeftSuper || k == ImGuiKey_RightSuper || k == ImGuiKey_Menu) {
                        continue;
                    }
                    if (!ImGui::IsKeyPressed(static_cast<ImGuiKey>(k))) continue;
                    auto& bind = clientSettings.binds[static_cast<std::size_t>(std::clamp(keybindCaptureSlot, 0, kActionBarSlotCount - 1))];
                    bind.key = k;
                    bind.ctrl = io.KeyCtrl;
                    bind.alt = io.KeyAlt;
                    bind.shift = io.KeyShift;
                    keybindCaptureSlot = -1;
                    clientSettingsDirty = true;
                    audio.playSfx("sfx.click", 0.6f);
                    break;
                }
            }
        }
        if (showKeybindPopup) {
            ImGui::SetNextWindowSize({470.0f, 0.0f}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("动作条键位设置", &showKeybindPopup)) {
                ImGui::TextDisabled("点击槽位按钮后按下新按键（支持 Ctrl / Alt / Shift 组合键，Esc 取消）");
                ImGui::Separator();
                for (int32_t i = 0; i < kActionBarSlotCount; ++i) {
                    const auto& b = clientSettings.binds[static_cast<std::size_t>(i)];
                    ImGui::PushID(920 + i);
                    const std::string lbl = std::format("槽位 {:2d}   {}", i + 1,
                                                        keybindCaptureSlot == i ? std::string("按下新按键…")
                                                                                : (b.key == 0 ? std::string("(未绑定)") : KeyBindLabel(b)));
                    if (ImGui::Button(lbl.c_str(), ImVec2(230.0f, 24.0f))) {
                        keybindCaptureSlot = (keybindCaptureSlot == i) ? -1 : i;
                    }
                    ImGui::SameLine();
                    const std::string& entry = clientSettings.bar[static_cast<std::size_t>(std::clamp(actionBarPage, 0, kActionBarPageCount - 1))][static_cast<std::size_t>(i)];
                    std::string slotDesc = entry.empty() ? std::string("(空)") : entry;
                    if (!entry.empty() && !entry.starts_with(kBarMacroPrefix)) {
                        const int abIdx = abilityIndexOf(entry);
                        if (abIdx >= 0 && primaryView)
                            slotDesc = primaryView->abilities[static_cast<std::size_t>(abIdx)].displayName;
                    }
                    ImGui::TextDisabled("%s", slotDesc.c_str());
                    ImGui::PopID();
                }
                ImGui::Separator();
                if (ImGui::Button("恢复默认键位 (1~9, 0, -, =)")) {
                    clientSettings.fillDefaultBinds();
                    clientSettingsDirty = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("关闭")) showKeybindPopup = false;
            }
            ImGui::End();
        }
        if (showMacroPopup) {
            ImGui::SetNextWindowSize({500.0f, 0.0f}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("宏命令", &showMacroPopup)) {
                ImGui::TextDisabled("/cast [@mouseover,help][@target,help][@player] 技能名  |  /stopcasting  /startattack  /focus  /use 物品名");
                ImGui::Separator();
                for (int32_t i = 0; i < kMacroSlotCount; ++i) {
                    if (i % 4 != 0) ImGui::SameLine();
                    const auto& m = clientSettings.macros[static_cast<std::size_t>(i)];
                    const std::string lbl = m.name.empty() ? std::format("宏 {}", i + 1) : m.name;
                    if (ImGui::Selectable(std::format("{}##mac{}", lbl, i).c_str(), macroEditIndex == i, 0, ImVec2(100.0f, 20.0f)))
                        macroEditIndex = i;
                    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                        ImGui::SetDragDropPayload("WCE_MACRO", &i, sizeof(i));
                        ImGui::Text("拖到动作条：%s", lbl.c_str());
                        ImGui::EndDragDropSource();
                    }
                }
                ImGui::Separator();
                if (macroSyncedIdx != macroEditIndex) {
                    macroSyncedIdx = macroEditIndex;
                    const auto& m = clientSettings.macros[static_cast<std::size_t>(std::clamp(macroEditIndex, 0, kMacroSlotCount - 1))];
                    std::snprintf(macroNameBuf, sizeof(macroNameBuf), "%s", m.name.c_str());
                    std::snprintf(macroBodyBuf, sizeof(macroBodyBuf), "%s", m.body.c_str());
                }
                auto& editMacro = clientSettings.macros[static_cast<std::size_t>(std::clamp(macroEditIndex, 0, kMacroSlotCount - 1))];
                if (ImGui::InputText("宏名称", macroNameBuf, sizeof(macroNameBuf))) {
                    editMacro.name = macroNameBuf;
                    clientSettingsDirty = true;
                }
                if (ImGui::InputTextMultiline("宏内容", macroBodyBuf, sizeof(macroBodyBuf), ImVec2(-1.0f, 84.0f))) {
                    editMacro.body = macroBodyBuf;
                    clientSettingsDirty = true;
                }
                if (ImGui::Button("执行宏")) runMacro(macroEditIndex);
                ImGui::SameLine();
                if (ImGui::Button("清空内容")) {
                    editMacro.body.clear();
                    macroBodyBuf[0] = '\0';
                    clientSettingsDirty = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("键位设置")) showKeybindPopup = true;
            }
            ImGui::End();
        }
        if (showGearSetPopup) {
            ImGui::SetNextWindowSize({560.0f, 0.0f}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("装备方案", &showGearSetPopup)) {
                if (!primaryView || !primaryView->isHero || !primarySel.valid()) {
                    ImGui::TextDisabled("请先选中一名英雄");
                } else {
                    const auto& pv = *primaryView;
                    auto equippedIds = [&]() {
                        std::array<std::string, kGearSlotCount> cur{};
                        for (int32_t i = 0; i < kGearSlotCount; ++i) {
                            const auto& eqv = pv.equipment[static_cast<std::size_t>(i)];
                            if (eqv.occupied) cur[static_cast<std::size_t>(i)] = eqv.itemId;
                        }
                        return cur;
                    };
                    auto itemLabel = [&](const std::string& id) -> std::string {
                        if (id.empty()) return {};
                        const auto* ip = sim.objectDB().getItemById(ProtoId(id));
                        return ip ? sim.objectDB().stringTable().lookup(ip->nameKey) : id;
                    };
                    auto applySet = [&](const ClientGearSet& gs) {
                        std::string csv;
                        for (int32_t i = 0; i < kGearSlotCount; ++i) {
                            if (i > 0) csv.push_back(';');
                            csv += gs.items[static_cast<std::size_t>(i)];
                        }
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.player = localPlayerId;
                        cmd.kind = SimCommandKind::ApplyGearSet;
                        cmd.units = {primarySel};
                        cmd.protoOrAbilityId = std::move(csv);
                        pushCommand(std::move(cmd));
                        replayBanner = std::format("已切换装备方案: {}", gs.name);
                    };

                    ImGui::TextDisabled("按 EquipSlot 槽位保存当前穿戴；点「一键切换」立即换装（物品从背包取，缺失的会被跳过）");
                    ImGui::Separator();
                    ImGui::InputText("方案名称", gearSetNameBuf, sizeof(gearSetNameBuf));
                    if (ImGui::Button("保存当前装备为新方案")) {
                        ClientGearSet gs;
                        const std::string typed = gearSetNameBuf;
                        gs.name = typed.empty() ? std::format("方案 {}", static_cast<int32_t>(clientSettings.gearSets.size()) + 1) : typed;
                        gs.items = equippedIds();
                        bool replaced = false;
                        for (auto& existing : clientSettings.gearSets) {
                            if (existing.name == gs.name) { existing = gs; replaced = true; break; }
                        }
                        if (!replaced) clientSettings.gearSets.push_back(gs);
                        clientSettingsDirty = true;
                        replayBanner = std::format("已保存装备方案: {}", gs.name);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("清空输入")) gearSetNameBuf[0] = '\0';
                    ImGui::Separator();

                    if (clientSettings.gearSets.empty()) {
                        ImGui::TextDisabled("尚未保存任何装备方案");
                    }
                    int32_t deleteIdx = -1;
                    for (int32_t gi = 0; gi < static_cast<int32_t>(clientSettings.gearSets.size()); ++gi) {
                        auto& gs = clientSettings.gearSets[static_cast<std::size_t>(gi)];
                        ImGui::PushID(gi);
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.45f, 1.0f), "%s", gs.name.c_str());
                        if (ImGui::IsItemHovered()) {
                            std::string tip = gs.name;
                            for (int32_t i = 0; i < kGearSlotCount; ++i) {
                                if (gs.items[static_cast<std::size_t>(i)].empty()) continue;
                                tip += "\n  " + std::string(EquipSlotNameZh(static_cast<EquipSlot>(i))) + ": " +
                                       itemLabel(gs.items[static_cast<std::size_t>(i)]);
                            }
                            ImGui::SetTooltip("%s", tip.c_str());
                        }
                        ImGui::SameLine();
                        int32_t pieces = 0, missing = 0;
                        std::string missingList;
                        for (int32_t i = 0; i < kGearSlotCount; ++i) {
                            const auto& want = gs.items[static_cast<std::size_t>(i)];
                            if (want.empty()) continue;
                            ++pieces;
                            const bool isEquipped = pv.equipment[static_cast<std::size_t>(i)].occupied &&
                                                    pv.equipment[static_cast<std::size_t>(i)].itemId == want;
                            if (isEquipped) continue;
                            bool inBag = false;
                            for (const auto& it : pv.inventory) {
                                if (it.occupied && it.itemId == want) { inBag = true; break; }
                            }
                            if (!inBag) {
                                ++missing;
                                if (!missingList.empty()) missingList += ", ";
                                missingList += itemLabel(want);
                            }
                        }
                        if (missing > 0) {
                            ImGui::TextColored(ImVec4(0.96f, 0.45f, 0.35f, 1.0f), "缺 %d 件", missing);
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("背包与身上都没有: %s", missingList.c_str());
                        } else {
                            ImGui::TextDisabled("%d 件", pieces);
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("一键切换")) applySet(gs);
                        ImGui::SameLine();
                        if (ImGui::Button("覆盖")) {
                            gs.items = equippedIds();
                            clientSettingsDirty = true;
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("删除")) deleteIdx = gi;
                        ImGui::PopID();
                    }
                    if (deleteIdx >= 0 && deleteIdx < static_cast<int32_t>(clientSettings.gearSets.size())) {
                        clientSettings.gearSets.erase(clientSettings.gearSets.begin() + deleteIdx);
                        clientSettingsDirty = true;
                    }
                }
            }
            ImGui::End();
        }

        // 魔兽第一/第三人称操作提示与第一人称准星
        if (camera.isDirectControlMode() && !showClassSelectModal) {
            if (camera.followMode == CameraFollowMode::FirstPerson) {
                ImVec2 ctr{static_cast<float>(fbW) * 0.5f, static_cast<float>(fbH) * 0.5f};
                bg->AddLine({ctr.x - 9.0f, ctr.y}, {ctr.x + 9.0f, ctr.y}, IM_COL32(255, 232, 130, 215), 1.6f);
                bg->AddLine({ctr.x, ctr.y - 9.0f}, {ctr.x, ctr.y + 9.0f}, IM_COL32(255, 232, 130, 215), 1.6f);
                bg->AddCircle(ctr, 3.0f, IM_COL32(255, 232, 130, 180), 12, 1.2f);
            }
            if (!sim.dungeonState().active && pendingCastSlot < 0 && !pendingAttack) {
                std::string wowHint = std::format(
                    "{} · WASD移动 · Space跳跃 · Q/E转向 · 右键视角 · 左键选目标/环视 · 1~8技能 · Tab切目标 · R攻击{}",
                    CameraFollowModeNameZh(camera.followMode),
                    autoRunActive ? " [自动奔跑]" : "");
                ImVec2 hsz = ImGui::CalcTextSize(wowHint.c_str());
                const float mmClusterLeft = static_cast<float>(fbW) - (172.0f + 22.0f) - 14.0f;
                const float pillPadX = 10.0f;
                const float pillPadY = 3.0f;
                const float pillW = hsz.x + pillPadX * 2.0f;
                const float pillX = std::max(16.0f, mmClusterLeft - 10.0f - pillW);
                const float pillY = 52.0f; // Safely below ##WowCameraModeBar (y=12..46) and clear of TargetFrame
                bg->AddRectFilled({pillX, pillY}, {pillX + pillW, pillY + hsz.y + pillPadY * 2.0f},
                                  IM_COL32(14, 12, 10, 185), 4.0f);
                bg->AddRect({pillX, pillY}, {pillX + pillW, pillY + hsz.y + pillPadY * 2.0f},
                            IM_COL32(168, 134, 66, 175), 4.0f, 0, 1.0f);
                bg->AddText({pillX + pillPadX + 1.0f, pillY + pillPadY + 1.0f}, IM_COL32(0, 0, 0, 210), wowHint.c_str());
                bg->AddText({pillX + pillPadX, pillY + pillPadY}, IM_COL32(255, 232, 140, 240), wowHint.c_str());
            }
        }

        // 魔兽世界风格 [J] 双页典籍任务日志 + 右侧迷你追踪浮窗
        if (showQuestPopup) {
            const UnitInspectorView* heroPtr = (primaryView && primaryView->isHero) ? &(*primaryView) : nullptr;
            DrawWowQuestLogWindow(&showQuestPopup, questLogState, heroPtr, sim, renderer, audio, uiAnimTimeSec);
        }
        if (!showClassSelectModal && !sim.leaderboard().visible) {
            DrawWowQuestTrackerHud(questLogState, sim, static_cast<float>(fbW) - 14.0f, 326.0f, &showQuestPopup);
        }

        // P1/v49 联机大厅：UDP 确定性帧同步（最多 6 人：合作 PvE / 竞技对抗 PvP 1v1~3v3）
        if (showNetLobby) {
            ImGui::SetNextWindowPos({static_cast<float>(fbW) - 390.0f, 40.0f}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize({370.0f, 0.0f}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("联机大厅 [F8]##WowNetLobby", &showNetLobby)) {
                ImGui::TextWrapped("确定性帧同步 (Lockstep UDP)：支持最多 %d 人联机（1 主机 + 最多 %d 远端，覆盖 1v1 / 2v2 / 3v3 竞技场与 6 人合作）。各端填好本地端口、玩家编号、总人数、模式/分队及其余玩家地址后同点「开启联机」。",
                                   LockstepSession::kMaxParticipants, static_cast<int>(LockstepSession::kMaxRemotePeers));
                ImGui::BeginDisabled(netSession != nullptr);
                // 模式选择：合作冒险 (PvE) vs 竞技对抗 (PvP)
                {
                    auto modeBtn = [&](const char* lbl, bool pvpVal) {
                        const bool active = (netPvpMode == pvpVal);
                        ImGui::PushStyleColor(ImGuiCol_Button, active ? (pvpVal ? ImVec4(0.68f, 0.24f, 0.16f, 0.98f)
                                                                                : ImVec4(0.18f, 0.48f, 0.30f, 0.98f))
                                                                      : ImVec4(0.16f, 0.14f, 0.13f, 0.92f));
                        if (ImGui::Button(lbl, ImVec2(166.0f, 26.0f))) {
                            netPvpMode = pvpVal;
                            audio.playSfx("sfx.click", 0.55f);
                        }
                        ImGui::PopStyleColor();
                    };
                    modeBtn("合作冒险 (PvE)##netModePve", false);
                    ImGui::SameLine(0.0f, 8.0f);
                    modeBtn("⚔ 竞技对抗 (PvP)##netModePvp", true);
                }
                ImGui::InputText("本地端口##net", netLocalPort, sizeof(netLocalPort));
                ImGui::InputText("玩家编号(1~6)##net", netPlayerId, sizeof(netPlayerId));
                ImGui::InputInt("联机总人数(2~6)##net", &netPartySize);
                netPartySize = std::clamp(netPartySize, 2, LockstepSession::kMaxParticipants);
                if (netPvpMode) {
                    ImGui::SeparatorText("红 / 蓝阵营分队（各端需保持一致）");
                    for (int p = 1; p <= netPartySize; ++p) {
                        if (p > 1 && ((p - 1) % 3) != 0) ImGui::SameLine(0.0f, 6.0f);
                        const bool isBlue = (netPvpTeams[static_cast<std::size_t>(p)] == 1);
                        ImGui::PushID(1600 + p);
                        ImGui::PushStyleColor(ImGuiCol_Button, isBlue ? ImVec4(0.16f, 0.38f, 0.68f, 0.96f)
                                                                      : ImVec4(0.68f, 0.20f, 0.18f, 0.96f));
                        std::string tLbl = std::format("P{}: {}", p, isBlue ? "蓝队" : "红队");
                        if (ImGui::Button(tLbl.c_str(), ImVec2(106.0f, 22.0f))) {
                            netPvpTeams[static_cast<std::size_t>(p)] = isBlue ? 2 : 1;
                            audio.playSfx("sfx.click", 0.5f);
                        }
                        ImGui::PopStyleColor();
                        ImGui::PopID();
                    }
                    ImGui::Checkbox("竞技场默认启用公平属性模板 (Lv.60 + 86装等)", &pvpWindowState.normalizeGear);
                }
                const std::string peersHint = std::format("其余玩家地址（每行 ip:端口，共 {} 行）##netPeers", netPartySize - 1);
                ImGui::InputTextMultiline(peersHint.c_str(), netPeerList, sizeof(netPeerList), ImVec2(-1.0f, 76.0f));
                ImGui::EndDisabled();
                if (!netSession) {
                    if (ImGui::Button(netPvpMode ? "⚔ 开启 PvP 联机##netStart" : "开启合作联机##netStart", ImVec2(-1.0f, 28.0f))) {
                        const int lp = std::atoi(netLocalPort);
                        const int partySize = std::clamp(netPartySize, 2, LockstepSession::kMaxParticipants);
                        const int pidRaw = std::atoi(netPlayerId);
                        if (lp <= 0 || lp > 65535) {
                            netMessage = "本地端口无效（1~65535）";
                        } else if (pidRaw < 1 || pidRaw > partySize) {
                            netMessage = std::format("玩家编号需在 1~{} 之间", partySize);
                        } else {
                            // 解析其余玩家地址（每行 ip:port，最多 5 个）
                            std::vector<std::pair<std::string, uint16_t>> peers;
                            bool parseErr = false;
                            std::string lineErr;
                            {
                                std::stringstream ss{std::string(netPeerList)};
                                std::string line;
                                while (std::getline(ss, line)) {
                                    auto b = line.find_first_not_of(" \t\r\n");
                                    if (b == std::string::npos) continue;
                                    auto e = line.find_last_not_of(" \t\r\n");
                                    line = line.substr(b, e - b + 1);
                                    if (line.empty()) continue;
                                    auto sep = line.rfind(':');
                                    if (sep == std::string::npos) { parseErr = true; lineErr = line; break; }
                                    std::string ip = line.substr(0, sep);
                                    const int port = std::atoi(line.substr(sep + 1).c_str());
                                    while (!ip.empty() && (ip.back() == ' ' || ip.back() == '\t')) ip.pop_back();
                                    if (ip.empty() || port <= 0 || port > 65535) { parseErr = true; lineErr = line; break; }
                                    peers.emplace_back(ip, static_cast<uint16_t>(port));
                                }
                            }
                            if (parseErr) {
                                netMessage = std::format("地址格式错误: \"{}\"（应为 ip:端口）", lineErr);
                            } else if (static_cast<int>(peers.size()) != partySize - 1) {
                                netMessage = std::format("{} 人联机需要填写 {} 个其余玩家地址，当前 {} 个", partySize, partySize - 1, peers.size());
                            } else {
                                std::vector<int32_t> participants;
                                for (int i = 1; i <= partySize; ++i) participants.push_back(i);
                                auto sess = std::make_unique<LockstepSession>(pidRaw, participants, 3);
                                if (!sess->bindUdp(static_cast<uint16_t>(lp), "", 0)) {
                                    netMessage = "UDP 绑定失败（端口被占用或网络不可用）";
                                } else {
                                    bool tooMany = false;
                                    for (const auto& [ip, port] : peers) {
                                        const std::size_t before = sess->remotePeerCount();
                                        sess->addRemotePeer(ip, port);
                                        if (sess->remotePeerCount() == before) tooMany = true;
                                    }
                                    if (tooMany || static_cast<int>(sess->remotePeerCount()) != partySize - 1) {
                                        netMessage = std::format("远端玩家地址数量/重复超出限制（最多 {} 个）",
                                                                 static_cast<int>(LockstepSession::kMaxRemotePeers));
                                    } else {
                                        netSession = std::move(sess);
                                        netTurnCommitted = false;
                                        localPlayerId = pidRaw;
                                        sim.setFogViewerPlayer(localPlayerId);
                                        sim.setMultiplayerSession(true);
                                        sim.setCommandRouter(pushCommand);
                                        if (netPvpMode) {
                                            // PvP 对抗模式：不发送 SetCoopParty，全端一致下发 SetPvpTeams 写入红蓝阵营
                                            std::string spec;
                                            for (int p = 1; p <= partySize; ++p) {
                                                if (!spec.empty()) spec.push_back(';');
                                                spec += std::format("{}:{}", p, netPvpTeams[static_cast<std::size_t>(p)]);
                                            }
                                            SimCommand teamCmd;
                                            teamCmd.tick = sim.currentTick();
                                            teamCmd.kind = SimCommandKind::SetPvpTeams;
                                            teamCmd.protoOrAbilityId = spec;
                                            netSession->queueLocalCommand(std::move(teamCmd));
                                            pvpWindowState.modeIdx = (partySize <= 2) ? 0 : (partySize <= 4 ? 1 : 2);
                                            netMessage = std::format("PvP 联机已开启：{} 人对抗 [{}]，本地端口 {}，你是玩家 {}（迷雾/潜行已切换为本地视角）",
                                                                     partySize, spec, lp, pidRaw);
                                        } else {
                                            // 合作冒险模式：玩家 1..N 互为盟友，地图上原本 owner 2..N 的中立怪改归 owner 7
                                            SimCommand coopCmd;
                                            coopCmd.tick = sim.currentTick();
                                            coopCmd.kind = SimCommandKind::SetCoopParty;
                                            coopCmd.slotIndex = partySize;
                                            netSession->queueLocalCommand(std::move(coopCmd));
                                            netMessage = std::format("合作联机已开启：{} 人合作，本地端口 {}，你是玩家 {}（{} 个远端），回合 3 ticks (10Hz)",
                                                                     partySize, lp, pidRaw, partySize - 1);
                                        }
                                    }
                                }
                            }
                        }
                    }
                } else {
                    if (ImGui::Button("断开联机##netStop")) {
                        sim.setCommandRouter(nullptr);
                        netSession.reset();
                        netTurnCommitted = false;
                        sim.setMultiplayerSession(false);
                        localPlayerId = 1;
                        sim.setFogViewerPlayer(1);
                        netMessage = "已断开联机（已恢复单人模式，本地视角回到玩家 1）";
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("保存战报 (.wrep)##netReplay")) {
                        auto repDir = std::filesystem::path(WCE_SOURCE_DIR) / "replays";
                        auto repPath = repDir / std::format("pvp_turn{}_tick{}.wrep",
                                                            static_cast<unsigned long long>(netSession->currentTurn()),
                                                            static_cast<unsigned long long>(sim.currentTick()));
                        std::string repErr;
                        if (ReplayFile::SaveToFile(repPath, sim.recordedReplay(),
                                                   sim.pvpMatchState().active ? sim.pvpMatchState().displayName : meta.name,
                                                   &repErr)) {
                            netMessage = std::format("已导出战报录像: {}", repPath.filename().string());
                            replayBanner = "已保存 PvP 录像";
                        } else {
                            netMessage = "录像保存失败: " + repErr;
                        }
                    }
                    if (netPvpMode) {
                        ImGui::SameLine();
                        if (ImGui::Button("竞技场 [Shift+H]##netOpenPvp")) {
                            showPvpPopup = true;
                        }
                    }
                    ImGui::Text("回合 #%llu · 玩家 %d (%s) · 远端 %zu",
                                static_cast<unsigned long long>(netSession->currentTurn()),
                                localPlayerId,
                                netPvpMode ? (netPvpTeams[static_cast<std::size_t>(std::clamp(localPlayerId, 1, 6))] == 1 ? "蓝队" : "红队")
                                           : "合作",
                                netSession->remotePeerCount());
                    const uint64_t waitMs = netSession->turnWaitElapsedMs();
                    if (waitMs >= 1500) {
                        const auto missing = netSession->missingPeersForCurrentTurn();
                        std::string missStr;
                        for (int32_t mp : missing) {
                            if (!missStr.empty()) missStr += ", ";
                            missStr += std::format("P{}", mp);
                        }
                        const bool timeoutWarn = (waitMs >= 10000);
                        ImGui::TextColored(timeoutWarn ? ImVec4(1.0f, 0.34f, 0.28f, 1.0f) : ImVec4(1.0f, 0.80f, 0.35f, 1.0f),
                                           "%s等待对端同步 [%s] 已 %.1fs%s",
                                           timeoutWarn ? "⚠ 断线超时告警：" : "",
                                           missStr.empty() ? "未知" : missStr.c_str(),
                                           static_cast<double>(waitMs) * 0.001,
                                           timeoutWarn ? "（可保存战报或断开联机）" : "");
                    }
                    const auto& dx = netSession->desyncInfo();
                    if (dx.detected) {
                        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.30f, 1.0f),
                                           "脱同步检测：回合 %llu 玩家 %d 哈希 %016llX ≠ 玩家 %d 哈希 %016llX",
                                           static_cast<unsigned long long>(dx.turnId), dx.peerA,
                                           static_cast<unsigned long long>(dx.hashA), dx.peerB,
                                           static_cast<unsigned long long>(dx.hashB));
                    }
                }
                if (!netMessage.empty()) ImGui::TextWrapped("%s", netMessage.c_str());
            }
            ImGui::End();
        }

        // P1-3: 战斗统计面板（Details 风格：按队友 / 技能拆分 输出·治疗·承伤 + 最近事件，F10 开关）
        if (showCombatLogPanel) {
            const auto& clog = sim.combatLog();
            const uint64_t nowTick = sim.currentTick();
            const uint64_t winStart = (nowTick > 1800) ? (nowTick - 1800) : 0;
            const float secs = std::max(1.0f, std::min(60.0f, static_cast<float>(nowTick - winStart) / 30.0f));
            float dmgSum = 0.0f, healSum = 0.0f, takenSum = 0.0f;
            std::map<std::string, std::map<std::string, float>> dmgBy, healBy, takenBy;
            for (const auto& ce : clog) {
                if (ce.tick < winStart) continue;
                const std::string ab = ce.ability.empty() ? std::string("普通攻击") : ce.ability;
                if (ce.kind == 1) {
                    if (ce.sourceOwner != localPlayerId) continue;
                    healSum += ce.amount;
                    healBy[ce.sourceName][ab] += ce.amount;
                } else {
                    if (ce.sourceOwner == localPlayerId) {
                        dmgSum += ce.amount;
                        dmgBy[ce.sourceName][ab] += ce.amount;
                    }
                    if (ce.targetOwner == localPlayerId) {
                        takenSum += ce.amount;
                        takenBy[ce.sourceName][ab] += ce.amount;
                    }
                }
            }
            ImGui::SetNextWindowPos({static_cast<float>(fbW) - 400.0f, 300.0f}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize({386.0f, 470.0f}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("战斗统计 [F10]##WowCombatLogPanel", &showCombatLogPanel)) {
                auto drawBreakdown = [&](const char* title, const char* perSecUnit, float total,
                                         const std::map<std::string, std::map<std::string, float>>& data,
                                         const ImVec4& color) {
                    ImGui::SeparatorText(title);
                    ImGui::TextColored(color, "总计 %.0f   (%.1f %s/s)", total, total / secs, perSecUnit);
                    if (data.empty()) {
                        ImGui::TextDisabled("(无)");
                        return;
                    }
                    std::vector<std::pair<std::string, float>> srcTotals;
                    for (const auto& [src, abs] : data) {
                        float s = 0.0f;
                        for (const auto& [ab, amt] : abs) s += amt;
                        srcTotals.emplace_back(src, s);
                    }
                    std::sort(srcTotals.begin(), srcTotals.end(),
                              [](const auto& a, const auto& b) { return a.second > b.second; });
                    for (const auto& [src, srcTotal] : srcTotals) {
                        const float barFrac = total > 0.01f ? srcTotal / total : 0.0f;
                        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, color);
                        ImGui::ProgressBar(barFrac, ImVec2(-1.0f, 16.0f),
                                           std::format("{}   {:.0f}  ({:.1f}/s)", src, srcTotal, srcTotal / secs).c_str());
                        ImGui::PopStyleColor();
                        std::vector<std::pair<std::string, float>> abRows(data.at(src).begin(), data.at(src).end());
                        std::sort(abRows.begin(), abRows.end(),
                                  [](const auto& a, const auto& b) { return a.second > b.second; });
                        for (const auto& [ab, amt] : abRows) {
                            ImGui::Indent(12.0f);
                            ImGui::TextDisabled("%s   %.0f  (%.0f%%)", ab.c_str(), amt,
                                                srcTotal > 0.01f ? amt / srcTotal * 100.0f : 0.0f);
                            ImGui::Unindent(12.0f);
                        }
                    }
                };
                ImGui::BeginChild("##WowCombatLogBody", ImVec2(0.0f, 0.0f), false);
                drawBreakdown("伤害输出", "DPS", dmgSum, dmgBy, ImVec4(1.0f, 0.85f, 0.45f, 1.0f));
                drawBreakdown("治疗量", "HPS", healSum, healBy, ImVec4(0.55f, 0.95f, 0.65f, 1.0f));
                drawBreakdown("承受伤害", "DTPS", takenSum, takenBy, ImVec4(1.0f, 0.55f, 0.5f, 1.0f));
                if (ImGui::CollapsingHeader("最近事件")) {
                    const int total = static_cast<int>(clog.size());
                    const int first = std::max(0, total - 24);
                    for (int ci = first; ci < total; ++ci) {
                        const auto& ce = clog[static_cast<std::size_t>(ci)];
                        const float agoSec = static_cast<float>(nowTick - ce.tick) / 30.0f;
                        const char* abName = ce.ability.empty() ? "" : ce.ability.c_str();
                        if (ce.kind == 1) {
                            ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.65f, 1.0f), "[%.1fs] %s %s治疗 %.0f",
                                               agoSec, ce.sourceName.c_str(), abName, ce.amount);
                        } else {
                            ImGui::TextColored(ce.sourceOwner == localPlayerId ? ImVec4(1.0f, 0.86f, 0.55f, 1.0f)
                                                                   : ImVec4(1.0f, 0.55f, 0.5f, 1.0f),
                                               "[%.1fs] %s → %s %s %.0f%s%s", agoSec, ce.sourceName.c_str(),
                                               ce.targetName.c_str(), abName, ce.amount,
                                               ce.crit ? " 暴击" : "", ce.isDot ? " (DoT)" : "");
                        }
                    }
                }
                ImGui::EndChild();
            }
            ImGui::End();
        }

        // 死亡回放：阵亡时展示死亡前 5 秒的承伤构成（按来源 / 技能拆分）
        if (showCombatStatsPanel) {
            const float nowSec = static_cast<float>(sim.currentTick()) / 30.0f;
            const float elapsedSec = std::max(1.0f, nowSec - combatStatsStartSec_);
            auto statsRows = sim.getCombatStatistics(localPlayerId);
            auto numFmt = [](double v) -> std::string {
                if (v >= 1e6) return std::format("{:.2f}M", v / 1e6);
                if (v >= 1e4) return std::format("{:.1f}k", v / 1e3);
                return std::format("{:.0f}", v);
            };
            ImGui::SetNextWindowPos({static_cast<float>(fbW) - 470.0f, 64.0f}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize({450.0f, 430.0f}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("伤害 / 治疗 / 仇恨统计 [Z]##WowPartyCombatStats", &showCombatStatsPanel)) {
                if (ImGui::SmallButton("清空统计##cstats_reset")) {
                    SimCommand rc;
                    rc.tick = sim.currentTick() + 1;
                    rc.player = localPlayerId;
                    rc.kind = SimCommandKind::ResetCombatStats;
                    pushCommand(std::move(rc));
                    combatStatsStartSec_ = static_cast<float>(sim.currentTick() + 1) / 30.0f;
                }
                ImGui::SameLine();
                ImGui::TextDisabled("累计时长 %.1fs (作用时长口径为本次统计)", elapsedSec);
                if (ImGui::BeginTabBar("##cstats_tabs")) {
                    if (ImGui::BeginTabItem("伤害输出")) {
                        std::vector<const SimWorld::CombatStatView*> sorted;
                        double total = 0.0;
                        for (const auto& r : statsRows) { sorted.push_back(&r); total += r.damageDone; }
                        std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return a->damageDone > b->damageDone; });
                        if (ImGui::BeginTable("##dmg_table", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
                            ImGui::TableSetupColumn("成员", ImGuiTableColumnFlags_WidthStretch, 0.36f);
                            ImGui::TableSetupColumn("总伤害", ImGuiTableColumnFlags_WidthFixed, 86.0f);
                            ImGui::TableSetupColumn("秒伤", ImGuiTableColumnFlags_WidthFixed, 68.0f);
                            ImGui::TableSetupColumn("占比", ImGuiTableColumnFlags_WidthFixed, 60.0f);
                            ImGui::TableHeadersRow();
                            for (auto* r : sorted) {
                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0);
                                std::string label = r->name + (r->isAlive ? "" : " [阵亡]");
                                ImGui::TextColored(r->isCompanion ? ImVec4(0.65f, 0.88f, 1.0f, 1.0f) : ImVec4(1.0f, 0.88f, 0.52f, 1.0f), "%s", label.c_str());
                                ImGui::TableSetColumnIndex(1); ImGui::Text("%s", numFmt(r->damageDone).c_str());
                                ImGui::TableSetColumnIndex(2); ImGui::Text("%.0f", r->damageDone / elapsedSec);
                                ImGui::TableSetColumnIndex(3); ImGui::Text("%.1f%%", total > 0.01 ? r->damageDone / total * 100.0 : 0.0);
                            }
                            ImGui::EndTable();
                        }
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem("承受伤害")) {
                        std::vector<const SimWorld::CombatStatView*> sorted;
                        for (const auto& r : statsRows) if (r.damageTaken > 0.0) sorted.push_back(&r);
                        std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return a->damageTaken > b->damageTaken; });
                        const double maxTaken = (!sorted.empty() && sorted.front()->damageTaken > 0.01) ? sorted.front()->damageTaken : 1.0;
                        for (auto* r : sorted) {
                            ImGui::Text("%s: ", r->name.c_str());
                            ImGui::ProgressBar(static_cast<float>(r->damageTaken / maxTaken), ImVec2(-1.0f, 20.0f),
                                               std::format("{}  (承伤 {:.0f}/s)", numFmt(r->damageTaken).c_str(), r->damageTaken / elapsedSec).c_str());
                        }
                        if (sorted.empty()) ImGui::TextDisabled("(暂无承伤数据)");
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem("治疗与护盾")) {
                        std::vector<const SimWorld::CombatStatView*> sorted;
                        double total = 0.0;
                        for (const auto& r : statsRows) {
                            if (r.healingDone + r.shieldAbsorbed > 0.0) {
                                sorted.push_back(&r);
                                total += r.healingDone + r.shieldAbsorbed;
                            }
                        }
                        std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return (a->healingDone + a->shieldAbsorbed) > (b->healingDone + b->shieldAbsorbed); });
                        if (ImGui::BeginTable("##heal_table", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
                            ImGui::TableSetupColumn("成员", ImGuiTableColumnFlags_WidthStretch, 0.32f);
                            ImGui::TableSetupColumn("治疗量", ImGuiTableColumnFlags_WidthFixed, 76.0f);
                            ImGui::TableSetupColumn("护盾吸收", ImGuiTableColumnFlags_WidthFixed, 76.0f);
                            ImGui::TableSetupColumn("HPS", ImGuiTableColumnFlags_WidthFixed, 56.0f);
                            ImGui::TableSetupColumn("占比", ImGuiTableColumnFlags_WidthFixed, 56.0f);
                            ImGui::TableHeadersRow();
                            for (auto* r : sorted) {
                                const double sum = r->healingDone + r->shieldAbsorbed;
                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0); ImGui::Text("%s", r->name.c_str());
                                ImGui::TableSetColumnIndex(1); ImGui::Text("%s", numFmt(r->healingDone).c_str());
                                ImGui::TableSetColumnIndex(2); ImGui::Text("%s", numFmt(r->shieldAbsorbed).c_str());
                                ImGui::TableSetColumnIndex(3); ImGui::Text("%.0f", sum / elapsedSec);
                                ImGui::TableSetColumnIndex(4); ImGui::Text("%.1f%%", total > 0.01 ? sum / total * 100.0 : 0.0);
                            }
                            ImGui::EndTable();
                        }
                        if (sorted.empty()) ImGui::TextDisabled("(暂无治疗数据)");
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem("仇恨统计")) {
                        std::vector<const SimWorld::CombatStatView*> sorted;
                        double total = 0.0;
                        for (const auto& r : statsRows) { sorted.push_back(&r); total += r.threatGenerated; }
                        std::sort(sorted.begin(), sorted.end(), [](auto* a, auto* b) { return a->threatGenerated > b->threatGenerated; });
                        if (ImGui::BeginTable("##threat_table", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
                            ImGui::TableSetupColumn("成员", ImGuiTableColumnFlags_WidthStretch, 0.34f);
                            ImGui::TableSetupColumn("累计仇恨", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                            ImGui::TableSetupColumn("当前仇恨", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                            ImGui::TableSetupColumn("占比", ImGuiTableColumnFlags_WidthFixed, 58.0f);
                            ImGui::TableHeadersRow();
                            for (auto* r : sorted) {
                                ImGui::TableNextRow();
                                ImGui::TableSetColumnIndex(0); ImGui::Text("%s", r->name.c_str());
                                ImGui::TableSetColumnIndex(1); ImGui::Text("%s", numFmt(r->threatGenerated).c_str());
                                ImGui::TableSetColumnIndex(2); ImGui::Text("%.0f", r->currentThreat);
                                ImGui::TableSetColumnIndex(3); ImGui::Text("%.1f%%", total > 0.01 ? r->threatGenerated / total * 100.0 : 0.0);
                            }
                            ImGui::EndTable();
                        }
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
            }
            ImGui::End();
        }

        {
            bool myHeroDead = false;
            for (const auto& dh : sim.deadHeroes()) {
                if (dh.owner == localPlayerId) { myHeroDead = true; break; }
            }
            const auto& recap = sim.lastDeathRecap(localPlayerId);
            if (myHeroDead && !recap.empty()) {
                const float rw = 360.0f;
                ImGui::SetNextWindowPos({(static_cast<float>(fbW) - rw) * 0.5f, 150.0f}, ImGuiCond_Always);
                ImGui::SetNextWindowSize({rw, 0.0f}, ImGuiCond_Always);
                ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.12f, 0.04f, 0.04f, 0.92f));
                ImGui::Begin("##WowDeathRecap", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoCollapse);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.62f, 0.55f, 1.0f));
                ImGui::TextUnformatted("死亡回放 · 阵亡前 5 秒承伤");
                ImGui::PopStyleColor();
                for (const auto& dh : sim.deadHeroes()) {
                    if (dh.owner != localPlayerId) continue;
                    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "%s 祭坛复活倒计时 %.1f 秒（买活 %d 金）",
                                       HeroClassNameZh(dh.heroClass), dh.reviveRemainingTicks / 30.0f, dh.buyoutGoldCost);
                }
                ImGui::Separator();
                float total5s = 0.0f;
                std::map<std::string, float> byAbility, bySource;
                for (const auto& r : recap) {
                    total5s += r.amount;
                    byAbility[r.ability.empty() ? std::string("普通攻击") : r.ability] += r.amount;
                    bySource[r.sourceName.empty() ? std::string("未知来源") : r.sourceName] += r.amount;
                }
                ImGui::Text("5 秒总承伤 %.0f   (%.0f 次命中)", total5s, static_cast<float>(recap.size()));
                for (const auto& [src, amt] : bySource) {
                    ImGui::BulletText("%s  %.0f (%.0f%%)", src.c_str(), amt, total5s > 0.01f ? amt / total5s * 100.0f : 0.0f);
                }
                ImGui::SeparatorText("按技能");
                for (const auto& [ab, amt] : byAbility) {
                    ImGui::TextDisabled("  %s   %.0f", ab.c_str(), amt);
                }
                ImGui::PopStyleColor();
                ImGui::End();
            }
        }

        // 战利品窗口（X 开关）：列出附近地面掉落，支持 拾取 / 需求 / 贪婪 掷骰与自动拾取开关
        if (showLootWindow) {
            ImGui::SetNextWindowSize({360.0f, 0.0f}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowPos({static_cast<float>(fbW) * 0.5f - 180.0f, 240.0f}, ImGuiCond_FirstUseEver);
            if (ImGui::Begin("战利品 [X]", &showLootWindow)) {
                bool autoPick = sim.isAutoPickupEnabled(localPlayerId);
                if (ImGui::Checkbox("走近自动拾取", &autoPick)) {
                    SimCommand c;
                    c.tick = sim.currentTick();
                    c.player = localPlayerId;
                    c.kind = SimCommandKind::ToggleAutoPickup;
                    c.slotIndex = autoPick ? 1 : 0;
                    pushCommand(std::move(c));
                }
                ImGui::Separator();
                int listed = 0;
                for (const auto& gi : currSnap.groundItems) {
                    const float dist = primaryView ? Vec2::distance(primaryView->pos, gi.pos) : 0.0f;
                    if (dist > 25.0f) continue;
                    ++listed;
                    const auto* itemProto = sim.objectDB().getItemById(ProtoId(gi.itemId));
                    const std::string disp = itemProto ? sim.objectDB().stringTable().lookup(itemProto->nameKey) : gi.itemId;
                    const Color4 rc = ItemRarityColor(gi.rarity);
                    ImGui::PushID(static_cast<int>(gi.id & 0x7fffffff));
                    ImGui::TextColored(ImVec4(rc.r, rc.g, rc.b, 1.0f), "[%s] %s", ItemRarityNameZh(gi.rarity), disp.c_str());
                    ImGui::SameLine();
                    ImGui::TextDisabled("%.1fm", dist);
                    if (ImGui::SmallButton("拾取") && primarySel.valid()) {
                        SimCommand c;
                        c.tick = sim.currentTick();
                        c.player = localPlayerId;
                        c.kind = SimCommandKind::PickupGroundItem;
                        c.units.push_back(primarySel);
                        c.protoOrAbilityId = std::to_string(gi.id);
                        pushCommand(std::move(c));
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("需求")) {
                        SimCommand c;
                        c.tick = sim.currentTick();
                        c.player = localPlayerId;
                        c.kind = SimCommandKind::LootRoll;
                        c.slotIndex = 1;
                        c.protoOrAbilityId = std::to_string(gi.id);
                        pushCommand(std::move(c));
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("贪婪")) {
                        SimCommand c;
                        c.tick = sim.currentTick();
                        c.player = localPlayerId;
                        c.kind = SimCommandKind::LootRoll;
                        c.slotIndex = 2;
                        c.protoOrAbilityId = std::to_string(gi.id);
                        pushCommand(std::move(c));
                    }
                    ImGui::PopID();
                }
                if (listed == 0) ImGui::TextDisabled("附近没有可拾取的战利品（25m 内）");
                if (sim.lastLootRollTick() > 0 && sim.currentTick() - sim.lastLootRollTick() < 300) {
                    ImGui::Separator();
                    ImGui::TextWrapped("%s", sim.lastLootRollText().c_str());
                }
            }
            ImGui::End();
        }

        // 开怪倒数（/pull N）：屏幕中上方大号倒计时
        if (pullCountdownSec > 0.0f) {
            pullCountdownSec = std::max(0.0f, pullCountdownSec - dt);
            const int secLeft = std::max(1, static_cast<int>(std::ceil(pullCountdownSec)));
            ImDrawList* fgdl = ImGui::GetForegroundDrawList();
            const float psz = 92.0f;
            const std::string ptxt = std::format("{}", secLeft);
            const ImVec2 ptsz = ImGui::GetFont()->CalcTextSizeA(psz, FLT_MAX, 0.0f, ptxt.c_str());
            const ImVec2 pc{static_cast<float>(fbW) * 0.5f - ptsz.x * 0.5f,
                            static_cast<float>(fbH) * 0.24f};
            fgdl->AddText(ImGui::GetFont(), psz, {pc.x + 3.0f, pc.y + 3.0f}, IM_COL32(0, 0, 0, 220), ptxt.c_str());
            fgdl->AddText(ImGui::GetFont(), psz, pc, IM_COL32(255, 96, 72, 255), ptxt.c_str());
            const std::string sub = std::format("开怪倒数 {} 秒", secLeft);
            const ImVec2 ssz = ImGui::CalcTextSize(sub.c_str());
            fgdl->AddText({static_cast<float>(fbW) * 0.5f - ssz.x * 0.5f, pc.y + ptsz.y + 4.0f},
                          IM_COL32(255, 232, 160, 235), sub.c_str());
        }
        // 就位确认（/rc）：列出队伍成员就绪状态（AI 队友自动应答，玩家点「就绪」）
        if (readyCheckActive) {
            readyCheckElapsed += dt;
            if (readyCheckElapsed > 8.0f) readyCheckActive = false;
            ImGui::SetNextWindowPos({(static_cast<float>(fbW) - 320.0f) * 0.5f, 210.0f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({320.0f, 0.0f}, ImGuiCond_Always);
            if (ImGui::Begin("##WowReadyCheck", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoCollapse)) {
                ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.45f, 1.0f), "就位确认");
                ImGui::Separator();
                const auto party = sim.getPartyHeroes(localPlayerId);
                int rowIdx = 0;
                for (EntityHandle ph : party) {
                    auto piv = sim.inspectUnit(ph);
                    if (!piv || !piv->isHero || piv->owner != localPlayerId) continue;
                    const bool isSelf = (ph == primarySel);
                    // AI 队友在 0.6 + 0.5*idx 秒后自动应答就绪；玩家由按钮决定
                    const bool ready = isSelf ? readyCheckSelfReady : (readyCheckElapsed > 0.6f + 0.5f * static_cast<float>(rowIdx));
                    ImGui::PushID(880 + rowIdx);
                    ImGui::TextColored(ready ? ImVec4(0.55f, 0.95f, 0.65f, 1.0f) : ImVec4(1.0f, 0.72f, 0.45f, 1.0f),
                                       "%s %s   %s", isSelf ? "▶" : " ", piv->displayName.c_str(), ready ? "就绪" : "等待…");
                    ImGui::PopID();
                    ++rowIdx;
                }
                ImGui::Separator();
                if (!readyCheckSelfReady) {
                    if (ImGui::Button("就绪", ImVec2(-1.0f, 26.0f))) {
                        readyCheckSelfReady = true;
                        audio.playSfx("sfx.click", 0.6f);
                    }
                } else {
                    ImGui::TextDisabled("已就绪，等待队友…");
                }
            }
            ImGui::End();
        }

        // 魔兽世界风格 [N] 青铜金框要塞指挥厅（基地建造蓝图、农民采集调度、兵营训练与帝国科技树）
        // 魔兽世界风格 [M] 世界地图：全屏地形图 + 英雄/任务/传送门/掉落/首领标记，左键跳转镜头
        if (showWorldMap) {
            const float mapWinW = std::min(static_cast<float>(fbW) - 80.0f, 860.0f);
            const float mapWinH = std::min(static_cast<float>(fbH) - 80.0f, 900.0f);
            ImGui::SetNextWindowSize({mapWinW, mapWinH}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowPos({(static_cast<float>(fbW) - mapWinW) * 0.5f, (static_cast<float>(fbH) - mapWinH) * 0.5f},
                                    ImGuiCond_FirstUseEver);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.045f, 0.035f, 0.97f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
            if (ImGui::Begin("世界地图 [M]##WowWorldMap", &showWorldMap)) {
                const float worldW = sim.terrain().worldWidth();
                const float worldH = sim.terrain().worldHeight();
                const float availW = ImGui::GetContentRegionAvail().x;
                const float availH = std::max(200.0f, ImGui::GetContentRegionAvail().y - 30.0f);
                const float aspect = worldW / std::max(1.0f, worldH);
                float mapW = availW;
                float mapH = mapW / aspect;
                if (mapH > availH) {
                    mapH = availH;
                    mapW = mapH * aspect;
                }
                ImVec2 mp0 = ImGui::GetCursorScreenPos();
                ImVec2 mp1{mp0.x + mapW, mp0.y + mapH};
                ImDrawList* mdl = ImGui::GetWindowDrawList();
                ImGui::InvisibleButton("##WorldMapCanvas", {mapW, mapH});
                const bool mapHovered = ImGui::IsItemHovered();
                mdl->AddRectFilled(mp0, mp1, IM_COL32(12, 14, 18, 255));
                mdl->AddImage(static_cast<ImTextureID>(renderer.minimapTextureId()), mp0, mp1);
                auto toMap = [&](Vec2 wp) -> ImVec2 {
                    return {mp0.x + std::clamp(wp.x / worldW, 0.0f, 1.0f) * mapW,
                            mp0.y + std::clamp(wp.y / worldH, 0.0f, 1.0f) * mapH};
                };
                // 区域边界与名称
                for (const auto& rg : sim.terrain().regions()) {
                    if (rg.name.empty() || rg.bounds.maxX <= rg.bounds.minX || rg.bounds.maxY <= rg.bounds.minY) continue;
                    const ImVec2 r0 = toMap({rg.bounds.minX, rg.bounds.minY});
                    const ImVec2 r1 = toMap({rg.bounds.maxX, rg.bounds.maxY});
                    mdl->AddRect(r0, r1, IM_COL32(static_cast<int>(rg.color.r * 255), static_cast<int>(rg.color.g * 255),
                                                  static_cast<int>(rg.color.b * 255), 110), 2.0f, 0, 1.0f);
                    const ImVec2 rc{(r0.x + r1.x) * 0.5f, (r0.y + r1.y) * 0.5f};
                    ImVec2 ts = ImGui::CalcTextSize(rg.name.c_str());
                    mdl->AddText({rc.x - ts.x * 0.5f + 1.0f, rc.y - ts.y * 0.5f + 1.0f}, IM_COL32(0, 0, 0, 190), rg.name.c_str());
                    mdl->AddText({rc.x - ts.x * 0.5f, rc.y - ts.y * 0.5f}, IM_COL32(255, 232, 160, 215), rg.name.c_str());
                }
                // 交互物：传送门(蓝) / 治疗泉(绿) / 可破坏物(棕)
                for (const auto& in : currSnap.interactables) {
                    if (in.destroyed) continue;
                    const ImVec2 p = toMap(in.pos);
                    if (in.kind == 0) {
                        mdl->AddCircleFilled(p, 4.5f, IM_COL32(70, 190, 255, 235), 12);
                        mdl->AddCircle(p, 6.2f, IM_COL32(180, 235, 255, 220), 12, 1.2f);
                    } else if (in.kind == 3) {
                        mdl->AddCircleFilled(p, 3.6f, IM_COL32(80, 230, 120, 220), 10);
                    } else {
                        mdl->AddCircleFilled(p, 2.4f, IM_COL32(190, 150, 80, 200), 8);
                    }
                }
                // 地面掉落物（按品质着色）
                for (const auto& gi : currSnap.groundItems) {
                    const Color4 rc = ItemRarityColor(gi.rarity);
                    const ImVec2 p = toMap(gi.pos);
                    mdl->AddCircleFilled(p, 2.5f, IM_COL32(static_cast<int>(rc.r * 255), static_cast<int>(rc.g * 255),
                                                           static_cast<int>(rc.b * 255), 235), 8);
                }
                // 单位：己方英雄(金色朝向箭头) / 任务标记(!/?) / 首领与精英(红/橙)
                for (const auto& u : currSnap.units) {
                    if (u.hp <= 0.0f || u.hiddenFromLocalViewer) continue;
                    const ImVec2 p = toMap(u.pos);
                    if (u.owner == localPlayerId) {
                        const float dx = std::sin(u.facing), dy = std::cos(u.facing);
                        const ImVec2 tip{p.x + dx * 7.0f, p.y + dy * 7.0f};
                        const ImVec2 bl{p.x - dx * 4.0f - dy * 3.6f, p.y - dy * 4.0f + dx * 3.6f};
                        const ImVec2 br{p.x - dx * 4.0f + dy * 3.6f, p.y - dy * 4.0f - dx * 3.6f};
                        mdl->AddTriangleFilled(tip, bl, br, IM_COL32(255, 214, 92, 250));
                        mdl->AddTriangle(tip, bl, br, IM_COL32(40, 26, 6, 230), 1.0f);
                    } else if (u.questMarker == 1 || u.questMarker == 2) {
                        mdl->AddCircleFilled(p, 3.2f, IM_COL32(230, 200, 90, 235), 10);
                        const char* qm = (u.questMarker == 1) ? "!" : "?";
                        const ImU32 qc = (u.questMarker == 1) ? IM_COL32(255, 232, 90, 255) : IM_COL32(110, 240, 130, 255);
                        mdl->AddText({p.x - 2.5f, p.y - 15.0f}, IM_COL32(0, 0, 0, 220), qm);
                        mdl->AddText({p.x - 3.5f, p.y - 16.0f}, qc, qm);
                    } else if (u.owner != 0) {
                        if (u.unitRank == UnitRank::Boss) {
                            mdl->AddCircleFilled(p, 5.0f, IM_COL32(255, 60, 48, 245), 12);
                            mdl->AddCircle(p, 7.0f, IM_COL32(255, 200, 120, 220), 12, 1.4f);
                        } else if (u.unitRank == UnitRank::Elite || u.unitRank == UnitRank::RareElite) {
                            mdl->AddCircleFilled(p, 3.6f, IM_COL32(255, 132, 52, 230), 10);
                        } else {
                            mdl->AddCircleFilled(p, 2.2f, IM_COL32(220, 70, 62, 200), 8);
                        }
                    }
                }
                // 左键点击地图跳转镜头
                if (mapHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    sim.clearCameraDirective();
                    if (camera.followMode == CameraFollowMode::HeroLock) camera.setMode(CameraFollowMode::FreeRts);
                    const float u01 = std::clamp((io.MousePos.x - mp0.x) / mapW, 0.0f, 1.0f);
                    const float v01 = std::clamp((io.MousePos.y - mp0.y) / mapH, 0.0f, 1.0f);
                    camera.target.x = u01 * worldW;
                    camera.target.z = v01 * worldH;
                    audio.playSfx("sfx.click", 0.7f);
                }
                // 悬停提示：坐标 + 所在区域
                if (mapHovered) {
                    const float u01 = std::clamp((io.MousePos.x - mp0.x) / mapW, 0.0f, 1.0f);
                    const float v01 = std::clamp((io.MousePos.y - mp0.y) / mapH, 0.0f, 1.0f);
                    const Vec2 wp{u01 * worldW, v01 * worldH};
                    std::string tip = std::format("坐标 ({:.0f}, {:.0f})", wp.x, wp.y);
                    for (const auto& rg : sim.terrain().regions()) {
                        if (!rg.name.empty() && rg.bounds.maxX > rg.bounds.minX && rg.bounds.maxY > rg.bounds.minY &&
                            rg.bounds.contains(wp)) {
                            tip = rg.name + "  " + tip;
                            break;
                        }
                    }
                    ImGui::SetTooltip("%s", tip.c_str());
                }
                mdl->AddRect(mp0, mp1, IM_COL32(204, 162, 74, 240), 3.0f, 0, 2.0f);
                ImGui::TextDisabled("左键点击地图跳转镜头 · 金=英雄/己方 红=首领 橙=精英 蓝=传送门 绿=治疗泉 彩点=掉落  !/?=任务");
            }
            ImGui::End();
            ImGui::PopStyleColor(2);
        }

        if (showRtsPopup) {
            DrawWowRtsCommandWindow(&showRtsPopup, rtsCommandState, pendingBuildProto,
                                    sim, renderer, audio, uiAnimTimeSec);
        }

        // 魔兽世界风格 [D] 青铜金框史诗钥石与随机副本大厅（5大主题首领卡 + 词缀勋章 + 实时缩放 + 平衡调优 + 技能库）
        if (showDungeonPopup) {
            const UnitInspectorView* heroPtr = (primaryView && primaryView->isHero) ? &(*primaryView) : nullptr;
            DrawWowDungeonFinderWindow(&showDungeonPopup, dungeonFinderState, heroPtr,
                                       heroPtr ? primarySel : kInvalidEntity,
                                       sim, renderer, audio, uiAnimTimeSec);
        }

        // 魔兽世界风格 [Shift+H] PvP 竞技场与决斗大厅 + 局内 HUD（准备室/抑制/暗影之眼/敌方框体/结算记分板）
        {
            EntityHandle localHeroH = resolvePlayerControlUnit();
            if (showPvpPopup) {
                DrawWowPvpWindow(&showPvpPopup, pvpWindowState, localPlayerId, localHeroH, lockedTarget,
                                 sim, renderer, audio, uiAnimTimeSec);
            }
            DrawWowPvpMatchHud(localPlayerId, localHeroH, &lockedTarget, sim, renderer, audio,
                               uiAnimTimeSec, static_cast<float>(fbW), static_cast<float>(fbH));
        }

        // 魔兽风 9 大职业与多英雄组队大厅（开局自动弹出并暂停仿真，局内可按 H 切换单人/多英雄组队编成）
        if (showClassSelectModal) {
            const auto& kClassCards = heroClassCards;
            auto classIdxFor = [&](HeroClass hc) -> int {
                for (int i = 0; i < static_cast<int>(kClassCards.size()); ++i) if (kClassCards[i].hc == hc) return i;
                return -1;
            };
            if (syncPartyDraftOnOpen) {
                syncPartyDraftOnOpen = false;
                const auto liveParty = sim.getPartyHeroes(localPlayerId);
                if (!liveParty.empty()) {
                    if (auto miv = sim.inspectUnit(liveParty.front()); miv) {
                        int mIdx = classIdxFor(miv->heroClass);
                        if (mIdx >= 0) selectedClassIdx = mIdx;
                    }
                    std::vector<int> syncedComps;
                    for (std::size_t i = 1; i < liveParty.size(); ++i) {
                        if (auto civ = sim.inspectUnit(liveParty[i]); civ && civ->isCompanion) {
                            int cIdx = classIdxFor(civ->heroClass);
                            if (cIdx >= 0) syncedComps.push_back(cIdx);
                            globalCompanionStance = civ->companionStance;
                        }
                    }
                    if (!syncedComps.empty()) {
                        multiHeroMode = true;
                        draftCompanionClasses = std::move(syncedComps);
                    }
                }
            }

            const float modalW = std::min(940.0f, static_cast<float>(fbW) - 40.0f);
            const float modalH = std::min(620.0f, static_cast<float>(fbH) - 36.0f);
            ImGui::SetNextWindowPos({(fbW - modalW) * 0.5f, (fbH - modalH) * 0.5f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({modalW, modalH}, ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.95f);
            ImGuiWindowFlags modalFlags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
            if (ImGui::Begin(isInitialClassPick ? "艾泽拉斯英雄殿堂 — 选择单人或组队出战" : "艾泽拉斯英雄殿堂 — 切换职业与多英雄组队",
                             isInitialClassPick ? nullptr : &showClassSelectModal, modalFlags)) {
                // P1 5 人联机：每位真人玩家出战 1 名英雄（玩家 1..5 = 5 名英雄），不额外招募 AI 辅助
                const bool netMode = (netSession != nullptr);
                if (netMode) multiHeroMode = false;
                // 模式切换行：单英雄模式 vs 多英雄组队模式（主英雄 + 最多4名AI辅助）
                auto modeTab = [&](const char* lbl, bool targetMulti, float bw) {
                    const bool active = (multiHeroMode == targetMulti);
                    if (active) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.76f, 0.52f, 0.12f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.64f, 0.18f, 1.0f));
                    } else {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.16f, 0.14f, 0.95f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.26f, 0.18f, 0.98f));
                    }
                    if (ImGui::Button(lbl, ImVec2(bw, 28.0f))) {
                        multiHeroMode = targetMulti;
                        audio.playSfx("sfx.click", 0.55f);
                    }
                    ImGui::PopStyleColor(2);
                };
                if (netMode) {
                    ImGui::TextColored({0.55f, 0.90f, 1.0f, 1.0f},
                                       "联机合作模式：你是玩家 %d（共 %d 人），每位玩家控制 1 名英雄出战；怪物血量会按队伍英雄数自动平衡。",
                                       localPlayerId, netPartySize);
                } else {
                modeTab("单英雄模式 (1人独行)", false, 185.0f);
                ImGui::SameLine();
                modeTab("多英雄组队模式 (1主 + 最多4AI辅助)", true, 275.0f);
                if (multiHeroMode) {
                    ImGui::SameLine(0.0f, 14.0f);
                    if (ImGui::Button("铁三角(战+牧+法)", ImVec2(132.0f, 28.0f))) {
                        selectedClassIdx = 2; // 战士主控
                        draftCompanionClasses = {1, 0}; // 牧师 + 法师
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("5人满编(战牧法猎萨)", ImVec2(146.0f, 28.0f))) {
                        selectedClassIdx = 2; // 战士主控
                        draftCompanionClasses = {1, 0, 8, 7}; // 牧师 + 法师 + 猎人 + 萨满
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("清空辅助", ImVec2(82.0f, 28.0f))) {
                        draftCompanionClasses.clear();
                    }
                }
                ImGui::TextColored({1.0f, 0.86f, 0.32f, 1.0f},
                                   multiHeroMode
                                       ? "多英雄模式：左侧点选【主英雄】由你手动操作，点右侧【+辅助】招募 AI 队友（全自动施法/治疗/打断/集火/加点）"
                                       : "单英雄模式：仅保留 1 名主英雄出战，专注单人开荒体验");
                }
                ImGui::Separator();

                const float footerH = multiHeroMode ? 106.0f : 56.0f;
                const float bodyH = std::max(240.0f, modalH - 118.0f - footerH);
                // 左栏：9 大职业卡片
                ImGui::BeginChild("ClassListCol", ImVec2(multiHeroMode ? 316.0f : 265.0f, bodyH), true);
                for (int i = 0; i < static_cast<int>(kClassCards.size()); ++i) {
                    const auto& cc = kClassCards[i];
                    const bool isSel = (i == selectedClassIdx);
                    ImGui::PushID(9000 + i);
                    if (isSel) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(cc.color.x * 0.35f, cc.color.y * 0.35f, cc.color.z * 0.35f, 0.92f));
                    auto ptTex = renderer.getHdPortraitTexture(cc.modelKind);
                    if (ptTex) {
                        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(ptTex)), ImVec2(36, 36));
                        ImGui::SameLine();
                    }
                    std::string itemLbl = std::format("{}{} [{}]\n{}##clsCard{}",
                                                      isSel ? "[主] " : "", cc.nameZh, cc.resourceTag, cc.roleTag, i);
                    const float selW = multiHeroMode ? 196.0f : 0.0f;
                    if (ImGui::Selectable(itemLbl.c_str(), isSel, 0, ImVec2(selW, 38))) {
                        selectedClassIdx = i;
                    }
                    if (isSel) ImGui::PopStyleColor();
                    if (multiHeroMode) {
                        ImGui::SameLine();
                        const bool canAdd = static_cast<int32_t>(draftCompanionClasses.size()) < sim.maxPartyCompanions();
                        ImGui::BeginDisabled(!canAdd);
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.42f, 0.56f, 0.94f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.56f, 0.74f, 1.0f));
                        if (ImGui::Button("+辅助##addc", ImVec2(54.0f, 36.0f))) {
                            draftCompanionClasses.push_back(i);
                            audio.playSfx("sfx.click", 0.55f);
                        }
                        ImGui::PopStyleColor(2);
                        ImGui::EndDisabled();
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();

                ImGui::SameLine();

                // 右栏：当前职业详情 + 动态读取的 6 槽招牌技能预览
                const auto& sel = kClassCards[std::clamp(selectedClassIdx, 0, static_cast<int>(kClassCards.size()) - 1)];
                ImGui::BeginChild("ClassDetailCol", ImVec2(0.0f, bodyH), true);
                {
                    auto bigTex = renderer.getHdPortraitTexture(sel.modelKind);
                    if (bigTex) {
                        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(bigTex)), ImVec2(84, 84));
                        ImGui::SameLine();
                    }
                    ImGui::BeginGroup();
                    const auto* uProto = sim.objectDB().getUnitById(ProtoId("unit.hero." + std::string(sel.id)));
                    std::string heroTitle = uProto ? sim.objectDB().stringTable().lookup(uProto->nameKey) : std::string(sel.nameZh);
                    ImGui::TextColored(sel.color, "%s", heroTitle.c_str());
                    ImGui::Text("定位: %s   |   护甲精通: %s   |   资源: %s", sel.roleTag.c_str(), sel.armorTag.c_str(), sel.resourceTag.c_str());
                    if (uProto) {
                        ImGui::TextDisabled("基础生命: %.0f  |  攻击力: %.0f  |  射程: %.1f  |  移速: %.1f",
                                            uProto->maxHp, uProto->attackDamage, uProto->attackRange, uProto->moveSpeed);
                    }
                    ImGui::TextWrapped("%s", sel.desc.c_str());
                    ImGui::EndGroup();

                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextColored({1.0f, 0.88f, 0.35f, 1.0f}, "专属 6 槽技能组 (1 / 2 / 3 / 4 / 5 / 6):");
                    ImGui::Spacing();

                    if (uProto && !uProto->abilityList.empty()) {
                        static constexpr const char* kSlotKeys[6] = {"1", "2", "3", "4", "5", "6"};
                        for (int si = 0; si < static_cast<int>(uProto->abilityList.size()) && si < 6; ++si) {
                            const auto* ab = sim.objectDB().getAbilityById(ProtoId(uProto->abilityList[static_cast<std::size_t>(si)]));
                            if (!ab) continue;
                            Color4 sc = DamageSchoolColor(ab->damageSchool);
                            auto abTex = renderer.getHdAbilityIconTexture(ab->idStr, sel.id);
                            if (abTex) {
                                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(abTex)), ImVec2(32, 32));
                                ImGui::SameLine();
                            }
                            ImGui::BeginGroup();
                            std::string abName = sim.objectDB().stringTable().lookup(ab->nameKey);
                            ImGui::TextColored({sc.r, sc.g, sc.b, 1.0f}, "[%s] %s  (%s)",
                                               kSlotKeys[si], abName.c_str(), DamageSchoolNameZh(ab->damageSchool));
                            if (ab->isPassive) {
                                ImGui::TextDisabled("被动光环  |  范围: %.1f", ab->aoeRadius);
                            } else {
                                ImGui::TextDisabled("消耗: %.0f  |  冷却: %.1fs  |  射程: %.1f%s",
                                                    ab->manaCostAtLevel(1), ab->cooldownAtLevel(1), ab->castRange,
                                                    ab->castTimeSec > 0.01f ? std::format("  |  吟唱: {:.1f}s", ab->castTimeSec).c_str() : "");
                            }
                            ImGui::EndGroup();
                            ImGui::Spacing();
                        }
                    }
                }
                ImGui::EndChild();

                // 多英雄编队槽位预览栏
                if (multiHeroMode) {
                    ImGui::Separator();
                    ImGui::TextColored({0.58f, 0.90f, 1.0f, 1.0f}, "当前小队编成 (%zu / %d):",
                                       1 + draftCompanionClasses.size(), 1 + sim.maxPartyCompanions());
                    ImGui::SameLine(0.0f, 14.0f);
                    ImGui::TextDisabled("辅助AI默认姿态:");
                    ImGui::SameLine();
                    auto draftStanceBtn = [&](const char* lbl, CompanionStance st) {
                        const bool act = (globalCompanionStance == st);
                        if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.66f, 1.0f));
                        if (ImGui::SmallButton(lbl)) globalCompanionStance = st;
                        if (act) ImGui::PopStyleColor();
                    };
                    draftStanceBtn("跟随协助##dst0", CompanionStance::FollowAssist);
                    ImGui::SameLine();
                    draftStanceBtn("主动出击##dst1", CompanionStance::Aggressive);
                    ImGui::SameLine();
                    draftStanceBtn("原地待命##dst2", CompanionStance::Hold);

                    // 主英雄芯片
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.44f, 0.12f, 0.96f));
                    std::string mainChip = std::format("[主英雄] {}##mchip", sel.nameZh);
                    ImGui::Button(mainChip.c_str(), ImVec2(140.0f, 26.0f));
                    ImGui::PopStyleColor();
                    // 辅助英雄芯片（可点击移除）
                    int removeDraftIdx = -1;
                    for (int ci = 0; ci < static_cast<int>(draftCompanionClasses.size()); ++ci) {
                        const auto& cInfo = kClassCards[std::clamp(draftCompanionClasses[static_cast<std::size_t>(ci)], 0, static_cast<int>(kClassCards.size()) - 1)];
                        ImGui::SameLine();
                        ImGui::PushID(9500 + ci);
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.34f, 0.46f, 0.96f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.20f, 0.18f, 0.98f));
                        std::string compChip = std::format("[AI{}] {} ×##cchip", ci + 1, cInfo.nameZh);
                        if (ImGui::Button(compChip.c_str(), ImVec2(138.0f, 26.0f))) {
                            removeDraftIdx = ci;
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("点击移除该 AI 辅助英雄");
                        ImGui::PopStyleColor(2);
                        ImGui::PopID();
                    }
                    if (removeDraftIdx >= 0) {
                        draftCompanionClasses.erase(draftCompanionClasses.begin() + removeDraftIdx);
                    }
                    if (draftCompanionClasses.empty()) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("（点击左侧职业旁的【+辅助】添加最多 4 名 AI 队友）");
                    }
                }

                ImGui::Separator();
                auto deployPartyFormation = [&](const HeroClassCardUi& mainPick, const std::vector<int>& companionIdxList) {
                    // P1 5 人联机：英雄派遣必须通过锁步命令（各端按相同顺序在相同回合执行），
                    // 直接改本地 sim 会让 5 端世界状态脱同步。每位玩家只出战 1 名英雄。
                    if (netSession) {
                        if (sim.getMainHero(localPlayerId).valid()) {
                            replayBanner = std::format("联机中不可更换主英雄（你 = 玩家 {}）", localPlayerId);
                            showClassSelectModal = false;
                            return;
                        }
                        Vec2 netSpawnPos = initialHeroSpawnPos;
                        if (!meta.playerSlots.empty()) {
                            const std::size_t slotIdx = static_cast<std::size_t>(std::clamp(localPlayerId - 1, 0,
                                static_cast<int32_t>(meta.playerSlots.size()) - 1));
                            const auto& sl = meta.playerSlots[slotIdx];
                            if (sl.startPos.x > 0.0f && sl.startPos.y > 0.0f &&
                                sl.startPos.x < sim.terrain().worldWidth() && sl.startPos.y < sim.terrain().worldHeight()) {
                                netSpawnPos = sl.startPos;
                            }
                        }
                        // 同一出生点多人时按玩家编号确定性错开（各端计算一致，且坐标随命令下发）
                        if (localPlayerId > 1) {
                            netSpawnPos.x = std::clamp(netSpawnPos.x + 1.8f * static_cast<float>(localPlayerId - 1),
                                                       1.0f, sim.terrain().worldWidth() - 1.0f);
                        }
                        SimCommand spawnCmd;
                        spawnCmd.tick = sim.currentTick();
                        spawnCmd.kind = SimCommandKind::SpawnHeroClass;
                        spawnCmd.protoOrAbilityId = mainPick.id;
                        spawnCmd.targetPos = netSpawnPos;
                        pushCommand(std::move(spawnCmd));
                        selectedUnits.clear();
                        camera.target = {netSpawnPos.x, sim.terrain().sampleHeight(netSpawnPos.x, netSpawnPos.y), netSpawnPos.y};
                        camera.resetFollowState();
                        audio.playSfx("sfx.click", 0.9f);
                        isInitialClassPick = false;
                        showClassSelectModal = false;
                        return;
                    }
                    Vec2 spawnPos = initialHeroSpawnPos;
                    EntityHandle keptMain = kInvalidEntity;
                    std::vector<EntityHandle> existingCompanions;
                    std::vector<EntityHandle> toRemove;

                    EntityHandle curMain = sim.getMainHero(localPlayerId);
                    if (curMain.valid()) {
                        if (auto iv = sim.inspectUnit(curMain); iv) spawnPos = iv->pos;
                    }
                    for (EntityHandle h : sim.allAliveUnits()) {
                        if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == localPlayerId) {
                            if (!keptMain.valid() && !iv->isCompanion && iv->heroClass == mainPick.hc) {
                                keptMain = h;
                                spawnPos = iv->pos;
                            } else if (iv->isCompanion) {
                                existingCompanions.push_back(h);
                            } else {
                                if (!keptMain.valid() && toRemove.empty()) spawnPos = iv->pos;
                                toRemove.push_back(h);
                            }
                        }
                    }

                    // Reuse matching existing companions (preserving their level/gear) and remove extras.
                    std::vector<int> compsToSpawn;
                    std::vector<bool> reused(existingCompanions.size(), false);
                    for (int cIdx : companionIdxList) {
                        if (static_cast<int32_t>(compsToSpawn.size()) >= sim.maxPartyCompanions()) break;
                        const auto& cPick = kClassCards[std::clamp(cIdx, 0, static_cast<int>(kClassCards.size()) - 1)];
                        bool matched = false;
                        for (std::size_t ei = 0; ei < existingCompanions.size(); ++ei) {
                            if (reused[ei]) continue;
                            if (auto civ = sim.inspectUnit(existingCompanions[ei]); civ && civ->heroClass == cPick.hc) {
                                reused[ei] = true;
                                sim.setCompanionStance(existingCompanions[ei], globalCompanionStance);
                                matched = true;
                                break;
                            }
                        }
                        if (!matched) compsToSpawn.push_back(cIdx);
                    }
                    for (std::size_t ei = 0; ei < existingCompanions.size(); ++ei) {
                        if (!reused[ei]) toRemove.push_back(existingCompanions[ei]);
                    }
                    for (EntityHandle h : toRemove) sim.removeUnit(h);

                    EntityHandle chosen = keptMain;
                    if (!chosen.valid()) {
                        chosen = sim.spawnHeroClass(localPlayerId, mainPick.id, spawnPos.x, spawnPos.y);
                        if (auto iv = sim.inspectUnit(chosen); iv) spawnPos = iv->pos;
                    }
                    if (chosen.valid()) {
                        sim.setMainHero(localPlayerId, chosen);
                        if (!campaignCarryItemsText.empty()) {
                            std::string carryErr;
                            if (!sim.loadCarriedItemsJson(campaignCarryItemsText, chosen, &carryErr)) {
                                Logger::Instance().warn("战役", "恢复跨图物品失败: {}", carryErr);
                            }
                            campaignCarryItemsText.clear();
                        }
                        for (int cIdx : compsToSpawn) {
                            const auto& cPick = kClassCards[std::clamp(cIdx, 0, static_cast<int>(kClassCards.size()) - 1)];
                            sim.recruitCompanionHero(localPlayerId, cPick.id, 0.0f, 0.0f, globalCompanionStance);
                        }
                        selectedUnits.clear();
                        selectedUnits.insert(chosen);
                        camera.target = {spawnPos.x, sim.terrain().sampleHeight(spawnPos.x, spawnPos.y), spawnPos.y};
                        camera.resetFollowState();
                        audio.playSfx("sfx.click", 0.9f);
                    }
                    isInitialClassPick = false;
                    showClassSelectModal = false;
                };

                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.82f, 0.56f, 0.12f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.68f, 0.18f, 1.0f));
                std::string confirmLbl = netMode ? std::format("选择【{}】以玩家{}身份出战 (联机)", sel.nameZh, localPlayerId) : (multiHeroMode
                    ? std::format("组队出战 (主:{} + {}名AI辅助)", sel.nameZh, draftCompanionClasses.size())
                    : std::format("选择【{}】单人出战", sel.nameZh));
                if (ImGui::Button(confirmLbl.c_str(), ImVec2(310.0f, 34.0f))) {
                    deployPartyFormation(sel, multiHeroMode ? draftCompanionClasses : std::vector<int>{});
                }
                ImGui::PopStyleColor(2);
                ImGui::SameLine();
                if (!isInitialClassPick) {
                    if (ImGui::Button("关闭", ImVec2(140.0f, 34.0f))) {
                        showClassSelectModal = false;
                    }
                } else {
                    if (ImGui::Button("默认出战", ImVec2(140.0f, 34.0f))) {
                        deployPartyFormation(sel, multiHeroMode ? draftCompanionClasses : std::vector<int>{});
                    }
                }
            }
            ImGui::End();
        }

        uiMouseoverPrev = uiMouseoverThisFrame;
        // Apply the context cursor (ImGui_ImplGlfw only re-applies its own cursor when its shape changes).
        if (!mouseLook.cursorLocked) {
            if (worldHoverCursor == WorldHoverCursor::Enemy) {
                glfwSetCursor(window, curCrosshair);
            } else if (worldHoverCursor != WorldHoverCursor::None) {
                glfwSetCursor(window, curHand);
            } else if (prevWorldHoverCursor != WorldHoverCursor::None) {
                glfwSetCursor(window, curArrow);
            }
        }
        prevWorldHoverCursor = worldHoverCursor;
        // HUD 拖拽编辑覆盖层（F12）：覆盖所有 HUD 面板，提供拖拽手柄、重置与退出
        if (hudEditMode) {
            ImGui::SetNextWindowPos({0.0f, 0.0f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({static_cast<float>(fbW), static_cast<float>(fbH)}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::Begin("##HudEditOverlay", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
            ImDrawList* odl = ImGui::GetWindowDrawList();
            for (const auto& h : hudHandleRects) {
                ImGui::PushID(h.label);
                ImGui::SetCursorScreenPos(h.pos);
                ImGui::InvisibleButton("##hudHandle", h.size);
                if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    const ImVec2 d = ImGui::GetIO().MouseDelta;
                    ImVec2 np{h.pos.x + d.x, h.pos.y + d.y};
                    np.x = std::clamp(np.x, 0.0f, std::max(0.0f, static_cast<float>(fbW) - 24.0f));
                    np.y = std::clamp(np.y, 0.0f, std::max(0.0f, static_cast<float>(fbH) - 24.0f));
                    if (h.dx) *h.dx += np.x - h.pos.x;
                    if (h.dy) *h.dy += np.y - h.pos.y;
                    clientSettingsDirty = true;
                }
                const bool activeHover = ImGui::IsItemHovered() || ImGui::IsItemActive();
                ImGui::PopID();
                odl->AddRect({h.pos.x - 2.0f, h.pos.y - 2.0f}, {h.pos.x + h.size.x + 2.0f, h.pos.y + h.size.y + 2.0f},
                             activeHover ? IM_COL32(255, 214, 96, 255) : IM_COL32(255, 214, 96, 140), 4.0f, 0, 2.0f);
                odl->AddText({h.pos.x + 2.0f, h.pos.y - 16.0f}, IM_COL32(255, 224, 130, 235), h.label);
            }
            // 顶部操作条（绘制在手柄之后，保证点击优先）
            const float editBarW = 430.0f;
            ImGui::SetCursorScreenPos({std::max(0.0f, (static_cast<float>(fbW) - editBarW) * 0.5f), 8.0f});
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.07f, 0.06f, 0.92f));
            ImGui::BeginChild("##HudEditBar", ImVec2(editBarW, 42.0f), true, ImGuiWindowFlags_NoScrollbar);
            ImGui::TextUnformatted("HUD 布局编辑：拖动面板调整位置，F12 完成");
            if (ImGui::Button("重置布局", ImVec2(90.0f, 22.0f))) {
                clientSettings.hud = ClientHudLayout{};
                clientSettingsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("完成", ImVec2(90.0f, 22.0f))) hudEditMode = false;
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::End();
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar();
        }
        if (clientSettingsDirty) {
            clientSettingsSaveDelaySec = 0.5f;
            clientSettingsDirty = false;
        }
        if (clientSettingsSaveDelaySec > 0.0f) {
            clientSettingsSaveDelaySec -= dt;
            if (clientSettingsSaveDelaySec <= 0.0f) {
                SaveClientSettings(clientSettings, ClientSettingsPath());
            }
        }
        if (showSaveLoadWindow) {
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGuiWindowFlags dlgFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize;
            if (ImGui::Begin("存档提示##SaveLoadResultWindow", &showSaveLoadWindow, dlgFlags)) {
                const bool failed = (saveLoadDialogTitle.find("失败") != std::string::npos);
                ImGui::TextColored(failed ? ImVec4(0.95f, 0.42f, 0.38f, 1.0f) : ImVec4(0.42f, 0.95f, 0.55f, 1.0f),
                                   "%s", saveLoadDialogTitle.c_str());
                ImGui::Separator();
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 380.0f);
                ImGui::TextUnformatted(saveLoadDialogBody.c_str());
                ImGui::PopTextWrapPos();
                ImGui::Dummy(ImVec2(0.0f, 8.0f));
                if (ImGui::Button("确定", ImVec2(120.0f, 28.0f))) {
                    showSaveLoadWindow = false;
                }
            }
            ImGui::End();
        }
        ImGui::Render();
        device->presentFrame(ImGui::GetDrawData());
    }

    unlockMouseLook();
    audio.clearLoopingEmitters();
    audio.shutdown();
    renderer.shutdown();
    device->shutdown();
    device.reset();
    ImGui::DestroyContext();
    if (curArrow) glfwDestroyCursor(curArrow);
    if (curCrosshair) glfwDestroyCursor(curCrosshair);
    if (curHand) glfwDestroyCursor(curHand);
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
