#include "sv_uvc_control.h"
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <linux/uvcvideo.h>
#include <linux/usb/video.h>
static unsigned calls,sets,gets;
static int fail_set,wrong_id,wrong_session,bad_magic;
static unsigned char sent[64];
int __wrap_ioctl(int fd,unsigned long request,...)
{
    assert(fd==42 && request==UVCIOC_CTRL_QUERY);
    va_list args;va_start(args,request);
    struct uvc_xu_control_query* q=va_arg(args,struct uvc_xu_control_query*);va_end(args);
    calls++;
    assert(q->unit==2 && q->selector==2 && q->size==64);
    if(q->query==UVC_SET_CUR) {
        sets++;memcpy(sent,q->data,64);
        if(fail_set) {errno=EIO;return -1;}
    } else {
        assert(q->query==UVC_GET_CUR);gets++;memcpy(q->data,sent,64);
        memset(q->data+20,0,44);
        if(!sent[4]) q->data[8]=9;
        if(sent[4]>=SV_UVC_OP_BOARD_START) {
            q->data[44]=0; q->data[45]=7; /* support, active, H264 */
            q->data[48]=2; q->data[52]=0xf7; q->data[53]=q->data[54]=q->data[55]=0xff;
            q->data[56]=42; q->data[60]=7;
        }
        if(wrong_id) q->data[16]++;
        if(wrong_session) q->data[8]++;
        if(bad_magic) q->data[0]=0;
    }
    return 0;
}
int main(void)
{
    sv_uvc_link link={.fd=42,.unit=2};sv_uvc_reply reply;
    assert(sv_uvc_command(&link,0,0,0,0,0,&reply)==0 && link.session==9);
    assert(sets==1 && gets==1 && calls==2 && !memcmp(sent,"SVC1",4));
    assert(sv_uvc_command(&link,8,0,0,0,0,&reply)==0 && link.leased);
    assert(sv_uvc_command(&link,9,-1000,1000,0,350,&reply)==0);
    assert(sent[20]==0x18 && sent[21]==0xfc && sent[22]==0xe8 && sent[23]==3 && sent[26]==0x5e && sent[27]==1);
    for(unsigned i=28;i<64;i++) assert(sent[i]==0);
    unsigned count=calls;fail_set=1;
    assert(sv_uvc_command(&link,9,1,0,0,350,&reply)==-EIO && calls==count+1); // no GET/retry after failed SET
    fail_set=0;wrong_id=1;
    assert(sv_uvc_command(&link,11,0,0,0,0,&reply)==-EPROTO);
    wrong_id=0;wrong_session=1;
    assert(sv_uvc_command(&link,11,0,0,0,0,&reply)==-EPROTO);
    wrong_session=0;bad_magic=1;
    assert(sv_uvc_command(&link,11,0,0,0,0,&reply)==-EPROTO);
    bad_magic=0;
    assert(sv_uvc_command(&link,10,0,0,0,0,&reply)==0 && !link.leased);
    assert(sv_uvc_command(&link,8,0,0,0,0,&reply)==0 && link.leased);
    assert(sv_uvc_command(&link,SV_UVC_OP_TURN_BACK,0,0,0,0,&reply)==0 && !link.leased);
    assert(sent[4]==12 && reply.status==0);
    for(unsigned i=20;i<64;i++) assert(sent[i]==0);
    count=calls;
    assert(sv_uvc_command(&link,SV_UVC_OP_BOARD_STATUS+1,0,0,0,0,&reply)==-EINVAL && calls==count);
    assert(sv_uvc_command(&link,SV_UVC_OP_BOARD_START,0,0,0,0,&reply)==0);
    assert(reply.op==13 && reply.recording_state==2 && reply.recording_error==-9);
    assert(reply.flags & SV_UVC_CAP_BOARD_RECORDING);
    assert(reply.video_frames==42 && reply.audio_frames==7);
    assert(sv_uvc_command(&link,SV_UVC_OP_BOARD_STOP,0,0,0,0,&reply)==0);
    assert(sv_uvc_command(&link,SV_UVC_OP_BOARD_STATUS,0,0,0,0,&reply)==0);
    for(unsigned i=20;i<64;i++) assert(sent[i]==0);
    count=calls; fail_set=1;
    assert(sv_uvc_command(&link,SV_UVC_OP_BOARD_START,0,0,0,0,&reply)==-EIO && calls==count+1);
    fail_set=0;
    link.request=UINT32_MAX;count=calls;
    assert(sv_uvc_command(&link,11,0,0,0,0,&reply)==-EINVAL && calls==count);
    return 0;
}
