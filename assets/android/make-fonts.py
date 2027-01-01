#!/usr/bin/env python3
"""Makes the fonts of the Android layout from the variable fonts of Google:

  GoogleSansFlex[...].ttf          github.com/google/fonts, ofl/googlesansflex (SIL OFL 1.1)
  MaterialSymbolsRounded[...].ttf  github.com/google/material-design-icons (Apache 2.0)
  MaterialSymbolsRounded[...].codepoints

  python make-fonts.py TEXT.ttf SYMBOLS.ttf SYMBOLS.codepoints
Needs: pip install fonttools. Writes text.ttf, text-bold.ttf, icons.ttf, icons-fill.ttf and
../../src/player/icons.h (the icons by name). Only the icons listed here are kept."""
import os, sys
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from fontTools import subset

ICONS = """home search settings wifi wifi_off bluetooth bluetooth_connected battery_full bolt arrow_back close check add remove
more_vert chevron_right expand_more keyboard_arrow_down keyboard_arrow_up call call_end call_made call_received call_missed
dialpad mic mic_off volume_up volume_down volume_off volume_mute headphones phone_in_talk pause play_arrow skip_next skip_previous stop
shuffle repeat repeat_one swap_calls call_merge person person_add contacts chat chat_bubble send delete edit star history schedule
backspace music_note library_music queue_music playlist_play movie smart_display music_video sports_esports folder directions_car
storage sd_card usb tune palette wallpaper equalizer graphic_eq speaker router lan network_cell signal_cellular_alt
signal_cellular_0_bar signal_cellular_1_bar signal_cellular_2_bar signal_cellular_3_bar signal_cellular_4_bar signal_cellular_nodata
airplanemode_active do_not_disturb_on flashlight_on brightness_6 brightness_medium light_mode dark_mode lock lock_open power_settings_new
restart_alt info help android notifications vibration touch_app apps memory update download cloud_download refresh bug_report
developer_mode hd high_quality subtitles aspect_ratio fast_forward replay closed_caption keyboard keyboard_hide shift shift_lock
space_bar language sim_card sms mark_chat_unread done_all error warning stay_current_portrait screen_rotation gamepad videogame_asset
location_on photo_camera image map mobile_off dock_to_bottom tv queue clear_all sort filter_list pin password visibility visibility_off
link_off delete_forever save system_update auto_awesome nightlight battery_alert battery_charging_full thermostat speed accessibility
videocam album artist select_all check_circle radio_button_checked radio_button_unchecked contact_phone dialer_sip forum circle
cameraswitch flash_on flash_off flash_auto timer timer_3 timer_10 photo_library my_location satellite_alt navigation""".split()

def main(text, sym, codes):
    cp = dict(l.split() for l in open(codes) if l.strip())
    for name, w in (("text.ttf", 400), ("text-bold.ttf", 600)):
        f = instantiateVariableFont(TTFont(text), {"wght": w, "wdth": 100, "opsz": 18, "ROND": 0, "slnt": 0})
        o = subset.Options(); o.layout_features = []; o.hinting = True; o.notdef_outline = True
        s = subset.Subsetter(o); s.populate(unicodes=sorted(f.getBestCmap())); s.subset(f); f.save(name)
    have = [n for n in dict.fromkeys(ICONS) if n in cp]
    print("not in the font:", [n for n in ICONS if n not in cp])
    for name, fill in (("icons.ttf", 0), ("icons-fill.ttf", 1)):
        f = TTFont(sym)
        o = subset.Options(); o.layout_features = []; o.notdef_outline = True
        s = subset.Subsetter(o); s.populate(unicodes=[int(cp[n], 16) for n in have]); s.subset(f)
        f = instantiateVariableFont(f, {"FILL": fill, "GRAD": 0, "opsz": 24, "wght": 500})
        f.save(name)
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(here, "../../src/player/icons.h"), "w", newline="\n") as h:
        h.write("/* icons.h - the icons of the Android layout (Material Symbols, Apache 2.0).\n"
                " * Made by assets/android/make-fonts.py: do not edit. */\n#ifndef TM_ICONS_H\n#define TM_ICONS_H\n\nenum {\n")
        for n in have:
            h.write("    IC_%s = 0x%s,\n" % (n.upper(), cp[n]))
        h.write("};\n\n#endif\n")

main(*sys.argv[1:4])
