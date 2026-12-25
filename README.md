# RCDash

## Status (2026-12-20)

- Emulator only (1.2.0): the screen in all six receiver states. Not yet run on a car.

## What it does

[Українська](README.uk.md)

RCDash reads optional settings from `/var/opt/rcdash/rcdash.conf`, one per line.
Use `serial=auto`, `serial=none` or a device path, and `udp_port=50010` (0 disables UDP).

When the HMI plugin locates the server, it copies the old plugin-folder file if the saved file is missing.
Start the updated plugin once before replacing its folder again. The saved copy takes priority and survives
HMI restarts, reboots and plugin updates. A manual server launch can override the file with `--conf FILE`.

## Contact

Questions, ideas, bug reports: info@nbte.online. Install the apps on your car: [nbte.online](https://nbte.online).
