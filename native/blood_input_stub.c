// Systems without a backend yet: every call reports UNSUPPORTED, so programs still build.
#include "blood_input.h"

int32_t blood_input_key(uint32_t code, uint32_t down) { (void)code; (void)down; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_text(const uint8_t *text, size_t len) { (void)text; (void)len; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_mouse_move_to(int32_t x, int32_t y) { (void)x; (void)y; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_mouse_move_by(int32_t dx, int32_t dy) { (void)dx; (void)dy; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_mouse_button(uint32_t button, uint32_t down) { (void)button; (void)down; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_mouse_scroll(int32_t delta_x, int32_t delta_y) { (void)delta_x; (void)delta_y; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_mouse_position(BloodInputRect *out) { (void)out; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_screen(BloodInputRect *out) { (void)out; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_key_is_down(uint32_t code) { (void)code; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_listen_start(uint32_t watch) { (void)watch; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_listen_next(BloodInputEvent *out, uint32_t timeout_ms) { (void)out; (void)timeout_ms; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_listen_stop(void) { return BLOOD_INPUT_UNSUPPORTED; }
uint64_t blood_input_listen_dropped(void) { return 0; }
int32_t blood_input_hotkey_add(uint32_t id, uint32_t modifiers, uint32_t code) { (void)id; (void)modifiers; (void)code; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_hotkey_remove(uint32_t id) { (void)id; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_hotkey_next(uint32_t *id, uint32_t timeout_ms) { (void)id; (void)timeout_ms; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_hotkey_stop(void) { return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_remap_set(uint32_t from, uint32_t to) { (void)from; (void)to; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_remap_remove(uint32_t from) { (void)from; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_remap_stop(void) { return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_clipboard_read(uint8_t *out, size_t cap, uint64_t *len) { (void)out; (void)cap; (void)len; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_clipboard_write(const uint8_t *text, size_t len) { (void)text; (void)len; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_active(uint64_t *id) { (void)id; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_list(uint64_t *ids, size_t cap, uint64_t *count) { (void)ids; (void)cap; (void)count; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_area(uint64_t id, BloodInputRect *out) { (void)id; (void)out; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_title(uint64_t id, uint8_t *out, size_t cap, uint64_t *len) { (void)id; (void)out; (void)cap; (void)len; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_program(uint64_t id, uint8_t *out, size_t cap, uint64_t *len) { (void)id; (void)out; (void)cap; (void)len; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_focus(uint64_t id) { (void)id; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_pixel(int32_t x, int32_t y, uint32_t *rgb) { (void)x; (void)y; (void)rgb; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_idle(uint64_t *ms) { (void)ms; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_monitors(BloodInputRect *areas, size_t cap, uint64_t *count) { (void)areas; (void)cap; (void)count; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_place(uint64_t id, int32_t x, int32_t y, int32_t width, int32_t height) { (void)id; (void)x; (void)y; (void)width; (void)height; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_minimize(uint64_t id) { (void)id; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_maximize(uint64_t id) { (void)id; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_window_close(uint64_t id) { (void)id; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_capture(int32_t x, int32_t y, int32_t width, int32_t height, uint8_t *out, size_t len) { (void)x; (void)y; (void)width; (void)height; (void)out; (void)len; return BLOOD_INPUT_UNSUPPORTED; }
