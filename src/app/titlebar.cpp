/* SPDX-License-Identifier: MIT */
#include "titlebar.h"
#include "theme.h"

#include "imgui.h"
#include "imgui_internal.h" /* BeginViewportSideBar, FindHoveredWindowEx */

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <windowsx.h>
#  include <dwmapi.h>
#  include <shellapi.h>

/* Names that older SDKs lack. */
enum { ATTR_DARK_MODE = 20, ATTR_CORNERS = 33, ATTR_BORDER_COLOUR = 34, CORNERS_ROUND = 2 };

/* Buttons from left to right, named by what Windows calls those places. */
static const int BUTTONS[3] = { HTMINBUTTON, HTMAXBUTTON, HTCLOSE };

/* The strip as last drawn, in pixels of the window. */
static struct {
    SDL_Window *win;
    HWND hwnd;    /* NULL: the system draws the title bar */
    WNDPROC next; /* SDL's */
    Uint32 wake;  /* event that asks for another frame */
    float height, menus_end, buttons, button_w;
    int edge;           /* how far in the window can be taken by its border */
    int hover, pressed; /* one of BUTTONS, or 0 */
} bar;

static bool is_button(WPARAM place) { return place == HTMINBUTTON || place == HTMAXBUTTON || place == HTCLOSE; }

static void set_state(int hover, int pressed) {
    if (hover == bar.hover && pressed == bar.pressed) return;
    bar.hover = hover;
    bar.pressed = pressed;
    SDL_Event e;
    SDL_zero(e);
    e.type = bar.wake;
    SDL_PushEvent(&e);
}

/* What a spot of the window stands for. */
static LRESULT place_at(POINT p) {
    RECT r;
    GetClientRect(bar.hwnd, &r);
    if (p.x < 0 || p.y < 0 || p.x >= r.right || p.y >= r.bottom) return HTNOWHERE;
    if (!IsZoomed(bar.hwnd)) {
        const int e = bar.edge, c = e * 2; /* corners reach further along the sides */
        if (p.x < e || p.y < e || p.x >= r.right - e || p.y >= r.bottom - e) {
            const bool left = p.x < c, right = p.x >= r.right - c, top = p.y < c, low = p.y >= r.bottom - c;
            if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (low) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            return left ? HTLEFT : HTRIGHT;
        }
    }
    const float x = (float)p.x, y = (float)p.y;
    if (y >= bar.height) return HTCLIENT;
    /* These work whatever else is open, as the system's own would. */
    if (x >= bar.buttons) return BUTTONS[SDL_clamp((int)((x - bar.buttons) / bar.button_w), 0, 2)];
    if (x < bar.menus_end || !ImGui::GetCurrentContext()) return HTCLIENT;
    /* A click beside an open menu closes it. A dialog does not keep the window from moving. */
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
        !ImGui::GetTopMostPopupModal())
        return HTCLIENT;
    ImGuiWindow *over = NULL; /* panels can be dragged on top of the strip */
    ImGui::FindHoveredWindowEx(ImVec2(x, y), true, &over, NULL);
    return over && !(over->Flags & ImGuiWindowFlags_MenuBar) ? HTCLIENT : HTCAPTION;
}

static void press(WPARAM place) {
    const WPARAM what = place == HTMINBUTTON ? SC_MINIMIZE
                        : place == HTCLOSE   ? SC_CLOSE
                        : IsZoomed(bar.hwnd) ? SC_RESTORE
                                             : SC_MAXIMIZE;
    PostMessageW(bar.hwnd, WM_SYSCOMMAND, what, 0);
}

/* A maximized window that covers the whole screen would keep a taskbar that
 * hides itself from coming back, so leave it a sliver. */
static void spare_hidden_taskbar(RECT *r) {
    MONITORINFO m;
    SDL_zero(m);
    m.cbSize = sizeof m;
    if (!GetMonitorInfoW(MonitorFromRect(r, MONITOR_DEFAULTTONEAREST), &m)) return;
    for (UINT side = ABE_LEFT; side <= ABE_BOTTOM; side++) {
        APPBARDATA d;
        SDL_zero(d);
        d.cbSize = sizeof d;
        d.uEdge = side;
        d.rc = m.rcMonitor;
        if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &d)) continue;
        if (side == ABE_LEFT)
            r->left = SDL_max(r->left, m.rcMonitor.left + 2);
        else if (side == ABE_TOP)
            r->top = SDL_max(r->top, m.rcMonitor.top + 2);
        else if (side == ABE_RIGHT)
            r->right = SDL_min(r->right, m.rcMonitor.right - 2);
        else
            r->bottom = SDL_min(r->bottom, m.rcMonitor.bottom - 2);
    }
}

