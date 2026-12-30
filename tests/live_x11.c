// Checks the Linux backend against a real X server. Use a virtual one, so your desktop isn't touched:
//   xvfb-run -a ./live
// To type the same text once, for repeating:
//   xvfb-run -a ./live text
// The window checks need a window manager and xclip:
//   xvfb-run -a sh -c "openbox & sleep 2; ./live windows"
#define _GNU_SOURCE
#include <sys/wait.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../native/blood_input.h"

enum { F23 = 0x86, F24 = 0x87, CONTROL = 0x11, KEY_A = 'A' };

static int failures;

#define CHECK(what, condition) do { \
    if (condition) { printf("ok    %s\n", what); } \
    else { printf("FAIL  %s (line %d)\n", what, __LINE__); failures++; } \
} while (0)

static bool wait_event(uint32_t kind, uint32_t code, BloodInputEvent *found) {
    for (int i = 0; i < 200; i++) {
        if (blood_input_listen_next(found, 20) == BLOOD_INPUT_OK && found->kind == kind && found->code == code) return true;
    }
    return false;
}

static void check_listening(void) {
    BloodInputEvent event;
    CHECK("next before start says not listening", blood_input_listen_next(&event, 0) == BLOOD_INPUT_NOT_RUNNING);
    for (int round = 0; round < 3; round++) {
        CHECK("start listening", blood_input_listen_start(3) == BLOOD_INPUT_OK);
        CHECK("second start refused", blood_input_listen_start(3) == BLOOD_INPUT_ALREADY_RUNNING);
        CHECK("press A", blood_input_key(KEY_A, 1) == BLOOD_INPUT_OK);
        CHECK("A heard", wait_event(BLOOD_INPUT_KEY_DOWN, KEY_A, &event));
        CHECK("marked as sent by a program", event.flags == BLOOD_INPUT_FLAG_INJECTED);
        CHECK("it types an a", event.character == 'a');
        CHECK("A is down", blood_input_key_is_down(KEY_A) == 1);
        CHECK("release A", blood_input_key(KEY_A, 0) == BLOOD_INPUT_OK);
        CHECK("release heard", wait_event(BLOOD_INPUT_KEY_UP, KEY_A, &event));
        CHECK("A is up", blood_input_key_is_down(KEY_A) == 0);
        blood_input_key(0x10, 1);
        blood_input_key(KEY_A, 1);
        CHECK("Shift makes it a capital", wait_event(BLOOD_INPUT_KEY_DOWN, KEY_A, &event) && event.character == 'A');
        blood_input_key(KEY_A, 0);
        blood_input_key(0x10, 0);
        blood_input_key(CONTROL, 1);
        blood_input_key(KEY_A, 1);
        CHECK("a shortcut types nothing", wait_event(BLOOD_INPUT_KEY_DOWN, KEY_A, &event) && event.character == 0);
        blood_input_key(KEY_A, 0);
        blood_input_key(CONTROL, 0);
        blood_input_mouse_move_to(50, 60);
        CHECK("move heard", wait_event(BLOOD_INPUT_MOVE, 0, &event) && event.x == 50 && event.y == 60);
        blood_input_mouse_button(4, 1);
        blood_input_mouse_button(4, 0);
        CHECK("back button heard", wait_event(BLOOD_INPUT_BUTTON_DOWN, 4, &event));
        blood_input_mouse_scroll(0, -120);
        CHECK("scroll heard", wait_event(BLOOD_INPUT_WHEEL, 0, &event) && event.delta == -120);
        CHECK("stop", blood_input_listen_stop() == BLOOD_INPUT_OK);
        CHECK("second stop says not listening", blood_input_listen_stop() == BLOOD_INPUT_NOT_RUNNING);
    }
    CHECK("nothing heard after stop", blood_input_listen_next(&event, 0) == BLOOD_INPUT_NOT_RUNNING);
}

static void *stop_soon(void *unused) {
    (void)unused;
    usleep(100000);
    blood_input_listen_stop();
    return NULL;
}

