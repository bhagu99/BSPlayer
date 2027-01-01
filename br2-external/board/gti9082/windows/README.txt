BSPlayer for the Samsung Galaxy Grand Duos GT-I9082
===================================================

BSPlayer replaces Android's interface on this phone. It starts by itself, and
Android stays on the phone as a way back.

You need
  - the GT-I9082 with a rooted Android 5.1.1 (tested with AICP 10 and SuperSU)
  - a data cable, and the battery at 30 % or more
  - "USB debugging" switched on in Android's developer options

Install or update
  1. Unpack the whole ZIP file into a folder.
  2. Connect the phone and double-click BSPlayer-GT-I9082.cmd.
  3. Type 1. Answer the question on the phone with "Grant" when Android asks.
  The phone restarts into BSPlayer. This takes about two minutes.

Later updates also work without a cable: on the phone, Settings, System update.

What happens to the phone
  - Android's start image moves to the recovery partition, BSPlayer's goes into
    the start partition. Copies of both partitions are saved in the folder
    "backup" first: keep them. An installed recovery (CWM, TWRP) is replaced;
    "Remove" in the menu puts it back.
  - Everything of BSPlayer is in /data/bsplayer. Android's files are not changed.

Back to Android
  - once: Settings, System, Start Android. Or 3 in the menu. Or hold both volume
    keys until the phone restarts, and keep holding them.
  - for good: 4 in the menu.
  If BSPlayer cannot start five times in a row, the phone goes back to the
  version before, and when there is none, to Android, by itself.

Without Android
  7 in the menu deletes Android for good: its apps, yours, all their data, and its
  system programs (about 1.7 GB, 1.5 GB of it for your files). Music, videos,
  photos and downloads stay. The driver files in /system stay too: calls, camera,
  Bluetooth, GPS and videos need them. There is no way back to Android then. When
  BSPlayer cannot start, the version that was running at that time is unpacked
  again; when that one fails too, the phone stays on for a repair over the cable:
  1 in the menu installs BSPlayer again.
