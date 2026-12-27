#!/bin/sh
# MGC Studio - PTZ Controller status/actions for /mgc/ (runs under boa as root).
#   ?action=status            JSON status
#   ?action=on | off          tracking on/off for the selected camera (same as F1/F2)
#   ?action=allon | alloff    tracking on/off for every camera in the list (same as holding F1/F2)
#   ?action=cam&n=1-9         select camera n (M1/M2 = 1/2, CAM n ENTER)
#   ?action=grid&on=0|1       framing grid;  ?action=lensdisp&on=0|1  lens display (focus/zoom/exposure scales)
#   ?action=goto&p=N          CALL PRESET N on the selected camera;  ?action=focusauto | irisauto
#   ?action=play (POST)       kind=patrol|pattern&n=1-10&loop=0|1 on the selected camera;  ?action=stopplay
#   ?action=patterns&ip=IP    recorded patterns of a camera (JSON);  ?action=patterndel (POST) ip=&n=
#   ?action=presets&ip=IP     learnt preset positions (JSON);  ?action=learnpresets (POST) from=&to= ;  ?action=learnstate
#   ?action=presetrestore (POST)  write learnt positions back into the selected camera as its presets
#   ?action=backup            download everything as a .tgz;  ?action=restorebackup (POST, the .tgz as body)
#   ?action=updinfo           add-on version, saved older version, restart needed (JSON)
#   ?action=updput   (POST)   install a signed update file (body = the .upd file);  ?action=updundo (POST) undo=1  put the older version back
#   ?action=crashlog          full crash log (text)
#   ?action=cams              camera list (JSON, no passwords)
#   ?action=camedit  (POST)   action=save&id=&ip=&port=&user=&pass=&keep=1 | action=del&id=
#   ?action=restoreinfo       restore point summary; keepmac = factory reset keeps the real MAC (JSON)
#   ?action=snapshot (POST)   save camera list + settings to /mnt/mtd/param/mgc-backup (factory reset leaves it alone)
#   ?action=restore  (POST)   copy them back and restart the controller
#   ?action=search            search the network for ONVIF cameras (JSON, ~10 s)
#   ?action=steptime[&s=N]    patrol time per step in seconds (read / set, 2-60)
#   ?action=patrols&ip=IP     patrols saved for that camera (JSON: "n":[[preset,holdseconds or 0,speed 0-5],...])
#   ?action=patrolsave (POST) ip=&n=1-10&steps=1.15.3-2.25-3 (preset[.hold 2-300 s or 0[.move speed 1-5]], presets 1-255, up to 16; empty = delete)
#   ?action=profiles          location profiles (JSON); ?action=profsave (POST) n=0 (new) or 1-8 & name= ; ?action=profdel (POST) n=
#   ?action=profload (POST)   n=0-8&write=0|1  switch to a profile (0 = how it was before the last switch); write=1 also
#                             saves its preset positions into the cameras;  ?action=profstate  progress of that
#   ?action=align             Quick Align: reference and correction of every camera (JSON); ?action=alignpos&ip=IP  where it is now;
#                             ?action=alignpic&ip=IP  reference picture; (POST, ip=) ?action=aligngo | alignmove (&x=&y=) | alignset |
#                             alignref (&name=) | alignundo | alignreset (no ip = every camera)
#   ?action=slowmove&s=N     slow preset move (number held in preset mode): 3, 5, 10 or 15 seconds, 0 = off
#   ?action=settings          language, key sound, firmware and network settings (JSON)
#   ?action=setedit  (POST)   what=system&language=0-2&sound=0|1 | what=network&type=0|1&ip=&mask=&gateway=&dns= | what=restart
OSD=/mnt/mtd/oem/bin/ptzosd
esc() { sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/\t/ /g' | tr -d '\r\000-\010\013-\037' ; }
tf() { [ -f "$1" ] && echo true || echo false; }
lines_json() { first=1; printf '['; while IFS= read -r l; do [ $first = 1 ] || printf ','; first=0; printf '"%s"' "$(printf '%s' "$l" | esc)"; done; printf ']'; }
cam_ip() { "$OSD" ip 2>/dev/null; }   # selected camera (M1/M2/keypad/web choice, or last connected)
tracking_on() { [ -n "$1" ] && [ "$(head -c 1 "/tmp/ptztrack.$1" 2>/dev/null)" = 1 ]; }   # is this camera tracking (last known)
cam_number_of() { n=$("$OSD" camlist 2>/dev/null | grep "^[0-9]*|$1|" | head -1 | cut -d'|' -f1); echo "${n:-0}"; }

# "Slower Pan When Zoomed" in a profile, backup or restore point: a file "zoomspeed" with 1 or 0.
# No such file (saved before 2026-12-22 12:00): the switch stays as it is.
zs_save() { if [ -f /mnt/mtd/oem/etc/ptzzoomspeed.off ]; then echo 0; else echo 1; fi > "$1/zoomspeed"; }
zs_get() { zs=''; [ ! -f "$1/zoomspeed" ] || read -r zs < "$1/zoomspeed"; }
zs_set() { case "$zs" in 1) rm -f /mnt/mtd/oem/etc/ptzzoomspeed.off ;; 0) touch /mnt/mtd/oem/etc/ptzzoomspeed.off ;; esac; }

# vision mixer in a backup or restore point: a file "mixer" = "<address or -> <live protection 1|0> <tally 1|0> <camera lights 1|0>
# <cameras on the wired inputs 1..4: ip or -, with commas>".
# Tally off = the address waits in ptzswitch.off, so ptzosd sees no mixer. Older copies do not have the third value (tally
# on then) or the file: the setting stays as it is then. Not in the location profiles.
WIREDF=/mnt/mtd/oem/etc/ptzwired   # "<ip or -> x4": the camera on each HDMI/SDI input of the mixer, set by the user
wi_get() { w1=-; w2=-; w3=-; w4=-; [ ! -f $WIREDF ] || read -r w1 w2 w3 w4 < $WIREDF; w1=${w1:--}; w2=${w2:--}; w3=${w3:--}; w4=${w4:--}; }
wi_put() {   # w1..w4
  if [ "$w1$w2$w3$w4" = ---- ]; then rm -f $WIREDF; else echo "$w1 $w2 $w3 $w4" > $WIREDF.new && mv $WIREDF.new $WIREDF; fi
}
mx_save() {
  m=-; t=1; g=1; l=1; w=/mnt/mtd/oem/etc/ptzswitch
  if [ -f $w ]; then read -r m < $w; elif [ -f $w.off ]; then read -r m < $w.off; t=0; fi
  [ ! -f /mnt/mtd/oem/etc/ptzlive.off ] || g=0
  [ ! -f /mnt/mtd/oem/etc/ptzlight.off ] || l=0
  wi_get; echo "${m:--} $g $t $l $w1,$w2,$w3,$w4" > "$1/mixer"
}
mx_set() {
  [ -f "$1/mixer" ] || return 0; read -r m g t l wi < "$1/mixer"; w=/mnt/mtd/oem/etc/ptzswitch
  case "$m" in
    -) rm -f $w $w.off ;;
    ''|*[!0-9.]*) return 0 ;;
    *.*.*.*) if [ "$t" = 0 ]; then echo "$m" > $w.off; rm -f $w; else echo "$m" > $w; rm -f $w.off; fi ;;
  esac
  case "$g" in 1) rm -f /mnt/mtd/oem/etc/ptzlive.off ;; 0) touch /mnt/mtd/oem/etc/ptzlive.off ;; esac
  case "$l" in 1) rm -f /mnt/mtd/oem/etc/ptzlight.off ;; 0) touch /mnt/mtd/oem/etc/ptzlight.off ;; esac
  case "$wi" in *[!0-9.,-]*) ;; *,*,*,*) IFS=, read -r w1 w2 w3 w4 <<EOF
$wi
EOF
    wi_put ;; esac
}

# slow preset move (hold a number in preset mode) in a backup or restore point: a file "slowmove" = seconds, 0 = off.
# Older copies do not have it: the setting stays as it is then. Not in the location profiles.
SLOWCONF=/mnt/mtd/oem/etc/ptzslow
sl_ok() { case "$1" in 0|3|5|10|15) return 0 ;; esac; return 1; }
sl_get() { sl=10; [ ! -f $SLOWCONF ] || read -r sl < $SLOWCONF; sl_ok "$sl" || sl=10; }
sl_save() { sl_get; echo "$sl" > "$1/slowmove"; }
sl_set() { [ -f "$1/slowmove" ] || return 0; read -r sl < "$1/slowmove"; ! sl_ok "$sl" || echo "$sl" > $SLOWCONF; }

