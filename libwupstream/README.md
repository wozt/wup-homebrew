# libwupstream

**Connect your GamePad to your computer.** A program made with libwupstream uses a Wii U GamePad running
[wup-homebrew](..) as its wireless screen and controller: the program draws and plays sound, and the GamePad shows it,
plays it, and sends back everything it senses. The GamePad's side is **Stream** in the Homebrew Menu
([menu/stream](../menu/stream)); no app to install.

[Cemu](https://github.com/ravensclawx/cemu-gamepad), [melonDS](https://github.com/ravensclawx/melonds-gamepad) and
[Azahar](https://github.com/ravensclawx/azahar-gamepad) for wup-homebrew use it.

## Try it

1. On the GamePad: press **-** in the Homebrew Menu for Stream: "Ready to Connect".
2. On a computer on the same network: `sh build.sh`, then run an example:

```
build/sketch                    # draw on the GamePad with your finger
build/play movie.mp4            # a video file with sound (needs ffmpeg)
build/padtest                   # every input, the rumble, the speakers, the brightness: check a pad
build/mirror echo               # the GamePad's camera, back on its own screen; its microphone as a bar and an echo
build/camera | ffplay -f h264 -flags low_delay -i -     # the GamePad's camera on this computer
```

Each finds the first GamePad waiting on the network (or give its IP address). **HOME** goes to the Homebrew Menu.

## Using it

```c
#include "wupstream.h"

wupstream *pad = wupstream_open(NULL, 30000, "My App");       /* the first GamePad on its Stream screen */
wupstream_input_t in;
while (wupstream_input(pad, &in) == 0) {                      /* buttons, sticks, touch, motion, volume, battery */
    /* draw 854 x 480 pixels */
    wupstream_frame(pad, pixels, 854 * 4, WUPSTREAM_RGBA);   /* returns when it went out: one per refresh, 59.94 a second */
    wupstream_audio(pad, samples, n);                         /* 48 kHz stereo: 800.8 frames per video frame */
}
wupstream_close(pad);
```

| In (from the GamePad) | Out (to the GamePad) |
|---|---|
| buttons (HOME, TV and the stick clicks too), both sticks, the touch screen | the picture (`wupstream_frame`, 854 x 480) |
| accelerometer and gyroscope, the volume slider, the battery | sound (`wupstream_audio`, 48 kHz stereo) |
| the microphone (`wupstream_mic`: 16-bit mono, 48 kHz) | the rumble motor (`wupstream_rumble`) |
| the camera (`wupstream_camera`: 640 x 480 H.264, about 59 frames a second) | the screen's brightness (`wupstream_backlight`, 1..6 or off) |
| NFC: amiibo and other tags (`wupstream_nfc`) | infrared: TV remote codes (`wupstream_ir_send`) |
| infrared: a code learned from a remote (`wupstream_ir_learn`) | the sensor bar (`wupstream_sensorbar`), the HOME button's light (`wupstream_home_light`) |

A GamePad takes one program at a time, the first to connect. Several GamePads: one `wupstream_open` each. A program slower
than the GamePad's screen needs nothing special: the library sends the last picture again in between. Brightness: six
levels, the GamePad's own table. Nintendo's level is only read, never changed.

Programs keep a copy of `wupstream.c` and `wupstream.h`: `tools/vendor.py YOUR_FOLDER` copies them, and `--check` says
whether they are still the same. `tools/standin.py` is a stand-in GamePad for testing without one.

`sh build.sh` (Linux, or Windows in an MSYS2 UCRT64 shell) writes `build/libwupstream.a` and the examples; `mirror` and
`play` need fork and pipes (Linux). It contains x264 (GPL), patched for the GamePad's decoder (`x264-drh-mode.patch`):
programs that link it must be GPL-compatible.

## Licence

GPL-3.0-or-later ([LICENSE](../LICENSE)), as the rest of [wup-homebrew](..).
