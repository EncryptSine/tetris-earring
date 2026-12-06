<!-- boardrepo-badge:v1 -->
[![View on BoardRepo](https://boardrepo.com/badge/github.svg?v=2)](https://boardrepo.com/b/345e83d1-1865-433c-9a96-845e8c4b2080?ref=github-readme)
<!-- /boardrepo-badge:v1 -->

# Tetris Earring

An earring that plays Tetris by itself on a 6x10 RGB LED matrix.

<p align="center"><img src="img/demo.gif" width="300" alt="The earring playing Tetris"></p>

[Higher quality video](img/demo.mp4)

## Photos

| Powered on | Front | Back (battery) | Side |
|---|---|---|---|
| ![powered on](img/front_active.jpg) | ![front](img/front.jpg) | ![back](img/back.jpg) | ![side](img/side.jpg) |

## PCB renders

| Front | Back |
|---|---|
| <img src="renders/tetris_earring_top.png" width="360"> | <img src="renders/tetris_earring_bottom.png" width="360"> |

## Features

- 60 SK6805-EC14 LEDs (1.4 mm, 1.9 mm pitch)
- ATtiny816 with a single 10 µF capacitor
- Side-actuated switch sticking out of the top edge (right = ON)
- 12.64 x 24.96 mm board (28.76 mm including the hanging tab), 2 layers, 1 mm
- All components on the front side, compatible with JLCPCB Economic PCBA
- 401020 LiPo (~50 mAh) on the back, **with a protection circuit (PCM)**

## Bill of materials

| Ref | Part | LCSC | Qty |
|---|---|---|---|
| D1..D60 | SK6805-EC14 | C2909055 | 60 |
| U1 | ATtiny816-MNR | C2052778 | 1 |
| C1 | 10 µF 0402 | C15525 | 1 |
| SW1 | G-Switch MK-11C04-G013 | C778185 | 1 |

## Manufacturing

In [`fabrication/`](fabrication/): Gerbers (zip, drill files included), BOM and CPL in JLCPCB format, and the schematic as a PDF.

In the JLCPCB 3D preview, check the rotation of SW1: the lever must point up. When the boards arrive, check the ON direction with a multimeter.

## Wiring

Three pads on the back, 2.54 mm pitch. Seen from the back, left to right: `GND`, `UPDI`, `BAT`.

Solder the battery between `BAT` (+) and `GND` (-). There is no charging circuit on the board.

## Firmware

The source is in [`firmware/tetris_earring/`](firmware/tetris_earring/), with a ready-to-flash binary next to it. There are two animations (Tetris and sparkle); each power-up switches to the next one.

Build with [megaTinyCore](https://github.com/SpenceKonde/megaTinyCore):

```sh
arduino-cli compile -b megaTinyCore:megaavr:atxy6:chip=816,clock=10internal,bodvoltage=2v6,bodmode=sampdisslow,eesave=enable firmware/tetris_earring
```

Flash using an Arduino Uno running jtag2updi (D6 → 1 to 4.7 kΩ resistor → `UPDI`, common `GND`), with the `avrdude` shipped with megaTinyCore / DxCore:

```sh
avrdude -C <path>/avrdude.conf -c jtag2updi -P /dev/ttyACM0 -b 115200 -p t816 \
  -U flash:w:firmware/tetris_earring_attiny816.hex:i
```

Set the fuses once with "Burn Bootloader", using the same options.

## Source files

The KiCad 10 project (schematic and PCB) is at the root, footprints, symbols and 3D models are in `lib/`, and the back artwork is in `art/`.

## Credits

The footprints and 3D models in `lib/` come from LCSC.
