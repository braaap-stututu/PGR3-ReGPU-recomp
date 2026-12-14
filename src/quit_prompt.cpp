// The quit box: a way out of the game that asks first. F4, or BACK + START held for half a second (Tab + Escape on
// the keyboard: the same buttons), opens a small "Quit to desktop?" window over the game. A / Enter, or a click on
// Quit, closes the game the way its window's close button does (WM_CLOSE); B / Backspace / Escape / F4, or a click on
// Cancel, goes back to the game. Alt+F4 and the close button still close at once.
//
// The box is a window of our own, owned by the game's window (it sits over it, hides with it, and is no "main
// window" to the tools that close the game), drawn with GDI on its own thread: nothing in ReGPU or in the game's
// frame changes. It is never activated, so the keyboard stays with the game. While it is open the game gets a
// neutral pad from ReadPad (src/kernel/imports_xam.cpp), and afterwards not the buttons still held from answering
// it. The world is not paused: a race goes on (the chord's START usually opens the game's own pause menu first).
// PGR3_NO_QUIT_PROMPT=1 (live) turns it off.
#include "quit_prompt.h"

#include <windows.h>
#include <windowsx.h>
#include <Xinput.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>

#include "live_switch.h"
#include "log.h"

namespace
{
constexpr wchar_t kClass[] = L"pgr3-quit";
constexpr uint64_t kChordMs = 500; // BACK + START held this long opens the box
constexpr uint64_t kGuardMs = 300; // Quit isn't taken this soon after the box opens
constexpr uint64_t kExitMs = 3000; // the game's window didn't close this long after Quit: exit from here

enum class Box : int { Closed, Open, Quitting };
std::mutex g_mutex;                  // the box's changes
std::atomic<Box> g_box{ Box::Closed };
uint64_t g_changedAt = 0;            // (g_mutex) when it opened, then when Quit was chosen
std::atomic<bool> g_notice{ false }; // the box is a message with OK (ShowNotice), not the quit question
std::wstring g_noticeTitle, g_noticeText; // (g_mutex)
std::atomic<uint32_t> g_closes{ 0 }; // times it went back to the game: ReadPad hides the buttons held at each

bool Enabled()
{
    static LiveSwitch off("PGR3_NO_QUIT_PROMPT");
    return !off;
}

void Open(const char* how)
{
    std::lock_guard lock(g_mutex);
    if (g_box != Box::Closed)
        return;
    g_changedAt = GetTickCount64();
    g_notice = false;
    g_box = Box::Open;
    Log("quit: box opened (%s)", how);
}

void Cancel(const char* how)
{
    std::lock_guard lock(g_mutex);
    if (g_box != Box::Open || (g_notice && GetTickCount64() - g_changedAt < kGuardMs))
        return;
    g_box = Box::Closed;
    g_closes++;
    Log("quit: cancelled (%s)", how);
}

void Confirm(const char* how)
{
    if (g_notice) // (OK)
        return Cancel(how);
    std::lock_guard lock(g_mutex);
    if (g_box != Box::Open || GetTickCount64() - g_changedAt < kGuardMs)
        return;
    g_changedAt = GetTickCount64();
    g_box = Box::Quitting;
    Log("quit: confirmed (%s), closing the game", how);
}

// ---- the game's side: ReadPad ----------------------------------------------------------------------------

struct User
{
    uint16_t last = 0;       // the buttons at the read before
    uint16_t hide = 0;       // held when the box closed: not the game's until let go
    uint64_t chordSince = 0; // BACK + START down since (0: not down)
    bool chordDone = false;  // this hold has opened the box already
    uint32_t closesSeen = 0;
};
std::mutex g_userMutex;
User g_users[4];

void Thread();
}

void ShowNotice(const wchar_t* title, const wchar_t* text)
{
    std::lock_guard lock(g_mutex);
    if (g_box == Box::Quitting)
        return;
    g_noticeTitle = title;
    g_noticeText = text;
    g_changedAt = GetTickCount64();
    g_notice = true;
    g_box = Box::Open;
}

bool QuitPromptInput(uint32_t user, uint16_t& buttons)
{
    if (user >= 4)
        return false;
    static std::once_flag once;
    std::call_once(once, [] { std::thread(Thread).detach(); });
    std::lock_guard lock(g_userMutex);
    User& u = g_users[user];
    const uint16_t pressed = buttons & ~u.last;
    u.last = buttons;
    const Box box = g_box.load();
    if (box == Box::Closed)
    {
        constexpr uint16_t chord = XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START;
        if ((buttons & chord) != chord || !Enabled())
            u.chordSince = 0, u.chordDone = false;
        else if (!u.chordSince)
            u.chordSince = GetTickCount64();
        else if (!u.chordDone && GetTickCount64() - u.chordSince >= kChordMs)
        {
            u.chordDone = true;
            Open("BACK + START held");
        }
    }
    else if (box == Box::Open)
    {
        if (pressed & XINPUT_GAMEPAD_A)
            Confirm("A");
        else if (pressed & XINPUT_GAMEPAD_B)
            Cancel("B");
    }
    if (g_box.load() != Box::Closed)
    {
        u.hide = buttons;
        return true;
    }
    // Back in the game: what is still held from the box (the B that cancelled it, the chord that opened it, a key the
    // box's own thread answered) stays hidden until it is let go.
    if (const uint32_t closes = g_closes.load(); u.closesSeen != closes)
    {
        u.closesSeen = closes;
        u.hide |= buttons;
    }
    u.hide &= buttons;
    buttons &= ~u.hide;
    return false;
}

