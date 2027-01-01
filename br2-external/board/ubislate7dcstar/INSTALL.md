# BSPlayer on the Datawind UbiSlate 7DC Star

**Experimental, not yet tested on hardware.** So far there is the start, the screen, touch and
the volume and power keys. Sound, Wi-Fi and Bluetooth do not work yet.

BSPlayer goes into the tablet's **recovery** partition and a folder on its storage. Android and
its data stay as they are, and a normal power-on still starts Android. What you give up is the
stock recovery menu, until you put it back (last section).

You need: a PC with `adb`, Python 3.8 or newer and
[mtkclient](https://github.com/bkerler/mtkclient) with its USB driver, and a charged tablet.

> Never write to `preloader`, `uboot`, `nvram`, `protect_f`, `protect_s` or `seccfg`. Every write
> in these steps names `recovery`.

## 1. Read the stock images (once) and keep them

With the tablet switched off, start the command, then plug in the USB cable (some tablets need a
volume key held down while plugging in):

```
python mtk.py r bootimg,recovery boot.img,recovery.img
```

If it does not know these names, stop and report what `python mtk.py printgpt` prints; do not write
anything by guessed addresses.

Both files should be 6291456 bytes. Copy them to a safe place: `recovery.img` is the way back.

## 2. Make the boot image

In the unpacked BSPlayer folder:

```
python mtkboot.py pack --stock recovery.img --ramdisk ramdisk.cpio.gz -o bsplayer-recovery.img
```

It joins the tablet's own kernel with BSPlayer's RAM disk, says what the kernel can do, and which
root filesystem file to copy. If it prints `MISSING`, `NOTE` or `ERROR`, stop there and report
the output.

## 3. Copy the system to the tablet

With Android running and USB debugging on (use `rootfs.ext4` if step 2 said so):

```
adb shell mkdir /sdcard/bsplayer
adb push bsplayer/rootfs.squashfs /sdcard/bsplayer/rootfs.squashfs
adb shell ls -l /sdcard/bsplayer
```

The size must be the same as on the PC. A FAT32 micro SD card with the same `bsplayer` folder
works too, and is looked at first.

## 4. Write the recovery partition

Tablet off, as in step 1:

```
python mtk.py w recovery bsplayer-recovery.img
```

Android 4.4 can put its own recovery back when it starts. If
`adb shell ls -l /system/recovery-from-boot.p /system/etc/install-recovery.sh` finds these files,
start BSPlayer directly after this step, before Android; and write the recovery partition again if
the stock recovery has returned.

## 5. Start it

Switch the tablet off, then hold the recovery keys (usually **Volume up + Power**; on some
tablets a small menu follows). Logo, then the BSPlayer animation, then Home. The first start takes
longer, because the settings file (64 MB) is created: wait two minutes before you decide it hangs.

Leaving: hold the power button, or *Settings -> Restart*. A normal start is Android.

## When it does not start

The screen's light blinks a number, three times, then the tablet restarts into Android:

| Blinks | Meaning |
|---|---|
| 1 | neither an SD card nor the internal storage could be opened |
| 2 | no `bsplayer/rootfs.squashfs` or `rootfs.ext4` found |
| 3 | the kernel cannot read that file system: copy the other rootfs file |
| 4 | the rootfs file is damaged: copy it again and compare the size |
| 5 | the rootfs file is for another board |

Fetch the logs from Android afterwards:

```
adb pull /sdcard/bsplayer/logs
adb pull /sdcard/bsplayer/bsplayer-report.txt
adb pull /sdcard/bsplayer/kernel-config.txt
```

`logs/boot.txt` comes from the RAM disk at every start. `bsplayer-report.txt` is written by itself
about a minute after a start (and by *Settings -> Save diagnostics report*).

## Back to the stock recovery

```
python mtk.py w recovery recovery.img
```

with the `recovery.img` from step 1. Then delete the `bsplayer` folder from the storage. Nothing
else was changed.
