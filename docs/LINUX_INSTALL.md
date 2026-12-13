# Karabiner-Elements for Linux (Ubuntu & Omarchy / Arch)

Karabiner-Elements has been ported to Linux using native `evdev` / `uinput` HID interception, `udev` device monitoring, Unix-domain-socket IPC, GTK4 + Libadwaita GUI, and desktop-specific integrations for **Ubuntu (GNOME Wayland / X11)** and **Omarchy / Arch Linux (Hyprland)**.

---

## 1. Ubuntu 24.04 LTS (GNOME Wayland / X11)

### Build `.deb` Package
```bash
./packaging/ubuntu/build-deb.sh
```

### Install
```bash
sudo apt install ./build/karabiner-elements_17.0.3_amd64.deb
```

### Start User Services (first time without relogin)
```bash
systemctl --user daemon-reload
systemctl --user enable --now \
  karabiner-console-user-server.service \
  karabiner-core-service-agent.service \
  karabiner-tray.service
```

For GNOME Wayland active-window tracking (`frontmost_application_if` / running app picker), enable the bundled GNOME Shell helper extension:
```bash
gnome-extensions enable karabiner-helper@pqrs.org
```

---

## 2. Omarchy / Arch Linux (Hyprland)

### Option A: Build Directly on Omarchy / Arch
```bash
./packaging/arch/build-arch-pkg.sh
sudo pacman -U ./build/karabiner-elements-17.0.3-1-x86_64.pkg.tar.zst
```

### Option B: Cross-Build `.pkg.tar.zst` on Ubuntu (via Docker)
```bash
./packaging/arch/build-arch-pkg.sh --docker --verify-install
```
Copy `build/karabiner-elements-17.0.3-1-x86_64.pkg.tar.zst` to your Omarchy machine and install:
```bash
sudo pacman -U ./karabiner-elements-17.0.3-1-x86_64.pkg.tar.zst
```

### Omarchy / Hyprland Integration
1. Add the bundled Hyprland config snippet to `~/.config/hypr/hyprland.conf`:
   ```ini
   source = /usr/share/karabiner-elements/hyprland-karabiner.conf
   ```
   This enables:
   - Floating & centered window rules for **Karabiner-Elements Settings** and **EventViewer**
   - Automatic `HYPRLAND_INSTANCE_SIGNATURE` export into the `systemd --user` environment so `karabiner-console-user-server` connects directly to Hyprland's `.socket.sock` and `.socket2.sock` IPC for instant `frontmost_application_if` and XKB layout tracking.
2. Start user services immediately (or log out & back in):
   ```bash
   systemctl --user daemon-reload
   systemctl --user enable --now \
     karabiner-console-user-server.service \
     karabiner-core-service-agent.service \
     karabiner-tray.service
   ```
3. **Waybar Tray**: Waybar's `tray` module natively displays the `karabiner-tray` StatusNotifierItem icon (profile switcher, Settings, EventViewer, Quit).

---

## 3. Applications & CLI
- **Settings UI**: `karabiner-settings`
- **EventViewer**: `karabiner-event-viewer`
- **System Tray**: `karabiner-tray`
- **CLI**: `karabiner-cli --list-profile-names`
- **Config Path**: `~/.config/karabiner/karabiner.json`
