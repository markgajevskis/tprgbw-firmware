Install over USB
================

Use USB for a blank controller or a lamp running beta5-dev, beta4 or earlier.
Paired lamps with a **Firmware** control can :doc:`update in Home Assistant <updates>`.

Connect the board
-----------------

Use a TPRGBW **v0.2 or v0.3** with an ESP32-C6 and 4 MB of flash.
Open this page in **Chrome or Edge on a computer**. Close any serial monitor.

#. Disconnect other ESP boards. Connect **J3** to the computer with a
   USB-C **data** cable. A 5 V port powers the controller during setup.
   The strips stay off.
#. Select the revision printed on the board. If you cannot see the marking,
   choose **Keep existing / unsure**.
#. Tick the confirmation box and choose **Install via USB**. Select the
   lamp’s port, usually **USB JTAG/serial**, then choose **Connect**.

For the first lighting test, use the original RGBW strips and a regulated
**12 V / 2 A** supply on **AUX**. If you use another 12 V adapter, :doc:`set its current rating <load>`
before turning the lights on.

After installation
------------------

Wait for **Installed** and the build number. Disconnect USB and connect the lamp supply.
On a paired lamp, wait for **CONN** to stay lit.
For a new lamp, continue to :doc:`pairing <pair>`.

**Using a USB-C charger?** Choose USB PD with a 9–12 V profile. Some
new boards can fail to start on a charger that also offers 20 V.
If both indicators stay dark, :ref:`check USB-C startup <pd-first-start>`.

USB installation keeps the saved Zigbee network and power settings.
For future releases, use **Settings → Updates** in Home Assistant.

For wired control, :doc:`assign a Modbus address over USB <rs485>`.
Skip this step if you only use Zigbee.
