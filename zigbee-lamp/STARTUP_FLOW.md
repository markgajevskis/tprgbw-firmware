# Startup and recovery

**TPRGBW v0.2 and v0.3 · Firmware 0.1.4**

[Startup](#startup-sequence) · [Light output](#light-output) · [Zigbee](#zigbee-recovery) · [USB power](#usb-power-delivery) · [Updates](#zigbee-firmware-updates) · [Indicators](#indicators)

The controller can start from 12 V AUX or USB-C. A 5 V USB connection
powers the ESP32-C6 for setup while the strips stay off. If the power
mux rejects a charger's initial voltage and AUX is absent, the firmware
never starts. See [USB-C cold start](README.md#usb-c-cold-start).

## Startup sequence

The board starts with all four outputs off. Power monitoring, USB PD
and Zigbee run independently. A lamp with a saved Modbus address can
accept wired commands before it joins a Zigbee network.

```mermaid
sequenceDiagram
    participant App as ESP32-C6
    participant Board as Board
    participant PD as USB PD
    participant ZB as Zigbee
    participant Bus as RS-485

    App->>App: Set up USB logging
    App->>Board: Set up pins, ADC and zero PWM
    Board->>Board: Start the 20 ms board loop
    App->>App: Read revision and open NVS
    alt NVS unavailable
        App->>Board: Leave both power budgets at zero
        App->>App: Reject a pending trial boot
    else NVS available
        App->>Board: Load voltage settings, LED load, AUX rating and limit switch
        App->>PD: Start the STUSB4531 manager
        App->>ZB: Start router and register endpoints
        opt Saved address from 1 to 247
            App->>Bus: Start UART1 at 19200 baud, 8N1
        end
        opt USB serial driver available
            App->>App: Start USB command handler
        end
        App->>App: Check for a pending OTA trial
    end
```

The [startup code](main/zigbee-lamp.c) leaves saved data intact if storage
initialisation fails. A missing, zero or invalid RS-485 address keeps the
transmitter disabled. If the address read, direction pin, UART or receiver
task fails, startup makes up to three attempts, 250 ms apart. USB settings
start after these attempts. [USB address changes](MODBUS.md#set-up-one-lamp)
take effect on the next boot.

## Light output

The latest command wins separately for colour and white. For example,
a wired white adjustment leaves the colour request unchanged. The
[control loop](main/light_control.c) mirrors wired changes to Zigbee
attributes when the stack is ready. Both control paths share the
[board's power checks](main/board.c).

The [USB power test](README.md#per-lamp-led-load) temporarily takes
control of PWM for eight seconds on 12 V AUX. It requires both lights
off, voltage checks on and regular USB polls. It never resumes after
a restart. During normal operation the saved AUX rating and full-load
current set the available output. A 12 V / 3 A PD contract can deliver
full output on a calibrated lamp. The voltage override suspends the
measurement and forces the AUX limit on. When the saved AUX limit is
off and voltage checks are active, normal AUX commands pass through
at the requested duty. A switch to USB immediately restores PD budgeting.

```mermaid
flowchart TD
    Z["Zigbee colour and white<br/>Endpoints 10 and 11"] --> R["Requested RGBW levels"]
    M["Modbus RTU<br/>Registers 272 to 275"] --> R
    S{"Active input?"} -->|AUX| V["Check 12 V rail<br/>and AUX rating"]
    S -->|USB| P["Check rail and<br/>9–12 V PD contract"]
    V --> G{"Power stable for 200 ms<br/>and no hold?"}
    P --> G
    G -->|No| OFF["Zero budget"]
    G -->|Yes| C{"AUX limit off on AUX<br/>with voltage checks active?"}
    C -->|No| B["Calculate LED budget"]
    C -->|Yes| U["Pass requested duties<br/>for enabled channels"]
    R --> U
    U --> OUT
    R --> L["Limit all channels together"]
    OFF --> L
    B --> L
    L --> OUT["Apply 12-bit PWM<br/>Zero budget keeps LEDs off"]
```

- A voltage trip or source loss under load cuts output. The affected
  input gets one retry after two seconds. A second trip within ten
  seconds holds it off. Turn both lights off and check the supply.
- Maintenance forces zero output. A failed PD negotiation only removes
  the USB power budget. A qualified AUX supply can still run the lights.
  On USB the board requires a fault-free contract refreshed within 500 ms.
- The [saved voltage override](README.md#saved-voltage-override) skips
  the divider check on both inputs. Contract checks, the 200 ms delay
  and power limits remain active. PD startup repair and automatic port
  recovery require verified AUX with the override off.

## Zigbee recovery

The router registers colour on endpoint 10, white on 11 and temperature
on 12 before commissioning. The OTA client shares endpoint 10. **CONN**
tracks a round trip to the coordinator. A light command can arrive while
the lamp is still waiting for that reply.

```mermaid
flowchart TD
    START{"Saved network?"} -->|No| JOIN["Pair for up to 180 s"]
    START -->|Yes| REJOIN["Rejoin saved network"]
    JOIN -->|Expired| IDLE["Wait for PAIR"]
    JOIN -->|Joined| WAIT["First probe after 2 s"]
    REJOIN --> WAIT
    WAIT --> PROBE{"Reply within 15 s?"}
    PROBE -->|Yes| OK["CONN steady<br/>Next probe in 30 s"]
    PROBE -->|No| FAIL{"Rejoin due?"}
    FAIL -->|No| RETRY["Retry in 10 s"]
    FAIL -->|Yes| AGAIN["Rejoin saved network"]
```

The [network task](main/zigbee_network.c) spaces commissioning retries
5–6 seconds apart. After three consecutive failed probes, it attempts
a rejoin at most once every two minutes. Loss of network membership
starts recovery separately.

While the connection is unconfirmed, a coordinator command can bring
the next check forward. A busy local queue gets a retry before recovery.

A short **PAIR** press leaves a saved network intact. Holding it for five
seconds requests a local leave and opens pairing again. If the saved
network is offline or the leave takes longer than 15 seconds, the lamp
waits for maintenance to finish, clears Zigbee settings and restarts.

## USB Power Delivery

The [PD manager](main/pd_manager.c) polls an unpowered controller every
250 ms. This is normal on AUX alone. Once the STUSB4531 responds, the
firmware verifies its identity and loads a temporary 5 V fallback.

```mermaid
flowchart TD
    OFFER{"9–12 V offer?"} -->|No| LOW["Keep 5 V fallback<br/>USB LED budget is zero"]
    OFFER -->|Yes| REQUEST["Request highest usable<br/>voltage, up to 3 A"]
    REQUEST --> CHECK{"Result?"}
    CHECK -->|Usable contract| RUN["Publish negotiated power"]
    CHECK -->|5 V, no fault| RETRY["Retry up to three times<br/>at 5 s intervals"]
    CHECK -->|No contract| WAIT["Continue polling"]
    RETRY -->|Contract reached| RUN
    RETRY -->|20 s stall| AUX{"Recovery allowed?"}
    WAIT -->|20 s stall| AUX
    AUX -->|Yes| RESET["Recover USB port"]
    AUX -->|No| POLL["Poll without a reset"]
```

The controller accepts fixed and programmable (PPS) offers. Port
recovery requires verified AUX power, a list of charger offers and no
PD fault. It runs at most once per minute.

A settled 5 V fallback with no usable higher offer is normal. The
[one-time startup profile check](main/pd_startup.c) requires that fallback
and verified AUX power. Before writing controller memory, the board
confirms zero duty on all channels and the firmware saves the original
profile. An I²C failure clears the USB budget and starts a retry after 250 ms.

## Zigbee firmware updates

The [OTA receiver](main/ota_update.c) writes incoming blocks directly to
the inactive slot. **100% means the download finished.** The new firmware
still has to start and confirm that the board and Zigbee connection work.

```mermaid
flowchart TD
    D["Stream to inactive slot"] --> V{"Image verified?"}
    V -->|No or interrupted| OLD["Keep current firmware"]
    V -->|Yes| ENDMSG["Wait for upgrade reply<br/>and restart delay"]
    ENDMSG --> READY{"Ready to restart?"}
    READY -->|No| OLD
    READY -->|Yes| BOOT["Select slot and restart"]
    BOOT --> TRIAL{"Trial confirmed?"}
    TRIAL -->|Yes| OK["Keep new firmware"]
    TRIAL -->|Reset, failure or timeout| RB["Boot previous firmware"]
```

1. **Verify the image.** Check the signature, project name and signed
   update number against the Zigbee offer.
2. **Prepare to restart.** After the requested delay, allow up to 30 s
   to acquire the maintenance lock and confirm zero PWM on all channels.
3. **Confirm the trial.** Wait at least 20 s after the trial starts.
   The board loop must be running and the coordinator must have replied.
   The trial times out after 180 s.

A power cut before slot selection leaves the old image selected. A reset
during an unconfirmed trial causes rollback. The serial log distinguishes
these cases. Look for `Trial boot, waiting for the board and a coordinator reply`
and then `Trial boot confirmed`. See [firmware updates and recovery](OTA_DEVELOPMENT.md#flash-layout-and-recovery).

## Indicators

| Indicator | Meaning |
| --- | --- |
| CONN off | Starting up, idle or no active neighbours |
| CONN blinking twice per second | Joining, checking the coordinator or recovering |
| CONN steady green | Coordinator recently replied |
| CONN steady with two short gaps every 2 s | Connected during a transfer, restart preparation or trial boot |
| STAT rapid blinking | USB PD negotiation |
| STAT three short flashes | USB PD negotiation succeeded |
| STAT two long flashes | USB PD negotiation failed or no usable contract |
| STAT brief flash every 2 s | LED power available |
| STAT four short flashes every 2 s | LED power available with the saved voltage override active |
| STAT two short flashes every 2 s | PD fault while using USB |
| STAT blinking twice per second | Outputs inhibited, including 5 V USB |
| Both blinking rapidly | Identify active or PAIR held for at least 5 s |

USB PD event patterns take priority over the normal STAT indication for
up to ten seconds. Identify and a long PAIR press take priority over both lights.
