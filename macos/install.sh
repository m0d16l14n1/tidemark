#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# tidemark for macOS: install, update, remove.
#   ./install.sh [install] [--esp UUID]     install or update (asks for the admin password once, in a dialog)
#   ./install.sh uninstall                  stop and delete everything below
#   ./install.sh status                     what the agent sees
# Needs the Xcode command line tools for clang (xcode-select --install).
# Your part:  ~/Library/Application Support/tidemark/bin/{tidemark-mcl,tidemark-agent}
#             ~/Library/LaunchAgents/org.tidemark.agent.plist          (at login and every 2 minutes)
# Root part:  /Library/Application Support/tidemark/{sbin/tidemark-esp,esp.conf,esp/}
#             /Library/LaunchDaemons/org.tidemark.esp.plist            (at boot, and when the agent has something to send)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ACTION=install; ESP_UUID=""
while [ $# -gt 0 ]; do
  case "$1" in
    install|uninstall|remove|status) ACTION=$1 ;;
    --esp) ESP_UUID=${2:?--esp UUID}; shift ;;
    -h|--help) sed -n '3,12p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac; shift
done
[ "$ACTION" = remove ] && ACTION=uninstall
[ "$(id -u)" != 0 ] || { echo "Run it as your normal user, not with sudo: the agent belongs to your account."; exit 1; }

UD="$HOME/Library/Application Support/tidemark"; BIN="$UD/bin"; OUTBOX="$UD/outbox.txt"
L=org.tidemark.agent; P="$HOME/Library/LaunchAgents/$L.plist"
RL=org.tidemark.esp; RD="/Library/Application Support/tidemark"; RP=/Library/LaunchDaemons/$RL.plist

[ "$ACTION" = status ] && exec /bin/sh "$BIN/tidemark-agent" status

# root(): run a staged script as root through the standard admin-password dialog
root() {
  R=$(mktemp -d /private/tmp/tidemark-root.XXXXXX); cp "$HERE/tidemark-esp" "$R/"; cat > "$R/root.sh"
  rc=0; osascript -e "do shell script \"/bin/sh $R/root.sh\" with administrator privileges with prompt \"tidemark: $1\"" || rc=$?
  rm -rf "$R"; return $rc
}

# Older copies of this tool (Aurora's tools/macos/install-charge-sync.sh) used these names.
OLD_USER="launchctl bootout gui/$(id -u)/org.aurora.charge-sync 2>/dev/null; rm -f '$HOME/Library/LaunchAgents/org.aurora.charge-sync.plist' '$HOME/Library/Application Support/aurora/bin/aurora-mcl' '$HOME/Library/Application Support/aurora/bin/aurora-charge-sync'"
OLD_ROOT='launchctl bootout system/org.aurora.esp-mirror 2>/dev/null; rm -f /Library/LaunchDaemons/org.aurora.esp-mirror.plist; rm -rf "/Library/Application Support/aurora/sbin" "/Library/Application Support/aurora/esp" "/Library/Application Support/aurora/esp-mirror.conf"'

launchctl bootout "gui/$(id -u)/$L" 2>/dev/null || true

if [ "$ACTION" = uninstall ]; then
  rm -f "$P" "$BIN/tidemark-mcl" "$BIN/tidemark-agent" "$OUTBOX"; rmdir "$BIN" 2>/dev/null || true
  root "remove the tidemark ESP helper" <<RS
launchctl bootout system/$RL 2>/dev/null; rm -f "$RP"; rm -rf "$RD"; true
RS
  echo "tidemark removed. macOS keeps its current charge limit; the shared record on the ESP is left for Linux."
  exit 0
fi

