// Checks the Windows backend against the real system. Run it with nothing important in front:
// it presses F23 and F24, which programs ignore, moves the pointer and puts it back, and types and
// clicks only inside its own small window, after checking that the window is in front.
#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../native/blood_input.h"

static int failures, skips;

#define CHECK(what, condition) do { \
    if (condition) { printf("ok    %s\n", what); } \
    else { printf("FAIL  %s (line %d)\n", what, __LINE__); failures++; } \
} while (0)

static void pump(DWORD ms) {
    ULONGLONG end = GetTickCount64() + ms;
    MSG message;
    do {
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(5);
    } while (GetTickCount64() < end);
}

static bool wait_event(uint32_t kind, uint32_t code, BloodInputEvent *found) {
    ULONGLONG end = GetTickCount64() + 2000;
    while (GetTickCount64() < end) {
        if (blood_input_listen_next(found, 100) == BLOOD_INPUT_OK && found->kind == kind && found->code == code) return true;
    }
    return false;
}

static void check_keyboard(void) {
    BloodInputEvent event;
    CHECK("next before start says not listening", blood_input_listen_next(&event, 0) == BLOOD_INPUT_NOT_RUNNING);
    CHECK("bad watch refused", blood_input_listen_start(0) == BLOOD_INPUT_INVALID);
    for (int round = 0; round < 3; round++) {
        CHECK("start listening", blood_input_listen_start(3) == BLOOD_INPUT_OK);
        CHECK("second start refused", blood_input_listen_start(3) == BLOOD_INPUT_ALREADY_RUNNING);
        CHECK("press F24", blood_input_key(VK_F24, 1) == BLOOD_INPUT_OK);
        CHECK("F24 heard", wait_event(BLOOD_INPUT_KEY_DOWN, VK_F24, &event));
        CHECK("marked as sent by a program", event.flags == BLOOD_INPUT_FLAG_INJECTED);
        CHECK("F24 is down", blood_input_key_is_down(VK_F24) == 1);
        CHECK("press F24 again", blood_input_key(VK_F24, 1) == BLOOD_INPUT_OK);
        CHECK("second press heard", wait_event(BLOOD_INPUT_KEY_DOWN, VK_F24, &event));
        CHECK("marked as a repeat", (event.flags & BLOOD_INPUT_FLAG_REPEAT) != 0);
        CHECK("release F24", blood_input_key(VK_F24, 0) == BLOOD_INPUT_OK);
        CHECK("release heard", wait_event(BLOOD_INPUT_KEY_UP, VK_F24, &event));
        CHECK("F24 is up", blood_input_key_is_down(VK_F24) == 0);
        CHECK("nothing dropped", blood_input_listen_dropped() == 0);
        CHECK("stop", blood_input_listen_stop() == BLOOD_INPUT_OK);
        CHECK("second stop says not listening", blood_input_listen_stop() == BLOOD_INPUT_NOT_RUNNING);
    }
    CHECK("bad key refused", blood_input_key(0, 1) == BLOOD_INPUT_INVALID && blood_input_key(1, 1) == BLOOD_INPUT_INVALID
        && blood_input_key(VK_PACKET, 1) == BLOOD_INPUT_INVALID && blood_input_key(0x141, 1) == BLOOD_INPUT_INVALID);
}

static DWORD WINAPI stop_soon(LPVOID unused) {
    (void)unused;
    Sleep(100);
    blood_input_listen_stop();
    return 0;
}

static void check_stop_wakes(void) {
    BloodInputEvent event;
    int32_t status;
    CHECK("start again", blood_input_listen_start(1) == BLOOD_INPUT_OK);
    HANDLE thread = CreateThread(NULL, 0, stop_soon, NULL, 0, NULL);
    ULONGLONG begin = GetTickCount64();
    do { status = blood_input_listen_next(&event, 5000); } while (status == BLOOD_INPUT_OK);
    CHECK("stop wakes a waiting next", status == BLOOD_INPUT_NOT_RUNNING && GetTickCount64() - begin < 2000);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}

