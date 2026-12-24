#include "sv_uvc_control.h"
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <sys/ioctl.h>
#include <linux/uvcvideo.h>
#include <linux/usb/video.h>
#include <libusb-1.0/libusb.h>
#define WIRE_SIZE 64
#define SELECTOR 2
static const uint8_t guid[16] = {0x6a,0xd1,0x49,0x2c,0xb8,0x32,0x85,0x44,0x3e,0xa8,0x64,0x3a,0x15,0x23,0x62,0xf2};
static uint64_t get_le(const uint8_t* p, unsigned n)
{
    uint64_t v=0;
    for(unsigned i=0;i<n;i++) v|=(uint64_t)p[i]<<(i*8);
    return v;
}
static void put_le(uint8_t* p,uint64_t v,unsigned n)
{
    for(unsigned i=0;i<n;i++) p[i]=v>>(8*i);
    return;
}
static int query(sv_uvc_link* link, uint8_t request, uint8_t* data, unsigned length)
{
    struct uvc_xu_control_query q = {.unit=link->unit,.selector=SELECTOR,.query=request,.size=length,.data=data};
    /* Do not retry a failed SET: its execution result may be unknown. */
    return ioctl(link->fd,UVCIOC_CTRL_QUERY,&q)<0 ? -errno : 0;
}
static uint8_t discover(uint64_t bus, uint64_t address)
{
    libusb_context* context=NULL;
    libusb_device** list=NULL;
    uint8_t unit=0;
    if(libusb_init(&context)<0) return 0;
    ssize_t count=libusb_get_device_list(context,&list);
    for(ssize_t i=0;i<count;i++) {
        if(libusb_get_bus_number(list[i])!=bus || libusb_get_device_address(list[i])!=address) continue;
        struct libusb_device_descriptor d;
        if(libusb_get_device_descriptor(list[i],&d)<0) continue;
        for(unsigned c=0;c<d.bNumConfigurations;c++) {
            struct libusb_config_descriptor* config=NULL;
            if(libusb_get_config_descriptor(list[i],c,&config)<0) continue;
            for(unsigned j=0;j<config->bNumInterfaces;j++) {
                for(int k=0;k<config->interface[j].num_altsetting;k++) {
                    const struct libusb_interface_descriptor* in=&config->interface[j].altsetting[k];
                    if(in->bInterfaceClass!=14 || in->bInterfaceSubClass!=1) continue;
                    for(int p=0;p+2<=in->extra_length;) {
                        const uint8_t* b=in->extra+p;
                        if(b[0]<2 || p+b[0]>in->extra_length) break;
                        if(b[0]>=24 && b[1]==0x24 && b[2]==6 && !memcmp(b+4,guid,16)) unit=b[3];
                        p+=b[0];
                    }
                }
            }
            libusb_free_config_descriptor(config);
        }
    }
    if(list) libusb_free_device_list(list,1);
    libusb_exit(context);
    return unit;
}
int sv_uvc_command(sv_uvc_link* link, unsigned op, int yaw, int pitch, int roll, unsigned speed, sv_uvc_reply* reply)
{
    if(link->fd<0 || op>SV_UVC_OP_BOARD_STATUS || link->request==UINT32_MAX) return -EINVAL;
    uint8_t data[WIRE_SIZE]={0};
    memcpy(data,"SVC1",4); data[4]=op;
    put_le(data+8,op ? link->session : 0,8);
    const uint32_t request=++link->request;
    put_le(data+16,request,4);
    if(op==9) { put_le(data+20,(uint16_t)yaw,2); put_le(data+22,(uint16_t)pitch,2); put_le(data+24,(uint16_t)roll,2); put_le(data+26,speed,2); }
    int status=query(link,UVC_SET_CUR,data,sizeof(data));
    if(status) return status;
    memset(data,0,sizeof(data));
    status=query(link,UVC_GET_CUR,data,sizeof(data));
    if(status) return status;
    if(memcmp(data,"SVC1",4) || data[4]!=op || get_le(data+16,4)!=request) return -EPROTO;
    const uint64_t session=get_le(data+8,8);
    if(!session || (op && session!=link->session)) return -EPROTO;
    link->session=session;
    reply->status=(int32_t)get_le(data+20,4); reply->id=get_le(data+24,8);
    reply->completed=get_le(data+32,8); reply->completed_status=(int32_t)get_le(data+40,4);
    reply->flags=get_le(data+44,4); reply->op=op;
    reply->recording_state=get_le(data+48,4); reply->recording_error=(int32_t)get_le(data+52,4);
    reply->video_frames=get_le(data+56,4); reply->audio_frames=get_le(data+60,4);
    if(!reply->status && op==8) link->leased=1;
    if(!reply->status && (op==10 || (op>=1 && op<=7) || op==SV_UVC_OP_TURN_BACK)) link->leased=0;
    return 0;
}
void sv_uvc_close(sv_uvc_link* link)
{
    if(link->fd>=0) {
        if(link->leased && link->session) { sv_uvc_reply reply; sv_uvc_command(link,10,0,0,0,0,&reply); }
        close(link->fd);
    }
    *link=(sv_uvc_link){.fd=-1};
    return;
}
int sv_uvc_connect(sv_uvc_link* link, const char* path, uint64_t bus, uint64_t device)
{
    sv_uvc_close(link);
    link->unit=discover(bus,device);
    if(!link->unit) return -ENODEV;
    link->fd=open(path,O_RDWR|O_NONBLOCK|O_CLOEXEC);
    if(link->fd<0) return -errno;
    uint8_t length[2]={0},info=0,magic[WIRE_SIZE]={0};
    int status=query(link,UVC_GET_LEN,length,2);
    if(!status && get_le(length,2)!=WIRE_SIZE) status=-EPROTO;
    if(!status) status=query(link,UVC_GET_INFO,&info,1);
    if(!status && (info&3)!=3) status=-EPROTO;
    if(!status) status=query(link,UVC_GET_CUR,magic,sizeof(magic));
    if(!status && memcmp(magic,"SVC1",4)) status=-EPROTO;
    sv_uvc_reply reply;
    if(!status) status=sv_uvc_command(link,0,0,0,0,0,&reply);
    if(status) sv_uvc_close(link);
    return status;
}
