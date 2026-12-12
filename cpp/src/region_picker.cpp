#include "region_picker.hpp"
#include "version.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace hd2 {

namespace {

struct PickerState {
    int vx = 0, vy = 0, vw = 0, vh = 0;
    HDC mem_orig = nullptr;
    HBITMAP bmp_orig = nullptr;
    HGDIOBJ old_orig = nullptr;
    HDC mem_dim = nullptr;
    HBITMAP bmp_dim = nullptr;
    HGDIOBJ old_dim = nullptr;
    HDC mem_back = nullptr;
    HBITMAP bmp_back = nullptr;
    HGDIOBJ old_back = nullptr;

    bool dragging = false;
    POINT start_pt{0, 0};
    POINT cur_pt{0, 0};
    bool confirmed = false;
    bool cancelled = false;
    Box result{};
};

RECT make_norm_rect(POINT a, POINT b) {
    RECT r;
    r.left = std::min(a.x, b.x);
    r.top = std::min(a.y, b.y);
    r.right = std::max(a.x, b.x);
    r.bottom = std::max(a.y, b.y);
    return r;
}

void paint_overlay(HWND hwnd, PickerState* st) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    if (!st || !st->mem_back || !st->mem_dim || !st->mem_orig) {
        EndPaint(hwnd, &ps);
        return;
    }

    // 1. Copy dimmed frozen desktop to backbuffer
    BitBlt(st->mem_back, 0, 0, st->vw, st->vh, st->mem_dim, 0, 0, SRCCOPY);

    // 2. If dragging, reveal bright original image inside selection + cyan border
    if (st->dragging) {
        RECT r = make_norm_rect(st->start_pt, st->cur_pt);
        int rw = r.right - r.left;
        int rh = r.bottom - r.top;
        if (rw > 0 && rh > 0) {
            BitBlt(st->mem_back, r.left, r.top, rw, rh, st->mem_orig, r.left, r.top, SRCCOPY);
            HPEN pen = CreatePen(PS_SOLID, 2, RGB(56, 189, 248));
            HGDIOBJ old_pen = SelectObject(st->mem_back, pen);
            HGDIOBJ old_brush = SelectObject(st->mem_back, GetStockObject(NULL_BRUSH));
            Rectangle(st->mem_back, r.left, r.top, r.right, r.bottom);
            SelectObject(st->mem_back, old_brush);
            SelectObject(st->mem_back, old_pen);
            DeleteObject(pen);

            // Coordinate/size pill near selection
            wchar_t info[128];
            std::swprintf(info, 128, L" %d, %d  (%d x %d) ",
                          r.left + st->vx, r.top + st->vy, rw, rh);
            int ty = (r.top >= 32) ? (r.top - 28) : (r.bottom + 6);
            int tx = r.left;
            SetBkMode(st->mem_back, OPAQUE);
            SetBkColor(st->mem_back, RGB(20, 24, 30));
            SetTextColor(st->mem_back, RGB(240, 246, 255));
            TextOutW(st->mem_back, tx, ty, info, (int)wcslen(info));
        }
    }

    // 3. Top instruction banner on primary monitor
    const wchar_t* hint = L"  拖动鼠标左键框选血条区域  |  松开确认  |  右键或 ESC 取消  ";
    SetBkMode(st->mem_back, OPAQUE);
    SetBkColor(st->mem_back, RGB(18, 22, 28));
    SetTextColor(st->mem_back, RGB(255, 255, 255));
    int hx = std::max(20, -st->vx + 36);
    int hy = std::max(20, -st->vy + 24);
    TextOutW(st->mem_back, hx, hy, hint, (int)wcslen(hint));

