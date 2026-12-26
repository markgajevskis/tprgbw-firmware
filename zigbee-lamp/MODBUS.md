# Modbus RTU over RS-485

Firmware 0.1.0 adds optional wired control to TPRGBW v0.2 and v0.3.
Zigbee remains available. A lamp can also use wired control before
it has joined a Zigbee network.

## Set up one lamp

1. Leave the bus disconnected. Connect J3 to a computer with a USB data
   cable and open **Set up RS-485** in the [local guide](../RELEASING.md#local-preview).
2. Choose a unique address from 1 to 247. TPRGBW Panel scans 1 to 61.
   The original TPRGB controller uses 1 to 31. Save the address and remove
   all power, including USB.
3. Connect the controller to J4 and restore power. Select Modbus RTU,
   **19200 baud, 8N1**. Read one holding register at `0x0100`.
   A TPRGBW lamp returns `0x5450`.

| J4 pin | Signal |
| --- | --- |
| 1 | 12 V power |
| 2 | Ground |
| 3 | RS-485 A |
| 4 | RS-485 B |
| 5, 6 | USB data, separate from RS-485 |

UART1 uses GPIO18 for TX and GPIO19 for RX. GPIO7 controls U3's DE and
active-low RE together. Leave the power pin separate from the data lines.

For setup without a browser, use the USB serial port at 115200 baud with
newline termination. Close the guide console first. Send `TPRGBW-RS485 GET`
to read the saved address or `TPRGBW-RS485 SET 7` to store address 7.
The reply ends with `TPRGBW-RS485 SAVED 7`. A saved value of 0 disables
the interface. The old address remains active until the next power cycle.
A missing or invalid setting leaves RS-485 disabled at startup.

## Diagnostics

From 0.1.4, **Read lamp** shows the saved and active addresses, the driver
state and the current baud rate. **Running** means the receiver started.
To confirm traffic, read the counters twice while the controller polls this
address. Each snapshot covers the current boot.

| Counter | Meaning |
| --- | --- |
| Valid requests | Unicast requests for this lamp that call for a reply, including Modbus exceptions |
| Replies sent | Replies that finished transmitting. Broadcasts never count toward either total. |
| Receive errors | Bad lengths or CRCs, UART line errors, oversized frames and lost data |
| Receiver resets | Input discarded to restore frame boundaries after a queue, buffer or read failure |
| Start attempts | Up to three attempts, with a 250 ms delay between failures |

If a later request is already buffered, the lamp skips the late unicast
and its reply. A lost receive notification or overflow clears both the
UART input and the event queue. The receiver waits for a frame gap before
processing new commands. The saved address and current baud rate stay intact.

The guide sends `TPRGBW-RS485 12345678 GET!` or `TPRGBW-RS485 12345678 SET 4!`
with a fresh eight-digit ID and newline termination. The final `!` keeps
an incomplete address from becoming a command. The reply echoes the ID,
then `STATUS`, saved address (`-` on a read error), active address (0 when
inactive), state, baud, requests, replies, receive errors, receiver resets
and start attempts. An error reply carries `ERROR ADDRESS` or `ERROR STORAGE`.
Read back after a failed save before assuming the old value is still stored.
Earlier firmware supports only the original console commands.

For an independent check, stop the panel before opening its adapter with
another controller. Read two holding registers from zero-based `0x0105`.
A lamp running at address 4 on the default bus returns `4, 192`. The
identifier at `0x0100` is shared by all lamps. If a second device answers
at 4 when the first is disconnected, check for duplicate addresses.

## Holding registers

Addresses below are zero-based. Function 03 reads registers, 06 writes
one and 16 (hex 10) writes several. The high byte of a register goes
first. The low byte of the RTU CRC goes first.

| Hex | Decimal | Access | Meaning |
| --- | ---: | --- | --- |
| 0100 | 256 | Read | TPRGB identifier, `0x5450` |
| 0101 | 257 | Read | TPRGB application interface version, `0x0100` |
| 0102 | 258 | Read | Reserved, returns zero |
| 0103–0104 | 259–260 | Read | Uptime in milliseconds, high word first, wraps after 2³² ms |
| 0105 | 261 | Read | Active unit address |
| 0106 | 262 | Read/write | Baud divided by 100. Default 192, range 12–9216 |
| 0110–0113 | 272–275 | Read/write | Red, green, blue, white requests, each 0–65535 |
| 0120–0121 | 288–289 | Read | Rail and temperature ADC codes, 12 bits. Zero if unavailable |
| 0122 | 290 | Read | Always zero. The earlier STM32 board used PB1 |
| 0123 | 291 | Read | Corrected rail estimate in millivolts, zero if unavailable |
| 0124 | 292 | Read | Signed temperature in hundredths of °C, −32768 if unavailable |
| 0125–0126 | 293–294 | Read | OTA file number, high word first. Firmware 0.1.0 returns 11 |
| 0200 | 512 | Write multiple | Packed RGBW list for the original gateway |

Read paired words in a single request. The ADC conversion differs from the
older STM32 board. Prefer 291 and 292 for physical units. A faulty sensor
still produces unreliable telemetry when a voltage override is enabled.

A speed change takes effect after the reply, or immediately for a broadcast.
For example, write 1152 for 115200 baud. Every restart restores 19200.
Use USB to change the address. It survives firmware updates.

## Light commands

Write four registers beginning at 272 in one request for an atomic RGBW
change. A partial write leaves the other channels untouched. The last
command wins separately for colour and white. For example, changing the
white brightness in Zigbee retains the previous wired RGB request.

The wired register values are requested linear intensities. The board
rounds them to 12-bit PWM and applies the same supply and LED limits as
Zigbee. The actual output can be lower or disabled. Zigbee reports colour
as XY and brightness on a 254-step scale. Polling a register or reading
a Zigbee attribute does not change control.

Address 0 broadcasts a write without any reply. A broadcast to 272 sets
all configured lamps to the same RGBW values. For different values per
lamp, send function 16 starting at 512 with four bytes per lamp, in
address order. The first register contains red and green, the second
blue and white. Each byte expands to a 16-bit value by multiplication
by 257. A list can hold up to 61 lamps. Higher addresses and lamps
outside the list ignore the command.

Only the application registers above are implemented. The STM32
bootloader range and reboot command at `0x0130` are unavailable.
Use the USB installer or signed Zigbee updates for firmware.

## Bench checks

- Confirm that a lamp without a saved address stays silent. Set a unique
  address over USB and verify identification after restart.
- Read registers 272–275, write one low channel value, then update all
  four in one request. Confirm both endpoints in ZHA and check readback.
- Change one light in Zigbee and the other over RS-485. Check that the
  previous values on the untouched light survive. Repeat during a fade.
- With two lamps, verify unicast isolation, a silent all-off broadcast,
  and a packed list with different colours for the two addresses.
- Check direction timing and replies at 19200 and 115200 baud. Restart
  and confirm the default rate. Check address retention after a signed
  update. Disable RS-485 over USB, restart and verify silence.
