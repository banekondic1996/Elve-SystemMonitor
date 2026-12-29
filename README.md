# Elve System Monitor

Linux system monitor in C++ and Qt 6. 

<img width="1326" height="916" alt="image" src="https://github.com/user-attachments/assets/a9a5e718-4129-45d7-99da-666e9716809c" />


## Run the AppImage

    chmod +x Elve-SystemMonitor-x86_64.AppImage
    ./Elve-SystemMonitor-x86_64.AppImage

It uses these system tools: `ss` (iproute2), `w`, `pkill` (procps), `systemctl`, `journalctl`,
`crontab`, `lsof`, `last`.

## Build

    sh packaging/build-appimage.sh        # -> dist/Elve-SystemMonitor-x86_64.AppImage

or only the program:

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build

Needs Qt 6.5+ with private headers, wayland-client, wayland-scanner, cmake and ninja.
Tests: add `-DELVE_TESTS=ON`, then run `QT_QPA_PLATFORM=offscreen build/elve-tests`
(run them in a VM or container: they kill a test terminal session and, as root, write a test file to /var/log).

## Notes

- Sampling stops while the window is minimized, unless "Keep monitoring while minimized" is on.
- The top cards open the matching graph. The Sensors tab lists the temperatures the kernel reports
  (hwmon and thermal zones, plus nvidia-smi for NVIDIA's driver).
- Actions that need root ask for your sudo password.
- Blur needs a compositor with ext-background-effect-v1 (KDE Plasma 6.7+, GNOME 51+) and a
  background transparency above 0%.
- `protocols/ext-background-effect-v1.xml` sets the blur capability to 1, as wayland-protocols 1.46
  does. Version 1.45 says 0, which makes blur silently unavailable.
- Network upload/download is measured for TCP only; UDP rows show "—".
- Network tab: right-click to copy an IP, close an app's connections (`ss -K`), or block an app. A block
  moves its processes into the cgroup `no-internet/app-<name>` and drops that group's traffic with
  iptables (or nftables). It ends on reboot, and a newly started copy of the app is not blocked.
- Processes: Ctrl+click and Shift+click select several, which Kill ends at once.
- CPU limits need cgroup v2. They are cgroups named `elve_<pid>`.
- Settings: `~/.config/elve-monitor/config.json`; window size and open tab: `window.json` next to it.
