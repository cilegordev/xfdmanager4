# xfdmanager4

A small display manager for X11 and Wayland sessions on Linux, written in C with GTK 3 and Xfce 4.18 libraries. The name stands for Xfce Display Manager 4, and the login and lock dialog comes from xfce4-screensaver 4.18.3.

## Features

- Manual login, with the last user shown after logout or reboot
- Screen lock with user switching from the Cancel button
- Session menu for the desktops in `/usr/share/xsessions` and `/usr/share/wayland-sessions`, remembered per user
- Reboot and Shutdown menu
- Black background
- Tap to click on touchpads (`30-touchpad.conf`)
- The screen stays on at the login and lock screens by default
- Xorg startup messages on the console during login and logout

## Requirements

- C, make, autoconf, automake and pkg-config
- Xfce 4.18 or newer: libxfce4util, libxfce4ui, xfconf and xfce4-dev-tools
- GLib (including `glib-compile-resources`) and GTK 3
- PAM, libX11, libXext and libXau
- Xorg server, the Xorg libinput driver and systemd at run time
- Optional: `xss-lock` to lock the screen on idle and before suspend

## Install dependencies

Debian base:

```bash
sudo apt install git gcc make autoconf automake pkg-config xfce4-dev-tools libxfce4util-dev libxfce4ui-2-dev libxfconf-0-dev libglib2.0-dev-bin libgtk-3-dev \
  libpam0g-dev libx11-dev libxext-dev libxau-dev xserver-xorg xserver-xorg-input-libinput
```

Fedora base:

```bash
sudo dnf install git gcc make autoconf automake pkgconf xfce4-dev-tools libxfce4util-devel libxfce4ui-devel xfconf-devel glib2-devel gtk3-devel \
  pam-devel libX11-devel libXext-devel libXau-devel xorg-x11-server-Xorg xorg-x11-drv-libinput
```

Arch base:

The build has not been tested on this distribution.

```bash
sudo pacman -S --needed git base-devel xfce4-dev-tools libxfce4util libxfce4ui xfconf glib2 gtk3 pam libx11 libxext libxau xorg-server xf86-input-libinput
```

## Build and install

```bash
git clone https://github.com/cilegordev/xfdmanager4.git
cd xfdmanager4
./autogen.sh --prefix=/usr
make
sudo make install
```

From a release tarball, run `./configure --prefix=/usr` instead of `./autogen.sh`.

For packaging with `DESTDIR`, create the `xfdmanager4` system user in your package script and give it `/var/lib/xfdmanager4` (mode 0700).

### Enable

Keep a way to reach a TTY (Ctrl+Alt+F2) or SSH before you switch display managers. Replace `<old-display-manager>` with the one you use now.

```bash
sudo systemctl disable <old-display-manager>
sudo systemctl enable xfdmanager4
sudo reboot
```

## Uninstall

Enable another display manager first, so you can still log in after a reboot.

```bash
sudo systemctl disable xfdmanager4
sudo systemctl enable <other-display-manager>
sudo make uninstall
```

The system user, `/var/lib/xfdmanager4*` and a modified `greeter.ini` stay on disk.

## Configuration

The lock screen follows your session theme. The login screen reads `/usr/share/xfdmanager4/greeter.ini`. Set `screen-off-seconds` in that file to let the screen turn off at the login screen. For the lock screen, use the settings dialog.

`make install` puts `30-touchpad.conf` in `/usr/share/X11/xorg.conf.d` (change it with `--with-xorgconfdir`). It applies to the login screen and all X11 sessions. To override it, put a file with your settings in `/etc/X11/xorg.conf.d`.

Edit the file, or run this inside your desktop session to copy your current look:

```bash
xfdmanager4-sync-theme
```

You can name a font:

```bash
xfdmanager4-sync-theme "Noto Sans 11"
```

## Usage

To lock the screen from Xfce, open **Settings Manager > xfdmanager4** (or run `xfdmanager4-settings`) and turn on "Use xfdmanager4 to lock the screen". The same dialog sets when the lock screen turns the display off.

Turn off xfce4-screensaver and light-locker so only one locker runs.

## Troubleshooting

To check for errors and collect logs for a bug report:

```bash
journalctl -u xfdmanager4 -b
cat ~/.xfdmanager4-session.log
```

## Limitations

- No security audit yet
- If the locker process dies, the session is left unlocked
- The login screen runs on Xorg, also for Wayland sessions
- The lock screen and its user switching work in X11 sessions only. Use a Wayland locker such as hyprlock in Wayland sessions
- One seat, up to 6 sessions

## Credits

- Dialog layout, style and some code come from xfce4-screensaver (GPL-2.0-or-later)
- Session menu behaviour is modelled on LightDM
- Session logos in `data/badges` come from lightdm-gtk-greeter 2.0.9 (GPL-3.0-or-later)

## License

GPL-2.0-or-later. See `COPYING`.
