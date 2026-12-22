#!/bin/bash
# Double-click: checks the PTZ controller and offers to reinstall the add-ons.
cd "$(dirname "$0")/ptz-tracking-source" || exit 1
HOST="${PTZ_HOST:-$(cat ../controller-address.txt 2>/dev/null)}"
if [ -z "$HOST" ]; then
  read -r -p "Controller address (on the controller: MENU, Network Set): " HOST
  echo "$HOST" > ../controller-address.txt   # remembered for next time
fi
echo "Checking the PTZ controller at $HOST ..."
echo
if python3 reinstall.py --host "$HOST"; then
  echo
  read -n 1 -s -r -p "Press any key to close."
  exit 0
fi
echo
read -r -p "Reinstall the missing parts now? The controller will restart. (y/n) " ans
if [ "$ans" = "y" ] || [ "$ans" = "Y" ]; then
  python3 reinstall.py --host "$HOST" --install
fi
echo
read -n 1 -s -r -p "Press any key to close."
