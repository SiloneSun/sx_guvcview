# SV UVC controls

Updated: 2026-12-24. This host module is independent of sv_hal sources and its cross compiler.

## Run

Use `./one_key_build.sh install`, then `./run.sh`. This turn built and installed locally. No hardware control was tested.

The device needs the new sv_hal executable and updated `resources/sv_hal_uvc_configfs.sh`. Reconfigure/re-enumerate USB before opening the PC video node; the old gadget descriptor does not advertise exposure controls.

In **Image Controls**, select Manual exposure, then Exposure Time. The device accepts Manual (UVC 1) and Aperture Priority (UVC 8, automatic exposure on this fixed-aperture device). Exposure time is in 100 microsecond units, with a 30fps range of 1–333; the interface default is 100 (10ms). An inactive/unready ISP returns an error. These are protocol defaults, not measured IQ-file defaults.

In **SV Controls**, select Connect for the current camera, Initialize, wait for completion, then Motors ON. Hold a direction to move, release to stop. Speed is 100–1000 thousandths of full speed. Recenter, 回头 / Turn Back, STOP, Motors OFF and Release are discrete commands. Turn Back switches front/back heading; it requires initialized communication and enabled motors. The button is disabled when the device does not advertise support (including older firmware). A command being accepted is distinct from completion. Motor flags represent the last communication result, not continuous measurement.

## Boundaries and lifetime

- `sv_uvc_control.[ch]`: discover the Customer GUID on the selected camera's USB bus/address, open its video node, validate GET_LEN/INFO and SVC1, perform bounded XU transactions.
- `gui_gtk3_sv_controls.[ch]`: GTK widgets, one background USB worker, hold/release handling, status display.
- USB is never executed on the GTK thread. Background code never touches widgets or borrows a live guvcview camera descriptor.
- Requests are never automatically replayed after an ioctl failure. Failed execution may be unknown. Reconnect explicitly after a transport error.
- Input is sent every 100ms while held. Release, focus loss, tab hiding, camera change and closing relinquish the client's lease. A stale GTK heartbeat stops renewal after 250ms. The device retains its independent 500ms input timeout.
- Idle status queries read the App cache every 500ms. Refresh requests a new hardware query; STOP deliberately requests the App's global stop. Other automatic cleanup only relinquishes this client's lease.

## Wire contract: SVC1

Customer GUID bytes: `6a d1 49 2c b8 32 85 44 3e a8 64 3a 15 23 62 f2`. Discover the actual unit; do not assume unit 2 for arbitrary cameras. Selector 2, GET_LEN 64, GET_INFO 3, fixed 64-byte SET_CUR and GET_CUR. All integers little endian.

Request: magic `SVC1` at 0, opcode at 4, reserved zero at 5–7, session uint64 at 8, increasing nonzero request uint32 at 16, signed yaw/pitch/roll int16 at 20/22/24 and speed uint16 at 26 for input only. Axes range -1000..1000, speed 0..1000. Remaining bytes zero.

Reply: same magic/op/session/request; signed acceptance status at 20, asynchronous command uint64 at 24, latest completed uint64 at 32, signed completion status at 40, flags uint32 at 44; new recording fields at 48–63 (zero on older firmware). Flags: supported, initialized, motors enabled, busy, link fault, stop unconfirmed, motors known (bits 0–6); bit 7 advertises Turn Back support.

Opcodes: 0 hello, 1 initialize, 2 release, 3 enable, 4 disable, 5 recenter, 6 stop, 7 refresh, 8 acquire, 9 input, 10 relinquish, 11 cached status, 12 turn back. Hello uses session 0 and returns a new nonzero session. The device keeps the App lease token private. Repeated identical latest requests return cached results without renewing input; older/conflicting IDs are rejected. Session isolation is not authentication.

## Local transport regression

Run from this directory:

```sh
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -Iguvcview \
  tests/sv_uvc_transport_test.c guvcview/sv_uvc_control.c \
  $(pkg-config --cflags --libs libusb-1.0) -Wl,--wrap=ioctl \
  -o /tmp/sv_uvc_transport_test
/tmp/sv_uvc_transport_test
```

