Pair with Home Assistant
========================

Start with the lamp on its normal power supply, within reach of your
Zigbee coordinator or a powered Zigbee router. Home Assistant needs
the `Zigbee Home Automation (ZHA) integration <https://www.home-assistant.io/integrations/zha/>`_.

Join the network
----------------

#. In Home Assistant, go to **Settings → Connectivity → Zigbee** and
   select **Add device**. On older versions, open **Zigbee Home Automation**
   under **Devices & services**.
#. Tap **PAIR** once. An unpaired lamp searches for three minutes.
   **CONN** blinks while the lamp joins and checks the connection.
#. When **CONN** stays lit, let Home Assistant finish setup.
   Give the lamp a name and assign it to a room.

A lamp that already belongs to this network reconnects automatically.
To move it to another network, :ref:`reset Zigbee pairing <reset-the-lamp>`.
A five-second hold on **PAIR** clears the saved network.

Check both lights
-----------------

Open the lamp in Home Assistant. Set a colour, then turn on the white
channel and adjust its brightness separately. White has a fixed colour
temperature. The temperature sensor measures the controller board.

.. _find-lamps-by-board-revision:

Find lamps by board revision
----------------------------

Open **Settings → Devices & services → Devices** and search for
``TPRGBW HW v0.2``. Lamps set up with the latest board revision
show ``TPRGBW HW v0.3``. The model reflects the choice made during
USB installation. Zigbee updates keep that choice.

**Already paired?** Older lamps can show ``TPRGBW v0.2`` for either
board. ``TPRGBW HW unknown`` means no revision was recorded.
Check the board marking and use a label to group these lamps without
reflashing or pairing again.

#. Create the label **TPRGBW HW v0.2** in **Settings → Areas, labels &
   zones → Labels**.
#. In **Devices**, enter selection mode, select all confirmed v0.2 lamps
   and choose **Add label**.
#. Filter by the label to see the older lamps together.
