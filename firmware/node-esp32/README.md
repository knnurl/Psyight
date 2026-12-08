# Psyight pixel node on ESP32 (WiFi)

The STM32 node (`../node-f767`) ported to an **ESP32 DevKit (WROOM-32)** for WiFi: Art-Net and sACN in, up to four WS2812-class outputs on the node board's **DOUT1 to DOUT4** (connectors J11 to J14, GPIO2, GPIO4, GPIO16 and GPIO17), and firmware updates over the network so the node never needs its box opened. It shares the STM32 node's hardware-free core unchanged (`../node-f767/src/core`: packet parsing, sync latching, signal-loss policies and the fallback show, the text configuration protocol), which the app's unit tests cover, so the app sees the same node: Preflight > Node setup and Art-Net discovery work as they do over Ethernet.

## Layout

- `src/main.c`: start-up, the LED loop (core 1), the command handler (the shared protocol plus the WiFi settings), the USB serial console.
- `src/led.c`: WS2812 on the RMT peripheral, one channel per active output (10 MHz: 0 bit 0.4 µs high, 1 bit 0.8 µs high, 300 µs latch; the RMT's memory shared out among the outputs).
- `src/ota.c`: firmware updates over the network (TCP 3232) with rollback; `tools/ota.py` sends them.
- `src/net.c`: UDP sockets on 6454 (Art-Net, ArtPollReply to the subnet's broadcast address), 5568 (sACN, a multicast join per universe and the sync universe), 4048 (DDP, always on) and 6455 (configuration), one task on core 0.
- `src/wifi.c`: joins the stored network; opens its own access point when it cannot.
- `src/config_store.c`: the settings and WiFi credentials in NVS.

## Build and flash

PlatformIO (the VS Code extension, or `pio` from `%USERPROFILE%\.platformio\penv\Scripts`), from `firmware/node-esp32`:

```
pio run                 # build (the first build downloads ESP-IDF)
pio run -t upload       # flash over USB (keeps the stored settings and WiFi network)
pio device monitor      # console, 115200 8N1
```

## Updates over the network (OTA)

Once a node runs OTA-capable firmware (2026-12-07 on), it takes new firmware over WiFi, from `firmware/node-esp32`:

```
pio run -e ota -t upload --upload-port 192.168.0.83
```

(the node's address: Preflight's discovery lists it, as does the console's status line). `tools/ota.py <address> <firmware.bin>` does the same without PlatformIO's build step, and the app's Preflight > Node setup > Firmware update does it with a button (it finds the newest build here, sends it and waits for the node to confirm it).

- **The first time** a node gets this firmware it must go in over USB (`pio run -t upload`): the flash layout changes from one app to two app slots (`partitions.csv`). The settings and WiFi network are kept (the NVS partition stays where it was).
- **Password:** the node's `ota_password`, default `psyight-node`. Change it with `set ota_password <new>` then `save` (console or UDP 6455); upload with `PSYIGHT_OTA_PASSWORD=<new>` set. It is never sent: the node sends a nonce and the sender proves the password with HMAC-SHA256 over the nonce, the size and the image's SHA-256.
- **Safety:** the image goes into the slot not running, its SHA-256 and ESP-IDF's image checks must pass before the node switches to it, and the new firmware then runs on trial: it is confirmed once the node has run 10 s with its network up (joined, or its own access point open). If it crashes, hangs (the task watchdog) or has no network after 2 minutes, the bootloader goes back to the previous firmware. A failed upload leaves the running firmware as it was.
- While the image is written the strips may glitch (flash writes pause the RMT's refills); the show resumes after the reboot, about 3 s.
- `get` reports `firmware <version> (<build date>), slot ota_0|ota_1` and `on trial` until the new image is confirmed.

## WiFi

- **Joining:** the node joins the stored network (DHCP, or the config's fixed address with `dhcp 0`). Power saving is off, so sACN at 60 fps arrives on time.
- **Fallback access point:** with no network stored, or not joined within 20 s, it also opens its own access point `Psyight-node-XXXX` (the MAC's last two bytes), password `psyight-node`, the node at 192.168.4.1, and keeps trying to join. Once joined, the access point closes.
- **Setting the network**, over the USB console or UDP 6455:
  ```
  set wifi_ssid <network>
  set wifi_password <password>
  save
  reboot
  ```
  `get` lists the network (never the password) and whether the node is joined.
- **A compiled-in default:** copy `src/wifi_secrets.example.h` to `src/wifi_secrets.h` (gitignored: never commit it) to give the node a network to use when none is stored.

## Wiring

- The node board (`hardware/node-power-board`): lanes 0 to 3 of the shared configuration are DOUT1 to DOUT4 on J11 to J14, from GPIO2, GPIO4, GPIO16 and GPIO17 through its 74AHCT245. Each lane up to 680 pixels (`lane<n> <first pixel> <count>`), switched by `active`; lanes 4 to 7 have no pin on the ESP32 and are ignored (the console says so if they are set).
- A bare DevKit: GPIO2 (labelled D2) through a 74HCT245 (3.3 V to 5 V) and a 33 to 100 Ω series resistor into the strip's DIN, grounds common, as lane 0. On many DevKits GPIO2 also drives the blue on-board LED, which then flickers with the data: harmless.
- A board with only some outputs fitted (J12 to J14, say): tick those in the app's Preflight > Node setup > Node outputs, then Set up the node and Save on the node; the rig's lines then go to them in order.

## In the app

The node answers ArtPoll, so Preflight's discovery lists it. Send sACN unicast to its address (WiFi multicast is less reliable than on a cable), then Preflight > Node setup > Set up the node and Save on the node, as for the STM32 node. Node setup's Node outputs says which of DOUT1 to DOUT4 the strips use.

## Console

Every 5 s: address, WiFi state and signal, output frames per second, packets, latches, sequence gaps, losses (times the signal was taken as lost), ignored universes, ArtPolls.
