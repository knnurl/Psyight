# Node power board r1 ("Photon Pump")

A 4-channel pixel node carrier board. It takes 5 V at up to 20 A, fuses it into four WS2812B outputs of up to 5 A each, and level-shifts four data lanes from either of two controllers: an ESP32 DevKitC plugged into sockets, or a Nucleo-F767ZI on a ribbon cable. It is designed in KiCad 10.

<p align="center">
  <img src="images/node-r1-top.jpg" alt="Top render" width="420">
  <img src="images/node-r1-bottom.jpg" alt="Bottom render" width="420">
</p>

## Summary

| | |
|---|---|
| Size | 82 x 73 mm, 2 layers, 2 oz copper, 1.6 mm FR-4, 4 x M3 corner holes |
| Input | 5 V, up to 20 A, Phoenix MKDS 7.62 mm screw terminal (not keyed) |
| Outputs | 4 x 5 A, each on its own ATM blade fuse, 3-pin 3.81 mm pluggable terminal (+5 V, data, GND) |
| Controller A | ESP32 DevKitC V4 (38-pin) in sockets: lanes on GPIO2, GPIO4, GPIO16, GPIO17 |
| Controller B | Nucleo-F767ZI over a 2x5 shrouded ribbon header (J2): lanes on PD0 to PD3 |
| Level shift | 74AHCT245 (3.3 V to 5 V), 47 R series resistor per lane |

Only one controller can be fitted at a time: unplug the ribbon when the ESP32 is in its sockets, and leave the sockets empty when the Nucleo is used.

## Circuit notes

- **Input protection.** An SMCJ5.0A 1500 W TVS clamps a reversed or overvoltage supply. When a reversed supply is clamped, the PSU's short-circuit protection trips. 3 x 1000 uF low-ESR capacitors plus 100 nF sit on the 5 V rail.
- **Output fusing.** Each output has a 5 A ATM fuse. An LED in series with 1 k sits across each fuse, so it lights when the fuse has blown and a strip is still attached.
- **Controller supply.** Each controller gets 5 V through its own SS14 Schottky diode (D2 for the ESP32, D3 for the Nucleo), so a controller plugged into USB can't back-power the LED rail. The Nucleo feed also has a 500 mA PTC (F5) ahead of its diode, because it leaves the board on the ribbon cable.
- **Data path.** The 74AHCT245 has DIR tied to 5 V (A to B) and OE tied to GND. 10 k pull-downs hold the lanes low when no controller is fitted. The 47 R series resistors sit within 5 mm of the buffer outputs. Each output has a TSD05 ESD diode on its data line.
- **Test points.** Keystone loops on DOUT1 to DOUT4 and GND. The lanes can also be probed on J2 pins 1, 3, 5 and 7, with GND on the even pins.

## Connectors

| Ref | Function | Pinout |
|---|---|---|
| J1 | Power in | 5 V and GND, 7.62 mm screw terminal. Check the polarity. |
| J11 to J14 | Outputs 1 to 4 | 1 +5 V (after the fuse), 2 data, 3 GND. Output n carries lane n-1. |
| J2 | Nucleo ribbon | Pins 1, 3, 5, 7 = lanes 0 to 3 (PD0 to PD3), pin 9 = 5 V, even pins = GND |

## Files

```
kicad/              KiCad 10 project, with the project-local symbol and footprint library
                    (Psyight_4out) and its 3D models
fab/                Gerbers and drill files (also zipped for ordering), BOM as CSV,
                    and a sourcing BOM (xlsx and pdf) with manufacturer part numbers and notes
assembly_guide.pdf  step-by-step build guide with placement maps
schematic.pdf
images/             3D renders
```

Checked with `kicad-cli` 10.0: DRC 0 violations, 0 unconnected items, and ERC 0 violations. The files need KiCad 10: KiCad 9 can't open them.

## Firmware

- The STM32 node firmware is in [firmware/node-f767](../../firmware/node-f767/).
- The ESP32 port is in [firmware/node-esp32](../../firmware/node-esp32/). At present it drives one output: lane 0, on GPIO2. The board brings out all four lanes, ready for a multi-lane ESP32 build.
