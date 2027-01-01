Charmy for OBS, for Linux
=========================

You need a 64-bit Intel or AMD computer, and OBS Studio 31.1 or newer from your
distribution's packages. The distribution has to be about as new as Debian 13:
glibc 2.38, Qt 6.8, and a libcurl 8.11 with WebSockets, or newer.

This is not for the Flatpak or Snap of OBS.

Install
-------
1. Close OBS.
2. In this folder:

       mkdir -p ~/.config/obs-studio/plugins
       cp -r charmy-obs ~/.config/obs-studio/plugins/

3. Start OBS, and open Tools > Charmy.

To update, do the same.

Everything is Off until you allow it in Tools > Charmy. The "What is sent" tab
there shows what Charmy gets.

Remove
------
Press Disconnect in Tools > Charmy, close OBS, and delete
~/.config/obs-studio/plugins/charmy-obs. Your choices stay in
~/.config/obs-studio/plugin_config/charmy-obs until you delete that too.

License and source code
-----------------------
Charmy for OBS is free software: GNU General Public License, version 2 or, at
your option, any later version. It comes with no warranty. The license is in
charmy-obs/LICENSE.

For at least three years from when you got this file, anyone can have the
complete source code of this version, at no charge. Ask Emmaly on Discord
(https://ch.army/discord) or write to privacy@ch.army, and name the version,
which is in this archive's file name.