static void check_hotkeys(void) {
    uint32_t id = 0;
    CHECK("no hotkeys yet", blood_input_hotkey_next(&id, 0) == BLOOD_INPUT_NOT_RUNNING);
    CHECK("add F23", blood_input_hotkey_add(1, 0, VK_F23) == BLOOD_INPUT_OK);
    CHECK("same keys again refused", blood_input_hotkey_add(2, 0, VK_F23) == BLOOD_INPUT_HOTKEY_TAKEN);
    CHECK("add Ctrl+F23", blood_input_hotkey_add(3, MOD_CONTROL, VK_F23) == BLOOD_INPUT_OK);
    blood_input_key(VK_F23, 1);
    blood_input_key(VK_F23, 0);
    CHECK("F23 fires", blood_input_hotkey_next(&id, 2000) == BLOOD_INPUT_OK && id == 1);
    blood_input_key(VK_CONTROL, 1);
    blood_input_key(VK_F23, 1);
    blood_input_key(VK_F23, 0);
    blood_input_key(VK_CONTROL, 0);
    CHECK("Ctrl+F23 fires", blood_input_hotkey_next(&id, 2000) == BLOOD_INPUT_OK && id == 3);
    CHECK("remove F23", blood_input_hotkey_remove(1) == BLOOD_INPUT_OK);
    CHECK("remove it twice refused", blood_input_hotkey_remove(1) == BLOOD_INPUT_INVALID);
    blood_input_key(VK_F23, 1);
    blood_input_key(VK_F23, 0);
    CHECK("removed hotkey is silent", blood_input_hotkey_next(&id, 200) == BLOOD_INPUT_TIMEOUT);
    CHECK("stop hotkeys", blood_input_hotkey_stop() == BLOOD_INPUT_OK);
    CHECK("add after stop", blood_input_hotkey_add(1, 0, VK_F23) == BLOOD_INPUT_OK);
    CHECK("stop again", blood_input_hotkey_stop() == BLOOD_INPUT_OK);
}

static void check_pointer(void) {
    BloodInputRect screen, home, at;
    CHECK("screen size", blood_input_screen(&screen) == BLOOD_INPUT_OK);
    printf("      desktop %dx%d at %d,%d\n", (int)screen.width, (int)screen.height, (int)screen.x, (int)screen.y);
    if (blood_input_mouse_position(&home) != BLOOD_INPUT_OK) {
        printf("skip  pointer position is unavailable\n");
        skips++;
        return;
    }
    int wrong = 0;
    for (int i = 0; i < 200; i++) {
        // Well inside the first monitor, so gaps between monitors can't matter.
        int32_t x = 100 + (i * 37) % (GetSystemMetrics(SM_CXSCREEN) - 200);
        int32_t y = 100 + (i * 53) % (GetSystemMetrics(SM_CYSCREEN) - 200);
        blood_input_mouse_move_to(x, y);
        blood_input_mouse_position(&at);
        if (at.x != x || at.y != y) wrong++;
    }
    printf("      %d of 200 moves missed\n", wrong);
    CHECK("pointer lands on the exact pixel", wrong <= 2); // a hand on the mouse can spoil a few
    blood_input_mouse_move_to(300, 300);
    blood_input_mouse_move_by(-7, 11);
    blood_input_mouse_position(&at);
    CHECK("relative move is exact", at.x == 293 && at.y == 311);
    blood_input_mouse_move_to(home.x, home.y);
}

