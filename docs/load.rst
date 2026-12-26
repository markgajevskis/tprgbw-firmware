Lamp power
==========

Connect **J3** to your computer with a USB data cable. Close the
:doc:`serial console <console>` and choose **Connect lamp** to read the
AUX power limit, measured current and adapter rating. Turn both lights
off before changing settings.

AUX power limit
---------------

Firmware **0.1.3** adds a switch for the 12 V AUX input. The default is
**On**. The lamp saves your choice across restarts and updates.
USB PD always uses the negotiated power budget.

* **On** scales brightness when the requested power exceeds the budget.
  Choose **Change AUX rating only** to update the adapter rating.
* **Off** allows all four channels to run at full brightness regardless
  of the saved rating. Verify that your supply can deliver the full load
  before choosing **Turn off AUX limit**. Confirm and save.
* Choose **Turn on AUX limit** before changing adapters. This keeps both
  saved currents. A :ref:`voltage check override <voltage-override>` also
  keeps limiting active until voltage checks resume.

Measure full load
-----------------

The optional test requires firmware **0.1.2** or later, the original
RGBW strips and a regulated lab supply. Set it to **12.0 V** with a
**3.0 A current limit** and connect it to **AUX**.

#. Choose **Connect lamp** and confirm the supply settings. Choose
   **Run 8-second test**. All four channels switch to full brightness.
   Watch the current on the lab supply.
#. Note the highest steady current in amps. If the voltage drops or the
   supply switches to current limiting (**CC**), choose **Stop test**.
   Discard the reading.
#. When the lights go out, enter the measured current and the continuous
   current rating printed on your everyday **12 V AUX adapter**.
   Choose **Save to lamp**.

After setup
-----------

With limiting on, a lamp measured at 2.8 A can use full output with a 3 A adapter.
On a 2 A adapter it can use about 70% with all channels on. A confirmed
12 V / 3 A USB PD contract also allows full output, independent of the
AUX rating. The lamp estimates average power. It has no current sensor.

**Clear measurement** keeps the AUX rating and the power limit switch
as set. Saving a new measurement also leaves the switch unchanged.

The test stops if the voltage strays outside 11.7–12.3 V, the USB
connection drops or another controller changes the lights. Keep this
tab open and visible. The test requires working :doc:`voltage checks <calibrate>`.
