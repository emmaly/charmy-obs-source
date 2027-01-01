# Charmy for OBS

An OBS Studio plugin that lets Charmy's flows on [ch.army](https://ch.army)
see and change OBS, as far as the streamer allows. The streamer sets what is
allowed in the plugin's own window, everything starts off, and nothing the
server sends can change it.

The source of each released version is in
[charmy-obs-source](https://github.com/emmaly/charmy-obs-source), with one commit and one
tag for each, such as `v0.4.0`. Issues and pull requests are not taken there. For help, or
to report a problem, ask on [Discord](https://ch.army/discord).

## What flows can change

Each row on the Change tab of Tools > Charmy is Off until you allow it.

| Row | What a flow can do |
|---|---|
| Switch scenes | Switch to a scene, put one in the preview, and switch to the preview. A step can name a transition and how long it takes. Your own are put back after. A scene with a transition of its own, set in OBS, uses that one and its time instead |
| Show or hide | Show a source in a scene or group, hide it, or swap |
| Text | Change the text of a text source that does not read from a file |
| Position, size, rotation, and opacity | Move, size, and turn an item, and set a source's opacity, at once or over up to 30 seconds |
| Order in scene | Move an item to the front, to the back, up, down, or just above or below another |
| Lock | Lock an item or unlock it |
| Mute and volume | Mute, unmute, or swap, and set the volume, at once or over up to 30 seconds |
| Filters on or off | Turn a filter on or off, or swap |
| Media play, pause, stop, and restart | Those four |
| Refresh a browser source | What its own refresh button does |
| Studio mode | Turn it on or off |
| Recording, pause, and chapter | Start, stop, pause, and resume a recording, and add a chapter |
| Replay buffer and saving a replay | Start and stop the replay buffer, and save a replay |
| Virtual camera | Turn it on or off |
| Start streaming | Start your stream. OBS then also starts a recording or the replay buffer, if its settings say so |
| Stop streaming | End your stream. OBS then also stops those, if its settings say so |

Each command is checked against your choices when it runs. The plugin runs at
most 20 a second, with a burst of 40, and refuses the rest.

For the stream, a recording, the replay buffer, and the virtual camera, it
refuses a start for 15 seconds after one that failed, and for 2 seconds after a
stop it made. It saves a replay at most every 3 seconds. None of this holds back
what you do in OBS.

A step that moves, sizes, or turns an item in a group is refused when it would make
the group wider or taller than 8192 pixels, or bigger that way when it already is. The
opacity of a source that wide or tall is refused. An animation that gets there
stops.

Opacity adds a Color Correction filter named "Charmy opacity" to the source, so
it changes in every scene. If the source has that filter, the step changes it. When
it is off, it is first set to 100 and turned on, so its saved opacity is replaced.
A source with two filters of that name, or one of another kind, is refused. The
plugin never removes the filter, except one it just made that could not be used.

## Turning it off

- **One thing:** set its row to Off, or untick the item. This holds at once, and
  stops what is moving because of it. For a See row, it also stops the events of
  that item or row: the plugin stops watching it, and what waited to be sent is
  not sent.
- **Everything, for now:** press Pause everything, or its hotkey (Settings >
  Hotkeys). It stays paused after a restart. Charmy is told that it is paused, and
  each command is refused. Nothing else is sent while paused: no event and no
  report. See What is sent.
- **The connection:** press Disconnect.
- **The plugin:** close OBS and remove its folder (see Install).

What was changed stays as it is. A move or fade that is stopped stays where it
was, and OBS may save it there. To take opacity off a source, remove its "Charmy
opacity" filter in OBS.

## Recent activity

The Recent activity tab lists the last 200 things flows asked for: the time, the
flow's name, what it was, the name of the scene or source when the plugin knows
it, and whether it was done. Names are in quotes. It shows no step's text or value, and no ID. It is
in memory only: it is not written to a file or to OBS's log, it is not sent, and
it is gone when OBS closes. Past the rate, it lists one refused command a second.
It lists commands only: the changes that the plugin tells Charmy about are not in it.

## What is sent

Everything is Off until you allow it in Tools > Charmy.

- **On connecting:** the plugin's version, OBS's version, the operations it can
  do, whether it is paused, and a random ID made each time OBS starts.
- **For each command:** its ID, and whether it was done, or a short code that
  says why not. That can tell more. When Show or hide allows a source, a step
  that names no place tells Charmy whether the source is in the program scene,
  since it is not found otherwise. Position, Order in scene, and Lock do the same.
- **The report:** the scene collection's name and the plugin's own ID for it,
  each row's choice, and, for each item a row allows, its UUID, name, kind, and
  rows. An item also brings the names of the scenes and groups that hold it, the
  names of its filters on the Filters rows, and, when it is a scene that Switch
  scenes allows, the names of your transitions. A scene that only the scene rows allow does not bring its
  holders.
- **Events:** each change you allow on the See tab, as it happens. Events are not
  in the report. Each has its kind, the scene collection's ID, the UUIDs and names
  of what changed, and what its kind says:
  - Scene names and scene changes: the scene now on, and the one before it when
    that one is allowed too.
  - Source names, show or hide, order, position, and size: a source shown or
    hidden, with the scene or group; each move, resize, or rotation, as a move, with
    the scene or group and where the item is (x and y); a change of order, with only the name of the scene or group.
    A change of order is sent only when the order of the allowed sources in it
    changed.
  - Mute and volume: a mute, an unmute, and a volume, with what it was before.
  - Text contents: the new text and what it said before, each cut to 2,000
    characters. Text that comes from a file is not read, and is never sent.
  - Filters on or off: the source and the filter's name.
  - Media state: that media started, and that it ended.
  - Streaming, recording, replay buffer, virtual camera, and studio mode: that the
    stream, a recording, or the virtual camera started or stopped, that a recording
    paused or resumed, that a replay was saved, and that studio mode was turned on
    or off.
- **How events go:** a change in OBS is not sent at once for a volume, or an
  item's position and size: it is sent once it has been still for half a second,
  as one change from what it was to where it ended. At most 30 events go a second,
  with a burst of 30. When more are raised, they wait their turn. What waits about
  the same thing goes as one, from what it was to what it is, and not at all when
  it came back. If 300 are waiting and another comes, the oldest is dropped, with one
  line in OBS's log that says so and nothing about it. When OBS raises more than
  1,024 changes before the plugin can look at them, it looks at what you allow
  instead, and sends what is not as it was. Nothing watches an item you do not allow, and an
  event that is checked against your choices again when it leaves is dropped if you
  no longer allow it.
- **Whose change it was:** a change that a command from Charmy made carries that
  command's ID, and one you made in OBS carries none. When the plugin cannot tell,
  it says the change was Charmy's. The plugin only says what changed and whose it
  was. The server decides what starts a flow, and nothing the server sends changes
  what is told.
- **Never, other than in names and the values above:** settings, states, file
  paths, web addresses, stream keys, text read from a file, or anything in a
  canvas other than OBS's main one. A name is sent as it is, and OBS names a file
  or web address you drop into it after that file or address.
- **While paused:** the hello, a notice that it is paused, and the refusal of each
  command. No event is sent, and none that came during the pause is told after it.
- **Not kept:** no event is written to a log or a list, in OBS or in the plugin.
  The Recent activity tab lists commands only. Events are in memory for the moment
  they wait, and are gone when they are sent or when OBS closes.
- **To keep the connection:** answers to the server's pings, and the token. To
  link, the messages that make the code and fetch the token.

To check it, open Tools > Charmy > What is sent. It shows the report byte for
byte, with line breaks added. It does not show events: they are not in the
report, and each See row's help says what its events send. A report goes when it has changed, at most once
a second.

"Only chosen" covers the items you tick, by OBS's own ID for them, so a rename
keeps them. "Everything" also covers what you add later in that scene
collection. Each scene collection has its own choices. A rename keeps them, a
duplicate starts with nothing, and removing the collection forgets them, also
when it was removed while the plugin was not loaded. The choices belong to one
channel on one server, and linking to another sets every one to Off.

## Files

In OBS's `plugin_config/charmy-obs` folder, which is in `~/.config/obs-studio` on
Linux, where they are readable by you alone, and in `%AppData%\obs-studio` on Windows,
where they have your profile's permissions:

| File | What |
|---|---|
| `permissions.json` | Your choices, and whether the plugin is paused |
| `connection.json` (Linux) | The server and the token |
| `connection.dat` (Windows) | The same, encrypted by Windows for your account (DPAPI) |

A damaged `permissions.json` is kept as `permissions.json.bad-<time>`.
Everything is then Off, and paused until you press Resume. The hotkey for Pause
everything is in OBS's profile, as OBS keeps it.

## Install on Windows

You need 64-bit Windows and OBS 31.1 or newer. Close OBS, and copy the
`charmy-obs` folder of the zip into `%ProgramData%\obs-studio\plugins`. Make
`plugins` if it is not there. Start OBS, and open Tools > Charmy. Remove the folder
to uninstall. An OBS in portable mode does not look there. The zip's
`README.txt` (`packaging/README-windows.txt`) says the same, and offers the source.

## Install on Linux

The archive `charmy-obs-<version>-linux-x64.tar.gz` is for distributions about as new as
Debian 13. Its `README.txt` (`packaging/README-linux.txt`) has the steps.
`podman build -f packaging/linux/Containerfile -o out .` makes it, and tests it.

### By hand

This is for an OBS from your distribution's packages, not the Flatpak. Get what
Build and test names, close OBS, and in this folder:

```sh
cmake --preset default
cmake --build --preset default
mkdir -p ~/.config/obs-studio/plugins/charmy-obs/bin/64bit
cp build/charmy-obs.so ~/.config/obs-studio/plugins/charmy-obs/bin/64bit/
cp -r data ~/.config/obs-studio/plugins/charmy-obs/
```

Start OBS, and open Tools > Charmy. Close OBS and remove the `charmy-obs` folder in
`plugins` to uninstall. Your choices and the token stay in
`~/.config/obs-studio/plugin_config/charmy-obs` until you remove that too.

OBS does not load a plugin built against a newer major version than its own, so
build against the OBS you run, or an older one. The plugin uses nothing newer
than OBS 31.1.

## Wire

Wire v1 is what the plugin and the server at ch.army say to each other. The server's
code is the authority for it. A frame holds at most 256 KiB
and at most 20,000 list entries, nested ones included. The plugin does not
count the entries: its own limits (500 items, 256 KiB, and OBS's 36-character
UUIDs) keep a report under that. A change that lets a report hold more, or
shorter, entries has to count them.

## Layout

| Folder | What |
|---|---|
| `core/` | Permissions, wire v1 and the report, reading and checking commands and finding what they act on, animations, which changes are told and whose they are, the activity list, rate limits, following scene collections, the JSON reader and writer, files, server addresses, back-off, and the steps of a link. C++20, standard library only (plus the system's own calls in `file.cpp`, `file_windows.cpp`, and `suspend.cpp`). No OBS, Qt, or curl. |
| `plugin/` | The connection, linking, and the token file (`connection`, `http`, `link`, `secret`) need libcurl, and no running OBS. The rest is the plugin itself: `inventory` reads OBS, `events` connects to OBS's signals, `controller` ties the parts together on the UI thread, and `window` is Tools > Charmy. |
| `packaging/` | The read-me files of the Windows zip and the Linux archive, and the container that the Linux one is built in. |
| `tools/winsdk/` | Fetches what a Windows build needs. See Build on Windows. |
| `data/locale/` | The window's words. A test holds the row names to the ones on the page at ch.army. |
| `tests/` | One program for each part, with no test framework. `tests/wsserver` is the Go server the connection is tested against. |
| `testdata/` | The operations (`ops.json`), the events (`events.json`), and the wire v1 fixtures (`wire/`), copied from the server's code. |

## Build and test

You need CMake 3.22 or newer, a C++20 compiler, and libcurl 7.86 or newer with
`wss`. The plugin also needs OBS 31.1 or newer with its headers, and Qt 6.
`-DCHARMY_PLUGIN=OFF` builds without the plugin, and `-DCHARMY_NET=OFF` without
libcurl, the connection, and the plugin. The sanitizer presets leave the plugin
out, since OBS is not built with them.
The connection's tests need Go, and are left out without it.

```sh
cmake -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

The same under AddressSanitizer and UndefinedBehaviorSanitizer:

```sh
cmake --preset san
cmake --build --preset san
ctest --preset san
```

The `tsan` preset is the same under ThreadSanitizer.

Warnings are errors. macOS is not supported yet: `core/suspend.cpp`, which tells by
two clocks that the computer slept, does not compile there.

### Build on Windows

You need Visual Studio 2022's build tools (C++, with their CMake and Ninja) and Go.
OBS ships no SDK, so `tools/winsdk` makes one: it fetches OBS 31.1.0's sources and
program, and the libcurl and Qt that it was built with, checks each against a
SHA-256, and makes import libraries from OBS's own DLLs. In an x64 Native Tools
prompt, in this folder:

```bat
go build -C tools\winsdk -o "%CD%\build\winsdk.exe" .
build\winsdk.exe build\sdk
set SDK=%CD:\=/%/build/sdk
cmake -G Ninja -B build\win -DCMAKE_BUILD_TYPE=RelWithDebInfo "-DCMAKE_PREFIX_PATH=%SDK%/cmake;%SDK%/deps;%SDK%/qt6" "-Dlibobs_DIR=%SDK%/cmake" "-Dobs-frontend-api_DIR=%SDK%/cmake"
cmake --build build\win
cd build\win && cpack
```

`cpack` makes `charmy-obs-<version>-windows-x64.zip`. The tests need the DLLs of OBS and
Qt: put `build\sdk\obs\bin\64bit` and `build\sdk\qt6\bin` first in `PATH`, and run
`ctest` there. Build against 31.1.0, not a newer OBS, so that the plugin loads in
all of them.

## License

GPL-2.0-or-later. See `LICENSE`.
