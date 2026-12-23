Firmware updates
================

Set up the update source once for all your lamps. ZHA then checks for new
releases automatically. Choose **Install** in Home Assistant to send an
update to a lamp over Zigbee.

Check the installed version
---------------------------

On the device page, open **Firmware** and check **Installed version**.
To read the full build name from a connected lamp, open **⋮ → Manage Zigbee
device → Clusters**. Select **Basic** on endpoint **10**, then read
``sw_build_id`` (``0x4000``) under **Attributes**.

* **0.1.0** appears in ZHA as ``0x0000000B``. It follows the early
  **0.2.0-beta5+1** to **+10** test builds. These can update over Zigbee.
* **beta5-dev, beta4 or earlier** needs :doc:`one USB installation <install>`.

The firmware build number is separate from the :ref:`board revision <find-lamps-by-board-revision>`.

If **Firmware** is missing after a USB upgrade, :ref:`refresh the lamp in ZHA <missing-firmware>`.

Add the update source
---------------------

.. only:: preview

   .. attention::

      **Local preview.** The GitHub address below is reserved for publication.
      Wait until the site is live before adding it to Home Assistant.

#. Back up ``configuration.yaml``. On Home Assistant OS, open it with the
   **File editor** app. No SSH connection is needed.
#. Add the following settings. If ``zha:`` already exists, merge the keys
   under it. If ``extra_providers:`` exists, append only the last two lines.
   If you used the local TPRGBW test folder, replace its ``zigpy_local``
   entry with the two lines below for ``zigpy_remote``. Keep any other
   update sources.

   .. literalinclude:: ../zigbee-lamp/home-assistant/github.yaml
      :language: yaml

#. Save the file, run **Check configuration** under **Settings → Tools → YAML**
   (formerly **Developer tools → YAML**) and restart Home Assistant.

ZHA includes zigpy, the software that reads the update list. Leave this
configuration in place for future releases. Home Assistant needs internet
access to fetch files. The lamp only needs Zigbee.

Install and confirm
-------------------

#. Open **Settings → Updates**. Select one lamp and choose **Install**.
   Allow about half an hour per lamp. The time depends on the Zigbee
   connection. Keep the lamp and nearby routers powered.
#. The lamp switches off briefly as it restarts. Home Assistant may show
   **Unavailable** while ZHA reconnects. Wait three minutes, then check
   **Installed version** again.

**Keep power connected at 100%.** The lamp uses the first 20 seconds
after restart to check the board and its connection. A power cut before
confirmation can bring back the previous version.

**Watch CONN.** The normally steady **CONN** light briefly
goes out twice every two seconds during an update. It stays lit again
after the new firmware confirms the connection. On early test builds
the first double blink may appear only after restart.
**STAT** continues to show power and fault information.

If power fails during the download, the lamp restarts on its existing
firmware. Wait for it to reconnect, then choose **Install** again.
The transfer starts from the beginning.

If the new firmware cannot reach the coordinator during its first three
minutes, the lamp returns to the previous version. Improve the Zigbee
connection before retrying.

Several lamps
-------------

Update one lamp first. Check both light controls and the installed version
before starting the next one. Each lamp downloads its own copy. Updating
one at a time leaves the other lamps available to relay Zigbee traffic.

If transfers repeatedly stop at different points, check for firmware
updates from the coordinator manufacturer. Leave the other lamps powered
while the update runs.

If Home Assistant offers **Update all** in the ZHA section, it can start
several transfers together, including updates for other Zigbee devices.
