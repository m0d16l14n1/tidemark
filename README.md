# tidemark

**One battery charge limit for macOS and Linux on Apple silicon Macs.**

Set "stop charging at 80 %" once, in either system, and the other one follows. No more booting into macOS
to find your limit gone, or booting Linux and having it quietly charge to 100 % again.

```
$ tidemark
Battery    macsmc-battery: 79 %, Not charging, on AC
Limit      stop at 80 %, resume at 75 %
Behaviour  [auto] inhibit-charge
Saved      80 %  (/var/lib/tidemark/limit, applied at boot)
Shared     80 %, set by macos 2026-11-26 15:02, macOS runs it as 80 %
Service    enabled
```

Works on any systemd distribution running an Apple silicon kernel with the `macsmc-power` battery driver
(Asahi and Aurora Silicon kernels): Arch Linux ARM / ALARM, Fedora (Asahi Remix), Omarchy, Pond, Debian/Ubuntu
ports, NixOS (flake module), and so on. It is a POSIX shell script plus three systemd units, so there is nothing
to compile on Linux.

- [Install](#install) · [Use](#use) · [Remove](#remove) · [How it works](#how-it-works) · [FAQ](#faq--troubleshooting)

---

## Install

### Linux (any systemd distro)

```sh
git clone https://github.com/m0d16l14n1/tidemark
cd tidemark
sudo ./install.sh
```

That installs `/usr/local/bin/tidemark`, the units in `/etc/systemd/system/`, a small `/etc/tidemark.conf`,
enables them, and prints the status plus the ESP partition UUID that macOS will need.

Options: `--prefix DIR` (default `/usr/local`). Packagers: `DESTDIR=/staging ./install.sh` installs into a staging
root and starts nothing.

| Distro | Notes |
|---|---|
| Arch Linux ARM / ALARM, Omarchy, Pond | `sudo ./install.sh`. Needs `util-linux` (findmnt, mount): always there. |
| Fedora Asahi Remix | `sudo ./install.sh`. SELinux labels are restored automatically (`restorecon`). |
| Debian / Ubuntu ports | `sudo ./install.sh` |
| NixOS | Use the flake module below. `install.sh` refuses to run on NixOS on purpose. |
| No systemd (Void, Alpine...) | Not supported out of the box: run `tidemark boot` at startup and `tidemark save` at shutdown yourself. |

### NixOS

```nix
# flake.nix
{
  inputs.tidemark.url = "github:m0d16l14n1/tidemark";
  outputs = { nixpkgs, tidemark, ... }: {
    nixosConfigurations.mymac = nixpkgs.lib.nixosSystem {
      modules = [
        tidemark.nixosModules.default
        { services.tidemark.enable = true; }
      ];
    };
  };
}
```

`nix run github:m0d16l14n1/tidemark` runs the CLI without installing anything.

### macOS (the other half)

Boot macOS, open Terminal in a copy of this folder and run, **as your normal user** (not with sudo):

```sh
xcode-select --install     # once, if clang is missing
./install.sh               # or: ./install.sh --esp <UUID printed by 'tidemark esp' on Linux>
```

It asks for your admin password once, in the standard macOS dialog. If the internal disk has only one EFI system
partition, it is found automatically; with several Linux installs you choose with `--esp`.

After that, keep using **System Settings → Battery → Charging** as usual. macOS's own setting takes 80, 85, 90, 95
or 100 %: a Linux value of 75 % runs as 80 % in macOS (lower values become 80, others round up to the next 5 %).
Linux keeps your exact number.

---

## Use

```sh
tidemark                 # status (no root needed)
sudo tidemark set 80     # stop at 80 %, resume at 75 %; saved and shared with macOS
sudo tidemark 85         # same as "set 85"
sudo tidemark off        # no limit (100 %), shared with macOS too
sudo tidemark hold       # pause charging right now at the current level
sudo tidemark auto       # normal charging again (the limit stays)
sudo tidemark test       # check the firmware really stops charging at the limit (on AC, while charging)
tidemark esp             # which ESP is used and its partition UUID (for the macOS installer)
```

KDE Plasma's **Power Management → Charge Limit**, GNOME extensions, or a plain
`echo 80 | sudo tee /sys/class/power_supply/macsmc-battery/charge_control_end_threshold` all work too: tidemark
notices any change and saves and shares it.

The limit range is 10-100 % (100 = no limit). Charging resumes at the value the driver chooses (5 % below).

---

## Remove

```sh
sudo ./install.sh uninstall           # keeps the saved value in /var/lib/tidemark
sudo ./install.sh uninstall --purge   # deletes the saved value and /etc/tidemark.conf too
```

On macOS: `./install.sh uninstall`. NixOS: drop the module.

Removing tidemark never changes your current limit. The shared record on the ESP is left in place for the other
system (it is a 40-byte text file; delete `<ESP>/aurora/charge-limit.txt` by hand if you want it gone).

---

## How it works

### The problem

The charge limit lives in the Mac's SMC (system management controller), and the firmware enforces it even while
the Mac sleeps or is off. Both systems can write it, but each one re-applies **its own** remembered value every
time it boots. So the last system booted always wins, and a limit set in the other one is silently lost.

### The shared record

Both systems can reach one place: the EFI system partition (ESP) that Linux boots from. tidemark keeps a tiny
text file there:

```
<ESP>/aurora/charge-limit.txt
limit=80              # 10-100, 100 = no limit
by=macos              # who changed it last: linux | macos
at=1795000000         # when (unix time)
applied_macos=80      # optional: what macOS actually runs (80-100, 5 % steps)
```

(The `aurora/` folder name keeps the format compatible with Aurora Silicon's initramfs, which reads the same file.)

### Linux side

```mermaid
flowchart TD
  boot["boot: tidemark.service runs 'tidemark boot'"] --> wait["wait up to 60 s for the battery driver"]
  wait --> rec{"record says by=macos?"}
  rec -- yes --> mac["apply macOS's limit"]
  rec -- no --> own["apply Linux's saved value (/var/lib/tidemark/limit)"]
  mac --> store["save it locally, write the record if it changed"]
  own --> store
  change["any write to charge_control_end_threshold"] --> path["tidemark-watch.path"] --> save["tidemark-save.service: save + share as by=linux"]
  stop["shutdown: ExecStop runs 'tidemark save'"] --> save
```

- **Which ESP:** `ESP=` in `/etc/tidemark.conf` if set; otherwise the ESP this system booted from (m1n1 puts its
  partition UUID in the device tree as `chosen/asahi,efi-system-partition`), mounted for a moment under
  `/run/tidemark/esp` if it is not mounted already; otherwise the vfat mounted at `/boot/efi`, `/efi` or `/boot`.
- **Safe defaults:** on the very first boot tidemark keeps whatever limit is set now. It never writes a first
  record that says "no limit" unless you asked for it (`tidemark off`), so Linux's default of 100 % cannot switch
  off a limit you set in macOS.
- **Writes are atomic** (temp file + rename + sync), so a power loss cannot leave half a record.
- `tidemark test` lowers the limit below the current charge and checks that the battery current really drops,
  which proves the firmware acts on the value instead of just storing it. Your limit is restored on every exit
  path (including Ctrl-C), and nothing is shared with macOS while the test runs.

### macOS side

- `tidemark-mcl`: a 100-line Objective-C tool, compiled locally by the installer, that reads and sets the limit
  through macOS's own charge-limit client (the same one System Settings uses) and reads the value back to confirm.
- `tidemark-agent` (LaunchAgent `org.tidemark.agent`, your user, at login and every 2 minutes):
  - once per macOS boot: a `by=linux` record newer than the last one it saw → macOS's limit is set to it;
  - every 2 minutes: you changed the limit in System Settings → it is queued for the ESP as `by=macos`.
- `tidemark-esp` (LaunchDaemon `org.tidemark.esp`, root): recent macOS versions do not let a user account mount
  the internal ESP, so this small helper does only that part. It copies the record off the ESP at boot, and writes
  the agent's queued record when there is one. It accepts the queued file only if it is a regular file owned by
  you, at most 256 bytes, with nothing but the four known keys and valid values. The ESP is unmounted again if it
  was not mounted before.

Files on macOS: `~/Library/Application Support/tidemark/`, `~/Library/LaunchAgents/org.tidemark.agent.plist`,
`/Library/Application Support/tidemark/`, `/Library/LaunchDaemons/org.tidemark.esp.plist`. Log:
`~/Library/Logs/tidemark.log`.

---

## FAQ / troubleshooting

**`No battery with a charge limit`**: your kernel has no `macsmc-power` battery driver, or it does not expose
`charge_control_end_threshold`. Use an Asahi or Aurora Silicon kernel.

**`no ESP found`**: set `ESP=/path/to/mounted/esp` in `/etc/tidemark.conf`. The limit still works on Linux; it is
just not shared.

**macOS shows 80 % but Linux set 75 %**: expected, macOS's setting has 5 % steps from 80. Linux keeps 75.

**I changed it in macOS but Linux still uses the old value**: the agent sends changes every 2 minutes. Wait that
long before rebooting, or run `~/Library/Application\ Support/tidemark/bin/tidemark-agent tick`.

**Does it wear the ESP?** It writes only when the value changes: a few bytes, a few times a month.

**Tests:** `sh tests/run.sh` runs the Linux logic against a fake sysfs and a fake ESP (no root, touches nothing).

## License

GPL-2.0-or-later. See [LICENSE](LICENSE).
