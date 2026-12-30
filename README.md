# blood-input

Control and watch the keyboard and mouse from [Blood](https://blood-lang.org).

```rust
fn greet() needs { input.Keyboard, input.Mouse } fails { input.Error } {
    input.Mouse.move_to(400, 300)?
    input.click(.Left)?
    input.Keyboard.type_text("Hello 👋")?
    input.chord([.Control, .S])?
}
```

`needs` shows what a function can do: this one can press keys and move the mouse, but it can't see what the user types. In tests, swap in a fake and check what would have happened without touching your real cursor.

Good for macros, automation, text shortcuts, accessibility tools and testing apps.

| System | Status |
|---|---|
| Windows 10 and 11 | Works |
| Linux, macOS | Programs build, but every call fails with `Unsupported` |

Blood is pre-alpha and changes often. This version is built and tested with Blood 0.0.28.

## Install

```sh
blood pkg add github:devyo1/blood-input@v0.2.0 --name input --caps Clock --allow-ffi
```

`--caps Clock` lets it pause between actions. `--allow-ffi` lets it call the operating system through a small C file in [`native/`](native/). On Windows you also need Clang 16 or newer and the Visual Studio C++ tools, as for Blood itself.

## Use

Provide the real keyboard and mouse once, in `main`:

```rust
pub fn main() fails { input.Error } {
    provide { input.Native, input.Control } {
        greet()?
    }
}
```

| Provide | To use |
|---|---|
| `input.Control` | `Keyboard`, `Mouse` |
| `input.Watching` | `Listener`, `Hotkeys` |
| `input.Remapper.Live` | `Remapper` |
| `input.Fake` | All of them, in tests. Doesn't need `input.Native` |

### Send

```rust
input.tap(.Enter)?
input.chord([.Control, .Shift, .T])?
input.with_held([.Shift]) { input.click(.Left)? }?
input.Keyboard.type_text("naïve 日本語")?
input.type_slowly("for slow apps", std.time.millis(30))?

input.Mouse.move_by(10, 0)?
input.Mouse.scroll(0, -3)?
input.drag(.Left, input.Point { x: 100, y: 100 }, input.Point { x: 400, y: 100 })?
input.glide_to(800, 600, std.time.millis(500))?
```

Positions are physical pixels, whatever the display scaling, across all monitors.

### Hotkeys

```rust
input.Hotkeys.add(1, input.Hotkey.parse("ctrl+alt+d")?)?
while true {
    if input.Hotkeys.next(1000)? is .Some(1) { insert_date()? }
}
```

### Remap and block keys

```rust
input.Remapper.remap(.CapsLock, .Escape)?
defer input.Remapper.clear()
input.Remapper.block(.LeftMeta)?
```

Rules change what physical keys do in every program. They end with your program.

### Watch

```rust
input.Listener.start(.Mouse)?
defer input.Listener.stop()
if input.Listener.next(100)? is .Some(event) {
    if event.action is .ButtonDown { button, at } { dbg(at) }
}
```

`event.injected` is true for input sent by a program, so you can ignore your own.

### Record and replay

```rust
let made = input.record(.All, .F8)?          // until F8
std.sys.write_text("demo.txt", made.to_text())?
input.replay(made, .{ speed_percent: 200 }) { input.Listener.is_down(.F8) }?
```

If a replay stops early or fails, any keys and buttons it was holding are released.

### Test

```rust
test "greet saves the file" {
    provide { input.Fake } {
        greet()?
        assert input.FakeControl.sent().contains(.Text { text: "Hello 👋" })
        assert input.Mouse.position()? == input.Point { x: 400, y: 300 }
    }
}
```

`FakeControl` can also `emit` events, press hotkeys and make the next call fail.

## Examples

From a clone of this repository:

```sh
blood run examples.selfcheck.main              # does it work on this computer?
blood run examples.hotkey.main                 # shortcuts that work in any program
blood run examples.macro.main -- record a.txt  # a macro recorder
blood run examples.remap.main                  # Caps Lock as Escape
blood run examples.events.main                 # print clicks and scrolls
```

## Limits

- Windows won't let a normal program control one running as administrator. It often reports success anyway, so `Blocked` isn't guaranteed.
- Antivirus and anti-cheat software may flag programs that send or watch input. Don't use this in online games.
- A program has one listener. If `next` isn't called often enough, events are lost; `dropped` counts them.

## Privacy

A listener sees everything typed, including passwords. Tell people when yours is on, watch only what you need, and use `Hotkeys` when you just want a shortcut. This library has no hidden mode, never writes events anywhere by itself, and clears waiting events when you stop.

## Development

```sh
blood check && blood lint && blood test
```

The tests use the fakes, so they're safe to run anywhere. [`tests/live_win.c`](tests/live_win.c) checks the real Windows calls: it presses F23 and F24, moves your pointer and types into its own window.

```sh
clang -std=c11 -DBLOOD_INPUT_TEST_REMAP tests/live_win.c native/blood_input_win.c -luser32 -o live.exe && ./live.exe
```

[MIT](LICENSE)