static void check_waiting(void) {
    BloodInputEvent event;
    pthread_t thread;
    struct timespec begin, end;
    int32_t status;
    blood_input_listen_start(1);
    clock_gettime(CLOCK_MONOTONIC, &begin);
    CHECK("next times out", blood_input_listen_next(&event, 150) == BLOOD_INPUT_TIMEOUT);
    clock_gettime(CLOCK_MONOTONIC, &end);
    double waited = (double)(end.tv_sec - begin.tv_sec) + (double)(end.tv_nsec - begin.tv_nsec) / 1e9;
    CHECK("after about the right time", waited > 0.14 && waited < 1.0);
    pthread_create(&thread, NULL, stop_soon, NULL);
    do { status = blood_input_listen_next(&event, UINT32_MAX); } while (status == BLOOD_INPUT_OK);
    pthread_join(thread, NULL);
    CHECK("stop wakes a waiting next", status == BLOOD_INPUT_NOT_RUNNING);
}

static void tap(uint32_t code) {
    blood_input_key(code, 1);
    blood_input_key(code, 0);
}

static void check_hotkeys(void) {
    uint32_t id = 0;
    CHECK("no hotkeys yet", blood_input_hotkey_next(&id, 0) == BLOOD_INPUT_NOT_RUNNING);
    CHECK("add F9", blood_input_hotkey_add(1, 0, 0x78) == BLOOD_INPUT_OK);
    CHECK("same keys again refused", blood_input_hotkey_add(2, 0, 0x78) == BLOOD_INPUT_HOTKEY_TAKEN);
    CHECK("add Ctrl+F9", blood_input_hotkey_add(3, 2, 0x78) == BLOOD_INPUT_OK);
    tap(0x78);
    CHECK("F9 fires", blood_input_hotkey_next(&id, 2000) == BLOOD_INPUT_OK && id == 1);
    blood_input_key(CONTROL, 1);
    tap(0x78);
    blood_input_key(CONTROL, 0);
    CHECK("Ctrl+F9 fires", blood_input_hotkey_next(&id, 2000) == BLOOD_INPUT_OK && id == 3);
    tap(0x90);
    tap(0x78);
    CHECK("F9 fires with Num Lock changed", blood_input_hotkey_next(&id, 2000) == BLOOD_INPUT_OK && id == 1);
    tap(0x90);
    CHECK("remove F9", blood_input_hotkey_remove(1) == BLOOD_INPUT_OK);
    CHECK("remove it twice refused", blood_input_hotkey_remove(1) == BLOOD_INPUT_INVALID);
    tap(0x78);
    CHECK("removed hotkey is silent", blood_input_hotkey_next(&id, 200) == BLOOD_INPUT_TIMEOUT);

    Display *other = XOpenDisplay(NULL);
    XGrabKey(other, XKeysymToKeycode(other, XK_F8), 0, DefaultRootWindow(other), False, GrabModeAsync, GrabModeAsync);
    XSync(other, False);
    CHECK("another program's hotkey refused", blood_input_hotkey_add(4, 0, 0x77) == BLOOD_INPUT_HOTKEY_TAKEN);
    XCloseDisplay(other);
    CHECK("stop hotkeys", blood_input_hotkey_stop() == BLOOD_INPUT_OK);
    CHECK("add after stop", blood_input_hotkey_add(1, 0, 0x78) == BLOOD_INPUT_OK);
    CHECK("stop again", blood_input_hotkey_stop() == BLOOD_INPUT_OK);
}

static void check_pointer(void) {
    BloodInputRect screen, at;
    CHECK("screen size", blood_input_screen(&screen) == BLOOD_INPUT_OK && screen.width > 200 && screen.height > 200);
    int wrong = 0;
    for (int i = 0; i < 200; i++) {
        int32_t x = (i * 37) % screen.width, y = (i * 53) % screen.height;
        blood_input_mouse_move_to(x, y);
        blood_input_mouse_position(&at);
        if (at.x != x || at.y != y) wrong++;
    }
    CHECK("pointer lands on the exact pixel", wrong == 0);
    blood_input_mouse_move_to(100, 100);
    blood_input_mouse_move_by(-7, 11);
    blood_input_mouse_position(&at);
    CHECK("relative move is exact", at.x == 93 && at.y == 111);
    blood_input_mouse_move_by(INT32_MAX, INT32_MIN);
    blood_input_mouse_position(&at);
    CHECK("moves stop at the edges", at.x == screen.width - 1 && at.y == 0);
}

