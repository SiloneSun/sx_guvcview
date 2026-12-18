#ifndef SV_UVC_CONTROL_H
#define SV_UVC_CONTROL_H
#include <stdint.h>
/* Independent SVC1 transport. No sv_hal source/build dependency. Worker owns fd. */
enum { SV_UVC_OP_TURN_BACK = 12, SV_UVC_CAP_TURN_BACK = 1u << 7 };
typedef struct { int fd; uint8_t unit; uint64_t session; uint32_t request; int leased; } sv_uvc_link;
typedef struct { int status, completed_status; uint64_t id, completed; unsigned flags; } sv_uvc_reply;
int sv_uvc_connect(sv_uvc_link*, const char* path, uint64_t bus, uint64_t device);
int sv_uvc_command(sv_uvc_link*, unsigned op, int yaw, int pitch, int roll, unsigned speed, sv_uvc_reply*);
void sv_uvc_close(sv_uvc_link*);
#endif