/* Restore, move, size and so on, as a right click on any title bar gives. */
static void window_menu(int x, int y) {
    const HMENU menu = GetSystemMenu(bar.hwnd, FALSE);
    if (!menu) return;
    const bool big = IsZoomed(bar.hwnd) != 0;
    const struct {
        UINT item;
        bool on;
    } ITEMS[] = {
        { SC_RESTORE, big }, { SC_MOVE, !big }, { SC_SIZE, !big }, { SC_MINIMIZE, true }, { SC_MAXIMIZE, !big }
    };
    for (const auto &i : ITEMS) EnableMenuItem(menu, i.item, MF_BYCOMMAND | (i.on ? MF_ENABLED : MF_GRAYED));
    SetMenuDefaultItem(menu, big ? SC_RESTORE : SC_MAXIMIZE, FALSE);
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const int chosen = TrackPopupMenu(menu, align | TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, bar.hwnd, NULL);
    if (chosen) PostMessageW(bar.hwnd, WM_SYSCOMMAND, (WPARAM)chosen, 0);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &p);
        return place_at(p);
    }
    case WM_NCCALCSIZE: {
        const LRESULT res = CallWindowProcW(bar.next, hwnd, msg, wp, lp);
        if (wp && IsZoomed(hwnd)) spare_hidden_taskbar(&((NCCALCSIZE_PARAMS *)lp)->rgrc[0]);
        return res;
    }
    case WM_NCMOUSEMOVE: {
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE | TME_NONCLIENT, hwnd, 0 };
        TrackMouseEvent(&t);
        set_state(is_button(wp) ? (int)wp : 0, GetKeyState(VK_LBUTTON) < 0 ? bar.pressed : 0);
        if (is_button(wp)) return 0;
        break;
    }
    case WM_NCMOUSELEAVE: set_state(0, bar.pressed); break;
    /* Left to itself, Windows would draw buttons of its own here. */
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (!is_button(wp)) break;
        set_state((int)wp, (int)wp);
        return 0;
    case WM_NCLBUTTONUP: {
        if (!is_button(wp)) break;
        const bool hit = bar.pressed == (int)wp;
        set_state(0, 0);
        if (hit) press(wp);
        return 0;
    }
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP:
        if (wp != HTCAPTION && !is_button(wp)) break;
        if (msg == WM_NCRBUTTONUP && wp == HTCAPTION) window_menu(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    default: break;
    }
    return CallWindowProcW(bar.next, hwnd, msg, wp, lp);
}

void titlebar_init(SDL_Window *win) {
    const HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                                                   NULL);
    const Uint32 wake = SDL_RegisterEvents(1);
    if (!hwnd || !wake || !SDL_SetWindowBordered(win, false)) return;
    bar.win = win;
    bar.wake = wake;
    bar.hwnd = hwnd;
    bar.next = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)window_proc);

    /* Keep the shadow, and on Windows 11 the round corners and a border in our
     * colour. Older versions refuse what they do not know. */
    const MARGINS sliver = { 0, 0, 1, 0 };
    DwmExtendFrameIntoClientArea(hwnd, &sliver);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, ATTR_DARK_MODE, &dark, sizeof dark);
    const DWORD corners = CORNERS_ROUND;
    DwmSetWindowAttribute(hwnd, ATTR_CORNERS, &corners, sizeof corners);
    const COLORREF border = theme_backdrop() & 0xffffff; /* the same order of colours */
    DwmSetWindowAttribute(hwnd, ATTR_BORDER_COLOUR, &border, sizeof border);
}

bool titlebar_begin(void) {
    if (!bar.hwnd) return ImGui::BeginMainMenuBar();
    /* What BeginMainMenuBar does, but higher and with the menus in the middle. */
    const float line = ImGui::GetFrameHeight(), pad = SDL_floorf(ImGui::GetFontSize() * 0.45f);
    ImGuiContext &g = *ImGui::GetCurrentContext();
    bar.height = line + pad * 2;
    bar.edge = SDL_max(4, (int)theme_gap());
    g.NextWindowData.MenuBarOffsetMinVal = ImVec2(0, pad);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg)); /* below the menus */
    const bool open = ImGui::BeginViewportSideBar("##MainMenuBar", ImGui::GetMainViewport(), ImGuiDir_Up, bar.height,
                                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                                                      ImGuiWindowFlags_MenuBar);
    ImGui::PopStyleColor();
    g.NextWindowData.MenuBarOffsetMinVal = ImVec2(0, 0);
    if (!open) {
        ImGui::End();
        return false;
    }
    ImGui::BeginMenuBar();
    return true;
}

