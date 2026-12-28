# FOURM Troubleshooting Guide

* **Launcher says GTA IV not found:** Open **Settings** and paste the folder containing `GTAIV.exe`.
* **Server shows Offline in browser:** Ensure `FourMServer.exe` is running and both **UDP 30120** and **TCP 30120** are allowed through Windows Firewall.
* **Unsupported GTA IV version:** FOURM verifies `GTAIV.exe` PE headers and FileVersion (`1.0.4.0`, `1.0.7.0`, `1.0.8.0`, `1.2.0.x`). Modified or non-x86 executables are rejected safely.