# ---- location profiles: PROF/<n>/{name,cams,pat/*,lens.off,grid.on,zoomspeed}, PROF/active; <0> = before the last switch ----
PROF=/mnt/mtd/oem/etc/ptzprof; PAT=/mnt/mtd/oem/etc/ptzpat
prof_cams() {   # id|ip|name of the cameras in the list now
  "$OSD" camlist 2>/dev/null | while IFS='|' read -r id ip rest; do
    nm=$(head -c 40 "/tmp/ptzname.$ip" 2>/dev/null); [ -n "$nm" ] || nm=$("$OSD" camname "$ip" 2>/dev/null </dev/null)
    echo "$id|$ip|$(printf '%s' "$nm" | tr -d '|\r\n')"
  done
}
# Files in PAT are named by camera address, and the same camera can have another address elsewhere. PROF/cams says which
# camera each address in PAT belonged to at the last save or switch; prof_who = that, plus cameras new since then.
prof_who() {
  ( [ -f $PROF/cams ] && while IFS='|' read -r id ip nm; do
      [ -n "$ip" ] && ls $PAT | grep -q "^${ip}_" && echo "$id|$ip|$nm"; done < $PROF/cams ) > /tmp/ptzprof.who   # ( ): keeps the caller's id, ip and nm
  prof_cams | while IFS='|' read -r id ip nm; do grep -q "|$ip|" /tmp/ptzprof.who || echo "$id|$ip|$nm"; done >> /tmp/ptzprof.who
  cat /tmp/ptzprof.who
}
prof_rm() {     # prof_rm <0-8|0-8.new>: only ever a folder inside ptzprof
  case "$1" in [0-8]|[0-8].new) rm -rf "/mnt/mtd/oem/etc/ptzprof/${1:?}" ;; *) return 1 ;; esac
}
prof_put() {    # prof_put <0-8> <name>: save everything as it is now
  prof_rm "$1.new" || return 1
  mkdir -p "$PROF/$1.new/pat" || return 1
  for f in $PAT/*; do [ -f "$f" ] || continue; cp "$f" "$PROF/$1.new/pat/" || { prof_rm "$1.new"; return 1; }; done
  prof_who > "$PROF/$1.new/cams"
  [ ! -f /mnt/mtd/oem/etc/ptzlens.off ] || touch "$PROF/$1.new/lens.off"
  [ ! -f /mnt/mtd/oem/etc/ptzgrid.on ] || touch "$PROF/$1.new/grid.on"
  zs_save "$PROF/$1.new"
  printf '%s\n' "$2" > "$PROF/$1.new/name" || { prof_rm "$1.new"; return 1; }
  prof_rm "$1"; mv "$PROF/$1.new" "$PROF/$1"; cp "$PROF/$1/cams" $PROF/cams; sync
}
prof_map() {    # prof_map <n> [suffix]: /tmp/ptzprof.now = the cameras here, .map = "<address in the profile> <address here>"
  prof_cams > "/tmp/ptzprof.now$2"; : > "/tmp/ptzprof.map$2"
  while IFS='|' read -r id ip nm; do
    to=''; bn=0
    [ -z "$nm" ] || [ "$(cut -d'|' -f3 "/tmp/ptzprof.now$2" | grep -c -x -F -- "$nm")" != 1 ] || to=$(awk -F'|' -v m="$nm" '$3 == m { print $2 }' "/tmp/ptzprof.now$2")
    [ -z "$to" ] || bn=1
    [ -n "$to" ] || to=$(awk -F'|' -v m="$ip" '$2 == m { print $2 }' "/tmp/ptzprof.now$2")
    [ -n "$to" ] || to=$(awk -F'|' -v m="$id" '$1 == m { print $2 }' "/tmp/ptzprof.now$2")
    [ -n "$to" ] && { [ $bn = 1 ] || ! grep -q " $to\$" "/tmp/ptzprof.map$2"; } && echo "$ip $to" >> "/tmp/ptzprof.map$2"
  done < "$PROF/$1/cams"
}
prof_busy() { [ -s /tmp/ptzprof.pid ] && kill -0 "$(cat /tmp/ptzprof.pid)" 2>/dev/null && return 0
  [ -f /tmp/ptzlearn.pid ] && grep -q presetlearnall "/proc/$(cat /tmp/ptzlearn.pid)/cmdline" 2>/dev/null; }
prof_json() {   # prof_json <pat folder> <cams file>: "cams":[{"id","ip","name","p":[..]}],"moves":n,"scenes":n
  printf '"cams":['; pj=''
  while IFS='|' read -r id ip nm; do
    [ -n "$ip" ] || continue
    printf '%s{"id":%s,"ip":"%s","name":"%s","p":[' "$pj" "$id" "$ip" "$(printf '%s' "$nm" | esc)"; pj=','
    ls "$1" 2>/dev/null | sed -n "s/^${ip}_pos\([0-9]*\)\.txt\$/\1/p" | sort -n | tr '\n' ',' | sed 's/,$//'
    printf ']}'
  done < "$2"
  sc=$(grep -c '|' "$1/scenes.txt" 2>/dev/null)
  printf '],"moves":%s,"scenes":%s' "$(ls "$1" 2>/dev/null | grep -c -E '_[0-9]+\.rec$|_patrol[0-9]+\.txt$')" "${sc:-0}"
}

# live status from the vision mixer (written by ptzosd): L live, P preview, S standby, U the mixer does not have this
# camera, empty = no mixer set up, switched off or no answer (then nothing is known). swok = 1: the mixer answers
SWCONF=/mnt/mtd/oem/etc/ptzswitch
tally_of() {
  tl=''; swok=0; [ -f $SWCONF ] || return 0
  [ -f /tmp/ptztally ] || return 0
  { read -r a b; read -r u c < /proc/uptime; u=${u%%.*}
    case "$a$b" in t[0-9]*) ;; *) return 0 ;; esac
    [ $((u - b)) -le 5 ] || return 0
    tl=U; swok=1
    while read -r a b; do
      [ "$a" = "$1" ] || continue
      case "$tl$b" in UL|UP|US|SL|SP|PL) tl=$b ;; esac
    done; } < /tmp/ptztally
}
live_on() { [ -f /mnt/mtd/oem/etc/ptzlive.off ] && return 1; tally_of "$1"; [ "$tl" = L ]; }
LIVEMSG='{"ok":false,"live":true,"error":"This camera is live. Reload the page to move it."}'
any_live() {   # is any camera on air (asked of the mixer in the last 5 s)
  [ -f $SWCONF ] && [ -f /tmp/ptztally ] || return 1
  { read -r a b; read -r u c < /proc/uptime; u=${u%%.*}
    case "$a$b" in t[0-9]*) ;; *) return 1 ;; esac
    [ $((u - b)) -le 5 ] || return 1
    while read -r a b; do [ "$b" != L ] || return 0; done; } < /tmp/ptztally
  return 1
}
# ---- software update: a file signed on the Mac (update/make_update.py), see "Software update" in README.md ----
UNDO=/mnt/mtd/oem/etc/ptzundo; UPT=/tmp/ptzupd; UPL=/tmp/ptzupd.lock
UPD_MAP='1 ptzosd /mnt/mtd/oem/bin/ptzosd
2 libptzkeys-qt.so.5 /mnt/mtd/oem/lib/libptzkeys-qt.so.5
3 mgc.cgi /mnt/mtd/oem/web/html/cgi-bin/mgc.cgi
4 index.html /mnt/mtd/oem/web/html/mgc/index.html
5 index.html /mnt/mtd/oem/web/html/index.html
6 logo.png /mnt/mtd/oem/web/html/mgc/logo.png'
sum_of() { md5sum "$1" 2>/dev/null | cut -d' ' -f1; }
upd_end() {   # upd_end <json>: clean up, answer, stop
  echo "$UPD_MAP" | while read -r i n d; do rm -f "$d.new"; done
  rm -rf /tmp/ptzupd /tmp/ptzupd.in /tmp/ptzupd.tgz; rmdir $UPL 2>/dev/null; printf '%s' "$1"; exit 0
}
upd_fail() { echo "UPDATE not installed: $1" >> /tmp/ptzkeys.log; upd_end "{\"ok\":false,\"error\":\"$1\"}"; }
upd_begin() {   # one at a time, never on air, only on the firmware this was made for
  [ "$REQUEST_METHOD" = POST ] && [ "${CONTENT_LENGTH:-0}" -gt 0 ] && [ "$CONTENT_LENGTH" -le 3000000 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request or file too big"}'; exit 0; }
  trap '' PIPE HUP
  mkdir $UPL 2>/dev/null || { printf '{"ok":false,"error":"another update is being installed"}'; exit 0; }
  ! any_live || upd_fail "A camera is live. Take it off air first."
}
upd_place() {   # upd_place <folder>: the .new files (listed in /tmp/ptzupd/todo) are all written and checked: switch over
  sync
  while read -r i d; do mv "$d.new" "$d" || return 1; done < $UPT/todo
  sync
  if grep -q '^[12] ' $UPT/todo; then touch /tmp/ptzupd.pending; again=true; else again=false; fi
}
# "&live=1" at the end: the page asked, and the answer was to move the live camera
golive=0; case "$QUERY_STRING" in *\&live=1) golive=1; QUERY_STRING=${QUERY_STRING%&live=1} ;; esac

case "$QUERY_STRING" in
  action=on|action=off)
    a=${QUERY_STRING#action=}
    ip=$(cam_ip)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ -z "$ip" ]; then printf '{"ok":false,"error":"no camera selected"}'; exit 0; fi
    "$OSD" "$a" sel web </dev/null >/dev/null 2>&1 &
    printf '{"ok":true,"camera":"%s"}' "$ip"; exit 0 ;;
  action=allon|action=alloff)
    # every camera in the list (same as holding F1/F2)
    a=${QUERY_STRING#action=all}
    n=$("$OSD" camlist 2>/dev/null | grep -c '|')
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$n" -gt 0 ] 2>/dev/null || { printf '{"ok":false,"error":"no cameras in the list"}'; exit 0; }
    "$OSD" "$a" all web </dev/null >/dev/null 2>&1 &
    printf '{"ok":true,"count":%s}' "$n"; exit 0 ;;
  action=cam\&n=[1-9])
    n=${QUERY_STRING##*=}
    echo "CAM $n (web)" >> /tmp/ptzkeys.log
    "$OSD" cam "$n" </dev/null >/dev/null 2>&1 &
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n{"ok":true}'; exit 0 ;;
  action=cams)
    # camera list (passwords are never sent, only whether one is set)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n['
    first=1
    "$OSD" camlist 2>/dev/null | while IFS='|' read -r id ip port user haspw; do
      [ $first = 1 ] || printf ','; first=0
      nm=$(head -c 40 "/tmp/ptzname.$ip" 2>/dev/null)   # the camera's own name, as on the controller screen
      [ -z "$nm" ] && ( "$OSD" camname "$ip" ) </dev/null >/dev/null 2>&1 &   # not asked yet: fetch it for next time
      printf '{"id":%s,"ip":"%s","port":%s,"user":"%s","haspass":%s,"name":"%s"}' "$id" "$ip" "$port" "$(printf '%s' "$user" | esc)" "$([ "$haspw" = 1 ] && echo true || echo false)" "$(printf '%s' "$nm" | esc)"
    done
    printf ']'; exit 0 ;;
  action=camedit)
    # add / change / delete a camera: form POST only; the helper decodes and validates it
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ "$REQUEST_METHOD" != POST ] || [ -z "$CONTENT_LENGTH" ] || [ "$CONTENT_LENGTH" -gt 2000 ] 2>/dev/null; then
      printf '{"ok":false,"error":"bad request"}'; exit 0
    fi
    head -c "$CONTENT_LENGTH" | "$OSD" camform
    exit 0 ;;
  action=search)
    # look for ONVIF cameras on the network (takes about 10 s), same as the touchscreen's Auto Search
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    echo "SEARCH cameras (web)" >> /tmp/ptzkeys.log
    "$OSD" search </dev/null 2>/dev/null || true
    exit 0 ;;
  action=steptime|action=steptime\&s=*)
    # patrol time per step in seconds (2-60): read, or set with &s=
    f=/mnt/mtd/oem/etc/ptzpat/steptime
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    v=${QUERY_STRING#action=steptime}; v=${v#\&s=}
    if [ -n "$v" ]; then
      case "$v" in *[!0-9]*) printf '{"ok":false,"error":"not a number"}'; exit 0 ;; esac
      if [ "$v" -lt 2 ] || [ "$v" -gt 60 ]; then printf '{"ok":false,"error":"use 2 to 60 seconds"}'; exit 0; fi
      mkdir -p /mnt/mtd/oem/etc/ptzpat && echo "$v" > $f.new && mv $f.new $f
      echo "PATROL step time ${v}s (web)" >> /tmp/ptzkeys.log
    fi
    s=$(cat $f 2>/dev/null); case "$s" in ''|*[!0-9]*) s=6 ;; esac
    printf '{"ok":true,"s":%s}' "$s"; exit 0 ;;
  action=patrols\&ip=*)
    # the controller-run patrols of one camera: PAT_DIR/<ip>_patrol<n>.txt = "1 2 1"
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    ip=${QUERY_STRING#action=patrols&ip=}
    case "$ip" in ''|*[!0-9.]*) printf '{"ok":false,"error":"bad camera address"}'; exit 0 ;; esac
    printf '{"ok":true,"ip":"%s","patrols":{' "$ip"; first=1
    for n in 1 2 3 4 5 6 7 8 9 10; do
      f=/mnt/mtd/oem/etc/ptzpat/${ip}_patrol$n.txt
      [ -f "$f" ] || continue
      st=''
      for tok in $(cat "$f"); do
        p=${tok%%:*}; r=${tok#*:}; [ "$r" = "$tok" ] && r=''
        t=${r%%:*}; v=${r#*:}; [ "$v" = "$r" ] && v=''
        case "$p" in ''|*[!0-9]*) continue ;; esac
        case "$t" in ''|*[!0-9]*) t=0 ;; esac
        case "$v" in ''|*[!0-9]*) v=0 ;; esac
        st="$st${st:+,}[$p,$t,$v]"
      done
      [ -n "$st" ] || continue
      [ $first = 1 ] || printf ','; first=0
      printf '"%s":[%s]' "$n" "$st"
    done
    printf '}}'; exit 0 ;;
  action=patrolsave)
    # save (or with no steps delete) one patrol of one camera (POST only)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ "$REQUEST_METHOD" != POST ] || [ -z "$CONTENT_LENGTH" ] || [ "$CONTENT_LENGTH" -gt 500 ] 2>/dev/null; then
      printf '{"ok":false,"error":"bad request"}'; exit 0
    fi
    body="&$(head -c "$CONTENT_LENGTH")"
    ip=$(printf '%s' "$body" | sed -n 's/.*&ip=\([0-9.]*\).*/\1/p')
    n=$(printf '%s' "$body" | sed -n 's/.*&n=\([0-9]*\).*/\1/p')
    steps=$(printf '%s' "$body" | sed -n 's/.*&steps=\([0-9.-]*\).*/\1/p')
    case "$ip" in ''|*[!0-9.]*) printf '{"ok":false,"error":"bad camera address"}'; exit 0 ;; esac
    case "$n" in [1-9]|10) ;; *) printf '{"ok":false,"error":"patrol number must be 1 to 10"}'; exit 0 ;; esac
    out=''; cnt=0
    for tok in $(printf '%s' "$steps" | tr '-' ' '); do
      p=${tok%%.*}; r=${tok#*.}; [ "$r" = "$tok" ] && r=''
      t=${r%%.*}; v=${r#*.}; [ "$v" = "$r" ] && v=''
      case "$p" in ''|*[!0-9]*) continue ;; esac
      case "$t" in *[!0-9]*) printf '{"ok":false,"error":"bad hold time"}'; exit 0 ;; esac
      case "$v" in ''|[0-5]) ;; *) printf '{"ok":false,"error":"bad move speed"}'; exit 0 ;; esac
      if [ "$p" -lt 1 ] || [ "$p" -gt 255 ]; then printf '{"ok":false,"error":"preset %s does not exist (1 to 255)"}' "$p"; exit 0; fi
      if [ -n "$t" ] && [ "$t" != 0 ] && { [ "$t" -lt 2 ] || [ "$t" -gt 300 ]; }; then printf '{"ok":false,"error":"hold time must be 2 to 300 seconds"}'; exit 0; fi
      if [ -n "$v" ] && [ "$v" != 0 ]; then p="$p:${t:-0}:$v"
      elif [ -n "$t" ] && [ "$t" != 0 ]; then p="$p:$t"; fi
      cnt=$((cnt+1)); out="$out${out:+ }$p"
    done
    [ $cnt -le 16 ] || { printf '{"ok":false,"error":"at most 16 stops"}'; exit 0; }
    D=/mnt/mtd/oem/etc/ptzpat; f=$D/${ip}_patrol$n.txt
    mkdir -p $D
    if [ $cnt = 0 ]; then rm -f "$f"; echo "PATROL $n deleted for $ip (web)" >> /tmp/ptzkeys.log
    else echo "$out" > "$f.new" && mv "$f.new" "$f" && chmod 600 "$f"; echo "PATROL $n = $out for $ip (web)" >> /tmp/ptzkeys.log; fi
    sync
    printf '{"ok":true,"n":%s,"count":%s}' "$n" "$cnt"; exit 0 ;;
  action=zoomspeed\&on=[01])
    v=${QUERY_STRING##*=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ "$v" = 1 ]; then rm -f /mnt/mtd/oem/etc/ptzzoomspeed.off; else touch /mnt/mtd/oem/etc/ptzzoomspeed.off; fi
    echo "SLOWER PAN WHEN ZOOMED $([ "$v" = 1 ] && echo on || echo off) (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=slowmove\&s=*)
    v=${QUERY_STRING#action=slowmove&s=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    sl_ok "$v" || { printf '{"ok":false,"error":"use 0, 3, 5, 10 or 15 seconds"}'; exit 0; }
    echo "$v" > $SLOWCONF.new && mv $SLOWCONF.new $SLOWCONF; sync
    echo "SLOW PRESET MOVE $([ "$v" = 0 ] && echo off || echo "$v s") (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=light\&on=[01])
    # red light on the cameras while they are on air
    v=${QUERY_STRING##*=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ "$v" = 1 ]; then rm -f /mnt/mtd/oem/etc/ptzlight.off; else touch /mnt/mtd/oem/etc/ptzlight.off; fi
    echo "CAMERA LIGHTS $([ "$v" = 1 ] && echo on || echo off) (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=wired\&n=[1-4]\&ip=*)
    # which camera is on wired input n of the mixer (HDMI or SDI); empty = none. A camera is on one input only
    n=${QUERY_STRING#action=wired&n=}; n=${n%%&*}; v=${QUERY_STRING##*&ip=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ -z "$v" ] || echo "$v" | grep -q -E '^((25[0-5]|2[0-4][0-9]|1[0-9][0-9]|[1-9]?[0-9])(\.|$)){4}$' || { printf '{"ok":false,"error":"That is not an address"}'; exit 0; }
    wi_get
    if [ -n "$v" ]; then [ "$w1" != "$v" ] || w1=-; [ "$w2" != "$v" ] || w2=-; [ "$w3" != "$v" ] || w3=-; [ "$w4" != "$v" ] || w4=-; fi
    case $n in 1) w1=${v:--} ;; 2) w2=${v:--} ;; 3) w3=${v:--} ;; 4) w4=${v:--} ;; esac
    wi_put || { printf '{"ok":false,"error":"could not save"}'; exit 0; }
    sync; echo "MIXER INPUT $n camera $([ -n "$v" ] && echo set || echo removed) (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=liveguard\&on=[01])
    v=${QUERY_STRING##*=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ "$v" = 1 ]; then rm -f /mnt/mtd/oem/etc/ptzlive.off; else touch /mnt/mtd/oem/etc/ptzlive.off; fi
    echo "LIVE PROTECTION $([ "$v" = 1 ] && echo on || echo off) (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=switcher\&ip=*)
    # address of the vision mixer (OSEE GoStream); empty = none
    v=${QUERY_STRING#action=switcher&ip=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ -z "$v" ]; then rm -f $SWCONF $SWCONF.off; echo "SWITCHER removed (web)" >> /tmp/ptzkeys.log
    else
      echo "$v" | grep -q -E '^((25[0-5]|2[0-4][0-9]|1[0-9][0-9]|[1-9]?[0-9])(\.|$)){4}$' || { printf '{"ok":false,"error":"That is not an address"}'; exit 0; }
      echo "$v" > $SWCONF.new && mv $SWCONF.new $SWCONF; rm -f $SWCONF.off; echo "SWITCHER set (web)" >> /tmp/ptzkeys.log
    fi
    printf '{"ok":true}'; exit 0 ;;
  action=tally\&on=[01])
    # tally on / off; the mixer's address is kept
    v=${QUERY_STRING##*=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ "$v" = 1 ]; then [ ! -f $SWCONF.off ] || mv $SWCONF.off $SWCONF; else [ ! -f $SWCONF ] || mv $SWCONF $SWCONF.off; fi
    sync; echo "TALLY $([ "$v" = 1 ] && echo on || echo off) (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=grid\&on=[01]|action=lensdisp\&on=[01])
    v=${QUERY_STRING##*=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    case "$QUERY_STRING" in
      action=grid*) if [ "$v" = 1 ]; then "$OSD" grid on; else "$OSD" grid off; fi
         echo "GRID $([ "$v" = 1 ] && echo on || echo off) (web)" >> /tmp/ptzkeys.log ;;
      *) if [ "$v" = 1 ]; then rm -f /mnt/mtd/oem/etc/ptzlens.off; else touch /mnt/mtd/oem/etc/ptzlens.off; fi
         echo "LENS DISPLAY $([ "$v" = 1 ] && echo on || echo off) (web)" >> /tmp/ptzkeys.log ;;
    esac
    printf '{"ok":true}'; exit 0 ;;
  action=goto\&p=*)
    p=${QUERY_STRING#action=goto&p=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    case "$p" in ''|*[!0-9]*) printf '{"ok":false,"error":"bad preset"}'; exit 0 ;; esac
    if [ "$p" -lt 1 ] || [ "$p" -gt 255 ]; then printf '{"ok":false,"error":"presets are 1 to 255"}'; exit 0; fi
    if [ $golive = 0 ] && live_on "$(cam_ip)"; then printf '%s' "$LIVEMSG"; exit 0; fi
    "$OSD" goto "$p" </dev/null >/dev/null 2>&1 &
    if tracking_on "$(cam_ip)"; then printf '{"ok":true,"tracking":true}'; else printf '{"ok":true}'; fi; exit 0 ;;
  action=focusauto|action=irisauto)
    a=${QUERY_STRING#action=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    echo "$(echo $a | tr a-z A-Z) (web)" >> /tmp/ptzkeys.log
    "$OSD" "$a" </dev/null >/dev/null 2>&1 &
    printf '{"ok":true}'; exit 0 ;;
  action=play)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] && [ -n "$CONTENT_LENGTH" ] && [ "$CONTENT_LENGTH" -le 200 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request"}'; exit 0; }
    body="&$(head -c "$CONTENT_LENGTH")"
    kind=$(printf '%s' "$body" | sed -n 's/.*&kind=\([a-z]*\).*/\1/p')
    n=$(printf '%s' "$body" | sed -n 's/.*&n=\([0-9]*\).*/\1/p')
    loop=$(printf '%s' "$body" | sed -n 's/.*&loop=\([01]\).*/\1/p')
    case "$n" in [1-9]|10) ;; *) printf '{"ok":false,"error":"number must be 1 to 10"}'; exit 0 ;; esac
    case "$kind" in patrol) key=0a ;; pattern) key=12 ;; *) printf '{"ok":false,"error":"bad kind"}'; exit 0 ;; esac
    if tracking_on "$(cam_ip)"; then printf '{"ok":false,"error":"Tracking is on. Turn it off to play a %s."}' "$kind"; exit 0; fi
    if [ $golive = 0 ] && live_on "$(cam_ip)"; then printf '%s' "$LIVEMSG"; exit 0; fi
    echo "$(echo $kind | tr a-z A-Z) $n (web)" >> /tmp/ptzkeys.log
    "$OSD" "$kind" "$n" "$key" 24 </dev/null >/dev/null 2>&1 &
    sleep 1; [ "$loop" = 1 ] && "$OSD" loopon
    printf '{"ok":true}'; exit 0 ;;
  action=stopplay|action=stopplay\&ip=*)   # with a camera: only what runs on that one
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    i=${QUERY_STRING#action=stopplay}; i=${i#&ip=}; case "$i" in *[!0-9.]*) printf '{"ok":false,"error":"bad camera"}'; exit 0 ;; esac
    "$OSD" playstop $i; echo "STOP playing (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=scenes)
    # scenes: one tap sends every camera to its preset. File: n|name|ip:preset ip:preset ...
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n{"ok":true,"scenes":['
    first=1
    [ -f /mnt/mtd/oem/etc/ptzpat/scenes.txt ] && while IFS='|' read -r n nm st; do
      case "$n" in [1-9]|1[0-2]) ;; *) continue ;; esac
      [ $first = 1 ] || printf ','; first=0
      printf '{"n":%s,"name":"%s","steps":[' "$n" "$(printf '%s' "$nm" | esc)"
      f2=1; for t in $st; do ip=${t%%:*}; p=${t#*:}; [ $f2 = 1 ] || printf ','; f2=0; printf '["%s",%s]' "$ip" "$p"; done
      printf ']}'
    done < /mnt/mtd/oem/etc/ptzpat/scenes.txt
    printf ']}'; exit 0 ;;
  action=scenesave)
    # POST n=1-12&name=Sermon+Time&steps=192.0.2.11:1-192.0.2.12:3 (empty steps = delete)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] && [ -n "$CONTENT_LENGTH" ] && [ "$CONTENT_LENGTH" -le 600 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request"}'; exit 0; }
    body="&$(head -c "$CONTENT_LENGTH")"
    n=$(printf '%s' "$body" | sed -n 's/.*&n=\([0-9]*\).*/\1/p')
    nm=$(printf '%s' "$body" | sed -n 's/.*&name=\([^&]*\).*/\1/p' | sed 's/%[0-9A-Fa-f][0-9A-Fa-f]//g' | tr '+' ' ' | tr -cd 'A-Za-z0-9 ._-' | head -c 24)
    st=$(printf '%s' "$body" | sed 's/%3[Aa]/:/g' | sed -n 's/.*&steps=\([0-9.:-]*\).*/\1/p')
    case "$n" in [1-9]|1[0-2]) ;; *) printf '{"ok":false,"error":"scene number must be 1 to 12"}'; exit 0 ;; esac
    out=''
    for t in $(printf '%s' "$st" | tr '-' ' '); do
      ip=${t%%:*}; p=${t#*:}
      case "$ip" in ''|*[!0-9.]*) printf '{"ok":false,"error":"bad camera"}'; exit 0 ;; esac
      case "$p" in ''|*[!0-9]*) printf '{"ok":false,"error":"bad preset"}'; exit 0 ;; esac
      if [ "$p" -lt 1 ] || [ "$p" -gt 255 ]; then printf '{"ok":false,"error":"presets are 1 to 255"}'; exit 0; fi
      out="$out${out:+ }$ip:$p"
    done
    [ -n "$out" ] && [ -z "$(printf '%s' "$nm" | tr -d ' ')" ] && { printf '{"ok":false,"error":"give the scene a name"}'; exit 0; }
    F=/mnt/mtd/oem/etc/ptzpat/scenes.txt; mkdir -p /mnt/mtd/oem/etc/ptzpat
    { [ -f $F ] && grep -v "^$n|" $F; [ -n "$out" ] && echo "$n|$nm|$out"; } | sort -n > $F.new && mv $F.new $F; sync
    echo "SCENE $n $([ -n "$out" ] && echo "saved: $nm" || echo deleted) (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=scenego\&n=*)
    n=${QUERY_STRING#action=scenego&n=}
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    case "$n" in [1-9]|1[0-2]) ;; *) printf '{"ok":false,"error":"bad scene"}'; exit 0 ;; esac
    line=$(grep "^$n|" /mnt/mtd/oem/etc/ptzpat/scenes.txt 2>/dev/null | head -1)
    [ -n "$line" ] || { printf '{"ok":false,"error":"no such scene"}'; exit 0; }
    if [ $golive = 0 ]; then for t in ${line##*|}; do live_on "${t%%:*}" && { printf '%s' "$LIVEMSG"; exit 0; }; done; fi
    c=0; k=0
    for t in ${line##*|}; do
      ip=${t%%:*}; p=${t#*:}
      "$OSD" playstop "$ip" 2>/dev/null   # a pattern or patrol on a camera that is not in the scene goes on
      tracking_on "$ip" && k=$((k+1))
      # Quick Align: with a correction the noted position is used, else the camera's own preset
      ( "$OSD" corrscene "$ip" "$p" || wget -q -T 3 -O /dev/null "http://$ip/cgi-bin/ptzctrl.cgi?ptzcmd&poscall&$p" ) </dev/null >/dev/null 2>&1 &
      c=$((c+1))
    done
    nm=${line#*|}; nm=${nm%%|*}
    echo "SCENE $nm: $c cameras (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true,"count":%s,"tracking":%s}' "$c" "$k"; exit 0 ;;
  action=snap|action=snap\&*)
    # live preview fallback (when the browser cannot load the camera's picture itself): the selected camera only
    ip=$(cam_ip)
    if [ -n "$ip" ] && wget -q -T 3 -O /tmp/mgcsnap.$$ "http://$ip/snapshot.jpg?stream=1" 2>/dev/null && [ -s /tmp/mgcsnap.$$ ]; then
      printf 'Content-Type: image/jpeg\r\nCache-Control: no-store\r\nContent-Length: %s\r\n\r\n' "$(wc -c < /tmp/mgcsnap.$$)"
      cat /tmp/mgcsnap.$$
    else
      printf 'Status: 502 Bad Gateway\r\nContent-Type: text/plain\r\n\r\nno picture\n'
    fi
    rm -f /tmp/mgcsnap.$$
    exit 0 ;;
  action=pic\&ip=*)
    # picture of a preset (taken when its spot was noted): ?action=pic&ip=IP&p=N
    q=${QUERY_STRING#action=pic&ip=}; ip=${q%%&*}; p=${q#*&p=}; p=${p%%&*}
    case "$ip" in ''|*[!0-9.]*) ip=x ;; esac
    case "$p" in ''|*[!0-9]*) p=x ;; esac
    f="/mnt/mtd/oem/etc/ptzpat/${ip}_pic$p.jpg"
    if [ "$ip" != x ] && [ "$p" != x ] && [ -f "$f" ]; then
      printf 'Content-Type: image/jpeg\r\nCache-Control: no-cache\r\nContent-Length: %s\r\n\r\n' "$(wc -c < "$f")"
      cat "$f"
    else
      printf 'Status: 404 Not Found\r\nContent-Type: text/plain\r\n\r\nno picture\n'
    fi
    exit 0 ;;
  action=align)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n{"ok":true,"now":%s,"cams":[' "$(date +%s)"
    AL=/mnt/mtd/oem/etc/ptzalign; c1=''
    "$OSD" camlist 2>/dev/null | while IFS='|' read -r id ip rest; do
      [ -n "$ip" ] || continue
      r=''; [ ! -f "$PAT/${ip}_ref.txt" ] || r=$(head -c 90 "$PAT/${ip}_ref.txt" | tr -cd '0-9.,eE+-')
      n=''; [ ! -f "$PAT/${ip}_ref.nm" ] || n=$(head -c 40 "$PAT/${ip}_ref.nm" | esc)
      t=0; [ -z "$r" ] || t=$(date -r "$PAT/${ip}_ref.txt" +%s 2>/dev/null || echo 0)
      p=false; [ ! -s "$PAT/${ip}_ref.jpg" ] || p=true
      x=0; y=0; at=0; if [ -f "$AL/$ip" ]; then read -r x y at < "$AL/$ip"; fi
      case "$x$y$at" in ''|*[!0-9-]*) x=0; y=0; at=0 ;; esac
      u=false; [ ! -f "$AL/$ip.prev" ] || u=true
      # spots: [kind and number, lowest pan, highest, lowest tilt, highest] of presets (p), home (h) and patterns (t; none yet: played once first)
      sp=$(cd $PAT 2>/dev/null && for f in ${ip}_pos*.txt ${ip}_home.txt ${ip}_*.rec; do
        [ -f "$f" ] || continue; k=${f#${ip}_}
        case $k in
          pos*) k=${k#pos}; echo "p${k%.txt},$(cat "$f")" ;;
          home*) echo "h,$(cat "$f")" ;;
          *.rec) k=${k%.rec}; e=''; [ ! -f "${ip}_$k.ext" ] || e=$(head -1 "${ip}_$k.ext" | tr ' ' ','); echo "t$k${e:+,$e}" ;;
        esac; done | awk -F, '{ if ($1 ~ /^t/) { if (NF < 5) x = ""; else x = sprintf(",%d,%d,%d,%d", $2, $3, $4, $5) } else x = sprintf(",%d,%d,%d,%d", $2*100000, $2*100000, $3*100000, $3*100000)
          printf "%s[\"%s\"%s]", c, $1, x; c = "," }')
      printf '%s{"id":%s,"ip":"%s","ref":"%s","refname":"%s","reft":%s,"pic":%s,"x":%s,"y":%s,"at":%s,"undo":%s,"spots":[%s],"home":%s,"noted":%s}' "$c1" "$id" "$ip" "$r" "$n" "$t" "$p" "$x" "$y" "${at:-0}" "$u" "$sp" "$([ -s "$PAT/${ip}_home.txt" ] && echo true || echo false)" "$(ls $PAT 2>/dev/null | grep -c "^${ip}_pos")"
      c1=','
    done
    printf ']}'; exit 0 ;;
  action=alignpos\&ip=*)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    ip=${QUERY_STRING#*&ip=}; case "$ip" in ''|*[!0-9.]*) printf '{"ok":false,"error":"bad camera address"}'; exit 0 ;; esac
    set -- $("$OSD" align pos "$ip" 2>/dev/null)
    [ $# = 3 ] && printf '{"ok":true,"pos":[%s,%s,%s]}' "$1" "$2" "$3" || printf '{"ok":false,"error":"the camera did not answer"}'
    exit 0 ;;
  action=alignpic\&ip=*)
    ip=${QUERY_STRING#*&ip=}; ip=${ip%%&*}; case "$ip" in ''|*[!0-9.]*) ip=x ;; esac
    f="$PAT/${ip}_ref.jpg"
    if [ -s "$f" ]; then printf 'Content-Type: image/jpeg\r\nCache-Control: no-cache\r\nContent-Length: %s\r\n\r\n' "$(wc -c < "$f")"; cat "$f"
    else printf 'Status: 404 Not Found\r\nContent-Type: text/plain\r\n\r\nno picture\n'; fi
    exit 0 ;;
  action=aligngo|action=alignmove|action=alignset|action=alignref|action=alignundo|action=alignreset)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] && [ "${CONTENT_LENGTH:-999}" -le 200 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request"}'; exit 0; }
    body="&$(head -c "$CONTENT_LENGTH")"; act=${QUERY_STRING#action=align}; AL=/mnt/mtd/oem/etc/ptzalign
    ip=$(printf '%s' "$body" | sed -n 's/.*&ip=\([0-9.]*\).*/\1/p')
    if [ $act = reset ] && [ -z "$ip" ]; then rm -f /mnt/mtd/oem/etc/ptzalign/*; sync; echo "ALIGN reset, all cameras (web)" >> /tmp/ptzkeys.log; printf '{"ok":true}'; exit 0; fi
    [ -n "$ip" ] && "$OSD" camlist 2>/dev/null | cut -d'|' -f2 | grep -q -x -F -- "$ip" || { printf '{"ok":false,"error":"no such camera"}'; exit 0; }
    case $act in
      reset) rm -f "/mnt/mtd/oem/etc/ptzalign/$ip" "/mnt/mtd/oem/etc/ptzalign/$ip.prev"; sync
        echo "ALIGN reset $ip (web)" >> /tmp/ptzkeys.log; printf '{"ok":true}'; exit 0 ;;
      undo) [ -f "$AL/$ip.prev" ] || { printf '{"ok":false,"error":"nothing to undo"}'; exit 0; }
        mv "$AL/$ip.prev" "$AL/$ip"; read -r x y at < "$AL/$ip"; [ "$at" != 0 ] || rm -f "/mnt/mtd/oem/etc/ptzalign/$ip"
        sync; echo "ALIGN undone $ip (web)" >> /tmp/ptzkeys.log; printf '{"ok":true}'; exit 0 ;;
      go|move)
        if [ $golive = 0 ] && live_on "$ip"; then printf '%s' "$LIVEMSG"; exit 0; fi
        if tracking_on "$ip"; then printf '{"ok":false,"error":"Tracking is on. Switch it off first."}'; exit 0; fi ;;
    esac
    case $act in
      go) [ -f "$PAT/${ip}_ref.txt" ] || { printf '{"ok":false,"error":"no reference saved yet"}'; exit 0; }
        w=0; [ ! -f /tmp/ptzplay ] || w=1; "$OSD" playstop "$ip"; sleep $w
        "$OSD" align go "$ip" >/dev/null 2>&1; rc=$? ;;
      move) x=$(printf '%s' "$body" | sed -n 's/.*&x=\(-\{0,1\}[0-9]\{1,5\}\).*/\1/p'); y=$(printf '%s' "$body" | sed -n 's/.*&y=\(-\{0,1\}[0-9]\{1,5\}\).*/\1/p')
        "$OSD" align move "$ip" "${x:-0}" "${y:-0}" >/dev/null 2>&1; rc=$? ;;
      set) "$OSD" align set "$ip" >/dev/null 2>&1; rc=$? ;;
      ref) mkdir -p $PAT; T=/tmp/mgcref.$$
        wget -q -T 4 -O $T "http://$ip/snapshot.jpg?stream=1" 2>/dev/null && [ "$(wc -c < $T)" -gt 1000 ] || { rm -f /tmp/mgcref.$$; printf '{"ok":false,"error":"no picture from the camera"}'; exit 0; }
        "$OSD" align ref "$ip" >/dev/null 2>&1; rc=$?
        if [ $rc = 0 ]; then
          cp $T "$PAT/${ip}_ref.jpg.new" && mv "$PAT/${ip}_ref.jpg.new" "$PAT/${ip}_ref.jpg"
          printf '%s' "$body" | sed -n 's/.*&name=\([^&]*\).*/\1/p' | sed 's/+/ /g; s/%20/ /g' | tr -cd 'A-Za-z0-9 ._-' | head -c 32 > "$PAT/${ip}_ref.nm"
          sync; echo "ALIGN reference saved $ip (web)" >> /tmp/ptzkeys.log
        fi; rm -f /tmp/mgcref.$$ ;;
    esac
    case $rc in
      0) printf '{"ok":true}' ;;
      3) printf '{"ok":false,"error":"no reference saved yet"}' ;;
      6) printf '{"ok":false,"error":"That is too far from the reference. Turn the tripod head closer first."}' ;;
      *) printf '{"ok":false,"error":"the camera did not answer"}' ;;
    esac
    exit 0 ;;
  action=patterns\&ip=*|action=presets\&ip=*)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    ip=${QUERY_STRING#*&ip=}
    case "$ip" in ''|*[!0-9.]*) printf '{"ok":false,"error":"bad camera address"}'; exit 0 ;; esac
    if [ "${QUERY_STRING%%&*}" = action=patterns ]; then
      printf '{"ok":true,"patterns":['; first=1
      for n in 1 2 3 4 5 6 7 8 9 10; do
        f=/mnt/mtd/oem/etc/ptzpat/${ip}_$n.rec; [ -f "$f" ] || continue
        sz=$(wc -c < "$f"); moves=$(( (sz - 8) / 10 ))
        ms=0; [ $moves -gt 0 ] && ms=$(tail -c 10 "$f" | head -c 4 | od -An -tu4 | tr -d ' ')
        st=false; [ -f "/mnt/mtd/oem/etc/ptzpat/${ip}_$n.sta" ] && st=true
        [ $first = 1 ] || printf ','; first=0
        printf '{"n":%s,"moves":%s,"ms":%s,"start":%s}' "$n" "$moves" "${ms:-0}" "$st"
      done
      printf ']}'
    else
      printf '{"ok":true,"presets":['; first=1
      for f in /mnt/mtd/oem/etc/ptzpat/${ip}_pos*.txt; do
        [ -f "$f" ] || continue
        p=${f##*_pos}; p=${p%.txt}
        [ $first = 1 ] || printf ','; first=0; printf '%s' "$p"
      done
      printf '],"pics":{'; first=1
      for f in /mnt/mtd/oem/etc/ptzpat/${ip}_pic*.jpg; do   # preset -> picture time (for reloading a new one)
        [ -f "$f" ] || continue
        p=${f##*_pic}; p=${p%.jpg}
        [ $first = 1 ] || printf ','; first=0; printf '"%s":%s' "$p" "$(date -r "$f" +%s 2>/dev/null || echo 0)"
      done
      printf '}}'
    fi
    exit 0 ;;
  action=patterndel)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] && [ -n "$CONTENT_LENGTH" ] && [ "$CONTENT_LENGTH" -le 200 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request"}'; exit 0; }
    body="&$(head -c "$CONTENT_LENGTH")"
    ip=$(printf '%s' "$body" | sed -n 's/.*&ip=\([0-9.]*\).*/\1/p')
    n=$(printf '%s' "$body" | sed -n 's/.*&n=\([0-9]*\).*/\1/p')
    case "$ip" in ''|*[!0-9.]*) printf '{"ok":false,"error":"bad camera address"}'; exit 0 ;; esac
    case "$n" in [1-9]|10) ;; *) printf '{"ok":false,"error":"number must be 1 to 10"}'; exit 0 ;; esac
    rm -f "/mnt/mtd/oem/etc/ptzpat/${ip}_$n.rec" "/mnt/mtd/oem/etc/ptzpat/${ip}_$n.sta" "/mnt/mtd/oem/etc/ptzpat/${ip}_$n.ext" "/mnt/mtd/oem/etc/ptzpat/${ip}_$n.spd"; sync
    echo "PATTERN $n deleted for $ip (web)" >> /tmp/ptzkeys.log
    printf '{"ok":true}'; exit 0 ;;
  action=learnpresets|action=presetrestore)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] && [ -n "$CONTENT_LENGTH" ] && [ "$CONTENT_LENGTH" -le 200 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request"}'; exit 0; }
    body="&$(head -c "$CONTENT_LENGTH")"
    if [ "$QUERY_STRING" = action=learnpresets ]; then
      a=$(printf '%s' "$body" | sed -n 's/.*&from=\([0-9]*\).*/\1/p'); b=$(printf '%s' "$body" | sed -n 's/.*&to=\([0-9]*\).*/\1/p')
      [ -n "$a" ] && [ -n "$b" ] && [ "$a" -ge 1 ] && [ "$b" -le 255 ] && [ "$a" -le "$b" ] || { printf '{"ok":false,"error":"use presets 1 to 255, from <= to"}'; exit 0; }
      "$OSD" playstop; sleep 1
      echo "learning $a $b 0" > /tmp/ptzlearn.state
      echo "PRESETS learn $a-$b (web)" >> /tmp/ptzkeys.log
      "$OSD" presetlearnall "$a" "$b" </dev/null >/dev/null 2>&1 &
      echo $! > /tmp/ptzlearn.pid
    else
      echo "PRESETS restore to camera (web)" >> /tmp/ptzkeys.log
      "$OSD" playstop; sleep 1
      echo "restoring" > /tmp/ptzlearn.state
      ( "$OSD" presetrestore; echo "restored" > /tmp/ptzlearn.state ) </dev/null >/dev/null 2>&1 &
    fi
    printf '{"ok":true}'; exit 0 ;;
  action=learnstop)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    p=$(cat /tmp/ptzlearn.pid 2>/dev/null)
    if [ -n "$p" ] && grep -q presetlearnall "/proc/$p/cmdline" 2>/dev/null; then
      kill "$p"; echo "stopped" > /tmp/ptzlearn.state; echo "PRESETS learning stopped (web)" >> /tmp/ptzkeys.log
    fi
    printf '{"ok":true}'; exit 0 ;;
  action=learnstate)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    printf '{"ok":true,"state":"%s"}' "$(head -1 /tmp/ptzlearn.state 2>/dev/null | tr -cd 'a-z0-9 ')"; exit 0 ;;
  action=profiles)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    prof_cams > /tmp/ptzprof.now
    act=$(head -1 $PROF/active 2>/dev/null | grep '^[1-8]$')
    printf '{"ok":true,"active":%s,"now":{' "${act:-0}"
    prof_json $PAT /tmp/ptzprof.now; printf '},"list":['; s=''
    for n in 0 1 2 3 4 5 6 7 8; do
      [ -f "$PROF/$n/name" ] || continue
      printf '%s{"n":%s,"name":"%s",' "$s" "$n" "$(head -1 "$PROF/$n/name" | esc)"; s=','
      prof_json "$PROF/$n/pat" "$PROF/$n/cams"; printf '}'
    done
    printf ']}'; exit 0 ;;
  action=profplan\&n=[1-8])   # for the list on the controller's screen: +presets the profile would write, !those not learnt here
    printf 'Content-Type: text/plain\r\nCache-Control: no-store\r\n\r\n'
    n=${QUERY_STRING##*=}; [ -f "$PROF/$n/cams" ] || exit 0
    prof_map "$n" .plan; all=''; lost=''
    while read -r from to; do
      nm=$(awk -F'|' -v m="$to" '$2 == m { print $3 }' /tmp/ptzprof.now.plan); nm=${nm%% *}; a=''; l=''
      for p in $(ls "$PROF/$n/pat" | sed -n "s/^${from}_pos\([0-9]*\)\.txt\$/\1/p" | sort -n); do
        a="$a${a:+, }$p"; [ -f "$PAT/${to}_pos$p.txt" ] || l="$l${l:+, }$p"
      done
      [ -z "$a" ] || all="$all${all:+ - }${nm:-Camera} $a"; [ -z "$l" ] || lost="$lost${lost:+ - }${nm:-Camera} $l"
    done < /tmp/ptzprof.map.plan
    [ -z "$all" ] || echo "+$all"; [ -z "$lost" ] || echo "!$lost"; exit 0 ;;
  action=profstate)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    st=$(head -1 /tmp/ptzprof.state 2>/dev/null | tr -cd 'a-z0-9. ')
    case "$st" in writing*) { [ -s /tmp/ptzprof.pid ] && kill -0 "$(cat /tmp/ptzprof.pid)" 2>/dev/null; } || st=idle ;; esac   # left by an interrupted run
    printf '{"ok":true,"state":"%s"}' "$st"; exit 0 ;;
  action=profsave|action=profdel|action=profload)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] && [ -n "$CONTENT_LENGTH" ] && [ "$CONTENT_LENGTH" -le 200 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request"}'; exit 0; }
    body="&$(head -c "$CONTENT_LENGTH")"
    n=$(printf '%s' "$body" | sed -n 's/.*&n=\([0-9]*\).*/\1/p')
    case "$n" in [0-8]) ;; *) printf '{"ok":false,"error":"bad profile"}'; exit 0 ;; esac
    prof_busy && { printf '{"ok":false,"error":"the cameras are still being set up, try again in a moment"}'; exit 0; }
    mkdir -p $PROF; act=$(head -1 $PROF/active 2>/dev/null | grep '^[1-8]$')
    case "$QUERY_STRING" in
    action=profsave)
      nm=$(printf '%s' "$body" | sed -n 's/.*&name=\([^&]*\).*/\1/p' | sed 's/%[0-9A-Fa-f][0-9A-Fa-f]//g' | tr '+' ' ' | tr -cd 'A-Za-z0-9 ._-' | head -c 24)
      [ -n "$(printf '%s' "$nm" | tr -d ' ')" ] || { printf '{"ok":false,"error":"give the profile a name"}'; exit 0; }
      if [ "$n" = 0 ]; then
        for i in 1 2 3 4 5 6 7 8; do [ -d "$PROF/$i" ] || { n=$i; break; }; done
        [ "$n" != 0 ] || { printf '{"ok":false,"error":"8 profiles are saved already, delete one first"}'; exit 0; }
      fi
      case "$body" in *"&rename=1"*)
        [ -f "$PROF/$n/name" ] || { printf '{"ok":false,"error":"no such profile"}'; exit 0; }
        printf '%s\n' "$nm" > "$PROF/$n/name"; sync; printf '{"ok":true,"n":%s}' "$n"; exit 0 ;;
      esac
      prof_put "$n" "$nm" || { printf '{"ok":false,"error":"could not save"}'; exit 0; }
      echo "$n" > $PROF/active; sync
      echo "PROFILE $nm saved (${PROF_SRC:-web})" >> /tmp/ptzkeys.log
      printf '{"ok":true,"n":%s}' "$n"; exit 0 ;;
    action=profdel)
      [ "$n" != 0 ] && [ -d "$PROF/$n" ] || { printf '{"ok":false,"error":"no such profile"}'; exit 0; }
      echo "PROFILE $(head -1 "$PROF/$n/name" 2>/dev/null) deleted (web)" >> /tmp/ptzkeys.log
      prof_rm "$n"; [ "$act" != "$n" ] || rm -f /mnt/mtd/oem/etc/ptzprof/active; sync
      printf '{"ok":true}'; exit 0 ;;
    esac
    # profload
    wr=$(printf '%s' "$body" | sed -n 's/.*&write=\([01]\).*/\1/p')
    [ -s "$PROF/$n/name" ] && [ -d "$PROF/$n/pat" ] || { printf '{"ok":false,"error":"no such profile"}'; exit 0; }
    "$OSD" playstop 2>/dev/null
    N=/tmp/ptzprof.pat; rm -rf /tmp/ptzprof.pat; mkdir -p $N
    # the same camera can have another address here: find it by its name, else its address, else its number
    prof_map "$n"
    newip() { m=$(awk -v m="$1" '$1 == m { print $2 }' /tmp/ptzprof.map); [ -n "$m" ] && { echo "$m"; return; }
              grep -q " $1\$" /tmp/ptzprof.map || echo "$1"; }   # empty: another camera has that address now
    for f in "$PROF/$n"/pat/*; do
      [ -f "$f" ] || continue
      b=${f##*/}
      case "$b" in
        scenes.txt) while IFS='|' read -r sn snm st; do
            o=''; for t in $st; do i=$(newip "${t%%:*}"); [ -z "$i" ] || o="$o${o:+ }$i:${t#*:}"; done
            [ -z "$o" ] || echo "$sn|$snm|$o"; done < "$f" > $N/scenes.txt ;;
        [0-9]*.*.*.*_*) i=$(newip "${b%%_*}")
          [ -n "$i" ] && [ "$i" != "${b%%_*}" ] && [ -f "$N/${i}_${b#*_}" ] && continue
          [ -z "$i" ] || cp "$f" "$N/${i}_${b#*_}" || { printf '{"ok":false,"error":"not enough memory"}'; exit 0; } ;;
        *) cp "$f" $N/ ;;
      esac
    done
    nm=$(head -1 "$PROF/$n/name"); L=0; [ ! -f "$PROF/$n/lens.off" ] || L=1; G=0; [ ! -f "$PROF/$n/grid.on" ] || G=1; zs_get "$PROF/$n"
    # keep what is on the controller now: in the profile being left, and as "before the last switch"
    if [ -n "$act" ] && [ "$act" != "$n" ]; then prof_put "$act" "$(head -1 "$PROF/$act/name")" || { printf '{"ok":false,"error":"could not save the current profile, nothing changed"}'; exit 0; }; fi
    prof_put 0 "Before the last switch" || { printf '{"ok":false,"error":"could not save the current state, nothing changed"}'; exit 0; }
    mkdir -p $PAT; rm -f /mnt/mtd/oem/etc/ptzpat/*; cp $N/* $PAT/ 2>/dev/null
    rm -f /mnt/mtd/oem/etc/ptzalign/*   # another place: its own reference, no correction yet
    if [ $L = 1 ]; then touch /mnt/mtd/oem/etc/ptzlens.off; else rm -f /mnt/mtd/oem/etc/ptzlens.off; fi
    if [ $G = 1 ]; then touch /mnt/mtd/oem/etc/ptzgrid.on; else rm -f /mnt/mtd/oem/etc/ptzgrid.on; fi
    zs_set
    if [ "$n" = 0 ]; then rm -f /mnt/mtd/oem/etc/ptzprof/active; else echo "$n" > $PROF/active; fi
    cp /tmp/ptzprof.now $PROF/cams; sync
    echo "PROFILE $nm loaded (${PROF_SRC:-web})" >> /tmp/ptzkeys.log
    if [ "$wr" = 1 ]; then
      echo "writing" > /tmp/ptzprof.state
      ( ok=0; bad=0
        for ip in $(cut -d'|' -f2 /tmp/ptzprof.now); do
          c=$(ls $PAT | grep -c "^${ip}_pos"); [ "$c" != 0 ] || continue
          r=$("$OSD" presetwrite "$ip" 2>/dev/null | tail -1); set -- $r
          if [ -z "$2" ] || [ "$1 $2" = "0 0" ]; then bad=$((bad + c)); else ok=$((ok + $1)); bad=$((bad + $2)); fi
        done
        echo "done $ok $bad" > /tmp/ptzprof.state; rm -f /tmp/ptzprof.pid ) </dev/null >/dev/null 2>&1 &
      echo $! > /tmp/ptzprof.pid
    else echo "loaded" > /tmp/ptzprof.state; fi
    printf '{"ok":true}'; exit 0 ;;
  action=backup)
    # everything the controller keeps: camera list + settings, patrols, patterns, learnt preset positions
    rm -rf /tmp/mgcbk; mkdir -p /tmp/mgcbk/config /tmp/mgcbk/ptzpat
    cp /mnt/mtd/param/config/config.xml /mnt/mtd/param/config/devices.db /tmp/mgcbk/config/ 2>/dev/null
    [ -f /mnt/mtd/param/config/LastConnectDev ] && cp /mnt/mtd/param/config/LastConnectDev /tmp/mgcbk/config/
    cp /mnt/mtd/oem/etc/ptzpat/* /tmp/mgcbk/ptzpat/ 2>/dev/null
    [ -f /mnt/mtd/oem/etc/ptzlens.off ] && touch /tmp/mgcbk/lens.off
    [ -f /mnt/mtd/oem/etc/ptzgrid.on ] && touch /tmp/mgcbk/grid.on
    zs_save /tmp/mgcbk; mx_save /tmp/mgcbk; sl_save /tmp/mgcbk
    for i in 0 1 2 3 4 5 6 7 8; do [ -f $PROF/$i/name ] && mkdir -p /tmp/mgcbk/ptzprof && cp -r $PROF/$i /tmp/mgcbk/ptzprof/; done   # location profiles
    [ -d /tmp/mgcbk/ptzprof ] && for f in active cams; do [ ! -f $PROF/$f ] || cp $PROF/$f /tmp/mgcbk/ptzprof/; done
    { echo "MGC-PTZ-BACKUP 1"; echo "boot $(cat /mnt/mtd/param/ptzboot.count 2>/dev/null)"; echo "cams $("$OSD" camlist 2>/dev/null | grep -c '|')"; } > /tmp/mgcbk/info
    printf 'Content-Type: application/gzip\r\nContent-Disposition: attachment; filename="ptz-controller-backup.tgz"\r\nCache-Control: no-store\r\n\r\n'
    extra=''; [ -f /tmp/mgcbk/lens.off ] && extra=lens.off; [ -f /tmp/mgcbk/grid.on ] && extra="$extra grid.on"; [ -d /tmp/mgcbk/ptzprof ] && extra="$extra ptzprof"
    (cd /tmp/mgcbk && tar czf - info zoomspeed mixer slowmove config ptzpat $extra) 2>/dev/null
    rm -rf /tmp/mgcbk
    echo "BACKUP downloaded (web)" >> /tmp/ptzkeys.log
    exit 0 ;;
  action=restorebackup)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] && [ -n "$CONTENT_LENGTH" ] && [ "$CONTENT_LENGTH" -le 3000000 ] 2>/dev/null || { printf '{"ok":false,"error":"bad request or file too big"}'; exit 0; }
    rm -rf /tmp/mgcup /tmp/mgcup.tgz; mkdir -p /tmp/mgcup
    head -c "$CONTENT_LENGTH" > /tmp/mgcup.tgz
    # only our own plain file names: no absolute paths, no .., nothing else
    bad=$(tar tzf /tmp/mgcup.tgz 2>/dev/null | grep -v -E '^(info|mixer|slowmove|lens\.off|grid\.on|zoomspeed|config/?|config/(config\.xml|devices\.db|LastConnectDev)|ptzpat/?|ptzpat/[A-Za-z0-9._-]+|ptzprof/?|ptzprof/(active|cams)|ptzprof/[0-8]/?|ptzprof/[0-8]/(name|cams|lens\.off|grid\.on|zoomspeed|pat/?|pat/[A-Za-z0-9._-]+))$' | head -1)
    if ! tar tzf /tmp/mgcup.tgz >/dev/null 2>&1 || [ -n "$bad" ]; then rm -rf /tmp/mgcup /tmp/mgcup.tgz; printf '{"ok":false,"error":"not a PTZ controller backup"}'; exit 0; fi
    (cd /tmp/mgcup && tar xzf /tmp/mgcup.tgz) 2>/dev/null
    if ! { [ "$(head -1 /tmp/mgcup/info 2>/dev/null)" = "MGC-PTZ-BACKUP 1" ] && [ -s /tmp/mgcup/config/config.xml ] && [ -s /tmp/mgcup/config/devices.db ] && \
         [ "$(head -c 15 /tmp/mgcup/config/devices.db)" = "SQLite format 3" ] && grep -q '<systemConfig>' /tmp/mgcup/config/config.xml; }; then
      rm -rf /tmp/mgcup /tmp/mgcup.tgz; printf '{"ok":false,"error":"backup is damaged"}'; exit 0
    fi
    [ -f /mnt/mtd/param/config/devices.db-journal ] && { rm -rf /tmp/mgcup /tmp/mgcup.tgz; printf '{"ok":false,"error":"camera list is busy, try again"}'; exit 0; }
    mkdir -p /mnt/mtd/oem/etc/ptzpat
    rm -f /mnt/mtd/oem/etc/ptzpat/*; cp /tmp/mgcup/ptzpat/* /mnt/mtd/oem/etc/ptzpat/ 2>/dev/null
    if [ -d /tmp/mgcup/ptzprof ]; then   # a file without profiles leaves the ones here alone
      mkdir -p $PROF; for i in 0 1 2 3 4 5 6 7 8; do prof_rm $i; done
      rm -f /mnt/mtd/oem/etc/ptzprof/active /mnt/mtd/oem/etc/ptzprof/cams; cp -r /tmp/mgcup/ptzprof/* $PROF/ 2>/dev/null
    else rm -f /mnt/mtd/oem/etc/ptzprof/cams; fi
    if [ -f /tmp/mgcup/lens.off ]; then touch /mnt/mtd/oem/etc/ptzlens.off; else rm -f /mnt/mtd/oem/etc/ptzlens.off; fi
    if [ -f /tmp/mgcup/grid.on ]; then touch /mnt/mtd/oem/etc/ptzgrid.on; else rm -f /mnt/mtd/oem/etc/ptzgrid.on; fi
    zs_get /tmp/mgcup; zs_set; mx_set /tmp/mgcup; sl_set /tmp/mgcup
    cp /tmp/mgcup/config/devices.db /mnt/mtd/param/config/devices.db.new && mv /mnt/mtd/param/config/devices.db.new /mnt/mtd/param/config/devices.db && \
    cp /tmp/mgcup/config/config.xml /mnt/mtd/param/config/config.xml.new && mv /mnt/mtd/param/config/config.xml.new /mnt/mtd/param/config/config.xml
    [ -f /tmp/mgcup/config/LastConnectDev ] && cp /tmp/mgcup/config/LastConnectDev /mnt/mtd/param/config/LastConnectDev
    sync; rm -rf /tmp/mgcup /tmp/mgcup.tgz
    echo "BACKUP restored (web), restarting" >> /tmp/ptzkeys.log
    echo "boot $(cat /mnt/mtd/param/ptzboot.count 2>/dev/null): settings restored from a backup file (web)" >> /mnt/mtd/param/ptzcrash.log
    printf '{"ok":true}'
    ( sleep 2; printf 'what=restart' | "$OSD" setform 2>/dev/null | grep -q '"ok":true' || reboot ) </dev/null >/dev/null 2>&1 &
    exit 0 ;;
  action=settings)
    # the touchscreen's System and Network settings, read from the controller program
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    "$OSD" settings </dev/null 2>/dev/null || true
    exit 0 ;;
  action=setedit)
    # what=system&language=&sound= | what=network&type=&ip=&mask=&gateway=&dns= | what=restart (POST only)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    if [ "$REQUEST_METHOD" != POST ] || [ -z "$CONTENT_LENGTH" ] || [ "$CONTENT_LENGTH" -gt 1000 ] 2>/dev/null; then
      printf '{"ok":false,"error":"bad request"}'; exit 0
    fi
    body=$(head -c "$CONTENT_LENGTH")
    what=$(printf '%s' "$body" | sed -n 's/.*what=\([a-z]*\).*/\1/p')
    echo "SET $what (web)" >> /tmp/ptzkeys.log
    printf '%s' "$body" | "$OSD" setform
    exit 0 ;;
  action=restoreinfo)
    # the saved restore point (kept outside the folder a factory reset overwrites)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    B=/mnt/mtd/param/mgc-backup
    dm=$(sed -n 's#.*<mac>\(.*\)</mac>.*#\1#p' /mnt/mtd/param/default/config.xml 2>/dev/null)
    cm=$(sed -n 's#.*<mac>\(.*\)</mac>.*#\1#p' /mnt/mtd/param/config/config.xml 2>/dev/null)
    keepmac=false; [ -n "$dm" ] && [ "$dm" = "$cm" ] && keepmac=true
    if [ -f $B/config.xml ] && [ -f $B/devices.db ] && [ -f $B/info ]; then
      . $B/info 2>/dev/null
      printf '{"exists":true,"boot":"%s","cams":%s,"pat":%s,"net":"%s","ip":"%s","mac":"%s","keepmac":%s}' \
        "$(printf '%s' "$boot" | esc)" "${cams:-0}" "${pat:-0}" "$(printf '%s' "$net" | esc)" "$(printf '%s' "$ip" | esc)" "$(printf '%s' "$mac" | esc)" "$keepmac"
    else
      printf '{"exists":false,"keepmac":%s}' "$keepmac"
    fi
    exit 0 ;;
  action=snapshot|action=restore)
    # snapshot: save camera list + settings as the restore point; restore: put them back and restart (POST only)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    [ "$REQUEST_METHOD" = POST ] || { printf '{"ok":false,"error":"bad request"}'; exit 0; }
    C=/mnt/mtd/param/config; B=/mnt/mtd/param/mgc-backup
    if [ "$QUERY_STRING" = action=snapshot ]; then
      [ -s $C/config.xml ] && [ -s $C/devices.db ] || { printf '{"ok":false,"error":"settings files missing"}'; exit 0; }
      rm -rf $B.new; mkdir -p $B.new || { printf '{"ok":false,"error":"cannot write"}'; exit 0; }
      cp $C/config.xml $C/devices.db $B.new/ && { [ ! -f $C/LastConnectDev ] || cp $C/LastConnectDev $B.new/; } || { rm -rf $B.new; printf '{"ok":false,"error":"copy failed"}'; exit 0; }
      { echo "boot='$(cat /mnt/mtd/param/ptzboot.count 2>/dev/null)'"
        echo "cams='$("$OSD" camlist 2>/dev/null | grep -c '|')'"
        echo "net='$(sed -n 's#.*<type>\(.*\)</type>.*#\1#p' $C/config.xml)'"
        echo "ip='$(sed -n 's#.*<ip>\(.*\)</ip>.*#\1#p' $C/config.xml)'"
        echo "mac='$(sed -n 's#.*<mac>\(.*\)</mac>.*#\1#p' $C/config.xml)'"
        echo "pat='$(ls /mnt/mtd/oem/etc/ptzpat/ 2>/dev/null | grep -c '')'"
        echo "disp='1'"; } > $B.new/info   # disp: this copy also holds the lens display and grid switches
      [ ! -f /mnt/mtd/oem/etc/ptzlens.off ] || touch $B.new/lens.off
      [ ! -f /mnt/mtd/oem/etc/ptzgrid.on ] || touch $B.new/grid.on
      zs_save $B.new; mx_save $B.new; sl_save $B.new
      [ -f $B/default-config.xml.orig ] && cp $B/default-config.xml.orig $B.new/
      mkdir -p $B.new/ptzpat && cp /mnt/mtd/oem/etc/ptzpat/* $B.new/ptzpat/ 2>/dev/null   # patrols, patterns, preset positions
      rm -rf $B.old; { [ ! -d $B ] || mv $B $B.old; } && mv $B.new $B && rm -rf $B.old && sync
      echo "RESTORE POINT saved (web)" >> /tmp/ptzkeys.log
      printf '{"ok":true}'; exit 0
    fi
    # restore
    [ -s $B/config.xml ] && [ -s $B/devices.db ] || { printf '{"ok":false,"error":"no restore point saved"}'; exit 0; }
    [ "$(head -c 15 $B/devices.db)" = "SQLite format 3" ] && grep -q '<systemConfig>' $B/config.xml || { printf '{"ok":false,"error":"restore point is damaged"}'; exit 0; }
    [ -f $C/devices.db-journal ] && { printf '{"ok":false,"error":"camera list is busy, try again"}'; exit 0; }
    cp $B/devices.db $C/devices.db.new && mv $C/devices.db.new $C/devices.db && \
    cp $B/config.xml $C/config.xml.new && mv $C/config.xml.new $C/config.xml || { printf '{"ok":false,"error":"copy failed"}'; exit 0; }
    [ -f $B/LastConnectDev ] && cp $B/LastConnectDev $C/LastConnectDev
    if [ -d /mnt/mtd/param/mgc-backup/ptzpat ]; then   # patrols, patterns, preset positions of the restore point
      mkdir -p /mnt/mtd/oem/etc/ptzpat; rm -f /mnt/mtd/oem/etc/ptzpat/*
      cp /mnt/mtd/param/mgc-backup/ptzpat/* /mnt/mtd/oem/etc/ptzpat/ 2>/dev/null
    fi
    if grep -q "^disp='1'" $B/info 2>/dev/null; then   # older copies do not have the switches: leave them as they are
      if [ -f $B/lens.off ]; then touch /mnt/mtd/oem/etc/ptzlens.off; else rm -f /mnt/mtd/oem/etc/ptzlens.off; fi
      if [ -f $B/grid.on ]; then touch /mnt/mtd/oem/etc/ptzgrid.on; else rm -f /mnt/mtd/oem/etc/ptzgrid.on; fi
    fi
    zs_get $B; zs_set; mx_set $B; sl_set $B
    sync
    echo "RESTORE settings (web), restarting" >> /tmp/ptzkeys.log
    echo "boot $(cat /mnt/mtd/param/ptzboot.count 2>/dev/null): settings restored from restore point (web)" >> /mnt/mtd/param/ptzcrash.log
    printf '{"ok":true}'
    # restart after the reply has gone out, so the controller program reads the restored files at start
    ( sleep 2; printf 'what=restart' | "$OSD" setform 2>/dev/null | grep -q '"ok":true' || reboot ) </dev/null >/dev/null 2>&1 &
    exit 0 ;;
  action=updinfo)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    set -- $("$OSD" version 2>/dev/null)
    u=''; [ ! -f $UNDO/info ] || read -r x u < $UNDO/info
    printf '{"ok":true,"build":%s,"version":"%s","undo":"%s","pending":%s,"live":%s}' "${1:-0}" "$2" "$u" "$(tf /tmp/ptzupd.pending)" "$(any_live && echo true || echo false)"
    exit 0 ;;
  action=updput)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    upd_begin
    rm -rf /tmp/ptzupd; mkdir -p $UPT; head -c "$CONTENT_LENGTH" > /tmp/ptzupd.in
    [ "$(wc -c < /tmp/ptzupd.in)" -eq "$CONTENT_LENGTH" ] || upd_fail "The file did not arrive complete. Try again."
    # nothing in the file is looked at before the signature is right
    "$OSD" updcheck /tmp/ptzupd.in /tmp/ptzupd.tgz </dev/null >/dev/null 2>&1 || upd_fail "This is not a genuine update file."
    rm -f /tmp/ptzupd.in
    [ -z "$(tar tzf /tmp/ptzupd.tgz 2>/dev/null | grep -v -x -E 'info|sums|ptzosd|libptzkeys-qt\.so\.5|mgc\.cgi|index\.html|logo\.png')" ] || upd_fail "Unknown files in the update."
    (cd $UPT && tar xzf /tmp/ptzupd.tgz) 2>/dev/null || upd_fail "Could not unpack the update."
    rm -f /tmp/ptzupd.tgz
    [ -s $UPT/info ] && [ -s $UPT/sums ] && [ "$(wc -l < $UPT/sums)" -eq 5 ] || upd_fail "The update is not complete."
    read -r nb nv nf < $UPT/info
    while read -r m n; do [ "$(sum_of "$UPT/$n")" = "$m" ] || upd_fail "The update is damaged."; done < $UPT/sums
    set -- $("$OSD" version 2>/dev/null)
    [ "$nb" -gt "${1:-0}" ] 2>/dev/null || upd_fail "Version $2 is installed already."
    fw=$(sed -n 's:.*<version>\(.*\)</version>.*:\1:p' /mnt/mtd/oem/version/version.xml 2>/dev/null)
    [ "$fw" = "$nf" ] || upd_fail "This update is for another controller firmware."
    sh -n $UPT/mgc.cgi 2>/dev/null || upd_fail "The web page script does not run here."
    # room for the changed files and for a copy of the old ones
    : > $UPT/todo; : > $UPT/src; kb=200
    while read -r i n d; do
      [ -s "$d" ] || upd_fail "The add-ons here are not complete. Install from the Mac once."
      [ "$(sum_of "$UPT/$n")" = "$(sum_of "$d")" ] && continue
      echo "$i $d" >> $UPT/todo; echo "$i $n $d" >> $UPT/src
      kb=$((kb + ($(wc -c < "$d") + $(wc -c < "$UPT/$n")) / 1024 + 2))
    done <<EOF
$UPD_MAP
EOF
    free=$(df -k /mnt/mtd/oem | tail -1 | awk '{print $(NF-2)}'); old=$(du -sk $UNDO 2>/dev/null | cut -f1)
    [ $((${free:-0} + ${old:-0})) -ge $kb ] || upd_fail "Not enough free space on the controller."
    rm -rf /mnt/mtd/oem/etc/ptzundo; mkdir -p $UNDO || upd_fail "Could not save the old version."
    while read -r i n d; do
      { cp "$d" "$UNDO/$i" && cmp -s "$d" "$UNDO/$i"; } || { rm -rf /mnt/mtd/oem/etc/ptzundo; upd_fail "Could not save the old version."; }
      { cp "$UPT/$n" "$d.new" && chmod 755 "$d.new" && cmp -s "$UPT/$n" "$d.new"; } || { rm -rf /mnt/mtd/oem/etc/ptzundo; upd_fail "Could not write the new version."; }
    done < $UPT/src
    # the new program has to run here, say the version it should be and pass its own test
    p=/mnt/mtd/oem/bin/ptzosd.new
    { [ -f $p ] && [ "$($p version 2>/dev/null)" = "$nb $nv" ] && $p updtest >/dev/null 2>&1; } || { rm -rf /mnt/mtd/oem/etc/ptzundo; upd_fail "The new version does not run here."; }
    ! any_live || { rm -rf /mnt/mtd/oem/etc/ptzundo; upd_fail "A camera is live. Take it off air first."; }
    echo "$1 $2" > $UNDO/info
    upd_place || upd_fail "Could not finish. Tap Go Back, or install from the Mac."
    echo "UPDATE $2 -> $nv installed (web)" >> /tmp/ptzkeys.log
    echo "boot $(cat /mnt/mtd/param/ptzboot.count 2>/dev/null): add-ons updated from $2 to $nv (web)" >> /mnt/mtd/param/ptzcrash.log
    upd_end "{\"ok\":true,\"version\":\"$nv\",\"restart\":$again}" ;;
  action=updundo)
    printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
    upd_begin
    [ "$(head -c "$CONTENT_LENGTH")" = undo=1 ] || upd_fail "bad request"
    [ -s $UNDO/info ] || upd_fail "No older version is saved."
    read -r ob ov < $UNDO/info
    rm -rf /tmp/ptzupd; mkdir -p $UPT; : > $UPT/todo
    while read -r i n d; do
      [ -f "$UNDO/$i" ] || continue
      { cp "$UNDO/$i" "$d.new" && chmod 755 "$d.new" && cmp -s "$UNDO/$i" "$d.new"; } || upd_fail "Could not write the older version."
      echo "$i $d" >> $UPT/todo
    done <<EOF
$UPD_MAP
EOF
    upd_place || upd_fail "Could not finish. Try again, or install from the Mac."
    rm -rf /mnt/mtd/oem/etc/ptzundo; sync
    echo "UPDATE undone, back to $ov (web)" >> /tmp/ptzkeys.log
    echo "boot $(cat /mnt/mtd/param/ptzboot.count 2>/dev/null): add-ons put back to $ov (web)" >> /mnt/mtd/param/ptzcrash.log
    upd_end "{\"ok\":true,\"version\":\"$ov\",\"restart\":$again}" ;;
  action=crashlog)
    printf 'Content-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n\r\n'
    [ -f /mnt/mtd/param/ptzcrash.log.old ] && { echo "===== older ====="; cat /mnt/mtd/param/ptzcrash.log.old; echo "===== current ====="; }
    cat /mnt/mtd/param/ptzcrash.log 2>/dev/null || echo "(no crash log yet)"
    exit 0 ;;
esac

# status. "action=status&lite=1" (what the page polls every 2 s): only what the Live tab needs, read with
# shell built-ins (about 3 programs instead of ~65). Without lite: also health, logs and firmware.
lite=0; case "$QUERY_STRING" in *lite=1*) lite=1 ;; esac
rd() { v=''; [ -f "$1" ] && read -r v < "$1"; printf '%s' "$v"; }   # first line of a file, no extra program
ip=$(cam_ip)
track=unknown
if [ -n "$ip" ] && [ -f "/tmp/ptztrack.$ip" ]; then [ "$(rd /tmp/ptztrack.$ip)" = 1 ] && track=on || track=off; fi
pl=''; if [ -f /tmp/ptzplay ] && [ ! -f /tmp/ptzslowrun ]; then pl=$(rd /tmp/ptzplay.prog); pl=${pl%%[!A-Z0-9 ]*}; [ -z "$pl" ] && pl=S; fi
runs=''   # patterns and patrols, at most one per camera: "<pid> <camera> <1 patrol, 2 pattern> <number>"
if [ -f /tmp/ptzrun ]; then for f in /tmp/ptzrun.[0-9]; do
  [ -f "$f" ] && read -r x i k n < "$f" || continue
  case "$i$k$n" in ''|*[!0-9.]*) continue ;; esac
  g=$(rd "$f.prog"); g=${g%%[!A-Z0-9 ]*}; [ -f "$f.loop" ] && l=true || l=false
  runs="$runs${runs:+,}{\"cam\":\"$i\",\"kind\":$k,\"n\":$n,\"prog\":\"${g:-S}\",\"loop\":$l}"
done; fi
sp=$(rd /tmp/ptzspeed); case "$sp" in ''|*[!0-9]*) sp=100 ;; esac
up=$(rd /proc/uptime); up=${up%%.*}
printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
printf '{"camera":"%s","tracking":"%s","uptime":%s,"time":%s,"playing":"%s","runs":[%s],"looping":%s,' "$ip" "$track" "${up:-0}" "$(date +%s)" "$pl" "$runs" "$(tf /tmp/ptzpatloop)"
printf '"grid":%s,"lensdisp":%s,"zoomspeed":%s,"speedpct":%s' "$(tf /mnt/mtd/oem/etc/ptzgrid.on)" "$([ -f /mnt/mtd/oem/etc/ptzlens.off ] && echo false || echo true)" \
  "$([ -f /mnt/mtd/oem/etc/ptzzoomspeed.off ] && echo false || echo true)" "$sp"
tally_of "$ip"
printf ',"tally":"%s","liveguard":%s,"light":%s,"switcher":"%s"' "$tl" "$([ -f /mnt/mtd/oem/etc/ptzlive.off ] && echo false || echo true)" "$([ -f /mnt/mtd/oem/etc/ptzlight.off ] && echo false || echo true)" "$(if [ -f $SWCONF ]; then rd $SWCONF; else rd $SWCONF.off; fi)"
printf ',"tallyon":%s,"mixerok":%s' "$(tf $SWCONF)" "$([ "$swok" = 1 ] && echo true || echo false)"
wi_get; printf ',"wired":["%s","%s","%s","%s"]' "${w1#-}" "${w2#-}" "${w3#-}" "${w4#-}"
sl_get; printf ',"slowmove":%s' "$sl"
# every camera's tracking state (written by the overlay's 2 s poll): [{"id":1,"ip":"...","t":"on|off|none"}];
# empty when the poll has not run for 8 s
printf ',"tracks":['
if [ -f /tmp/ptztrackall ]; then
  now=$(date +%s); sep=''
  { read -r tt ts
    if [ "$tt" = t ] && [ -n "$ts" ] && [ $((now - ts)) -le 8 ] 2>/dev/null; then
      while read -r tid tip tst; do
        case "$tid$tip" in *[!0-9.]*|'') continue ;; esac
        case "$tst" in 0|1) [ -f "/tmp/ptztrack.$tip" ] && tst=$(rd "/tmp/ptztrack.$tip") ;; esac   # F1/F2 update it at once
        case "$tst" in 1) tst=on ;; 0) tst=off ;; *) tst=none ;; esac
        printf '%s{"id":%s,"ip":"%s","t":"%s"}' "$sep" "$tid" "$tip" "$tst"; sep=','
      done
    fi; } < /tmp/ptztrackall
fi
printf ']'
[ $lite = 1 ] && { printf '}'; exit 0; }
# all the lines of a log as one JSON array, in one pass
jlines() { tr -d '\r\000-\010\013-\037' | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/\t/ /g' -e 's/^/"/' -e 's/$/"/' -e '$!s/$/,/' | tr -d '\n'; }
qp=$(pidof qt); qp=${qp%% *}
hook=false; [ -n "$qp" ] && grep -q ptzkeys "/proc/$qp/maps" 2>/dev/null && hook=true
wd=false; dp=$(rd /tmp/ptzdot.pid); [ -n "$dp" ] && grep -q ptzosd "/proc/$dp/cmdline" 2>/dev/null && wd=true
kb=false; pidof keyboard >/dev/null && kb=true
fw=$(sed -n 's:.*<version>\(.*\)</version>.*:\1:p' /mnt/mtd/oem/version/version.xml 2>/dev/null)
crashes=$(grep -c 'stopped' /mnt/mtd/param/ptzcrash.log 2>/dev/null); [ -z "$crashes" ] && crashes=0
printf ',"firmware":"%s","boot":"%s",' "$(printf '%s' "$fw" | esc)" "$(rd /mnt/mtd/param/ptzboot.count)"
printf '"screen_running":%s,"addon_loaded":%s,"watchdog":%s,"controller_running":%s,"crashes":%s,' \
  "$([ -n "$qp" ] && echo true || echo false)" "$hook" "$wd" "$kb" "$crashes"
printf '"presses":['; tail -n 10 /tmp/ptzkeys.log 2>/dev/null | jlines
printf '],"crashlog":['; grep '^boot' /mnt/mtd/param/ptzcrash.log 2>/dev/null | tail -n 8 | jlines
printf ']}'
