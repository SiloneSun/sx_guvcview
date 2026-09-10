# Seevision guvcview

This repository is a Seevision customized build of `guvcview` 2.2.2.

The original upstream README has been saved as [original_README.md](original_README.md).

## What Changed

This version keeps the normal guvcview preview behavior and adds a startup workflow for Seevision UVC devices:

- Shows a GTK3 startup dialog before opening the stream.
- Filters `/dev/video*` nodes and only lists real capture nodes.
- Ignores metadata-only nodes such as UVC payload header metadata devices.
- Defaults to GTK3 GUI.
- Defaults to direct V4L2 access by disabling `libv4l2`.
- Supports normal preview mode.
- Supports UVC stress test mode.
- Supports selecting which `format + resolution` items are included in a stress test.
- Records stress test results to `~/uvc_stress_test_result.txt`.
- Installs a desktop launcher that can run this locally built guvcview without manually setting `LD_LIBRARY_PATH`.

## Screenshots

Startup dialog:

![Seevision guvcview startup dialog](./res/sx_guvcview.png)

Stress test item selection:

![Seevision guvcview stress item selection](./res/sx_guvcview_select_test_item.png)

## Build

Use the provided one-key script from the repository root:

```sh
./one_key_build.sh
```

This configures and builds into:

```text
build_sx/
```

The script uses these defaults:

```text
USE_GTK3=ON
USE_QT6=OFF
USE_SDL2=ON
USE_SFML=OFF
INSTALL_DEVKIT=OFF
CMAKE_BUILD_TYPE=RelWithDebInfo
```

Useful commands:

```sh
./one_key_build.sh build
./one_key_build.sh install
./one_key_build.sh rebuild
./one_key_build.sh clean
```

`install` installs into the local project directory:

```text
install_sx/
```

The installed executable is:

```text
install_sx/bin/guvcview
```

## Run

After local install:

```sh
./one_key_build.sh install
./run.sh
```

`run.sh` executes:

```sh
./install_sx/bin/guvcview
```

The binary is built/installed with runtime library path support, so it should not require manually setting:

```sh
LD_LIBRARY_PATH=./install_sx/lib
```

## Startup Policy

Startup behavior is controlled by:

```text
sx_guvcview_startup.conf
```

Current defaults:

```ini
force_gui=gtk3
force_disable_libv4l2=1
```

`force_gui=gtk3` makes the GTK3 startup dialog the default.

`force_disable_libv4l2=1` opens V4L2 devices directly. This is required for the current Seevision UVC gadget because direct V4L2 access works while the `libv4l2` wrapper may fail.

The config file is also installed under:

```text
install_sx/etc/sx_guvcview_startup.conf
```

## Normal Preview Mode

In the startup dialog:

1. Select `Normal preview`.
2. Select the capture video node.
3. Select camera output format.
4. Select resolution.
5. Select frame rate.
6. Click `Start`.

The stream starts only after the user confirms the startup dialog.

## Stress Test Mode

In the startup dialog:

1. Select `Stress test`.
2. Select the capture video node.
3. Enter `Test Count`, `Stream duration (s)`, and `Close interval (s)`.
4. Keep `Actually pull stream` checked if real preview streaming is required.
5. Click `Select Test Items` if only part of the device capability list should be tested.
6. Click `Start`.

The test count must be an integer from `1` to `10000`.

`Stream duration (s)` defaults to `2` and accepts `1..3600`. `Close interval (s)` defaults to `2` and accepts `0..3600`; set it to `0` to switch cases without an additional idle interval. One full pass through all selected `format + resolution` items is one round.

Frame rate is not a stress test dimension. For each selected `format + resolution`, the first frame rate advertised by the device is used.

During stress testing, the normal guvcview preview window is used so the current stream is visible. The control panel is locked and used only as an information display. The current format, resolution, and frame rate are updated in the UI as each test item runs.

If the process is closed during a stress test, the current item is written as `interrupted`, and the stress thread exits without waiting for all remaining rounds.

## Selecting Stress Test Items

`Select Test Items` opens a dialog listing all supported `format + resolution` combinations for the selected capture node.

Behavior:

- Default selection is all items.
- `Select All` checks every item.
- `Select None` clears every item.
- `OK` saves the current selection and overwrites the previous selection.
- `Cancel` leaves the previous selection unchanged.
- At least one item must be selected.

If the selected video device is changed, the stress item list is rebuilt from the new device and defaults back to all selected.

## Stress Result File

Stress test output is written to:

```text
~/uvc_stress_test_result.txt
```

The result file contains a header and CSV-style rows:

```text
round,case,format,width,height,result,frames,detail
```

Typical result values:

```text
success
fail
interrupted
not_run
```

`not_run` is used when `Actually pull stream` is unchecked. In that mode, guvcview writes the planned test list but does not open the preview stream.

## Desktop Launcher

After installing locally:

```sh
./one_key_build.sh install
./install_desktop_shortcut.sh
```

This installs:

```text
~/.local/share/applications/guvcview.desktop
```

It also attempts to add `guvcview.desktop` to GNOME favorites.

If a distribution-installed guvcview exists, remove it first if you want the desktop icon to launch this customized build instead.

Example:

```sh
sudo apt remove guvcview
```

## Device Notes

A Seevision UVC gadget may expose multiple `/dev/video*` nodes. For example:

- `/dev/video1`: video capture node
- `/dev/video2`: metadata capture node

The startup dialog filters metadata-only nodes and lists only usable capture nodes.

If no usable capture node is found, the application shows a warning and exits instead of entering the preview workflow.

If manual command-line debugging is needed, direct V4L2 access can be forced explicitly:

```sh
./install_sx/bin/guvcview --gui=gtk3 --device=/dev/video1 --disable_libv4l2
```
