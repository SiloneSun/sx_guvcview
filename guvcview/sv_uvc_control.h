#ifndef SV_UVC_CONTROL_H
#define SV_UVC_CONTROL_H
#include <stdint.h>
/* Independent SVC1 transport. No sv_hal source/build dependency. Worker owns fd. */
enum { SV_UVC_OP_TURN_BACK = 12, SV_UVC_OP_BOARD_START = 13,
       SV_UVC_OP_BOARD_STOP = 14, SV_UVC_OP_BOARD_STATUS = 15,
       SV_UVC_CAP_TURN_BACK = 1u << 7, SV_UVC_CAP_BOARD_RECORDING = 1u << 8,
       SV_UVC_BOARD_ACTIVE = 1u << 9, SV_UVC_H264_STREAMING = 1u << 10 };
typedef struct { int fd; uint8_t unit; uint64_t session; uint32_t request; int leased; } sv_uvc_link;
typedef struct { int status, completed_status; uint64_t id, completed; unsigned flags, op, recording_state; int recording_error; uint32_t video_frames, audio_frames; } sv_uvc_reply;
int sv_uvc_connect(sv_uvc_link*, const char* path, uint64_t bus, uint64_t device);
int sv_uvc_command(sv_uvc_link*, unsigned op, int yaw, int pitch, int roll, unsigned speed, sv_uvc_reply*);
void sv_uvc_close(sv_uvc_link*);
#endif