// Needs -DBLOOD_INPUT_TEST_REMAP, which lets rules act on sent keys; nothing can fake a physical press.
static void check_remap(void) {
#ifdef BLOOD_INPUT_TEST_REMAP
    BloodInputEvent event;
    CHECK("listen for remaps", blood_input_listen_start(1) == BLOOD_INPUT_OK);
    CHECK("swap F23 and F24", blood_input_remap_set(VK_F23, VK_F24) == BLOOD_INPUT_OK
        && blood_input_remap_set(VK_F24, VK_F23) == BLOOD_INPUT_OK);
    blood_input_key(VK_F23, 1);
    CHECK("F23 became F24", blood_input_listen_next(&event, 2000) == BLOOD_INPUT_OK && event.kind == BLOOD_INPUT_KEY_DOWN && event.code == VK_F24);
    CHECK("remove the rule while held", blood_input_remap_remove(VK_F23) == BLOOD_INPUT_OK);
    blood_input_key(VK_F23, 0);
    CHECK("the release still matches the press", blood_input_listen_next(&event, 2000) == BLOOD_INPUT_OK && event.kind == BLOOD_INPUT_KEY_UP && event.code == VK_F24);
    CHECK("block F22", blood_input_remap_set(VK_F22, 0) == BLOOD_INPUT_OK);
    blood_input_key(VK_F22, 1);
    blood_input_key(VK_F22, 0);
    CHECK("F22 does nothing", blood_input_listen_next(&event, 200) == BLOOD_INPUT_TIMEOUT);
    blood_input_key(VK_F24, 1);
    CHECK("F24 became F23", blood_input_listen_next(&event, 2000) == BLOOD_INPUT_OK && event.code == VK_F23);
    CHECK("stop while held", blood_input_remap_stop() == BLOOD_INPUT_OK);
    CHECK("stopping let F23 go", blood_input_listen_next(&event, 2000) == BLOOD_INPUT_OK && event.kind == BLOOD_INPUT_KEY_UP && event.code == VK_F23);
    blood_input_key(VK_F24, 0);
    CHECK("keys are normal again", blood_input_listen_next(&event, 2000) == BLOOD_INPUT_OK && event.code == VK_F24);
    CHECK("bad rule refused", blood_input_remap_set(0, VK_F24) == BLOOD_INPUT_INVALID);
    blood_input_listen_stop();
#else
    printf("skip  remapping: build with -DBLOOD_INPUT_TEST_REMAP\n");
    skips++;
#endif
}

static int clicks, wheel;

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_LBUTTONDOWN) clicks++;
    if (message == WM_MOUSEWHEEL) wheel += GET_WHEEL_DELTA_WPARAM(w);
    return DefWindowProcW(window, message, w, l);
}

static void check_window(void) {
    WNDCLASSW class = {0};
    class.lpfnWndProc = window_proc;
    class.hInstance = GetModuleHandleW(NULL);
    class.lpszClassName = L"BloodInputLiveTest";
    RegisterClassW(&class);
    HWND window = CreateWindowExW(WS_EX_TOPMOST, class.lpszClassName, L"blood-input test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        200, 200, 420, 240, NULL, NULL, class.hInstance, NULL);
    HWND edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 0, 0, 400, 90, window, NULL, class.hInstance, NULL);
    SetForegroundWindow(window);
    SetFocus(edit);
    pump(300);
    if (GetForegroundWindow() != window) {
        printf("skip  typing and clicking: Windows kept another program in front\n");
        skips++;
        DestroyWindow(window);
        return;
    }
    const char *text = "Hi, \xC3\xA9\xE2\x82\xAC \xF0\x9F\x98\x80\n\xE6\x97\xA5\xE6\x9C\xAC";
    CHECK("type text", blood_input_text((const uint8_t *)text, strlen(text)) == BLOOD_INPUT_OK);
    pump(300);
    wchar_t got[64] = {0};
    GetWindowTextW(edit, got, 64);
    CHECK("window received it exactly", wcscmp(got, L"Hi, \u00E9\u20AC \U0001F600\r\n\u65E5\u672C") == 0);
    CHECK("invalid UTF-8 refused", blood_input_text((const uint8_t *)"\xFF", 1) == BLOOD_INPUT_INVALID);

    BloodInputRect home;
    blood_input_mouse_position(&home);
    POINT target = {200, 150};
    ClientToScreen(window, &target);
    blood_input_mouse_move_to(target.x, target.y);
    pump(100);
    if (WindowFromPoint(target) == window && GetForegroundWindow() == window) {
        SetFocus(window);
        CHECK("click", blood_input_mouse_button(1, 1) == BLOOD_INPUT_OK && blood_input_mouse_button(1, 0) == BLOOD_INPUT_OK);
        CHECK("scroll", blood_input_mouse_scroll(0, -240) == BLOOD_INPUT_OK);
        pump(300);
        CHECK("window was clicked once", clicks == 1);
        CHECK("window was scrolled down two notches", wheel == -240);
    } else {
        printf("skip  clicking: the test window is covered\n");
        skips++;
    }
    CHECK("bad button refused", blood_input_mouse_button(6, 1) == BLOOD_INPUT_INVALID);
    blood_input_mouse_move_to(home.x, home.y);
    DestroyWindow(window);
}

int main(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    check_keyboard();
    check_stop_wakes();
    check_hotkeys();
    check_remap();
    check_pointer();
    check_window();
    printf("%s: %d failed, %d skipped\n", failures ? "FAILED" : "PASSED", failures, skips);
    return failures != 0;
}