static void check_text(void) {
    Display *display = XOpenDisplay(NULL);
    Window window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 300, 200, 0, 0, 0);
    XSelectInput(display, window, KeyPressMask | ButtonPressMask | ExposureMask);
    XMapWindow(display, window);
    XEvent event;
    do { XNextEvent(display, &event); } while (event.type != Expose);
    XSetInputFocus(display, window, RevertToParent, CurrentTime);
    XSync(display, False);

    const char *text = "aB! \xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\n\xE6\x97\xA5";
    const KeySym want[] = {'a', 'B', '!', ' ', 0xE9, 0x010020AC, 0x0101F600, XK_Return, 0x010065E5};
    size_t got = 0, right = 0;
    // Typing waits after unusual characters, so read events from here while a child types.
    pid_t child = fork();
    if (child == 0) _exit(blood_input_text((const uint8_t *)text, strlen(text)) != BLOOD_INPUT_OK);
    struct pollfd file = {ConnectionNumber(display), POLLIN, 0};
    while (got < 9 && (XPending(display) > 0 || poll(&file, 1, 2000) > 0)) {
        while (got < 9 && XPending(display) > 0) {
            XNextEvent(display, &event);
            if (event.type == MappingNotify) XRefreshKeyboardMapping(&event.xmapping);
            if (event.type != KeyPress) continue;
            char buffer[32];
            KeySym sym = NoSymbol;
            XLookupString(&event.xkey, buffer, sizeof buffer, &sym, NULL);
            if (IsModifierKey(sym)) continue;
            if (sym == XK_EuroSign) sym = 0x010020AC;
            if (sym == want[got]) right++;
            else printf("      character %zu, key %u at %lu: wanted %lx, got %lx\n", got, event.xkey.keycode, event.xkey.time, want[got], sym);
            got++;
        }
    }
    // Typing ends by giving back the keys it borrowed, which would spoil whatever is typed next.
    int typed = -1;
    waitpid(child, &typed, 0);
    if (got != 9) printf("      only %zu characters came\n", got);
    CHECK("typing succeeded", typed == 0);
    CHECK("window received the text exactly", got == 9 && right == 9);
    CHECK("invalid UTF-8 refused", blood_input_text((const uint8_t *)"a\xFF", 2) == BLOOD_INPUT_INVALID);

    blood_input_mouse_move_to(20, 20);
    blood_input_mouse_button(1, 1);
    blood_input_mouse_button(1, 0);
    blood_input_mouse_scroll(0, 60);
    blood_input_mouse_scroll(0, 60);
    unsigned pressed[2] = {0, 0};
    for (int i = 0; i < 2;) {
        if (XPending(display) == 0 && poll(&file, 1, 2000) <= 0) break;
        XNextEvent(display, &event);
        if (event.type == ButtonPress) pressed[i++] = event.xbutton.button;
    }
    CHECK("window was clicked, then scrolled one notch by two halves", pressed[0] == 1 && pressed[1] == 4);
    XCloseDisplay(display);
}

static void check_clipboard(void) {
    static uint8_t got[1u << 21];
    static char big[1000001];
    uint64_t len;
    CHECK("empty clipboard", blood_input_clipboard_read(got, sizeof got, &len) == BLOOD_INPUT_NOTHING);
    const char *text = "caf\xC3\xA9 \xF0\x9F\x98\x80\nline two";
    for (int i = 0; i < 2; i++) {
        CHECK("write the clipboard", blood_input_clipboard_write((const uint8_t *)text, strlen(text)) == BLOOD_INPUT_OK);
        CHECK("read it back", blood_input_clipboard_read(got, sizeof got, &len) == BLOOD_INPUT_OK && len == strlen(text) && memcmp(got, text, len) == 0);
    }
    CHECK("a small buffer learns the length", blood_input_clipboard_read(got, 2, &len) == BLOOD_INPUT_OK && len == strlen(text));
    CHECK("empty text", blood_input_clipboard_write(NULL, 0) == BLOOD_INPUT_OK && blood_input_clipboard_read(got, sizeof got, &len) == BLOOD_INPUT_OK && len == 0);
    memset(big, 'x', sizeof big - 1);
    CHECK("write 1 MB", blood_input_clipboard_write((const uint8_t *)big, sizeof big - 1) == BLOOD_INPUT_OK);
    CHECK("read 1 MB", blood_input_clipboard_read(got, sizeof got, &len) == BLOOD_INPUT_OK && len == sizeof big - 1 && memcmp(got, big, len) == 0);
}

