#!/bin/sh
# Live control of a running DSR Native (from peanuts-native's nxctl.sh): appends a command to ctl.txt in the app folder, then shows the answers ("ctl:" log lines).
#   tools/dsrctl.sh set skip_hidden 1      a setting, applied now when it can be (not written to settings.txt)
#   tools/dsrctl.sh save skip_prepass 0    the same, and kept in settings.txt
#   tools/dsrctl.sh stats                  frame times of the last 512 frames, the live settings, and the renderer's report now
#   tools/dsrctl.sh settings | help
#   tools/dsrctl.sh tpfscan                reads the game archives once (a few minutes): tpfscan.txt in the app folder
# DSR_DIR: the app folder on the phone (default /sdcard/Download/DSRNative)
DIR=${DSR_DIR:-/sdcard/Download/DSRNative}
[ $# -ge 1 ] || { echo "usage: $0 set <key> <value> | save <key> <value> | stats | settings | help"; exit 1; }
adb shell "echo '$*' >> $DIR/ctl.txt" || exit 1
sleep 1.5
adb logcat -d -t 400 | grep "ctl:" | tail -${DSR_LINES:-12}
