Charmy for OBS, for Windows
===========================

You need 64-bit Windows 10 or 11, and OBS Studio 31.1 or newer.

Install
-------
1. Close OBS.
2. Press Windows+R, type this, and press Enter:

       %ProgramData%\obs-studio\plugins

   If Windows cannot find it, open %ProgramData%\obs-studio instead, and make a
   folder named "plugins" in it.
3. Copy the "charmy-obs" folder of this zip into it. Windows may ask for
   administrator permission.
4. Start OBS, and open Tools > Charmy.

To update, do the same, and let Windows replace the files.

An OBS in portable mode does not look in that folder.

Everything is Off until you allow it in Tools > Charmy. The "What is sent" tab
there shows what Charmy gets.

Remove
------
Press Disconnect in Tools > Charmy, close OBS, and delete the "charmy-obs"
folder. Your choices stay in %AppData%\obs-studio\plugin_config\charmy-obs until
you delete that too.

License and source code
-----------------------
Charmy for OBS is free software: GNU General Public License, version 2 or, at
your option, any later version. It comes with no warranty. The license is in
charmy-obs\LICENSE.

For at least three years from when you got this file, anyone can have the
complete source code of this version, at no charge. Ask Emmaly on Discord
(https://ch.army/discord) or write to privacy@ch.army, and name the version,
which is in this zip's file name.