This wraps ioctl and requires no attached camera. It checks request packing, negative axes, reserved padding, response IDs/sessions/magic, no retry after failed SET, lease changes and request exhaustion. It does not test kernel XU routing, GTK interaction, actual exposure effects or mechanical motion.


## Turn Back addition (2026-12-18)

Uses the existing SVC1 selector and 64-byte layout; no configfs script change is required. Existing opcodes remain unchanged. The device serial adapter sends Zhiyun command 0xC021 parameter 1, distinct from Recenter parameter 0. It first stops manual velocity and invalidates old joystick input. A reply means the command was acknowledged, not that physical turning has finished. No automatic image mirroring or camera reconfiguration is added.

Changed device files (relative to sv_hal):

- hal/hal_gimbal.h
- app/gimbal/gimbal_control.h, app/gimbal/gimbal_controller.cpp
- app/control/application_control.h, app/control/application_controller.h, app/control/application_controller.cpp
- hal_adaptor/zhiyun/zhiyun_gimbal.h, hal_adaptor/zhiyun/zhiyun_gimbal.cpp
- bsp/308g/gimbal/zhiyun_protocol.h
- app/uvc/uvc_controls.cpp
- tests/gimbal_controller_test.cpp, tests/zhiyun_gimbal_test.cpp, tests/uvc_controls_test.cpp
- rule/project_rule.md

Changed host files:

- guvcview/sv_uvc_control.h, guvcview/sv_uvc_control.c
- guvcview/gui_gtk3_sv_controls.c
- tests/sv_uvc_transport_test.c
- SV_UVC_CONTROLS.md

Local host build/install and mock transport test passed. Device test sources cover lease revocation, unsupported capability, opcode dispatch/replay, actual serial command parameter, pre-command zero velocity and timeout cleanup; per user rules these device tests were not compiled or executed. Physical turning remains unverified.


## Board MP4 recording (2026-12-24)

This is separate from guvcview's existing PC recording. Enable device UVC and UAC at build time, configure `sv_hal_uvc_configfs.sh uvc-uac`, start H.264 video in guvcview, then select **SV Controls → Connect → Board Record**. Gimbal initialization is not required for recording. Use **Board Stop** and wait for Completed; stopping PC video also closes the board recording. MJPEG is unsupported. Files default to `/sdcard/sv_uvc_*.mp4` on the board; the board process can override its directory using `SV_HAL_RECORDING_DIR`. No arbitrary path is accepted over USB.

The board writes data to `.mp4.part` while recording, reserving an empty final path against overwrite. Successful drain/close renames the data file to `.mp4`; failure removes the empty reservation and keeps `.part`. A 1.5GiB file limit currently fails the session rather than splitting. State values are 0 Idle, 1 Waiting for IDR, 2 Recording, 3 Closing, 4 Completed, 5 Failed. Accepted means queued; it does not mean a valid file has been completed.

Protocol additions keep existing opcodes and 64-byte selector unchanged:

| Field | Meaning |
| --- | --- |
| Opcode 13 / 14 / 15 | Board start / stop / cached status |
| Reply flags bit 8 / 9 / 10 | Board recording supported / active / UVC H.264 running |
| Reply uint32 at 48 | Recording state |
| Reply int32 at 52 | File/session error |
| Reply uint32 at 56 / 60 | Video / AAC frames, saturated at UINT32_MAX |
| Reply id/completed/result for op 13–15 | Camera queue namespace, independent of gimbal IDs |

Status opcode 15 reports the latest start/stop result without resubmitting it. Identical latest SET requests remain deduplicated; the host never retries a possibly executed start/stop after an ioctl error. Firmware without capability bit 8 does not receive opcode 15 polling. Closing the SV Controls panel does not itself request Board Stop; stopping UVC video does.

Host native build/install and mocked ioctl transport are checked locally. Device AAC encoding, MP4 readability, sync, USB stop/disconnect timing and slow/full storage still require Docker compilation and board verification. Existing PC MKV audio verification does not validate this new board MP4 path.
