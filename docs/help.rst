Troubleshooting
===============

.. _reset-the-lamp:

Restart or reset the lamp
-------------------------

Wait for any firmware update to finish before restarting or resetting.

**Restart and keep pairing.** Disconnect both AUX and USB-C power. When
the indicators go out, reconnect the usual supply. The lamp rejoins
its saved network automatically.

**Reset Zigbee pairing** to move the lamp to a different network or pair
it again from scratch. This clears the saved network. The firmware and
recorded board revision stay in place.

#. In Home Assistant, open **Add device** on the :doc:`Zigbee network <pair>`
   you want to join.
#. With the lamp powered, hold **PAIR** for **five seconds**, then release.
   Both indicators flash rapidly together at the five-second mark.
   An offline lamp may restart.
#. **CONN** blinks while the lamp searches and stays lit when the coordinator
   replies. If the search ends after three minutes, reopen **Add device**
   and tap **PAIR** once to try again.

The lamp does not appear
------------------------

Open **Add device** again and tap **PAIR** once. Try one lamp close to the
coordinator. If Home Assistant already lists the lamp, check its connection
before pairing again. An ordinary power interruption leaves pairing intact.

CONN keeps blinking after a restart
------------------------------------

The lamp can respond to a command while **CONN** is still blinking.
**CONN** turns steady green when the coordinator replies to the lamp.
A command from the coordinator prompts an earlier check.

Keep nearby Zigbee routers powered and allow a few minutes for recovery.
If the lamp works near the coordinator, add a powered Zigbee router between
the two locations. Check that the antenna has clearance from the metal
housing. Reflashing will not improve radio coverage.

.. _pd-first-start:

Neither indicator lights on a USB-C charger
-------------------------------------------

Disconnect USB-C. Try the board on a regulated **12 V / 2 A** supply
connected to **AUX** alone. If the indicators come on, the lamp can run
from AUX. Leave it on that supply until the board builder has checked
the USB-C startup profile.

On one v0.2 board, the USB-C controller selected 20 V before the lamp
firmware could start. The board blocked that input. A charger can offer
both 12 V and 20 V, so changing the wattage alone may make no difference.
Reinstalling the lamp firmware or changing voltage calibration will
not fix the initial choice of voltage.

Home Assistant says “on” but the lamp is dark
---------------------------------------------

Watch the red **STAT** light for 30 seconds. On a computer's 5 V USB
port, two long flashes may appear before the light settles into a blink
twice a second. The strips stay off at 5 V.
Use the lamp's rated 12 V supply or a USB PD
supply that offers a usable 9–12 V profile. A charger’s wattage alone
does not tell you which voltages it offers.

If the lights come on briefly and go out again, check the supply and
cable. The lamp waits two seconds before trying again
after a voltage fault or loss of the active supply under load. A second
interruption on that input within ten seconds keeps the strips off
on that supply. Turn **both colour and white off** in Home
Assistant. Correct the power issue before trying a lower brightness.

Colour and white get dimmer together
-------------------------------------

Both lights share the available power. When their total demand exceeds
the LED budget, the lamp dims them together. Home Assistant keeps showing
the brightness you selected.

Open **LED power** in the :doc:`serial console <console>`. Compare the
requested and applied levels. A value of 4095 is full output. Open :doc:`Lamp power <load>`
to check the AUX limit, change the adapter rating or measure full output.

The voltage reading looks wrong
-------------------------------

Turn off both lights. Compare ``rail`` in the :doc:`serial console <console>`
with the voltage measured at the lamp’s AUX input. If they consistently differ, :doc:`calibrate
the rail voltage over USB <calibrate>`. Each lamp stores its own correction.

**Four short STAT flashes** mean the voltage sensor check is disabled
while LED power is available. Open :ref:`Voltage check override <voltage-override>`
to restore protection or check the saved setting.

The USB port is missing
-----------------------

Use desktop Chrome or Edge. Check the cable supports data, connect directly
to **J3**, then close other serial tools and try again. A charge-only cable
can light the indicators without providing a serial port.

Read the lamp log
-----------------

Open the :doc:`serial console <console>` and choose **Connect** before
reproducing the issue. Choose **Save log** to keep a copy. Check for
Zigbee addresses before sharing the file.

On an already paired lamp, tap **PAIR** briefly to see ``Network saved``
in the log. Release the button immediately to keep the current pairing.

.. _missing-firmware:

Firmware is missing after a USB installation
--------------------------------------------

A lamp paired before its first USB upgrade can still switch on and off
while Home Assistant remembers an older list of features.

#. Check the :doc:`build name <updates>`. For signed firmware, leave the
   lamp powered and wait for **CONN** to stay lit.
#. As a Home Assistant administrator, open the lamp's device page. Under
   **Device info**, choose **Reconfigure → Start reconfiguration**.
#. Wait for the process to finish, then reopen the device page. Look for
   **Firmware**. This refresh keeps the lamp paired.

If **Firmware** is still missing, open **⋮ → Manage Zigbee device → Signature**.
On endpoint **10**, check for ``0x0019`` under ``output_clusters``. This is the
Zigbee firmware update client. Save the signature and any reconfiguration
errors for troubleshooting.

An update is missing or stopped
--------------------------------

If **Firmware** appears but the newer version does not, open
**Settings → Updates** and choose **Check for updates**. If needed, restart
the lamp once and allow two minutes for it to request an update. ZHA only
offers newer builds. Its update list can take up to a day to refresh.

After an interrupted Zigbee download, wait two minutes and check the
installed version. If the lamp still runs the earlier build, choose
**Install** again. The transfer starts from the beginning. Keep other
lamps powered. If several attempts stop at different points, check the
coordinator manufacturer's firmware release notes before retrying.

If a USB write was interrupted, repeat the USB installation.

Lamps running custom builds only accept updates signed with their own
key. To switch to the project releases, :doc:`install over USB <install>` once.

No response over RS-485
-----------------------

Use :doc:`RS-485 setup <rs485>` to read the saved address. Restart the
lamp after saving a change. Check that the address is unique and the
controller uses 19200 baud, 8N1. A broadcast to address 0 gets no reply.
