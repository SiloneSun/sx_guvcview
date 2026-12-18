# SV UVC controls

Updated: 2026-12-18. This host module is independent of sv_hal sources and its cross compiler.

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

Reply: same magic/op/session/request; signed acceptance status at 20, asynchronous command uint64 at 24, latest completed uint64 at 32, signed completion status at 40, flags uint32 at 44, remaining bytes zero. Flags: supported, initialized, motors enabled, busy, link fault, stop unconfirmed, motors known (bits 0–6); bit 7 advertises Turn Back support.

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
