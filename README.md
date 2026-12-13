# netwatch

Tiny network connectivity monitor for Linux, in C. A terminal version and a GTK3 window,
sharing one core. It warns you the moment your connection drops, tells you *where* it dropped,
and keeps a log of every outage, which is useful evidence when an ISP won't listen.

Author: Paymaan Jafari - License: MIT - Version: 1.3.0

## What it does

- Probes the internet every 3 s using non-blocking TCP connects to 1.1.1.1, 8.8.8.8 and 9.9.9.9
  in parallel. No root needed. A refused connection counts as alive (the packet still made the
  round trip).
- When the internet is unreachable it checks your default gateway to classify the fault:
  - **INTERNET DOWN**: your router answers but the internet does not (ADSL / ISP side)
  - **LOCAL LINK DOWN**: no route, or your router is unreachable (Wi-Fi, cable, router)
- Needs 2 consecutive failed probes before declaring an outage (no false alarms from one lost packet).
- Deliberately few alarms: one notification + warning sound when the line goes down, and one
  silent notification (with the outage length) when it is back. Nothing repeats while it stays down.
- Alarms can be muted on demand (see below). The tray icon and the log keep working while muted.
- Logs every outage to `~/.local/share/netwatch/outages.csv`
  (`down_at,up_at,duration_s,cause`). `netwatch -r` prints a summary.

## Tray icon and muting (GUI)

- The tray icon is a coloured dot: green = online, red = internet down, orange = local link down,
  grey = checking. The tooltip shows the state and whether alarms are muted.
- Left-click the icon: show / hide the window. Right-click: menu with **Mute alarms**, show/hide, Quit.
- Closing the window hides it to the tray; use Quit in the tray menu to exit.
- The window also has a **Mute alarms** checkbox, kept in sync with the tray menu.
- Terminal version: `kill -USR1 <pid>` toggles mute; `-q` starts muted.

## Charts

`netwatch-charts` draws one A4-landscape page from the outage log: pies for outages by cause,
downtime by cause, ISP-side outage lengths, downtime by day and outages by time of day, plus a
bar chart by hour. It needs `sudo apt install python3-matplotlib`.

    netwatch-charts                          # writes netwatch-charts.png in the current folder
    netwatch-charts -o outages.pdf           # PDF instead (format follows the extension)
    netwatch-charts -s 2026-12-01            # only outages since that date
    netwatch-charts -l /path/to/outages.csv  # another log file

## Build (Linux Mint / Ubuntu / Debian)

    sudo apt install build-essential libgtk-3-dev   # libgtk-3-dev only for the GUI
    make            # builds netwatch and netwatch-gui
    make cli        # terminal version only (no GTK needed)
    sudo make install   # optional; installs to /usr/local and adds a menu entry

## Use

    ./netwatch                 # live status line, Ctrl+C to stop
    ./netwatch -v              # one line per probe
    ./netwatch -r              # outage report: totals, per day, by hour, worst periods
    ./netwatch -r -s 2026-12-01   # report only from that date (or 'YYYY-MM-DD HH:MM')
    ./netwatch-gui             # window + tray icon
    ./netwatch-gui -m          # start hidden in the tray
    ./netwatch-gui -q          # start with alarms muted
    ./netwatch -i 2 -f 3       # probe every 2 s, 3 failures = outage
    ./netwatch -T 1.1.1.1:443 -T 8.8.4.4:53   # your own targets

Options (both programs): `-i SEC` interval, `-t MS` timeout, `-f N` failures needed,
`-T IP[:PORT]` target (repeatable), `-q` start muted, `-V` version, `-h` help.
CLI only: `-v` verbose, `-r` report, `-s DATE` report start date. GUI only: `-m` start hidden in the tray.

Autostart the GUI at login (hidden in the tray):
`mkdir -p ~/.config/autostart && cp packaging/netwatch-autostart.desktop ~/.config/autostart/`
(needs `netwatch-gui` on your PATH, i.e. after `sudo make install`).

## Notes

- If your router silently drops all traffic to itself (ports 80/443/53/23), an ISP fault can be
  reported as "LOCAL LINK DOWN". The outage itself is still detected and logged.
- Alerts use `notify-send` and `paplay`, both present on a default Mint install.
- The tray icon uses GtkStatusIcon, which Cinnamon supports. If your panel has no tray area,
  closing the window quits the program instead of hiding it.
- Only one netwatch process writes the outage log at a time (a lock file enforces it); a second
  instance still monitors and alerts but does not log, so outages are never counted twice.

## Publish to GitHub

    cd netwatch
    git init -b main
    git add .
    git commit -m "netwatch 1.0.0: terminal and GTK connectivity monitor"
    git remote add origin git@github.com:PaymaanJ/netwatch.git
    git push -u origin main

## Version history

- 1.3.0 - new `netwatch-charts` tool (pie and bar charts of the log, PNG or PDF), author credit
  shown small in the GUI window and tray menu, `make install` also installs the chart tool.
- 1.2.0 - richer `-r` report (ISP side vs local link, median/longest, length buckets, per-day table,
  hour-of-day histogram, worst periods, longest outages), `-s DATE` filter, merges duplicate records,
  and a single-writer lock so two running instances can no longer double-log.
- 1.1.1 - fix: popups no longer stay on screen until dismissed. They now use normal urgency with a
  timeout (10 s for DOWN, 5 s for restored) and replace the previous netwatch popup.
- 1.1.0 - system tray icon (state colours, menu), Mute alarms toggle (tray, window, SIGUSR1 in the
  terminal version), close-to-tray, `-m` start hidden, quieter alerts (sound only on DOWN, no
  repeats, restore notice is silent, window no longer pops up).
- 1.0.0 - first release: CLI + GTK3 GUI, parallel TCP probing, ISP/local fault classification,
  outage log and report, notifications and sound.
