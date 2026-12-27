# xfdmanager4

A small display manager for X11 and Wayland sessions. The name stands
for Xfce Display Manager 4.

The login and lock dialog comes from xfce4-screensaver 4.18.3.

## Features

- Manual login, with the last user shown after logout or reboot
- Screen lock with user switching from the Cancel button
- Session menu for the desktops in `/usr/share/xsessions` and `/usr/share/wayland-sessions`, remembered per user
- Reboot and Shutdown menu
- Black background
- The screen stays on at the login and lock screens. Set `screen-off-seconds` in `greeter.ini` to change this
- Xorg startup messages on the console during login and logout

## Dependencies

Fedora base:

    sudo tdnf install gcc make autoconf automake pkgconf glib2-devel gtk3-devel pam-devel libX11-devel libXext-devel libXau-devel xorg-x11-server-Xorg

Debian base:

    sudo apt install gcc make autoconf automake pkg-config libglib2.0-dev-bin libgtk-3-dev libpam0g-dev libx11-dev libxext-dev libxau-dev xserver-xorg

Optional: `xss-lock` locks the screen on idle and before suspend.

## Build and install

From a git checkout:

    ./autogen.sh --prefix=/usr
    make
    sudo make install

From a release tarball, run `./configure --prefix=/usr` instead of `autogen.sh`.

For packaging with `DESTDIR`, create the `xfdmanager4` system user and give it
`/var/lib/xfdmanager4` (mode 0700) in your package script.

## Enable

Keep a way to reach a TTY (Ctrl+Alt+F2) or SSH before you switch display managers.

    sudo systemctl disable <old-display-manager>
    sudo systemctl enable xfdmanager4
    sudo reboot

To check for errors:

    journalctl -u xfdmanager4 -b
    cat ~/.xfdmanager4-session.log

## Lock the screen from Xfce

    xfconf-query -c xfce4-session -p /general/LockCommand -n -t string -s xfdmanager4-lock

Turn off xfce4-screensaver and light-locker so one locker runs.

## Appearance

The lock screen follows your session theme. The login screen reads
`/usr/share/xfdmanager4/greeter.ini`. Edit that file, or run this inside your
desktop session to copy your current look:

    xfdmanager4-sync-theme

You can name a font:

    xfdmanager4-sync-theme "Noto Sans 11"

## Uninstall

Enable another display manager first.

    sudo systemctl disable xfdmanager4
    sudo systemctl enable <other-display-manager>
    sudo make uninstall

The system user, `/var/lib/xfdmanager4*` and a modified `greeter.ini` stay on disk.

## Limitations

- No security audit yet
- If the locker process dies, the session is left unlocked
- The login screen runs on Xorg, also for Wayland sessions
- The lock screen and its user switching work in X11 sessions only. Use a Wayland locker such as hyprlock there
- One seat, up to 6 sessions

## Credits

- Dialog layout, style and some code: xfce4-screensaver (GPL-2.0-or-later)
- Session menu behaviour modelled on LightDM

## License

GPL-2.0-or-later. See `COPYING`.
