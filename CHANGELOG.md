# Changelog

Each section below becomes the description of its GitHub release. The release
workflow adds the download list and flashing steps.

## 1.16.1 - 2027-01-02

**The images for the Raspberry Pi 3B, the Orange Pi 5 Plus and the H96 Max+ that were missing
from 1.16.0. They have everything new of 1.16.0 that is for all boards.**

- 1.16.0 was published for the phone GT-I9082 only: two places in the player did not build with
  the FFmpeg version of the other boards
- The boards show the right version again (1.16.0 would have said 1.15.0)
- The player is now tested with both FFmpeg versions at every change, and a release is
  published only when every board was built
- GT-I9082: same functions as 1.16.0

## 1.16.0 - 2027-01-02

**New board: the Samsung Galaxy Grand Duos GT-I9082. BSPlayer is the phone's system:
music, videos, calls, messages and Wi-Fi in an Android 17 style layout. Made for and
tried on one phone, whose power button is broken. Updates over the air
were tried with a test server only.**

- The phone starts BSPlayer by itself. Android moves to the recovery partition and stays
  the way back (*Settings > System > Start Android*). The start image is made on the phone
  from its own, so nothing of Samsung or Android is in the download.
- **Windows:** `BSPlayer-GT-I9082.cmd` in the ZIP installs, updates and removes BSPlayer
  over the data cable, saves both start partitions first and saves the log files.
- **Without Android, when you want that** (7 in the Windows menu, cannot be undone): deletes Android's
  apps, your apps, all their data and its system programs. Your music, videos, photos and downloads stay,
  and so do the driver files that calls, camera, Bluetooth, GPS and videos need. BSPlayer then is in both
  start partitions, and when it cannot run, the version of that day is unpacked again.
- **Updates over the air:** *Settings > System update* looks for a new version, fetches it
  over HTTPS and checks it. The version before is kept. When the new one ends five times in
  a row within 30 seconds, the phone goes back by itself; settings, messages and music stay.
- Calls, messages and contacts on SIM 1, Android's list taken over once. Do not rely on it
  for emergency calls.
- YouTube and YouTube Music, up to 480p.
- The loudspeaker is louder: 4 dB more than the recording, with a limiter so that nothing
  clips, and the middle volume steps are no longer so quiet. Headphones are as before.
- Wi-Fi with the networks saved in Android, and mobile data of either SIM (off until it is
  switched on; the access point can be changed).
- **Videos use the phone's decoder chip** and go straight to the screen, turned or not.
  No picture was missing in four starts of a 1080p video, nor in a whole 480p video.
- **Camera** (back and front, flash, self-timer, volume key as shutter) and **Photos**.
- **Map** with your position, moved with one finger and made larger with two. Map pictures come from
  OpenStreetMap over the internet and are kept on the phone (up to 150 MB). The receiver is told
  about where the phone is (the position found last, kept on the phone; else the place the way begins at or the map shows)
  and then hears satellites even in a room, where it heard none before. A position was not found yet: untested outdoors.
- **Search and navigation on the map:** places and streets by name, a place chosen with a finger that
  rests on the map, the way by car, bicycle or on foot with its steps, and guidance with the next turn,
  the time of arrival and a new way when you leave it. No voice: a banner and the vibrator. It needs
  the internet: the search (Photon by komoot) gets your words and about where the map is, the route
  service (FOSSGIS, OSRM) the start and the end of the way, and only when you ask for one. Guidance is
  not tried on a road yet.
- **Storage and memory** (Android layout): how much of each disk is used and free, by music, videos,
  photos and the rest, and the working memory.
- **Bluetooth** for headsets, speakers and cars: music with titles and keys, and calls. Music is
  confirmed with one speaker; calls are not yet confirmed with a headset.
- **Standby:** five seconds after the screen goes off the phone may sleep, when no music plays and
  nothing is connected over Bluetooth. Calls, messages and the Home key wake it. Warnings at 15 and
  5 % battery, and a clean power-off when it is empty. How long the battery lasts is not measured yet.
- The Menu and Back buttons are lit while the screen is on, except beside a video or a game.
- **New music player in the Android layout:** a first page with the newest albums and songs,
  song list with search, albums, queue, playlists, covers in every list, lyrics (from the song
  or from a `.lrc` file next to it, in time with the music) and a heart that fills the playlist
  *Favourites*.
- **All boards: skipping in a video.** The sound went on at once and the picture came later, by up to
  2.5 s on the phone, with up to 120 pictures lost after it. Now the sound waits for the picture and both start
  together, at the start of a video as well. Pictures that nobody will see are left out on the way, and a long
  skip goes to a place within 5 s from which the video can start at once.
- **All boards: YouTube videos that hang for up to 80 s or do not start.** Two causes, both measured:
  - About one stream address in seven of the kind asked for first gave its first megabyte and
    `403 Forbidden` for the rest. The check read only the first byte and did not see it. Now a kind is
    asked first of which none of 35 was refused and which answers in half the time; each address is
    checked beyond the first megabyte; picture and sound get a new one together; and nothing is asked
    for a video that was closed.
  - IPv6 was tried first. Where it does not work (the phone, now and then), each request waited 17 s.
    IPv4 comes first now, and the phone uses IPv6 on Wi-Fi only in a network without IPv4.
  - On the phone: 10 of 10 videos and songs, videos ready in 4 to 9 s.
- **All boards: a video can be turned** to either side or upside down: the round button next to
  *Options* in the video player, *Options > Turn the picture*, or the key R. The choice is kept.
  A turned picture is drawn by the processor, without the video layer.
- Videos on a plain framebuffer (the phone): a picture with nothing over it goes to the screen
  in one step, turned or not, which took 4 ms instead of 17 to 20 ms on the phone, and the
  decoder gives way to the thread that shows the pictures. The controls over a video are drawn only when they
  change, not with every picture (60 to 90 ms each), and their shading has no stripes any more.
  Pictures get their size and colours with the vector unit on 32-bit ARM, in less than half the processor time, and the
  thread that shows them goes before the decoder's.
- The memory figure in the system statistics was wrong on kernels before 3.14, as on the phone: all memory
  looked used. It now agrees with *Storage and memory*.
- **All boards:** the Android layout can be chosen in *Settings > Layout*.
- Android layout: a button pressed for longer than half a second works like a short tap; it did nothing before.
- **All boards:** the screen no longer stands still for two seconds when the Wi-Fi service ends, as it does
  when Wi-Fi is switched off on the phone.
- **All boards:** files copied to or deleted from a drive show up by themselves, without
  "Search for new music and videos".
- **All boards:** the page *Touch screen test* is gone. Touch screens still get their
  driver by themselves, and a driver kept there before stays in use.

## 1.15.0 - 2026-12-24

**New experimental board, untested on hardware: the Datawind UbiSlate 7DC Star
tablet (MediaTek MT8312C). First step: start, screen, touch and keys. No sound,
Wi-Fi or Bluetooth on it yet. Nothing changes on the other boards.**

- The tablet starts BSPlayer from its recovery partition with its own Linux
  3.4 kernel; Android stays installed and starts as before. The root filesystem
  is a file on the internal storage or an SD card. `board/ubislate7dcstar` has
  the parts, `INSTALL.md` there the steps and the way back.
- The kernel is not part of BSPlayer: `mtkboot.py` joins the one read from the
  tablet with BSPlayer's RAM disk on a PC. It checks the size, the MediaTek
  headers and what the kernel can do, and refuses an image that cannot start.
- Android's partitions are switched to read-only before anything else happens,
  and the image has no program that partitions or formats.
- Screen: MediaTek's `mtkfb` framebuffer is set to 32 bits a pixel, gets an
  opaque alpha byte and is told about every change (`FBIOPAN_DISPLAY`), and the
  tablet's backlight follows the brightness setting. Touch: MediaTek's
  `mtk-tpd` announces axes it never sends; the ones it does send are used.
- The player also builds with Linux 3.4 headers. Input events are read in the
  kernel's own layout: with old headers and musl the structure was too large on
  32-bit ARM.
- The tablet starts with the car layout (large buttons). The Android Auto and
  Dreamcast entries are not shown on it.
- A diagnostics report is written by itself a minute after each start of the
  tablet, and the screen's light blinks a number when the start fails.

## 1.14.9 - 2026-12-20

**H96 Max+ / RK3328 TV box, read live over the USB cable (1.14.8's "Connect
to a computer" works: the PC sees the network adapter and the serial port, and
the log pages at 192.168.77.1 answer): videos dropped a quarter of their
pictures, and a YouTube video failed with "I/O error".**