    BitBlt(hdc, 0, 0, st->vw, st->vh, st->mem_back, 0, 0, SRCCOPY);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK PickerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<PickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_SETCURSOR:
            SetCursor(LoadCursor(nullptr, IDC_CROSS));
            return TRUE;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE && st) {
                st->cancelled = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_RBUTTONDOWN:
            if (st) {
                st->cancelled = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_LBUTTONDOWN:
            if (st) {
                SetCapture(hwnd);
                st->dragging = true;
                st->start_pt.x = (int)(short)LOWORD(lParam);
                st->start_pt.y = (int)(short)HIWORD(lParam);
                st->cur_pt = st->start_pt;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_MOUSEMOVE:
            if (st && st->dragging) {
                st->cur_pt.x = (int)(short)LOWORD(lParam);
                st->cur_pt.y = (int)(short)HIWORD(lParam);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (st && st->dragging) {
                ReleaseCapture();
                st->dragging = false;
                st->cur_pt.x = (int)(short)LOWORD(lParam);
                st->cur_pt.y = (int)(short)HIWORD(lParam);
                RECT r = make_norm_rect(st->start_pt, st->cur_pt);
                int rw = r.right - r.left;
                int rh = r.bottom - r.top;
                if (rw >= 4 && rh >= 4) {
                    st->result = Box{r.left + st->vx, r.top + st->vy, rw, rh};
                    st->confirmed = true;
                } else {
                    st->cancelled = true;
                }
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
        case WM_KILLFOCUS:
            if (st && !st->confirmed && !st->cancelled) {
                if (st->dragging) {
                    st->dragging = false;
                    ReleaseCapture();
                }
                st->cancelled = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_PAINT:
            paint_overlay(hwnd, st);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool create_dimmed_copy(HDC screen_dc, HBITMAP src_bmp, int w, int h,
                        HDC& out_dc, HBITMAP& out_bmp, HGDIOBJ& out_old) {
    out_dc = CreateCompatibleDC(screen_dc);
    if (!out_dc) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    out_bmp = CreateDIBSection(out_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!out_bmp || !bits) return false;
    out_old = SelectObject(out_dc, out_bmp);

    // Per Win32 GetDIBits contract, src_bmp must NOT be selected into any DC here.
    if (!GetDIBits(out_dc, src_bmp, 0, (UINT)h, bits, &bi, DIB_RGB_COLORS)) {
        return false;
    }
    // Darken by ~50% so the selected bright region pops like a screenshot tool
    uint8_t* p = static_cast<uint8_t*>(bits);
    size_t total = (size_t)w * (size_t)h * 4;
    for (size_t i = 0; i < total; i += 4) {
        p[i + 0] = (uint8_t)(p[i + 0] >> 1);
        p[i + 1] = (uint8_t)(p[i + 1] >> 1);
        p[i + 2] = (uint8_t)(p[i + 2] >> 1);
    }
    return true;
}

} // namespace

bool pick_screen_region_interactive(Box& out_box) {
    PickerState st{};
    st.vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    st.vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    st.vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    st.vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (st.vw <= 0 || st.vh <= 0) return false;

    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) return false;

    st.mem_orig = CreateCompatibleDC(screen_dc);
    st.bmp_orig = CreateCompatibleBitmap(screen_dc, st.vw, st.vh);
    st.mem_back = CreateCompatibleDC(screen_dc);
    st.bmp_back = CreateCompatibleBitmap(screen_dc, st.vw, st.vh);

    bool ok = st.mem_orig && st.bmp_orig && st.mem_back && st.bmp_back;
    if (ok) {
        st.old_orig = SelectObject(st.mem_orig, st.bmp_orig);
        st.old_back = SelectObject(st.mem_back, st.bmp_back);
        BitBlt(st.mem_orig, 0, 0, st.vw, st.vh, screen_dc, st.vx, st.vy, SRCCOPY);
        // Deselect bmp_orig before passing it to GetDIBits (Win32 requirement)
        SelectObject(st.mem_orig, st.old_orig);
        st.old_orig = nullptr;
        ok = create_dimmed_copy(screen_dc, st.bmp_orig, st.vw, st.vh, st.mem_dim, st.bmp_dim, st.old_dim);
        if (ok) {
            st.old_orig = SelectObject(st.mem_orig, st.bmp_orig);
        }
    }
    ReleaseDC(nullptr, screen_dc);

    if (ok) {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        const wchar_t* cls_name = L"HD2DGLABRegionPickerOverlay";
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PickerWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursor(nullptr, IDC_CROSS);
        wc.lpszClassName = cls_name;
        RegisterClassExW(&wc);

        HWND hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            cls_name, L"选择血条区域",
            WS_POPUP | WS_VISIBLE,
            st.vx, st.vy, st.vw, st.vh,
            nullptr, nullptr, hInst, nullptr);
        if (hwnd) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
            ShowWindow(hwnd, SW_SHOW);
            SetForegroundWindow(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);

            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        UnregisterClassW(cls_name, hInst);
    }

    // Restore original GDI objects BEFORE deleting bitmaps and DCs to prevent GDI leaks
    if (st.mem_dim && st.old_dim) SelectObject(st.mem_dim, st.old_dim);
    if (st.bmp_dim) DeleteObject(st.bmp_dim);
    if (st.mem_dim) DeleteDC(st.mem_dim);

    if (st.mem_back && st.old_back) SelectObject(st.mem_back, st.old_back);
    if (st.bmp_back) DeleteObject(st.bmp_back);
    if (st.mem_back) DeleteDC(st.mem_back);

    if (st.mem_orig && st.old_orig) SelectObject(st.mem_orig, st.old_orig);
    if (st.bmp_orig) DeleteObject(st.bmp_orig);
    if (st.mem_orig) DeleteDC(st.mem_orig);

    if (st.confirmed && st.result.is_valid()) {
        out_box = st.result;
        return true;
    }
    return false;
}

} // namespace hd2