// ---- the box's window, on its own thread -----------------------------------------------------------------

namespace
{
struct Layout
{
    float scale = 1;
    int w = 0, h = 0;
    RECT quit{}, cancel{};
    int Px(int v) const { return int(v * scale + 0.5f); }
};

Layout MakeLayout(float scale)
{
    Layout l;
    l.scale = scale;
    l.w = l.Px(460), l.h = l.Px(176);
    const int pad = l.Px(24), gap = l.Px(12), bh = l.Px(42), top = l.h - pad - bh, bw = (l.w - 2 * pad - gap) / 2;
    l.quit = { pad, top, pad + bw, top + bh };
    l.cancel = { pad + bw + gap, top, l.w - pad, top + bh };
    return l;
}

HFONT Font(int px, int weight)
{
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void Fill(HDC dc, const RECT& r, COLORREF colour)
{
    HBRUSH brush = CreateSolidBrush(colour);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

void Text(HDC dc, HFONT font, COLORREF colour, const wchar_t* text, RECT r, UINT format)
{
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, colour);
    DrawTextW(dc, text, -1, &r, format | DT_NOPREFIX);
    SelectObject(dc, old);
}

// The whole box (ReGPU's overlay colours: near-black with an orange edge). hover: 1 Quit, 2 Cancel under the mouse.
void Paint(HDC dc, const Layout& l, Box box, int hover)
{
    const int pad = l.Px(24), edge = std::max(2, l.Px(2));
    Fill(dc, { 0, 0, l.w, l.h }, RGB(255, 140, 0));
    Fill(dc, { edge, edge, l.w - edge, l.h - edge }, RGB(14, 16, 22));
    SetBkMode(dc, TRANSPARENT);
    HFONT title = Font(l.Px(26), FW_SEMIBOLD), text = Font(l.Px(17), FW_NORMAL), button = Font(l.Px(17), FW_SEMIBOLD);
    std::wstring heading = L"Quit to desktop?", body = L"Anything the game has not saved yet is lost.";
    const bool notice = g_notice;
    if (notice)
    {
        std::lock_guard lock(g_mutex);
        heading = g_noticeTitle, body = g_noticeText;
    }
    Text(dc, title, RGB(255, 255, 255), heading.c_str(), { pad, l.Px(20), l.w - pad, l.Px(58) }, DT_LEFT | DT_SINGLELINE);
    Text(dc, text, RGB(190, 196, 206), body.c_str(), { pad, l.Px(64), l.w - pad, l.quit.top - l.Px(8) },
        DT_LEFT | DT_WORDBREAK);
    if (box == Box::Quitting)
        Text(dc, button, RGB(255, 170, 40), L"Closing…", { pad, l.quit.top, l.w - pad, l.quit.bottom }, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    else if (notice)
    {
        Fill(dc, l.cancel, hover == 2 ? RGB(255, 172, 70) : RGB(255, 140, 0));
        Text(dc, button, RGB(20, 14, 4), L"OK   ·   A / Enter", l.cancel, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    else
    {
        Fill(dc, l.quit, hover == 1 ? RGB(255, 172, 70) : RGB(255, 140, 0));
        Text(dc, button, RGB(20, 14, 4), L"Quit   ·   A / Enter", l.quit, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        Fill(dc, l.cancel, hover == 2 ? RGB(64, 70, 86) : RGB(42, 46, 58));
        Text(dc, button, RGB(236, 238, 242), L"Cancel   ·   B / Esc", l.cancel, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    DeleteObject(title);
    DeleteObject(text);
    DeleteObject(button);
}

// (All below: the box's thread only.)
HWND g_popup = nullptr;
Layout g_layout;
RECT g_placed{};
int g_hover = 0;
Box g_painted = Box::Closed;
bool g_closePosted = false, g_hadFocus = false;
bool g_f4 = false, g_enter = false, g_escape = false, g_backspace = false;

BOOL CALLBACK FindGameWindow(HWND hwnd, LPARAM result)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) || hwnd == g_popup)
        return TRUE;
    HWND* found = reinterpret_cast<HWND*>(result);
    wchar_t name[32] = {};
    GetClassNameW(hwnd, name, 32);
    if (wcscmp(name, L"regpu") == 0) // ReGPU's own window
    {
        *found = hwnd;
        return FALSE;
    }
    if (!*found)
        *found = hwnd;
    return TRUE;
}

HWND GameWindow()
{
    HWND found = nullptr;
    EnumWindows(FindGameWindow, LPARAM(&found));
    return found;
}

bool GameHasFocus()
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

bool Key(int vk)
{
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

// Where the box goes: the middle of the game's picture, sized with it (1x at 900 rows).
RECT Place(HWND game, Layout& layout)
{
    RECT area{};
    if (game && !IsIconic(game) && GetClientRect(game, &area) && area.bottom > 0)
    {
        POINT origin{ 0, 0 };
        ClientToScreen(game, &origin);
        OffsetRect(&area, origin.x, origin.y);
    }
    else
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    layout = MakeLayout(std::clamp(float(area.bottom - area.top) / 900.0f, 1.0f, 3.0f));
    const LONG x = area.left + (area.right - area.left - layout.w) / 2, y = area.top + (area.bottom - area.top - layout.h) / 2;
    return { x, y, x + layout.w, y + layout.h };
}

int Hit(LPARAM lp)
{
    const POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    return PtInRect(&g_layout.quit, p) ? 1 : PtInRect(&g_layout.cancel, p) ? 2 : 0;
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bitmap = CreateCompatibleBitmap(dc, g_layout.w, g_layout.h);
        HGDIOBJ old = SelectObject(mem, bitmap);
        g_painted = g_box.load();
        Paint(mem, g_layout, g_painted, g_hover);
        BitBlt(dc, 0, 0, g_layout.w, g_layout.h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bitmap);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        if (const int hover = Hit(lp); hover != g_hover)
        {
            g_hover = hover;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_hover = 0;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (const int hit = Hit(lp); hit == 1)
            Confirm("Quit clicked");
        else if (hit == 2)
            Cancel("Cancel clicked");
        return 0;
    case WM_CLOSE:
        Cancel("the box was closed");
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// About 30 times a second: the keyboard, the window following the box's state, and the close itself.
void Tick()
{
    const bool focus = GameHasFocus();
    const bool f4 = Key(VK_F4), enter = Key(VK_RETURN), escape = Key(VK_ESCAPE), backspace = Key(VK_BACK);
    if (focus)
    {
        if (const Box box = g_box.load(); box == Box::Closed)
        {
            if (f4 && !g_f4 && !Key(VK_MENU) && Enabled()) // (Alt+F4 closes the game at once, as before)
                Open("F4");
        }
        else if (box == Box::Open)
        {
            if (enter && !g_enter)
                Confirm("Enter");
            else if (escape && !g_escape)
                Cancel("Escape");
            else if (backspace && !g_backspace)
                Cancel("Backspace");
            else if (f4 && !g_f4)
                Cancel("F4");
        }
    }
    g_f4 = f4, g_enter = enter, g_escape = escape, g_backspace = backspace;

    // The player went to another program with the box up: back to the game, so no later button answers a box
    // nobody is looking at. (Opened while the game was in the background, it waits: a pad works there too.)
    if (g_box.load() != Box::Open)
        g_hadFocus = false;
    else if (focus)
        g_hadFocus = true;
    else if (g_hadFocus)
        Cancel("the game lost focus");

    const Box box = g_box.load();
    if (box == Box::Closed)
    {
        if (g_popup)
        {
            DestroyWindow(g_popup);
            g_popup = nullptr;
            g_hover = 0;
        }
        return;
    }
    HWND game = GameWindow();
    Layout layout;
    const RECT at = Place(game, layout);
    if (!g_popup)
    {
        g_layout = layout;
        g_placed = at;
        g_popup = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | (game ? 0 : WS_EX_TOPMOST), kClass, L"Quit", WS_POPUP, at.left, at.top,
            layout.w, layout.h, game, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (g_popup)
            ShowWindow(g_popup, SW_SHOWNOACTIVATE);
        else
            LOG_ONCE("quit: the box's window could not be made (error %lu): Enter or A still quits, Escape or B cancels", GetLastError());
    }
    else if (!EqualRect(&at, &g_placed)) // the game's window moved or changed size
    {
        g_layout = layout;
        g_placed = at;
        SetWindowPos(g_popup, nullptr, at.left, at.top, layout.w, layout.h, SWP_NOACTIVATE | SWP_NOZORDER);
        InvalidateRect(g_popup, nullptr, FALSE);
    }
    if (g_popup && box != g_painted)
        InvalidateRect(g_popup, nullptr, FALSE);

    if (box == Box::Quitting)
    {
        if (!g_closePosted)
        {
            g_closePosted = true;
            if (game)
                PostMessageW(game, WM_CLOSE, 0, 0); // what the close button does: ReGPU's window ends the process
        }
        uint64_t since;
        {
            std::lock_guard lock(g_mutex);
            since = g_changedAt;
        }
        if (!game || GetTickCount64() - since > kExitMs)
        {
            Log("quit: the game's window did not close, exiting");
            LogFlush();
            std::_Exit(0);
        }
    }
}

void Thread()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    SetTimer(nullptr, 0, 33, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (msg.message == WM_TIMER && !msg.hwnd)
            Tick();
        else
            DispatchMessageW(&msg);
    }
}
}
