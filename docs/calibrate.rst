Calibrate rail voltage
======================

Use a multimeter to correct a consistent error in one lamp’s voltage reading.
Use the :doc:`current firmware <updates>` for all measurement options.

Prepare the lamp
----------------

#. Turn off both lights in Home Assistant. Leave a **regulated 12 V
   power supply** connected to the lamp’s AUX input.
#. Connect the lamp to a computer with a USB-C data cable. Close the serial
   console, then choose **Connect** in Chrome or Edge.
#. Measure the DC voltage at the lamp’s **AUX input**. This accounts for
   any voltage drop along the cable. With both lights off, you can also
   use the voltage measured at the supply’s **12 V output**.

Save the reading
----------------

Enter the measured voltage, even if the label says 12 V. Check the proposed correction,
then choose **Save calibration**. The lamp measures the rail again before
saving. If the voltage has changed, choose **Read again** and take a
fresh meter reading.

The correction applies to both AUX and USB PD. It affects when the lamp
allows the LEDs to turn on. If the required correction exceeds **±5%**,
the lamp rejects it. Check the supply, cable and meter reading.

The setting survives firmware updates. **Restore default** returns this
lamp to its original calibration. It keeps Zigbee pairing intact.

Check an unexpected reading
---------------------------

Open **ADC measurements**. The rail minimum and
maximum show how much the readings varied before correction. A difference
over **0.220 V** blocks calibration. If the lamp missed a sample, wait
a few seconds and choose **Read again**.

At **12.00 V**, both internal sensor readings labelled **GPIO0** should
be close to **1.09 V**. If they disagree while the meter stays steady,
leave the correction unchanged. Choose **Copy readings** to keep a record
for troubleshooting.

.. _voltage-override:

Voltage check override
----------------------

.. warning::

   **Risk of LED damage.** This setting disables the sensor check for
   both AUX and USB-C PD. The lamp can no longer detect an incorrect
   voltage at the LEDs. It keeps this setting after power loss, USB and
   Zigbee updates, and pairing resets.

Use this only for a confirmed sensor fault with a regulated supply.
If the voltage at the lamp fluctuates or the cause is unclear, leave
the checks on and inspect the power connections.

#. Prepare the lamp as above, with both
   lights off, 12 V AUX connected and USB attached to the computer.
#. Choose **Connect** or **Read again**. Expand **Voltage check override**
   even if the sensor reports an error.
#. Enter the steady voltage measured at the lamp’s **AUX input**. Confirm both inputs
   and choose **Save override**. Check for **Voltage override saved**.

Four short **STAT** flashes every two seconds indicate the override
while LED power is available. USB-C still needs a valid 9–12 V PD
contract. The lamp continues to limit estimated LED power. If the
:doc:`AUX power limit <load>` was saved as **Off**, restoring voltage
checks also restores that choice.

**To undo it**, connect over USB and choose **Restore voltage checks**.
Verify the confirmation before changing supplies or passing the lamp
to someone else. The saved calibration and Zigbee pairing stay intact.