- Dropped pictures. Cause found on the box: at that start-up none of the
  drivers that are loaded for the devices found at boot was loaded, so there
  was no hardware video decoder (`no /dev/video*`), and 1080p video was
  decoded by the processor (41 ms a picture where 24 pictures a second leave
  41.7 ms: 476 of 1827 pictures dropped, all "decoder late"). The HDMI sound
  drivers were missing for the same reason. The start-up script read all
  device files with one `sort`; BusyBox `sort` prints nothing when one of the
  files cannot be opened (tested on the box), which happens when a device goes
  away while USB is still being looked at. Each file is now read by itself.
  Loading the two decoder drivers by hand on the running box brought
  `/dev/video0` and `/dev/video1` back. Which device went away at that
  start-up is not known.
- YouTube "Cannot play this video: I/O error" after 150 s, and a song that
  started 50 s late. Cause: YouTube answered `403 Forbidden` for a stream
  address although its first byte could be read a moment before, so 1.14.8's
  check passed it. Seen again in a test on the box: one address in about 22
  was refused from the first read on, over IPv4 and IPv6 alike, while other
  addresses for the same song worked. Why YouTube gives such an address is not
  known.
  - The helper now asks for the video again as soon as a read is refused, and
    goes on at the same byte with the new address (at most 4 times a stream),
    so the player neither waits nor gets an error.
  - The helper's log names the video, the format, the clients and the age of
    the address for every failed read.

- New: *Settings* -> **Screen brightness**, 100 % down to 20 % in steps of 10,
  then back to 100 %. It is kept for the next start.
  - A panel with a backlight (DSI or LVDS panels, `/sys/class/backlight`) gets
    its backlight set.
  - Any other screen (HDMI; the TV box's display chip has no brightness or
    gamma control in the kernel) gets darker colours from the player. Videos
    on the display's video layer are dimmed by the overlay above them, which
    stays on while the brightness is below 100 %.
  - Below 100 % the copy of the controls to the screen takes longer (each
    point is calculated instead of copied); how much on the box is not
    measured.