# ---- which ESP: the Linux system's EFI partition on the internal disk
if [ -z "$ESP_UUID" ]; then
  n=0; list=""
  for d in $(diskutil list internal physical 2>/dev/null | awk '$2 == "EFI" && $NF ~ /^disk[0-9]+s[0-9]+$/ {print $NF}'); do
    u=$(diskutil info "$d" | awk -F': *' '/Partition UUID/ {print $2; exit}')
    nm=$(diskutil info "$d" | awk -F': *' '/Volume Name/ {print $2; exit}')
    [ -n "$u" ] || continue; n=$((n + 1)); ESP_UUID=$u; list="$list
    $d  $u  ${nm:-(no name)}"
  done
  if [ $n = 0 ]; then
    echo "No EFI system partition found on the internal disk. Is Linux installed? Pass it with --esp UUID"
    echo "(on Linux, 'tidemark esp' prints the UUID)."; exit 1
  elif [ $n -gt 1 ]; then
    echo "More than one EFI system partition (one per Linux install):$list"
    echo "Choose the one of the Linux system you run tidemark on: ./install.sh --esp UUID"
    echo "(on that Linux, 'tidemark esp' prints its UUID)."; exit 1
  fi
fi
case "$ESP_UUID" in *[!0-9A-Fa-f-]*|'') echo "--esp: not a partition UUID: $ESP_UUID"; exit 2 ;; esac
ESP_UUID=$(echo "$ESP_UUID" | tr 'a-f' 'A-F')
echo "==> ESP: partition $ESP_UUID"

# ---- your part
command -v clang >/dev/null 2>&1 && clang --version >/dev/null 2>&1 ||
  { echo "clang is missing: run 'xcode-select --install', then this script again."; exit 1; }
mkdir -p "$BIN" "$HOME/Library/LaunchAgents"
clang -O2 -fobjc-arc -framework Foundation -o "$BIN/tidemark-mcl" "$HERE/tidemark-mcl.m"
"$BIN/tidemark-mcl" get >/dev/null || { echo "This macOS does not offer the charge-limit client tidemark uses (PowerUISmartChargeClient)."; exit 1; }
cp "$HERE/tidemark-agent" "$BIN/tidemark-agent"; chmod 755 "$BIN/tidemark-agent"
sh -c "$OLD_USER" 2>/dev/null || true
cat > "$P" <<PL
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>$L</string>
  <key>ProgramArguments</key><array><string>/bin/sh</string><string>$BIN/tidemark-agent</string><string>auto</string></array>
  <key>RunAtLoad</key><true/>
  <key>StartInterval</key><integer>120</integer>
  <key>ProcessType</key><string>Background</string>
  <key>LowPriorityIO</key><true/>
</dict></plist>
PL
plutil -lint "$P" >/dev/null

# ---- root part first, with a pull right away, so the agent's first run sees this boot's record
root "install the tidemark ESP helper (LaunchDaemon $RL)" <<RS
set -e
$OLD_ROOT
mkdir -p "$RD/sbin" "$RD/esp"; chown root:wheel "$RD" "$RD/sbin" "$RD/esp"; chmod 755 "$RD" "$RD/sbin" "$RD/esp"
install -o root -g wheel -m 755 "\$(dirname "\$0")/tidemark-esp" "$RD/sbin/tidemark-esp"
printf 'ESP_UUID=%s\nOUTBOX=%s\nOWNER=%s\n' "$ESP_UUID" "$OUTBOX" "$(id -u)" > "$RD/esp.conf"
chown root:wheel "$RD/esp.conf"; chmod 644 "$RD/esp.conf"
cat > "$RP" <<'PL'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>$RL</string>
  <key>ProgramArguments</key><array><string>/bin/sh</string><string>$RD/sbin/tidemark-esp</string><string>run</string></array>
  <key>RunAtLoad</key><true/>
  <key>WatchPaths</key><array><string>$OUTBOX</string></array>
  <key>ProcessType</key><string>Background</string>
</dict></plist>
PL
chown root:wheel "$RP"; chmod 644 "$RP"; plutil -lint "$RP" >/dev/null
launchctl bootout system/$RL 2>/dev/null || true
/bin/sh "$RD/sbin/tidemark-esp" pull
launchctl bootstrap system "$RP"
RS
echo "==> root helper installed; ESP record now: $(tr '\n' ' ' < "$RD/esp/charge-limit.txt" 2>/dev/null || echo none)"
launchctl bootstrap "gui/$(id -u)" "$P"
sleep 3
"$BIN/tidemark-agent" status || true
echo
echo "Done. Set the limit as usual in System Settings > Battery > Charging; Linux follows at its next boot."
