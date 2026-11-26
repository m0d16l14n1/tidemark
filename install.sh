#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# tidemark installer. One script for both systems:
#   Linux:  sudo ./install.sh [install|uninstall|status] [--purge] [--prefix DIR]
#   macOS:       ./install.sh [install|uninstall|status] [--esp UUID]      (asks for the admin password in a dialog)
# NixOS: use the flake module instead (see README.md).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
[ "$(uname -s)" = Darwin ] && exec /bin/sh "$HERE/macos/install.sh" "$@"

ACTION=install; PURGE=0; PREFIX=/usr/local
DESTDIR=${DESTDIR:-}                         # packaging / tests: install into a staging root, start nothing
while [ $# -gt 0 ]; do
  case "$1" in
    install|uninstall|remove|status) ACTION=$1 ;;
    --purge) PURGE=1 ;;
    --prefix) PREFIX=${2:?--prefix DIR}; shift ;;
    -h|--help) sed -n '3,6p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac; shift
done
[ "$ACTION" = remove ] && ACTION=uninstall

BIN=$DESTDIR$PREFIX/bin; UNITS=$DESTDIR/etc/systemd/system
live() { [ -z "$DESTDIR" ]; }
say() { echo "==> $*"; }

if [ "$ACTION" = status ]; then exec "$PREFIX/bin/tidemark" status; fi
if live; then
  [ "$(id -u)" = 0 ] || { echo "Run it with sudo: sudo ./install.sh $ACTION"; exit 1; }
  [ -e /etc/NIXOS ] && { echo "NixOS: add the tidemark flake module to your configuration instead (README.md, 'NixOS')."; exit 1; }
  [ -d /run/systemd/system ] || { echo "tidemark needs systemd (the boot and save steps are systemd units)."; exit 1; }
fi

if [ "$ACTION" = uninstall ]; then
  live && systemctl disable --now tidemark-watch.path tidemark.service 2>/dev/null || true
  rm -f "$UNITS/tidemark.service" "$UNITS/tidemark-save.service" "$UNITS/tidemark-watch.path" "$BIN/tidemark"
  live && systemctl daemon-reload
  if [ $PURGE = 1 ]; then rm -rf "$DESTDIR/var/lib/tidemark" "$DESTDIR/etc/tidemark.conf"; say "removed, saved value deleted too"
  else say "removed (the saved value stays in /var/lib/tidemark; --purge deletes it)"; fi
  echo "    The current limit stays set until the next boot. The shared record on the ESP is left for macOS."
  exit 0
fi

# install
BAT=""
for p in /sys/class/power_supply/*; do
  [ "$(cat "$p/type" 2>/dev/null)" = Battery ] && [ -e "$p/charge_control_end_threshold" ] && { BAT=${p##*/}; break; }
done
if [ -z "$BAT" ]; then
  live && { echo "No battery with a charge limit (charge_control_end_threshold) on this machine."
            echo "tidemark needs an Apple silicon Mac running a kernel with macsmc-power (Asahi / Aurora kernels)."; exit 1; }
  BAT=macsmc-battery
fi
say "battery: $BAT"
mkdir -p "$BIN" "$UNITS"
install -m 0755 "$HERE/linux/tidemark" "$BIN/tidemark"
for u in tidemark.service tidemark-save.service tidemark-watch.path; do
  sed -e "s|@BINDIR@|$PREFIX/bin|g" -e "s|@BATTERY@|$BAT|g" "$HERE/linux/systemd/$u" > "$UNITS/$u"; chmod 0644 "$UNITS/$u"
done
[ -f "$DESTDIR/etc/tidemark.conf" ] || cat > "$DESTDIR/etc/tidemark.conf" <<'EOF'
# tidemark settings. Empty = automatic.
# ESP: the mounted EFI system partition that holds the shared record (aurora/charge-limit.txt).
#      Automatic: the ESP this system booted from (device tree), else /boot/efi, /efi or /boot.
ESP=
EOF
say "installed $BIN/tidemark and the systemd units in $UNITS"
live || exit 0
command -v restorecon >/dev/null 2>&1 && restorecon -F "$BIN/tidemark" "$UNITS"/tidemark* /etc/tidemark.conf 2>/dev/null || true
systemctl daemon-reload
systemctl enable --now tidemark.service tidemark-watch.path
echo
"$BIN/tidemark" status || true
echo
"$BIN/tidemark" esp | sed -n '1,2p'
cat <<EOF

Done. Change the limit with:   sudo tidemark set 80      (or: sudo tidemark off)
KDE Plasma's "Charge Limit" setting works too; tidemark picks it up.
For macOS, boot it and run there:   ./install.sh   (from this folder)
EOF