static void check_desktop(void) {
    BloodInputRect monitors[4], area;
    uint64_t count = 0, idle = UINT64_MAX;
    uint32_t rgb = 0;
    CHECK("one monitor", blood_input_monitors(monitors, 4, &count) == BLOOD_INPUT_OK && count == 1 && monitors[0].width > 200 && monitors[1].width == monitors[0].width);
    tap(0xA0); // Shift
    usleep(300000);
    CHECK("idle time", blood_input_idle(&idle) == BLOOD_INPUT_OK && idle >= 200 && idle < 5000);
    CHECK("no active window without a window manager", blood_input_window_active(&count) == BLOOD_INPUT_NOTHING);
    CHECK("a missing window is reported", blood_input_window_area(0x7FFFFF, &area) == BLOOD_INPUT_NOTHING && blood_input_window_focus(0x7FFFFF) == BLOOD_INPUT_NOTHING);
    Display *display = XOpenDisplay(NULL);
    XColor color = {.red = 0x1212, .green = 0x3434, .blue = 0x5656};
    XAllocColor(display, DefaultColormap(display, DefaultScreen(display)), &color);
    Window window = XCreateSimpleWindow(display, DefaultRootWindow(display), 30, 40, 100, 80, 0, 0, color.pixel);
    XMapWindow(display, window);
    XSync(display, False);
    usleep(100000);
    CHECK("its color", blood_input_pixel(60, 70, &rgb) == BLOOD_INPUT_OK && rgb == 0x123456);
    static uint8_t shot[40 * 20 * 4];
    int off = 0;
    CHECK("picture of it", blood_input_capture(50, 60, 40, 20, shot, sizeof shot) == BLOOD_INPUT_OK);
    for (size_t i = 0; i < sizeof shot; i += 4) off += shot[i] != 0x12 || shot[i + 1] != 0x34 || shot[i + 2] != 0x56 || shot[i + 3] != 255;
    CHECK("every pixel is right", off == 0);
    CHECK("picture off the screen refused", blood_input_capture(-1, 0, 40, 20, shot, sizeof shot) == BLOOD_INPUT_INVALID);
    CHECK("no pixel off the screen", blood_input_pixel(-1, 0, &rgb) == BLOOD_INPUT_INVALID);
    CHECK("its area", blood_input_window_area(window, &area) == BLOOD_INPUT_OK && area.x == 30 && area.y == 40 && area.width == 100);
    XCloseDisplay(display);
}