static void draw_button(ImDrawList *dl, int place, ImVec2 a, ImVec2 b, float em, bool focus) {
    const bool on = bar.hover == place && (!bar.pressed || bar.pressed == place), down = on && bar.pressed == place;
    if (on) {
        const float in = SDL_roundf(em * 0.25f);
        const ImU32 back = place == HTCLOSE ? (down ? IM_COL32(158, 44, 52, 255) : IM_COL32(205, 58, 67, 255))
                                            : ImGui::GetColorU32(down ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered);
        dl->AddRectFilled(ImVec2(a.x + 1, a.y + in), ImVec2(b.x - 1, b.y - in), back, ImGui::GetStyle().FrameRounding);
    }
    const ImU32 ink = ImGui::GetColorU32(on || focus ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const float line = SDL_max(1.0f, SDL_roundf(em / 14)), r = SDL_roundf(em * 0.32f), round = em * 0.12f;
    const ImVec2 c(SDL_floorf((a.x + b.x) * 0.5f), SDL_floorf((a.y + b.y) * 0.5f));
    if (place == HTMINBUTTON)
        dl->AddRectFilled(ImVec2(c.x - r, c.y), ImVec2(c.x + r, c.y + line), ink);
    else if (place == HTCLOSE) {
        dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ink, line);
        dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x - r, c.y + r), ink, line);
    } else if (!IsZoomed(bar.hwnd))
        dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ink, round, line);
    else { /* two sheets, one behind the other */
        const float d = SDL_max(2.0f, SDL_roundf(r * 0.45f));
        dl->AddRect(ImVec2(c.x - r, c.y - r + d), ImVec2(c.x + r - d, c.y + r), ink, round, line);
        dl->AddLine(ImVec2(c.x - r + d, c.y - r), ImVec2(c.x + r, c.y - r), ink, line);
        dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r, c.y + r - d), ink, line);
    }
}

void titlebar_end(void) {
    if (!bar.hwnd) {
        ImGui::EndMainMenuBar();
        return;
    }
    const float em = ImGui::GetFontSize(), right = ImGui::GetWindowWidth();
    const bool focus = (SDL_GetWindowFlags(bar.win) & SDL_WINDOW_INPUT_FOCUS) != 0;
    bar.menus_end = ImGui::GetCursorScreenPos().x;
    bar.button_w = SDL_roundf(em * 2.8f);
    bar.buttons = right - bar.button_w * 3 - (IsZoomed(bar.hwnd) ? 0 : SDL_roundf(em * 0.25f));

    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImVec2(0, 0), ImVec2(right, bar.height));
    for (int i = 0; i < 3; i++) {
        const float x = bar.buttons + bar.button_w * (float)i;
        draw_button(dl, BUTTONS[i], ImVec2(x, 0), ImVec2(x + bar.button_w, bar.height), em, focus);
    }
    /* The title sits in the middle of the window, or of what the menus leave. */
    const char *title = SDL_GetWindowTitle(bar.win);
    const ImVec2 size = ImGui::CalcTextSize(title);
    const float lo = bar.menus_end + em, hi = bar.buttons - em;
    if (hi - lo > em * 4) {
        const float x = SDL_roundf(SDL_max(lo, SDL_min((right - size.x) * 0.5f, hi - size.x))),
                    y = SDL_roundf((bar.height - size.y) * 0.5f);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(focus ? ImGuiCol_Text : ImGuiCol_TextDisabled));
        ImGui::RenderTextEllipsis(dl, ImVec2(x, y), ImVec2(hi, y + size.y), hi, title, NULL, &size);
        ImGui::PopStyleColor();
    }
    dl->PopClipRect();
    ImGui::EndMainMenuBar();
}

#else
void titlebar_init(SDL_Window *win) { (void)win; }
bool titlebar_begin(void) { return ImGui::BeginMainMenuBar(); }
void titlebar_end(void) { ImGui::EndMainMenuBar(); }
#endif
