#!/system/bin/sh
# Takes Android's contacts, call list and messages over into BSPlayer, once.
# Runs on the phone, as root; nothing leaves the phone:
#   adb push import-android.sh /data/local/tmp/ ; adb shell su -c "sh /data/local/tmp/import-android.sh"
# Android's own files are only read (from copies). BSPlayer reads the results
# at its next start and then deletes them. Running it again adds only what is new.
S=/system/xbin/sqlite3
B=/data/bsplayer/root/bin/busybox
O=/data/bsplayer/root/data/tinymusic
T=/data/bsplayer/import
P=/data/data/com.android.providers
[ -x $S ] || { echo "no sqlite3 on this phone"; exit 1; }
[ -d $O ] || { echo "start BSPlayer once first"; exit 1; }
umask 077
rm -rf $T; mkdir -p $T
cp $P.contacts/databases/contacts2.db* $P.telephony/databases/mmssms.db* $T/
# one line each: \ , line ends and tabs are written as \\ \n \t
esc() { printf '%s' "replace(replace(replace(replace($1,'\\','\\\\'),char(13),''),char(10),'\\n'),char(9),'\\t')"; } # not echo: this shell's echo changes backslashes
num="replace(replace(replace(replace(replace(NUM,' ',''),'-',''),'(',''),')',''),char(9),'')"
N=$(printf '%s' "$num" | $B sed 's/NUM/d.data1/')
q() { # DB SQL FILE
	$S -separator "	" $T/$1 "$2" > $T/$3 && $B mv $T/$3 $O/$3 && echo "$3: $($B wc -l < $O/$3)"
}
# the same person is there once for every account (Google, WhatsApp, SIM card)
q contacts2.db "select max(r.starred), $N, $(esc "max(coalesce(r.display_name,d.data1))") from data d
 join mimetypes m on m._id=d.mimetype_id join raw_contacts r on r._id=d.raw_contact_id
 where m.mimetype='vnd.android.cursor.item/phone_v2' and r.deleted=0 and d.data1 is not null
 group by substr($N,-10), lower(coalesce(r.display_name,''))" import-contacts.tsv
N=$(printf '%s' "$num" | $B sed 's/NUM/number/')
q contacts2.db "select date/1000, case type when 1 then 0 when 2 then 1 else 2 end, 0, coalesce(duration,0), $N
 from calls where number is not null and number<>'' and type in (1,2,3,5) order by date" import-calls.tsv
# old messages that were never opened are mostly advertising: only the last week stays new
N=$(printf '%s' "$num" | $B sed 's/NUM/address/')
q mmssms.db "select date/1000, type<>1, case when type=5 then 4 when type<>1 then 3
 when read=0 and date/1000 > strftime('%s','now')-604800 then 1 else 0 end, max(phone_id,0),
 case when address glob '*[A-Za-z]*' then replace(address,char(9),'') else $N end, $(esc body)
 from sms where type in (1,2,5) and address is not null and body is not null order by date" import-messages.tsv
rm -rf $T