static int check_windows(void) {
    Display *display = XOpenDisplay(NULL);
    Window made[2];
    const char *names[2] = {"first caf\xC3\xA9", "second"};
    for (int i = 0; i < 2; i++) {
        made[i] = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 200, 100, 0, 0, 0);
        XChangeProperty(display, made[i], XInternAtom(display, "_NET_WM_NAME", False), XInternAtom(display, "UTF8_STRING", False), 8,
            PropModeReplace, (const unsigned char *)names[i], (int)strlen(names[i]));
        long pid = getpid();
        XChangeProperty(display, made[i], XInternAtom(display, "_NET_WM_PID", False), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&pid, 1);
        XMapWindow(display, made[i]);
        XSync(display, False);
        usleep(500000);
    }
    uint64_t id = 0, ids[16], count = 0, len = 0;
    uint8_t text[64];
    for (int i = 0; i < 4; i++) {
        CHECK("bring a window to the front", blood_input_window_focus(made[i % 2]) == BLOOD_INPUT_OK);
        CHECK("it's the active one", blood_input_window_active(&id) == BLOOD_INPUT_OK && id == made[i % 2]);
        usleep(200000);
        CHECK("it's listed first", blood_input_window_list(ids, 16, &count) == BLOOD_INPUT_OK && count == 2 && ids[0] == made[i % 2]);
    }
    CHECK("its title", blood_input_window_title(made[0], text, sizeof text, &len) == BLOOD_INPUT_OK && len == strlen(names[0]) && memcmp(text, names[0], len) == 0);
    CHECK("its program", blood_input_window_program(made[0], text, sizeof text, &len) == BLOOD_INPUT_OK && len == 4 && memcmp(text, "live", 4) == 0);
    BloodInputRect area;
    CHECK("move and resize it", blood_input_window_place(made[0], 60, 70, 300, 200) == BLOOD_INPUT_OK);
    CHECK("its visible edges are exact", blood_input_window_area(made[0], &area) == BLOOD_INPUT_OK && area.x == 60 && area.y == 70 && area.width == 300 && area.height == 200);
    CHECK("maximize", blood_input_window_maximize(made[0]) == BLOOD_INPUT_OK);
    usleep(400000);
    CHECK("it's as wide as the screen", blood_input_window_area(made[0], &area) == BLOOD_INPUT_OK && area.width >= DisplayWidth(display, DefaultScreen(display)) - 2);
    CHECK("place it again", blood_input_window_place(made[0], 60, 70, 300, 200) == BLOOD_INPUT_OK && blood_input_window_area(made[0], &area) == BLOOD_INPUT_OK && area.width == 300);
    XWindowAttributes attributes;
    CHECK("minimize", blood_input_window_minimize(made[0]) == BLOOD_INPUT_OK);
    usleep(400000);
    CHECK("it's hidden", XGetWindowAttributes(display, made[0], &attributes) != 0 && attributes.map_state != IsViewable);
    CHECK("focus brings it back", blood_input_window_focus(made[0]) == BLOOD_INPUT_OK);
    Atom closing = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(display, made[0], &closing, 1);
    XSync(display, True);
    CHECK("ask it to close", blood_input_window_close(made[0]) == BLOOD_INPUT_OK);
    usleep(400000);
    XEvent event;
    CHECK("it was asked", XCheckTypedEvent(display, ClientMessage, &event) && (Atom)event.xclient.data.l[0] == closing);
    XCloseDisplay(display);

    // xclip hands over long text in pieces.
    static uint8_t got[1u << 23];
    CHECK("another program copies 5 MB", system("head -c 5000000 /dev/zero | tr '\\0' y | xclip -selection clipboard") == 0);
    CHECK("read it in pieces", blood_input_clipboard_read(got, sizeof got, &len) == BLOOD_INPUT_OK && len == 5000000 && got[0] == 'y' && got[len - 1] == 'y');
    CHECK("write for another program", blood_input_clipboard_write((const uint8_t *)"over", 4) == BLOOD_INPUT_OK);
    CHECK("it reads the same", system("test \"$(xclip -selection clipboard -o)\" = over") == 0);
    printf("%s: %d failed\n", failures ? "FAILED" : "PASSED", failures);
    return failures != 0;
}

int main(int count, char **words) {
    setvbuf(stdout, NULL, _IOLBF, 0); // so a hang shows how far it got
    if (count > 1 && strcmp(words[1], "windows") == 0) return check_windows();
    if (count > 1 && strcmp(words[1], "text") == 0) {
        check_text();
        return failures != 0;
    }
    check_text(); // first, because it forks before any threads or connections exist
    check_listening();
    check_waiting();
    check_hotkeys();
    check_pointer();
    check_clipboard();
    check_desktop();
    CHECK("bad key and button refused", blood_input_key(0, 1) == BLOOD_INPUT_INVALID && blood_input_mouse_button(6, 1) == BLOOD_INPUT_INVALID);
    CHECK("remapping is unsupported", blood_input_remap_set(F23, F24) == BLOOD_INPUT_UNSUPPORTED);
    printf("%s: %d failed\n", failures ? "FAILED" : "PASSED", failures);
    return failures != 0;
}
