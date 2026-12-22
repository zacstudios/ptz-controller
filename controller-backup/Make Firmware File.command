#!/bin/bash
# Double-click: makes a firmware upgrade file with the add-ons, using the original files on your own controller.
# Only reads from the controller; you load the file yourself on its Upgrade page.
cd "$(dirname "$0")/ptz-tracking-source" || exit 1
HOST="${PTZ_HOST:-$(cat ../controller-address.txt 2>/dev/null)}"
if [ -z "$HOST" ]; then
  read -r -p "Controller address (on the controller: MENU, Network Set): " HOST
  echo "$HOST" > ../controller-address.txt   # remembered for next time
fi
python3 make_firmware.py --host "$HOST" && open -R ../S3_v0.1.9_240722_MGC.csf
echo
read -n 1 -s -r -p "Press any key to close."