- New: *Settings* -> **Layout**: standard, car or TV box. Standard is what
  the player looked like before and stays the default; the choice is kept for
  the next start.
  - **Car**, for a touch screen at arm's length:
    - Everything is drawn 1.4 times larger (list rows about 10 mm high on a
      7 inch screen instead of 6 mm).
    - Five large buttons at the left replace the list of seventeen menus:
      Home, Playing, Music, Videos, Phone (Bluetooth). The other menus open
      from Home, which shows all of them on one page.
    - The bar at the bottom has previous, play/pause and next as 14 mm
      buttons, volume - and + buttons (5 % a tap; a tap on the number mutes),
      and the progress as a strip along its top edge (tap or drag to seek).
      Stop and the output button are not on this bar.
    - Now Playing shows the cover, the title and the artist in large letters,
      and Shuffle and Repeat as large buttons.
  - **TV box**, for a television seen from a sofa and a remote control:
    - Everything is drawn 1.25 times larger.
    - No menu list at the left (a remote control cannot reach it): Home is
      the menu. The arrows move, OK opens, Back or Home returns to Home. A
      "Back: Home" button at the top right does the same for a mouse.
    - Up and Down always move through a list (as *Arrow keys: move list
      selection* does); the volume is on the remote's volume keys or + and -.
    - Not done: a margin for televisions that cut off the edges of the
      picture (overscan), and reaching the bar's buttons with the arrows
      (play/pause, next and previous need the remote's media keys).
  - Both leave the key hints out of the headings.
  - The video controls, the dialogs and the on-screen keyboard only get the
    larger scale.
- The Back, Home and OK keys of a remote control now work in every layout
  (Back and Home open Home, OK is Enter).

Not tested on the box: all of the above (the image cannot be changed while
it runs). Host tests cover the helper change and the brightness arithmetic.
The layouts are checked on the PC only, in rendered pictures (car: 1280x720,
1024x600 and 800x480; TV box: 1280x720 and 1920x1080); no finger and no
remote control has used them.

## 1.14.8 - 2026-12-18

**H96 Max+ / RK3328 TV box, from a 1.14.7 report and a filmed session: the PC
did not see the box on the USB cable, some YouTube videos took half a minute
to open, and a video played to a Bluetooth speaker slowed down and stopped.**

- Connect to a computer: the PC saw nothing. Cause found in the report: the
  Settings row was selected four times in four seconds, each press started the
  switch tool, and they took each other's work apart. The last one then hung
  for good, because the kernel waits for the USB serial port to be closed and
  the first tool's login still held it. From 23 s after start-up there was no
  USB device on the cable. The kernel side worked: `USB device mode asked
  for`, `bound driver configfs-gadget`.
  - The tool takes a lock, so one switch runs at a time; the serial login is
    ended, and waited for, before the USB device is taken apart.
  - The player ignores further presses of the row for 8 s.
  - The box's network script no longer starts a DHCP client on the USB
    network (it took the fixed address away, and the log pages then could not
    start); the log pages wait for the address.
  - Still not known: whether the PC then sees the box. A 1.14.4 report shows a
    device on this controller, so one of the two sockets is wired to it.
- Videos that open slowly. Cause found in the report: YouTube answered `403
  Forbidden` for a stream address it had just given (41 times in the helper's
  log), from the first byte on and for as long as it was asked. The player
  waited about 30 s, played the picture without sound, and asked again; the
  second answer worked. Why YouTube refuses is not known.
  - The helper now reads the first byte of the picture and the sound stream
    before it hands the addresses to the player. On a refusal it asks the next
    group of YouTube clients at once, and logs which format and which clients
    were refused. Clients refused twice in a row are no longer asked first.
- Bluetooth speaker (the box plays to a speaker): the picture ran at about
  half speed, stopped, and the speaker disconnected. What the report shows:
  the speaker was found at -76 and -79 dBm, the first pairing failed with
  "Page Timeout", the sound service logged `BT write error: Operation timed
  out`, and the link ended with reason 1 (timed out). That is a weak radio
  link; the serial port to the chip ran at 1,500,000 baud without errors. The
  picture follows the sound, so it slows down and stops with it. Why the link
  is weak is not known (aerial, or the chip's Bluetooth settings file, which
  is one for a Murata module). Nothing is changed for this yet; the report
  now measures it:
  - for each connected Bluetooth device: signal strength, link quality and
    transmit power (`hcitool`, now in the image, with `btmon`);
  - the signal strengths of the devices found;
  - a new Wi-Fi search before the list of networks, so the 2.4 GHz networks'
    levels show whether the aerial path that Bluetooth shares works.
- Videos, short freezes (about 3 % of the pictures lost, almost all counted
  "display"). The per-picture lines of 1.14.6 show the pattern: about every
  10 s, right after the controls over the picture were drawn again, the
  player slept its full 250 ms although pictures were due; the next ones
  were then 230 ms late and 2 to 4 were passed over. While a video plays the
  player now sleeps 30 ms at most, so such a pause cannot get longer than
  that. Why the long sleep was chosen is not settled (no picture was ready at
  that moment, or the sound clock read low): a new log line says which. Not
  tested on the box.
- Confirmed on the box by its owner (1.14.7): the start-up and shut-down
  animation shows, and music from a phone to the box is clear, so the serial
  port speed of 1.14.6 was the cause of the clicks.
- Tests: `tests/ythelper-test.py` (refused streams, without YouTube);
  `tests/usbpc-test.py` has three switches at once.

## 1.14.7 - 2026-12-18

**H96 Max+ / RK3328 TV box: the box can be connected to a computer with a USB
cable, so its logs can be read without carrying the SD card.**

- New Settings row on the TV box: **Connect to a computer (USB 2 socket)**.
  Switched on, the USB 2 socket stops being a socket for sticks and
  controllers and the box becomes a USB device. A PC on an A-to-A cable sees:
  - a network adapter (RNDIS; Windows 10 and later, Linux and macOS have the
    driver). The box is `192.168.77.1` and gives the PC `192.168.77.2`, with no
    route, so the PC's internet connection is not touched.
    `http://192.168.77.1` lists the box's logs; `/report` writes a new
    diagnostics report and returns it, `/dmesg` is the kernel log. The pages
    are read-only.
  - a serial port (115200) with the same login as the board's serial console.
  The row shows the state: waiting for a computer, connected, or why it
  failed. The setting is remembered over a restart; the other USB socket is
  not changed. Switching off gives the socket back to sticks.
- How: the box's USB 2 socket is on the chip's dual-role controller (dwc2),
  which the device tree fixes as a host. A kernel patch adds a parameter
  (`dwc2.peripheral`) that is read when the driver takes the controller;
  `usr/lib/tinymusic/usbpc` sets it, unbinds and binds the driver, and
  describes the USB device (configfs). With the setting off, the controller
  is the same host as before. The kernel now has USB device support built in
  (network, serial).
- If the box restarts while switching on, the setting is dropped at the next
  start-up instead of being tried again.
- The diagnostics report has a new part "connect to a computer": the state,
  the controller's state and speed, the tool's log.
- **Not tested on a box.** Not known from here: whether the USB 2 socket is
  the one on this controller (if the PC sees nothing, try the cable in the
  other socket, and send the report), and whether Windows installs its
  network driver without help.
- Tests: `tests/usbpc-test.py` (the switch with folders in place of the
  kernel's files, the log pages on a local port).

## 1.14.6 - 2026-12-18

**H96 Max+ / RK3328 TV box, from a 1.14.5 report: Bluetooth is there 8 s after
power-on and a phone paired, but its music came out as clicks; videos lose
about one picture a second.**

- TV box Bluetooth sound. Cause found in the report: the Bluetooth chip's
  serial port ran at 115200 baud, about 11 kB/s, and music (A2DP) needs about
  41 kB/s. The port counted 1.0 MB received in about 100 s of music, which is
  that limit, and the sound service logged missing packets 1315 times: about
  three of four were lost. The port had no overruns or bad bytes. The kernel's
  driver (`hci_bcm`) stays at 115200 when the device tree names no power pin
  for the chip, whatever `max-speed` says, and this box's pins are driven by
  `boxbt` instead.
  - A kernel patch keeps the device tree's 1,500,000 baud: the driver changes
    the speed after the chip has answered and its firmware is loaded. `boxbt`
    resets the chip with its pins before every start of the driver, so the
    chip always begins at 115200, which is what the driver's caution was about.
  - The kernel log (and the report) now has a line `BCM: UART speed 1500000
    baud: set`, or `refused, the default stays`.
  - Not tested on the box. If the port loses bytes at the higher speed, the
    report's serial port line shows it as `oe:`.
- TV box Bluetooth pins: confirmed. With 1.14.5 the chip answered to
  `C5=1 C7=1 D2=1` at the first step, 8 s after power-on, and the setting was
  kept.
- Videos, from the new counts. Ten playbacks (360p to 1080p, 24, 25 and 30
  pictures a second): about 4 % of the pictures were lost, four of five of
  them at the display ("two due at once"), at about the same rate for 640x360
  as for 1920x1080. Decoding took 2 to 13 ms a picture and the display update
  8 to 11 ms, so neither is too slow. A picture was thrown away whenever the
  player came to it more than one picture time (33 to 42 ms) late. Three
  things in the player that make it late were found in the code; which share
  each had on the box is not measured:
  - A picture that is a little late is now shown, and the next one at the
    next refresh, instead of being thrown away. Only a picture more than
    0.1 s behind is passed over.
  - The sound clock, which times the pictures, stood still for up to 27 ms
    and then jumped, about 20 times a second: it ran on for at most 23 ms
    after each measurement, but the sound output measures only every 50 ms
    when it waits for room in its buffer. It now runs on for up to 100 ms.
  - Once a second the unchanged picture was sent to the display again
    (because the position had moved on), which waits for the next refresh,
    up to 17 ms. It is no longer sent when nothing changed.
  - The video log line now also says how long after its time a picture was
    taken (average and longest) and names the longest step of the player's
    main loop (network, Bluetooth, input, drawing the controls, ...), so the
    next report shows what is left.
  - To find what is left: a picture taken more than 25 ms after its time,
    and every dropped one, gets its own log line (at most six in 10 s) with
    how late it was and what the player did since the picture before it:
    each step of its main loop that took 3 ms or more, how long it slept and
    how long it had asked to sleep, the display update, and how old the
    sound clock's last measurement was. A picture dropped at the decoder
    says how long after the picture before it came, which tells a decoder
    that stood still from a clock that ran ahead. The 10 s line counts the
    pictures by how late they were taken (up to 8, 17, 33, 50 ms, later).
  - In this report an internal memory search ran in the background during
    all the videos (see below); it used processor time, too.
- Start-up and shut-down animation, on all boards. While the player gets
  ready (about 2 s on the TV box, where the screen was black until now) the
  BSPlayer tile pops in, the name rises under it and five equalizer bars
  move, then it fades into the first screen. *Shut down* and *Restart* show
  the same logo with the bars coming to rest and fade to black, in place of
  the small message; a shutdown from outside the player gets a short one.
  It uses the colours of the chosen theme. The first seconds after power-on
  (boot loader and kernel, about 4 s on the TV box) are still black: the
  player is not running yet. Seen on a PC only, not yet on a box.
- TV box, the search for Android's Wi-Fi settings. On a fresh card it starts
  at power-on, and the install waits for it. In the report Wi-Fi had joined
  the network after one minute, and the install still waited the full
  15 minutes; the search went on through all the video tests. The search now
  stops as soon as Wi-Fi works with a settings file, and the install goes on
  at once.

## 1.14.5 - 2026-12-17

**H96 Max+ / RK3328 TV box, from a 1.14.4 report: the Bluetooth chip answers,
but only at the end of a three minute search; videos are decoded in hardware,
and the player now says where a dropped picture was lost.**

- TV box Bluetooth. The report shows the chip (BCM4334B0) answering, loading
  its firmware and coming up as an adapter, on two starts, each time only at
  the last step of the pin search, about three minutes after power-on. It
  answered to none of the settings of GPIO1_C5 and GPIO1_C7 alone, nor to
  "C5=0 C7=0 D2=1", and at once when C5 and C7 were then set high. A pin that
  is let go keeps its level, so GPIO1_D2 was most likely still high: the
  three pins high is the likely working setting, not a proven one.
  - `boxbt` tries the three pins high first and keeps it if the chip answers,
    so Bluetooth should be there within the first minute. The old order
    follows it unchanged, so the sequence that worked stays as the fallback.
  - 1.14.4 logged "answered with none of 5 pin settings" although the chip
    had answered at that last step. The log now says what happened, and an
    answer that may depend on an earlier step is used but not kept.
- TV box video. The report confirms hardware decoding on the box: five
  YouTube videos (720p and 1080p H.264) on the hardware decoder, pictures on
  the display's video layer without a copy, no fallback. Pictures were still
  dropped; the report could not show where, because it had no counts.
  - Dropped pictures are now counted by cause: the decoder was late, the
    data came late (network, drive), or two pictures were due at once at the
    display. The statistics panel shows the three numbers, and the log gets a
    line every 10 s while pictures are lost and one at the end of each video,
    with the file's picture rate and how long decoding and the display update
    take. These lines are in the report.
  - After showing a picture the player now asks again how long to wait for
    the next one. Before, the wait was worked out first, and the time the
    display update took (up to one refresh) was not taken off it. Whether
    this was the cause of the drops is not known; the counts will show.
  - In the 1.14.4 report the videos played while "install to the internal
    memory" was writing (started twice). That alone can cost pictures, so
    judge playback when no install is running.
- TV box, "Install to the internal memory" looked stuck at "keeping the box's
  Wi-Fi settings (2-3 minutes)". From the report: before it writes anything,
  the install searches the first 8 GB of the internal memory for Android's
  Wi-Fi settings files. On this box that search covered 2 GB in about 9-10
  minutes, so the whole of it would take about 40 minutes; the install gave
  it 15 minutes and then went on. A second copy of the same search, started
  at boot, was running at the same time.
  - When Wi-Fi has already joined a network with one of the image's settings
    files, the install no longer searches at all: Android's files are not
    needed then. That is the case on this box.
  - Otherwise the message shows how far the search is (percent and MB) and
    that the install goes on after at most 15 minutes. Only one search runs
    at a time; the install waits for the one started at boot.
  - The system copy shows its percentage.
  - The same search is no longer started at every boot from the card once
    Wi-Fi works. In the report it was reading the internal memory in the
    background the whole time the videos played.

## 1.14.4 - 2026-12-17

**H96 Max+ / RK3328 TV box: videos are decoded by the processor's hardware
decoders, and the box searches for the pins that switch its Bluetooth chip
on. Neither has run on a box yet: the next report shows what they do.**

- TV box Wi-Fi, from a 1.14.3 report: the box joined its network (on the
  router's 5 GHz band) with the HS2734C module's settings file. The new
  kernel messages show what failed before: with the old file, on 2.4 GHz, the
  chip sent its authentication and got no acknowledgement ("AUTH status 5").
  Whether 2.4 GHz works with the new file is not known yet.
  - The file that got through is now recorded as the good one. In 1.14.3 a
    join in the first seconds after a switch was missed, so the search went
    on although Wi-Fi worked.
- TV box Bluetooth, from the same report: with DMA off the serial port still
  got no answer, and it saw a single interrupt, which is what a port looks
  like whose other side never raises its "ready" line. So the chip is most
  likely not switched on by the pins the image assumed.
  - The device tree no longer names those pins. A new tool (`boxbt`) drives
    them: it tries five settings of GPIO1_C5, GPIO1_C7 and GPIO1_D2 in turn,
    starts the Bluetooth driver again after each, and keeps the first one
    the chip answers with. That setting is used at once on later starts.
  - Each attempt is logged with the port's byte counts and "ready" line; the
    report includes the log. Not confirmed on a box: no setting may work.
- TV box video: hardware decoding. A 1.14.3 report showed every video
  decoded by the four processor cores ("h264_v4l2m2m: Could not find a valid
  device"): the RK3328's decoders had no driver in the kernel, and they are
  of a kind FFmpeg 4.4 cannot drive.
  - Kernel: the decoder drivers are built (rkvdec for H.264, HEVC and VP9;
    Hantro VPU for MPEG-2 and VP8).
  - FFmpeg: these decoders take one picture at a time through the kernel's
    V4L2 request interface. FFmpeg gets LibreELEC 11's patch for it
    (`board/h96maxplus/br-patches/ffmpeg`) and a small patch of ours, because
    that code looks for the devices with udev, which BSPlayer does not have.
    Only the TV box image is built this way.
  - Player: 8-bit H.264, HEVC, VP9, VP8 and MPEG-2 videos are tried on the
    hardware decoder first. Its pictures go to the display's video layer as
    they are, without being copied. Where the video layer is not in use
    (rotated videos, a display that refuses it) they are copied and shown
    the old way.
  - If the decoder does not take a video, the software decoder starts with
    the same data, so nothing is lost at the start. The reason FFmpeg gives
    goes to the log ("video: ffmpeg: ..."), together with the line that says
    which way the pictures take. 10-bit videos and Android Auto stay with
    the software decoder.
  - "Videos: hardware decoding" in the settings shows "on" on the box, and
    the "may stutter" warning no longer appears for videos up to 1080p in
    these formats.
  - Tested without a box: the patched FFmpeg 4.4.4 builds with the image's
    options, the player passes all host tests against it, and with the
    hardware decoder forced on a machine without one the switch to software
    works. Decoding on the box itself is untested.
- Statistics panel ("Statistics" in the settings): while a video plays it
  now says in one coloured line whether hardware decoding is working for
  this video ("WORKING", "being tried", "NOT in use", "off in the
  settings"), and shows the video part of the log live, the newest six lines with their
  age: which decoder was opened, what FFmpeg said if the hardware decoder
  refused the video, the switch to software, and which way the pictures
  take. The "Video" line names that way too: "decoder's pictures on the
  display's video layer, no copy", "copied to the display's video layer" or
  "drawn by the processor".
- The log line "video: pictures go to the display's video layer / are drawn
  by the processor" was never written (a counter was checked too late). It
  is now written once per video.
- Diagnostics report: the serial port statistics were missing in 1.14.3 and
  the pin list left out the serial port's pins; both are fixed.
- Orange Pi 5 Plus: the 1.14.3 image was not built. The build could not
  download Mesa 24.2.8: its server timed out three times and Buildroot's
  mirror does not carry that release. The build now fetches the archive
  itself before Buildroot starts: three rounds over three servers, each copy
  checked against the known checksum.

## 1.14.3 - 2026-12-16

**H96 Max+ / RK3328 TV box: the built-in Broadcom Wi-Fi starts with the
settings file of the module maker the chip's address names, and the report
now records why a join fails and whether the Bluetooth chip answers at all.**

- TV box Wi-Fi, from a 1.14.2 report: the report was saved 3 minutes after
  the start, while the search of the internal memory for Android's settings
  file was still running, so no other file had been tried. What the report
  does show: the image's settings file for the BCM4334 carries the transmit
  calibration of a Murata module (line for line Samsung's
  `nvram_net.txt_murata`), and the chip's own address (38:aa:3c:...) is one of
  Samsung Electro-Mechanics, whose modules (SWB-B52, SWB-B53) have their own
  files with other calibration values.
  - Photos of the board (RK3328_8D4_V1.1) show the module is an HS2734C.
    The settings file of that module's Android, as Volumio keeps it for these
    boxes, has the values of Samsung's SWB-B53 file, not the Murata ones.
  - The image now carries the HS2734C file and Samsung's two files for its
    own modules (`/lib/firmware/brcm/alt/`). On a chip with such an address
    the HS2734C file is used from the first start, before the network starts.
  - The files are tried in turn as before (three "status 16" in a row move on
    to the next); Android's own file, once the search finds it, goes first.
  - The search runs in the background and no longer holds up the switching.
    Its progress is in the report, and a failed join says that other chip
    settings are being tried.
- TV box Wi-Fi: the kernel log now has the chip firmware's own account of
  each join (network found, authentication sent, answered or not). Until now
  a failed join only showed as "failed"; with this a report tells a
  transmission that is never acknowledged from a refusal by the router.
- TV box Bluetooth, from the same report: the chip did not answer the first
  command on its serial port. The port no longer uses the DMA controller, and
  the report now shows how many bytes were sent and received on the port,
  whether the chip holds its "ready" line, and which pins are in use. This
  is a test with a read-out, not a confirmed fix: the pins of this board are
  still not known.

## 1.14.2 - 2026-12-16

**H96 Max+ / RK3328 TV box: the built-in Broadcom Wi-Fi now takes its radio
settings from the box's own Android, which is what lets it join a network.
The diagnostics report also shows how Android wires the Bluetooth chip.**

- TV box, from a 1.14.1 report of a box with a BCM4334 chip: the chip still
  found networks and still could not join one ("status 16"), with the clock
  and key-exchange changes of 1.14.1 in place. The chip's address shows a
  module of another maker than the one the image's settings file (NVRAM) is
  for; with the wrong file the chip receives but its transmissions do not
  reach the router. The right file is in the Android that is on the box:
  - on the first start from a card the internal memory is read once, in the
    background (2-3 minutes; nothing is written to it), and Android's
    settings files for the chip are copied to the card's settings partition;
  - the first of them is used at once. If the router still does not hear the
    chip, the next one is tried after three failed tries, until a join gets
    through; that file is then kept for every later start. **If joining
    fails right after the first start, wait a few minutes and try again.**
  - *Install BSPlayer to the internal memory* copies the files first, so
    they survive Android being replaced.
- TV box: the Bluetooth chip did not answer in 1.14.1 (no adapter in the
  Bluetooth view). Nothing is changed for it in this version; the report
  now holds the Bluetooth and Wi-Fi wiring from Android's device tree and
  the state of the box's control lines, which is what the fix needs.
- Not confirmed on a box yet.

## 1.14.1 - 2026-12-15

**H96 Max+ / RK3328 TV box: fixes for the built-in Broadcom Wi-Fi, which
found networks but could not join one, and its built-in Bluetooth. Game
controller buttons can be set per controller. Joining Wi-Fi now tells the
real reason when it fails, and the diagnostics report says much more about
Wi-Fi, Bluetooth and the video layer.**

- All boards: *Settings* -> **Game controller buttons**. Controllers differ
  in what their buttons send, so on some the button marked A did nothing and
  B confirmed. Press the buttons marked A, B, X, Y, L, R, Select and Start in
  turn; a button the controller does not have is skipped after a few seconds.
  The layout is remembered per controller model, the row shows the
  controller's name, and **Standard layout** undoes it.
- TV box, from a report of a box with a BCM4334 chip (every join ended with
  "association rejected, status 16", whatever the password):
  - the chip's 32.768 kHz clock was switched off by the kernel shortly after
    start-up, because nothing claimed it. It now stays on, at the exact rate.
  - the WPA key exchange is done by the system, not by the chip's old
    firmware (the setting Raspberry Pi OS uses for these chips).
- *Save diagnostics report* failed on NTFS drives that Windows had flagged as
  "dirty" (unplugged without ejecting): the box mounts those read-only. The
  report is now written anyway.
- Wi-Fi: "Could not join ... check the password" was shown for every failure.
  The message now says what happened: the password was not accepted, the
  router refused or did not answer, or the network was not found. It waits
  40 instead of 25 seconds before giving up.
- *Network* shows the driver of each Wi-Fi adapter, for example
  "Wi-Fi (wlan0, brcmfmac)".
  - Wi-Fi power saving is off.

  Not yet confirmed on a box which of these was the cause.
- TV box: the Bluetooth half of the Broadcom module (BCM4334, BCM4330) is
  set up, so the *Bluetooth* menu works without a USB dongle. Not yet tried
  on a box.
- The diagnostics report now has: the Wi-Fi driver's own messages while
  joining, the networks in range with their signal, the chip's clock, the
  display's layers as the kernel sees them, the processor's temperature and
  speed. When the display refuses the video layer, the kernel's reason is
  recorded, and the player log says for every video which way its pictures
  go.
- The message after saving a report is shorter: on a small screen only its
  end ("failed: ...") was readable although the report had been saved on the
  card.

## 1.14.0 - 2026-12-14

**A new About page shows which release is running: version, release date,
board, build date, system, and what the release is about.**

- *Settings* -> **About BSPlayer** opens it. The release date and the headline
  come from this changelog when the image is built.

## 1.13.1 - 2026-12-14

**H96 Max+ / RK3328 TV box: two fixes found in a diagnostics report from a
box running 1.13.0. The built-in Wi-Fi chip was never switched on, and the
display's video layer was never used.**

- Wi-Fi: the controller the chip sits on never started, because the kernel
  waited for a part of its power switch that was never loaded ("pwrseq: reset
  control not ready"). The chip's enable line is now simply held on.
- Videos: 1.13.0 still drew every picture with the processor ("the display
  refused the video planes"). The player assumed the display's layers stack
  in the order of their numbers; on the RK3328 the top ("cursor") layer has a
  lower number than the video layer, so no combination was even tried. Layers
  are now ordered by kind.
- Firmware and settings files for Broadcom BCM4334 (AP6334, HS2734C), BCM4330
  (AP6330), BCM43362 (AP6210), BCM43430 (AP6212) and BCM43455 (AP6255), and
  for Realtek RTL8703BS / RTL8723CS. New drivers: Realtek RTL8723BS and
  RTL8723DS.
- The Wi-Fi chip is now also found on boxes that wire it to the second SD
  controller.
- *Network* now shows, when there is no Wi-Fi: **Built-in Wi-Fi chip:** its
  name and number, and whether a driver took it. The chips SSV6051P, ESP8089
  and RTL8189ES/FS have no driver in the Linux kernel: with one of those, use
  a USB Wi-Fi adapter or the network cable.

Not yet tried on a box.

## 1.13.0 - 2026-12-13

**H96 Max+ / RK3328 TV box: BSPlayer can be installed in the box itself, and
Android can be backed up and restored. Smoother videos and built-in Wi-Fi on
the box, and a statistics panel on all boards.**

- TV box: videos are now shown and scaled by the display chip's video layer.
  The RK3328 has one overlay layer and one "cursor" layer; the player wanted
  two overlay layers, so it drew every picture with the processor, which
  stuttered from 720p up. The cursor layer now carries the controls.
- TV box: driver and firmware for the Broadcom BCM43342 ("SP6330") Wi-Fi chip
  of many of these boxes (Armbian's kernel patch and firmware). The
  diagnostics report now names the box's Wi-Fi chip.
- All boards: *Settings* -> **Show system statistics** shows a small panel in
  the corner, also over a video: processor load per core, speed, temperature,
  memory, and how a video is decoded and shown, with pictures shown and
  dropped.

- Three new rows in *Settings* on the TV box image, for when BSPlayer runs
  from the microSD card:
  - **Back up the box's system (Android)** copies the whole internal memory,
    compressed, to a USB drive (folder `BSPlayer-backup`).
  - **Install BSPlayer to the internal memory** erases Android and copies
    BSPlayer and your settings into the box. Afterwards the box starts
    BSPlayer without a card; a BSPlayer card in the slot still starts first.
  - **Restore the box's system from the backup** writes the newest backup
    back.

  Each asks before it starts and shows its progress. The box's own boot
  loader is kept, so the card keeps working whatever happens. See *H96 Max+*
  in the README. Not yet tried on a box.

## 1.12.1 - 2026-12-13

**The H96 Max+ / RK3328 TV box image now starts from the card with Android
still installed.**

- The box image's boot loader is now the one the Multitool uses, written in
  Rockchip's legacy layout (`idbloader.img`, `uboot.img` at 8 MiB,
  `trust.img` at 12 MiB). Android's own boot loader on the box checks the
  card for exactly this layout and starts it, so there is no need to erase
  the internal memory: take the card out and the box starts Android again.
  The 1.12.0 image used a mainline U-Boot layout that Android's loader does
  not read, so the box went straight to Android. Confirmed on an H96 Max+
  RK3328 with Android installed: the card starts BSPlayer.

## 1.12.0 - 2026-12-13

**A new image for the H96 Max+ and other RK3328 TV boxes, and a sound quality
setting for YouTube Music.**

- New image `BSPlayer-1.12.0-H96MaxPlus-RK3328.img.gz` for RK3328 Android TV
  boxes such as the H96 Max+ (4 GB RAM, 32/64 GB). It has the same player as
  the other images: music, videos, YouTube and YouTube Music, Android Auto,
  retro games and Cab Rush. Sound goes to HDMI, the AV jack, the optical
  output or a USB/Bluetooth device; the network is the box's Ethernet port
  or a USB Wi-Fi stick. Not on this image: Dreamcast games (the Mali-450 GPU
  is too old for Flycast) and the box's own Wi-Fi/Bluetooth chip in most
  boxes. Videos are decoded by the CPU, so 720p is the comfortable limit.
  The box starts Android from its internal memory before it looks at the
  card: see *H96 Max+* in the README for how to boot BSPlayer from the card.
  **This image has not been tried on a box yet.**
- *Settings → YouTube Music: sound quality* sits under *YouTube: video
  quality*: standard (AAC, 128 kbit/s, as before), high (Opus, about
  160 kbit/s) or data saver (about 50 kbit/s, handy on a phone hotspot). A
  change applies from the next song.

## 1.11.1 - 2026-12-12

**A tidier menu bar and player bar.**

- The menu on the left is now in four groups (listen, online, browse, system)
  with a small key cap for each shortcut instead of loose digits, a play-tile
  logo, and no cramped footer; *YouTube Music* is shown as *YT Music* where
  the full name did not fit. Every menu still fits on one screen, from 1080p
  down to 480x320 panels, where the group lines and key caps give way.
- The player bar: the track and its artist and album on the left (tap it to
  open Now Playing), stop, shuffle, previous, play, next and repeat in one
  row with play in the middle of the progress bar, and the output button
  next to its device name and the volume on the right. It shares the menu's
  colour so the two read as one frame.

## 1.11.0 - 2026-12-12

**Dreamcast and NAOMI games in Flycast, on the Orange Pi 5 Plus.**

- The Orange Pi 5 Plus image now has **Flycast**, the open-source Dreamcast
  emulator, for your own games: put disc images (`.chd`, `.gdi`, `.cdi`,
  `.cue`) in `Games` or `ROMs` on the drive and they appear in **Retro Games**
  with a *DREAMCAST* badge; NAOMI / Atomiswave ROM sets are listed from folders
  named after them. No game and no BIOS is in the image. Opening one hands the
  display, the keys, the game pads and the sound output to Flycast; Tab opens
  its menu, and holding Esc or a pad's Home button for a second brings
  BSPlayer back, with the music where it was. Flycast's settings, VMU files
  and save states are kept in the data partition.
- Under the hood: the Mali-G610 GPU is driven by the kernel's panthor driver
  (loaded on first use) with its firmware from linux-firmware, Mesa 24.2 with
  the panfrost driver, and SDL2 on KMS/DRM with OpenGL ES. The Raspberry Pi 3B
  image is unchanged and does not list these files.
- Retro Games has a *Dreamcast* filter; the page header names the platforms
  the board can play.
- CI: the manual "Run workflow" button takes a list of boards to build.
- Not yet tried on the board: CI builds the image and runs the player with a
  stand-in for Flycast (`tests/fake-flycast.sh`).

## 1.10.0 - 2026-12-12

**Cab Rush: a built-in arcade taxi game.**

- **Retro Games** now has a game of its own, no download needed: **Cab Rush**,
  an original top-down arcade taxi game. People wave at the kerb; stop next to
  them, then race them to the hospital, the stadium, the harbour or one of
  eight other places before their patience runs out. Quick rides pay more and
  add seconds to the clock, consecutive quick rides build a combo, close passes
  and drifts pay tips, and the shift ends with a rank from E to S. The best
  score is kept. Keyboard, game pad and touch controls, with the same buttons
  as the Game Boy games (Up/A gas, Down/B brake, Start, Select = horn). The
  city, the cars and the sounds are drawn and synthesised by the player.
- The games list shows Cab Rush first; the Home card and the Retro Games tile
  mention it when the Game Boy library is not downloaded yet, and the download
  panel moved under the game.
- Not yet tried on the boards: CI runs the game headless (`--taxi-test`) and in
  the off-screen render test.

## 1.9.2 - 2026-12-11

**One image per board, with the newer kernels.**

- The newer kernels from the *NewKernel* test images are now the only ones:
  Raspberry Pi's 6.18 kernel (rpi-6.18.y) on the Raspberry Pi 3B, mainline
  Linux 7.3 on the Orange Pi 5 Plus. The images built with the old kernels
  (6.1 on the Pi, 6.18 on the Orange Pi) are gone.
- The images are named `BSPlayer-<version>-RPi3B.img.gz` and
  `BSPlayer-<version>-OrangePi5Plus.img.gz` again; there are no
  `-NewKernel` files any more.
- RTL8811AU/8821AU USB Wi-Fi (TP-Link Archer T2U Nano etc.) on the Pi now uses
  the kernel's own rtw88 driver instead of the separate rtl8821au driver.

## 1.9.1 - 2026-12-10

**Touch screen test, for HDMI touch screens whose touch does nothing.**

- *Settings → Touch screen test* lists the USB touch controllers with the
  kernel driver each one has, every input device with a live event counter
  and its latest event, and draws where BSPlayer sees your touches.
- Try another driver for a controller without restarting: Multitouch
  (standard, Windows 8 or eGalax settings), Generic HID, or eGalax USB
  (usbtouchscreen). A tried driver goes back by itself after 15 seconds
  unless you keep it; a kept driver is set again at every start and replug.
- Touch controllers that report contact as a finger or pen tool, without a
  touch button, now work as touch screens.

## 1.9.0 - 2026-12-10

**Home dashboard and Retro Games.**

- **Home** is the new start screen: a card for what is playing, a card to
  continue the last game, and a tile for every menu with its status (tracks,
  videos, games, network, Bluetooth, output, theme). The sidebar has an icon
  and a colour for every menu. Esc now goes back to Home.
- **Retro Games** plays Game Boy and Game Boy Color games, with sound, on the
  built-in Peanut-GB emulator. *Download library* fetches the free Homebrew Hub
  collection once (about 1,370 games, demos and tools, about 930 of them games,
  with screenshots, about 250 MB) to the music drive; from then on it plays
  offline. *Update* fetches only what is new. Your own `.gb`/`.gbc` files in a
  `Games` or `ROMs` folder show up too. The library is downloaded rather than
  built into the image because most entries do not state a licence that allows
  passing them on.
- Search, filters (Recent, Game Boy, Game Boy Color, games, demos, your own),
  battery saves, and *continue where you stopped* for the 12 most recent games,
  also after a power cut. Music pauses while you play and resumes after.
- Controls: keyboard, USB game pads (Xbox, PlayStation, Switch and most
  generic pads; the kernel now includes their drivers) and touch buttons on a
  touch screen. Game pads also move through the menus.
- The number keys follow the new menu order: 1 Home, 2 Now Playing, 3 Library,
  4 Videos, 5 Retro Games, 6 YouTube, 7 YouTube Music, 8 Android Auto,
  9 Folders, 0 Settings.
- **Videos:** the controls have a volume slider (drag it or tap it; the
  speaker mutes), next to the level.
- **Settings** scrolls as one page: the system information now follows the
  last setting instead of taking a third of the screen, so far more settings
  fit. The mouse wheel scrolls the page without moving the selection, and a
  touch drag scrolls from anywhere on it.
- Not yet tried on the boards: the emulator and the downloader were tested on
  a PC with real Homebrew Hub games; CI runs generated test ROMs.

## 1.8.0 - 2026-12-06

**Android Auto: Google Maps navigation on the player's screen.** Connect an
Android phone with a USB cable and its Android Auto car screen fills the
display: Google Maps with live turn-by-turn navigation, voice guidance,
traffic and destination search, plus the phone's other car apps. Location and
internet come from the phone (its GPS and mobile data).

- Touch works like on the phone; a mouse and the keyboard work too (Enter,
  Backspace = back, H = home, Space, N/B, volume). Esc returns to BSPlayer,
  and the navigation voice keeps talking while you use the player.
- The phone's sound plays through the chosen output with the volume and the
  equalizer, Bluetooth speakers included.
- New **Android Auto** menu entry (key 6) with the connection status and the
  phone setup steps. The keys of the views after it moved by one: Folders is
  now 7, Queue 8, Playlists 9.
- First time: the phone may need *Unknown sources* turned on in Android Auto's
  developer settings (see the README).
- Not yet: wireless Android Auto, the microphone (voice commands, calls).
- Built with the open-source aasdk library and its published head-unit
  certificate, in a separate GPL-3.0 helper program (`bsp-aa`). Not certified
  by Google. Not yet tried with a real phone: the player side was tested in CI
  with a simulated phone that streams H.264 and receives the touches.

## 1.7.5 - 2026-12-06

**YouTube playback fix.** Tested this time against live YouTube on a PC, with the
player's own YouTube code (search, play, seeking) before the release.

- YouTube refused the streams (403 Forbidden): with a JavaScript engine on
  board, yt-dlp asks as YouTube's TV app, whose streams may only be read a few
  seconds later. The player now asks as the Apple Vision app first: 720p H.264
  with sound, in about 2 seconds, without JavaScript (which is slow on the
  Raspberry Pi 3) and without waiting. Other apps are tried when YouTube
  refuses (bot check, no playable format); for the TV app the player waits
  until YouTube allows the stream.
- Live streams (24/7 radios) are no longer listed in YouTube search: they
  cannot be played here.
- New `tests/youtube-live.py`: runs the player's YouTube helper against live
  YouTube on a PC.

## 1.7.4 - 2026-12-06

**YouTube "not a bot" check, and garbled text.**

- When YouTube answers *"Sign in to confirm you're not a bot"*, the player now
  tries other ways of asking (YouTube's TV, Android VR / iOS and Safari / mobile
  clients) and remembers the one that worked. If YouTube still refuses, the
  message says what to do: update the YouTube support in Settings, or give the
  player your YouTube cookies as `youtube-cookies.txt` on a USB drive or the
  MUSIC partition (see the README).
- The Wi-Fi password field showed broken characters instead of dots, and some
  messages showed "â" instead of a dash, quotes or "…" (since 1.7.0).

## 1.7.3 - 2026-12-06

**Wi-Fi fix.** Since 1.7.0, Wi-Fi never started on any board: the player
showed "No Wi-Fi adapter" or "Wi-Fi is starting…" even with a working adapter.
The network service started the Wi-Fi program (wpa_supplicant) with an option
that this build of it does not have, so it quit at once. The Wi-Fi adapter
itself was found and its driver loaded fine (confirmed with a diagnostics
report from an Orange Pi 5 Plus with a Tenda MT7601U stick).

- A Wi-Fi adapter is now ready within seconds of starting. Before, each
  Ethernet port without a cable delayed it by about 10 seconds (35 seconds on
  the Orange Pi 5 Plus with its two ports and a USB-C hub).
- The diagnostics report now includes the Wi-Fi program's log.

## 1.7.2 - 2026-12-05

**Two more images: the same player with newer Linux kernels.** Each board now
has a second image to try:

- **Raspberry Pi 3B, newer kernel**: Raspberry Pi's current kernel (6.18,
  long-term series) instead of 6.1. More USB Wi-Fi chips work with the
  kernel's own drivers (the TP-Link Archer T2U Nano no longer needs a separate
  driver), and Bluetooth and USB have three more years of fixes.
- **Orange Pi 5 Plus, newer kernel**: the newest Linux release (7.3) instead
  of 6.18, with the newest RK3588 support.

The normal images are unchanged and stay the recommended ones. The newer
kernel images are for testing: if something works worse with one, use the
normal image and please report it.

## 1.7.1 - 2026-12-05

**Wi-Fi on the Raspberry Pi 3B, and an on-screen keyboard.** In 1.7.0 the Pi
did not find USB Wi-Fi sticks. YouTube search and Wi-Fi passwords can now be
typed without a keyboard.

### Fixed
- Raspberry Pi 3B: the firmware for USB Wi-Fi sticks (MediaTek MT7601U,
  Realtek, Ralink) was missing from the image. The build now checks for it.
  (The kernel's drivers are also stored uncompressed now, as on the Orange Pi;
  this was not needed, the Pi could already load compressed ones.)
- Bluetooth pairing: the code dialog could stay on screen with the code of an
  earlier attempt (for example after the pairing was refused because
  "Visible to phones" had timed out, a message the dialog then covered). A
  refused or replaced request now closes the old dialog, and a code is never
  shown for more than 45 seconds.
- Diagnostics report: the Bluetooth section now lists the adapter (address,
  device class, profiles, visibility) and the known devices.

### Added
- On-screen keyboard for touch screens and mice: tap the YouTube or YouTube
  Music search box, or the Wi-Fi password field, and a keyboard comes up at the
  bottom of the screen (letters with Shift and caps lock, a page with digits
  and symbols, delete, hide, and Search or Connect).
- USB Wi-Fi with the Realtek RTL8811AU/RTL8821AU chip, such as the TP-Link
  Archer T2U Nano: on the Raspberry Pi 3B with the rtl8821au driver, on the
  Orange Pi 5 Plus with the kernel's rtw88 driver and its firmware.

## 1.7.0 - 2026-12-05

**YouTube and YouTube Music.** BSPlayer can now search and play YouTube, over
a network cable or Wi-Fi.

### Added
- **YouTube** view (key 4): search with a USB keyboard, a grid of results with
  thumbnails, and videos play fullscreen in the same player as your own videos
  (seeking, resume where you stopped, Bluetooth audio delay). A adds just the
  sound of a video to the music queue.
- **YouTube Music** view (key 5): search songs and artists. Enter plays the song
  and queues the other results after it; A adds a song to the queue. The queue,
  playlists, shuffle, repeat, the equalizer and Bluetooth speakers work as for
  your own music.
- **Network** view: Ethernet status, and Wi-Fi networks to join with a password
  (saved on the card). Raspberry Pi 3B: built-in Ethernet and Wi-Fi. Orange Pi
  5 Plus: both Ethernet ports, and USB Wi-Fi adapters. USB Ethernet adapters
  and common USB Wi-Fi adapters (Realtek, MediaTek, Ralink) work on both.
- Settings: **YouTube video quality** (automatic: 720p on the Pi 3B, 1080p on
  the Orange Pi) and **Update YouTube support** (downloads the newest yt-dlp
  when YouTube changes its site).
- The time is set from the internet.

### Changed
- The view keys: 4 = YouTube, 5 = YouTube Music, 6 = Folders, 7 = Queue,
  8 = Playlists, 9 = Devices. Bluetooth, Network, Equalizer and Themes are in
  the menu (Tab steps through all views).
- The images are larger (Python 3.11, QuickJS and yt-dlp for YouTube, Wi-Fi
  firmware).

### How it works
A small helper (`ythelper.py`, Python) uses yt-dlp to search YouTube and find
the streams, and passes them to the player over a local connection. Nothing on
the player can be reached from the network.

## 1.6.2 - 2026-12-05

### Fixed
- **Orange Pi 5 Plus: still no picture with 1.6.1.** The boot loader built
  by BSPlayer (U-Boot 2026.01) never starts on board revision v1.2, so Linux
  never ran. Armbian's build of the same U-Boot version does start on the
  same board (tested). The image now contains Armbian's boot loader unchanged
  (DDR init v1.20, U-Boot 2026.01, TF-A 2.13); see
  `board/opi5plus/u-boot/README.md`.
- **The MUSIC partition was created in the wrong place** (1.6.1): on the
  first boot it was put in the small gap before the boot partition, over the
  Orange Pi boot loader (on the Raspberry Pi in the 1-4 MiB gap). It is now
  created after the settings partition, and is never formatted if it starts
  before it.
- **Orange Pi 5 Plus: the USB-C port (not the power port) did not work.**
  The kernel built its USB controller as host-only, so the USB-C port's
  controller chip (FUSB302) never started and the port's 5 V stayed off.
  The controller is now built as dual-role, so USB-C sticks, hubs and
  adapters work there.

### Note for boards with a boot loader in the SPI flash
The RK3588 starts a boot loader in the board's SPI flash before the SD card.
An old Orange Pi boot loader there (2023, U-Boot 2017.09) does not start
BSPlayer: the screen stays black. Erase the SPI flash once (for example from
Orange Pi's own OS: `sudo dd if=/dev/zero of=/dev/mtdblock0 bs=1M count=16`).

## 1.6.1 - 2026-12-04

### Fixed
- **The Orange Pi 5 Plus image did not build** (1.5.3 and 1.6.0 have no
  Orange Pi download): U-Boot 2026.01 keeps its licence file as a link, and
  copying it failed. This release contains everything from 1.5.3 and 1.6.0.

## 1.6.0 - 2026-12-04

**Smooth video on the Raspberry Pi 3B.** Videos stuttered and drifted away
from the sound, even 720p H.264 that the GPU decodes easily: the processor
then converted and scaled every picture to the screen size and copied it to
the screen, about 24 MB of work per picture at 1080p.

### Changed
- **Video pictures go to a hardware video plane.** The decoded picture is
  handed to the display controller as it is (YUV), and the display hardware
  scales it to the screen. The processor only copies the decoded picture once.
- **The controls, subtitles and mouse pointer are on a transparent layer
  above the picture**, redrawn only when they change (not for every picture).
- Works on both boards wherever the display offers the planes. Otherwise, or
  for rotated videos, pictures are drawn by the processor as before. The
  player log says which is used (`gfx: video layer ...`).

## 1.5.3 - 2026-12-04

### Fixed
- **Orange Pi 5 Plus: black screen.** Linux 6.18.y dropped a line from the
  RK3588 HDMI driver (a stable-series backport without the change it depends
  on), so the HDMI outputs were never connected to the display controller:
  no picture at all, not even boot messages. The image now carries a small
  kernel patch that restores it.
- **Orange Pi 5 Plus: the board did not start from the SD card** (seen on
  board revision v1.2). The boot loader is now mainline U-Boot 2026.01 with
  upstream TF-A 2.13 (the combination Armbian uses), with Rockchip's DDR init
  v1.24.
- **The MUSIC partition was never created** on the first boot (both boards):
  the `sfdisk` tool was missing from the image.

## 1.5.1 - 2026-12-04

### Fixed
- **Orange Pi 5 Plus: no picture, the board never started** on newer boards
  (seen on board revision v1.2). The memory set-up firmware that runs before
  the boot loader was too old (Rockchip DDR init v1.12) for their RAM. The
  image now uses Rockchip's current firmware (DDR init v1.24, BL31 v1.56).

## 1.5.0 - 2026-12-04

**Videos.** BSPlayer now plays video files from the same USB drives and SD card
as your music.

### New
- **Videos section** (key 3): a thumbnail grid of every video, with folder
  chips and **Continue watching**. Thumbnails are made in the background and
  cached on the settings partition (at most 4 MB).
- **Fullscreen playback** with on-screen controls: play/pause, back 10 s,
  forward 30 s, previous/next video, a progress bar to drag. Keyboard: Space,
  ←/→ seek, ↑/↓ volume, N/P next/previous video, Esc back.
- **Touch:** tap to show or hide the controls, double-tap the left or right side
  to seek.
- **Music and video stay apart:** starting a video pauses the music. Afterwards
  the music is still paused at the same position.
- **Resume:** a video you stop continues where you left it. BSPlayer asks
  "Continue watching?" (or always continues / always starts over, see
  Settings).
- **Up next:** at the end of a video the next one in the folder starts after a
  5-second countdown (can be turned off).
- **Options sheet** (O): audio track, subtitles, picture (fit with black bars,
  fill, stretch) and audio delay for Bluetooth speakers.
- **Subtitles** from `.srt` files next to the video (`Movie.srt`,
  `Movie.en.srt`) and text subtitles inside MKV/MP4 files. Three sizes.
- **Hardware H.264 decoding on the Raspberry Pi 3B** (up to 1080p30) through
  the VideoCore decoder. The GPU memory is raised from 64 to 128 MB for it.
- **"This video may stutter" warning** before playing a video that is more than
  the board can decode smoothly, with *Play anyway*.
- **Six new settings:** resume, play next, subtitles, picture, hardware
  decoding and Bluetooth audio delay.

### Changed
- View keys: Videos is key 3, so Folders is 4, Queue 5, Playlists 6, Devices 7,
  Bluetooth 8 and Equalizer 9. Themes has no number key any more (Tab or
  click). Settings stays 0.
- The Devices view and the sidebar count videos separately from tracks.

### Known issues
- Videos are drawn by the processor, not by a hardware display plane, so 1080p
  uses noticeably more CPU than 720p.
- The Orange Pi 5 Plus decodes video in software; its hardware video decoder is
  not supported yet. Videos above 1440p get the stutter warning there.
- Video playback is not yet tested on hardware.

## 1.4.0 - 2026-12-04

**TinyMusicOS is now called BSPlayer**, like the player it runs. The project has
moved to <https://github.com/bhagu99/BSPlayer> (old links redirect).

### Changed
- **Image files are named `BSPlayer-<version>-<board>`**, e.g.
  `BSPlayer-1.4.0-RPi3B.img.gz` and `BSPlayer-1.4.0-OrangePi5Plus.img.gz`.
- **The SD card's partitions are labelled `BSPBOOT` and `BSPDATA`** (were
  `TMOSBOOT` / `TMOSDATA`). On a PC the boot partition, which holds the
  diagnostics report, now shows up as **BSPBOOT**.
- **The system calls itself BSPlayer:** the Settings info line, the console
  login banner, the release file `/etc/bsplayer-release` and the kernel log
  messages (`bsplayer: ...`). The device name is `bsplayer`.

### Known issues
- Same as 1.3.1: the Waveshare 7" HDMI touch screen is still being investigated,
  and the Orange Pi 5 Plus is not yet tested on hardware.

## 1.3.1 - 2026-12-03

Touch-screen investigation and diagnostics-report fixes. Nothing changes in
normal use.

### Changed
- **Release files carry the version**, e.g. `TinyMusicOS-1.3.1-RPi3B.img.gz` and
  `TinyMusicOS-1.3.1-OrangePi5Plus.img.gz`.
- **Diagnostics report records the touch screen.** After you press *Settings →
  Save diagnostics report*, the player asks you to tap the screen for 10
  seconds. In that time it records the raw USB data of every touch and input
  device. That shows whether the screen sends anything at all, even if the
  touch driver drops it.
- **The report contains each HID device's report descriptor** (how the
  touch controller formats its data).
- **Settings shows how many raw events each touch device has sent**, e.g. "no
  taps yet, 0 events received". The first 60 events are written to the
  player log exactly as received.
- **Settings keeps the result of the last report** on a "Report:" line.

### Fixed
- **Report on NTFS USB drives:** if Windows did not close the drive cleanly
  (no *Safely Remove*, or Windows Fast Startup), Linux will not write to it.
  The message on screen now says so, instead of just "saved on boot
  partition". Eject the drive safely in Windows and try again.
- **Report on USB drives:** making a drive writable for a moment now tries
  again with the drive's own mount options, and the reason for any failure
  goes into the report.
- **MUSIC partition:** it is now checked on every boot. Before, a leftover
  "already done" marker from an earlier install could stop it from ever being
  created, with nothing in the log. Every reason for skipping it is now logged.

### Known issues
- The Waveshare 7" HDMI touch screen (USB `0eef:0005`) is detected but sends
  no touch events on the Raspberry Pi 3B. A report from this version will
  show whether the cause is the screen or its power, or the driver. The Pi
  also logs *undervoltage* with that screen: use a 5 V / 2.5 A supply.
- Orange Pi 5 Plus: not yet tested on hardware.

## 1.3.0 - 2026-12-03

**New board: Orange Pi 5 Plus.** Each board has its own image:
`TinyMusicOS-RPi3B.img.gz` and `TinyMusicOS-OrangePi5Plus.img.gz`.

### Added
- **Orange Pi 5 Plus (RK3588, 64-bit):** mainline Linux 6.18 LTS, U-Boot
  2024.10, boots from the microSD card.
  - Both HDMI outputs work, for picture and sound (*HDMI* and *HDMI 2* in
    Settings).
  - The 3.5 mm jack works (ES8388 codec, switched on at boot).
  - USB storage, keyboards, mice and USB touch screens work.
  - Bluetooth works with a USB dongle: Realtek-based dongles (firmware
    included) or CSR8510 dongles.
- **Bluetooth also starts when the adapter appears later** (a USB dongle
  plugged in after boot).

### Changed
- **Shared scripts find the boot card automatically**, so mounting, the
  MUSIC partition and the diagnostics report behave the same on both boards.
- **For developers:** `./build.sh --board rpi3b|opi5plus`, output in
  `output/<board>/`; CI builds both boards in parallel.

### Known issues
- Orange Pi 5 Plus: not yet tested on hardware. Boot settings are in
  `extlinux/extlinux.conf`, the serial console runs at 1,500,000 baud.
- Waveshare 7" HDMI touch screen still not responding (see 1.3.1).

## 1.2.3 - 2026-12-03

### Added
- **Live touch check in Settings:** the info panel shows a tap counter and
  the position of the last tap for each touch device. If no touch screen
  is found, it lists every input device the system sees.
- **The player log records each input device**: USB id, axes and ranges,
  the first taps, and the devices it ignores.
- **The diagnostics report is also copied to plugged-in USB drives** and
  the MUSIC partition, and the result is shown on screen.

### Known issues
- Touch on the Waveshare 7" HDMI screen still does not work.
- Copying the report to USB drives fails silently on some drives (fixed in
  1.3.1).

## 1.2.2 - 2026-12-03

### Fixed
- **Bluetooth audio works.** The Bluetooth service blocked during start-up,
  so the audio part (A2DP) never started: phones could pair but not play,
  and speakers could not be used. Confirmed working on a Raspberry Pi 3B.
- **Taps hit the right place:** taps used the previous finger position,
  because touch drivers send the touch before its coordinates.
- **Touch screens plugged in after start-up are detected** (the player
  checks again every 3 s).
- **Bluetooth stops cleanly on shutdown**, before the settings partition is
  released.

### Added
- **Settings → Save diagnostics report:** writes `bsplayer-report.txt` (input
  devices, USB devices, Bluetooth state and logs, player and kernel log) to
  the SD card's boot partition, readable on any PC.

## 1.2.1 - 2026-12-03

### Fixed
- **Bluetooth pairing:** pairing could fail with "authentication error" when
  the player started before the Bluetooth service. Pairing now shows the
  6-digit code to confirm on screen, asks before accepting a device, and
  shows the PIN for older devices.
- **Touch drivers load automatically.** Automatic loading of kernel drivers
  never worked. USB multitouch, Goodix and FT5x06 touch controllers and DSI
  panel drivers are now built into the kernel.
- **Waveshare DSI screen options in `config.txt`** corrected.

### Added
- **Forget a Bluetooth device**, or forget all of them.
- **Settings shows the detected touch device.**

## 1.2.0 - 2026-12-03

### Added
- **Bluetooth audio (no network or PulseAudio needed):**
  - **Phone → player:** BSPlayer is a Bluetooth speaker. Music from the phone
    plays through the equalizer, volume and selected output. The track title
    is shown, and play/pause/next are sent back to the phone.
  - **Player → speakers or headphones:** connected Bluetooth speakers become
    an output, are selected on connect, and reconnect after a restart.
  - **Bluetooth menu:** power, "visible to phones", scan, pair, connect,
    disconnect and forget. Pairing is only accepted while the player is
    visible or when it started the pairing itself.
- **Touch screens:**
  - Supported: USB touch screens, the official 7" DSI display, Waveshare
    DSI panels and 3.5" SPI screens. `config.txt` has one line to enable
    each screen type.
  - Tap to play or open, drag to scroll lists, and set the touch
    orientation in Settings.
  - The layout adapts down to 480×320.

### Changed
- The serial console moves to `ttyS0` (Bluetooth uses the main UART).

## 1.1.0 - 2026-12-03

### Added
- **10-band equalizer** (31 Hz to 16 kHz, ±12 dB) with 10 presets and
  automatic protection against clipping. It uses no CPU when it is off or
  flat.
- **16 colour themes** (13 dark, 3 light, high contrast), applied instantly
  and saved. Press **T** to cycle through them.

### Changed
- The player is now called **BSPlayer**. Existing settings and data are
  kept.

## 1.0.0 - 2026-12-02

First release: **TinyMusicOS for the Raspberry Pi 3 Model B.**

- Boots straight into a fullscreen music player. There is no desktop, no login
  and no network.
- Plays MP3, FLAC, OGG, Opus, WAV and AAC from USB drives (FAT32, exFAT,
  NTFS, ext4) and from a MUSIC partition the SD card creates on first boot.
- Sound through the 3.5 mm jack, HDMI or a USB DAC.
- Uses a keyboard and mouse. The system is read-only, so pulling the power
  is safe.
