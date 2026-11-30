# netwatch

Tiny network connectivity monitor for Linux, in C. A terminal version and a GTK3 window,
sharing one core. It warns you the moment your connection drops, tells you *where* it dropped,
and keeps a log of every outage, which is useful evidence when an ISP won't listen.

Author: Paymaan Jafari - License: MIT - Version: 1.0.0

## What it does

- Probes the internet every 3 s using non-blocking TCP connects to 1.1.1.1, 8.8.8.8 and 9.9.9.9
  in parallel. No root needed. A refused connection counts as alive (the packet still made the
  round trip).
- When the internet is unreachable it checks your default gateway to classify the fault:
  - **INTERNET DOWN**: your router answers but the internet does not (ADSL / ISP side)
  - **LOCAL LINK DOWN**: no route, or your router is unreachable (Wi-Fi, cable, router)
- Needs 2 consecutive failed probes before declaring an outage (no false alarms from one lost packet).
- On outage: desktop notification (critical), warning sound, and the live status line turns to DOWN.
  On recovery: a notification with the outage length.
- Logs every outage to `~/.local/share/netwatch/outages.csv`
  (`down_at,up_at,duration_s,cause`). `netwatch -r` prints a summary.

## Build (Linux Mint / Ubuntu / Debian)

    sudo apt install build-essential libgtk-3-dev   # libgtk-3-dev only for the GUI
    make            # builds netwatch and netwatch-gui
    make cli        # terminal version only (no GTK needed)
    sudo make install   # optional; installs to /usr/local and adds a menu entry

## Use

    ./netwatch                 # live status line, Ctrl+C to stop
    ./netwatch -v              # one line per probe
    ./netwatch -r              # outage report from the log
    ./netwatch-gui             # window: green / red / orange status card
    ./netwatch -i 2 -f 3       # probe every 2 s, 3 failures = outage
    ./netwatch -T 1.1.1.1:443 -T 8.8.4.4:53   # your own targets

Options (both programs): `-i SEC` interval, `-t MS` timeout, `-f N` failures needed,
`-T IP[:PORT]` target (repeatable), `-q` no notification/sound, `-V` version, `-h` help.
CLI only: `-v` verbose, `-r` report.

Autostart the GUI at login: `cp packaging/netwatch.desktop ~/.config/autostart/`
(the Exec line needs `netwatch-gui` on your PATH, i.e. after `make install`).

## Notes

- If your router silently drops all traffic to itself (ports 80/443/53/23), an ISP fault can be
  reported as "LOCAL LINK DOWN". The outage itself is still detected and logged.
- Alerts use `notify-send` and `paplay`, both present on a default Mint install.
- Do not run both programs at once if you want a single, unduplicated outage log.

## Publish to GitHub

    cd netwatch
    git init -b main
    git add .
    git commit -m "netwatch 1.0.0: terminal and GTK connectivity monitor"
    git remote add origin git@github.com:PaymaanJ/netwatch.git
    git push -u origin main

## Version history

- 1.0.0 - first release: CLI + GTK3 GUI, parallel TCP probing, ISP/local fault classification,
  outage log and report, notifications and sound.
