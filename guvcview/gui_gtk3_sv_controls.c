#include "gui_gtk3_sv_controls.h"
#include "sv_uvc_control.h"
#include "video_capture.h"
#include <errno.h>
#include <string.h>
/* GTK only touches widgets; USB operations run on a dedicated worker. */
typedef struct {
    GMutex mutex;
    GCond changed;
    GThread* worker;
    gboolean closing, connect, release, pending, disconnect;
    char* path;
    uint64_t bus, device;
    unsigned op, speed;
    int yaw, pitch, roll;
    gint64 heartbeat;
    char message[240];
    GtkWidget* label;
    GtkWidget* board_start_button;
    GtkWidget* board_stop_button;
    GtkWidget* board_label;
    gboolean board_supported, board_active, h264_streaming;
    char board_message[320];
    uint64_t board_request;
    int board_result;
    GtkWidget* turn_back_button;
    gboolean turn_back_supported;
    GtkWidget* speed_scale;
    GtkWidget* window;
    guint timer;
    gulong focus_handler;
} panel;
static void describe(panel* p,int status,const sv_uvc_reply* reply)
{
    g_mutex_lock(&p->mutex);
    p->board_supported=!status && (reply->flags & SV_UVC_CAP_BOARD_RECORDING)!=0;
    p->board_active=!status && (reply->flags & SV_UVC_BOARD_ACTIVE)!=0;
    p->h264_streaming=!status && (reply->flags & SV_UVC_H264_STREAMING)!=0;
    if(!status && reply->op>=SV_UVC_OP_BOARD_START) {
        if(reply->op!=SV_UVC_OP_BOARD_STATUS) {
            p->board_request=reply->id;
            p->board_result=reply->status ? reply->status : -5; /* accepted; completion is separate */
        }
        if(reply->completed && reply->completed==p->board_request) p->board_result=reply->completed_status;
    }
    static const char* states[]={"Idle","Waiting for H.264 keyframe","Recording","Closing MP4","Completed","Failed"};
    const char* state=reply->recording_state<G_N_ELEMENTS(states)?states[reply->recording_state]:"Unknown";
    if(status) g_snprintf(p->board_message,sizeof(p->board_message),"Board recording: USB unavailable; state unknown. No automatic retry.");
    else g_snprintf(p->board_message,sizeof(p->board_message),
        "Board recording: %s; file error: %d\nVideo frames: %u; AAC frames: %u\nBoard request: %llu; result: %d (-5 = awaiting completion)",
        p->board_supported?state:"Unsupported by this firmware",reply->recording_error,reply->video_frames,reply->audio_frames,
        (unsigned long long)p->board_request,p->board_result);
    if(!status && reply->op>=SV_UVC_OP_BOARD_START) { g_mutex_unlock(&p->mutex); return; }
    if(status) p->turn_back_supported=FALSE;
    else p->turn_back_supported=(reply->flags & SV_UVC_CAP_TURN_BACK)!=0;
    if(status) g_snprintf(p->message,sizeof(p->message),"USB error %d (%s); result unknown; no automatic retry",status,g_strerror(-status));
    else g_snprintf(p->message,sizeof(p->message),
        "Accepted: %d; request ID: %llu\nLast completed: %llu, result: %d\nInitialized: %s; motors: %s; busy: %s; link fault: %s; stop unconfirmed: %s",
        reply->status,(unsigned long long)reply->id,(unsigned long long)reply->completed,reply->completed_status,
        reply->flags&2?"yes":"no",!(reply->flags&64)?"unknown":reply->flags&4?"on":"off",reply->flags&8?"yes":"no",reply->flags&16?"yes":"no",reply->flags&32?"yes":"no");
    g_mutex_unlock(&p->mutex);
    return;
}
static gpointer worker(gpointer data)
{
    panel* p=data;
    sv_uvc_link link={.fd=-1};
    gint64 last_status=0, last_board_status=0;
    gboolean board_capable=FALSE;
    for(;;) {
        g_mutex_lock(&p->mutex);
        g_cond_wait_until(&p->changed,&p->mutex,g_get_monotonic_time()+100000);
        gboolean closing=p->closing,connect=p->connect,release=p->release,pending=p->pending,disconnect=p->disconnect;
        char* path=connect?g_strdup(p->path):NULL;
        uint64_t bus=p->bus,device=p->device;
        unsigned op=p->op,speed=p->speed;
        int yaw=p->yaw,pitch=p->pitch,roll=p->roll;
        gboolean moving=(yaw||pitch||roll) && g_get_monotonic_time()-p->heartbeat<250000;
        p->connect=p->release=p->pending=p->disconnect=FALSE;
        g_mutex_unlock(&p->mutex);
        if(closing) { g_free(path); break; }
        sv_uvc_reply reply={0};
        int status=0;
        if(connect) {
            status=sv_uvc_connect(&link,path,bus,device);
            if(!status) status=sv_uvc_command(&link,11,0,0,0,0,&reply);
            board_capable=!status && (reply.flags & SV_UVC_CAP_BOARD_RECORDING);
            g_mutex_lock(&p->mutex); p->board_request=0; p->board_result=0; g_mutex_unlock(&p->mutex);
            describe(p,status,&reply); g_free(path);
            continue;
        }
        if(disconnect) { sv_uvc_close(&link); continue; }
        if(link.fd<0) continue;
        if((release || !moving) && link.leased) {
            status=sv_uvc_command(&link,10,0,0,0,0,&reply);
            describe(p,status,&reply);
        }
        if(!status && pending) {
            status=sv_uvc_command(&link,op,0,0,0,0,&reply);
            describe(p,status,&reply);
        }
        if(!status && moving && !release && !pending) {
            if(!link.leased) {
                status=sv_uvc_command(&link,8,0,0,0,0,&reply);
                if(!status && reply.status) status=-EBUSY;
            }
            if(!status) status=sv_uvc_command(&link,9,yaw,pitch,roll,speed,&reply);
            describe(p,status,&reply);
            if(!status && reply.status) { // An expired lease must be reacquired after a fresh press.
                g_mutex_lock(&p->mutex); p->yaw=p->pitch=p->roll=0; g_mutex_unlock(&p->mutex);
                sv_uvc_command(&link,10,0,0,0,0,&reply);
            }
        }
        if(!status && !moving && !pending && g_get_monotonic_time()-last_status>=500000) {
            status=sv_uvc_command(&link,11,0,0,0,0,&reply);
            describe(p,status,&reply);last_status=g_get_monotonic_time();
        }
        if(!status && board_capable && g_get_monotonic_time()-last_board_status>=500000) {
            status=sv_uvc_command(&link,SV_UVC_OP_BOARD_STATUS,0,0,0,0,&reply);
            describe(p,status,&reply); last_board_status=g_get_monotonic_time();
        }
        if(status) sv_uvc_close(&link); // Do not keep renewing movement after unknown execution.
    }
    sv_uvc_close(&link);
    return NULL;
}
static void stop_input(panel* p)
{
    g_mutex_lock(&p->mutex);
    p->yaw=p->pitch=p->roll=0; p->release=TRUE; g_cond_signal(&p->changed);
    g_mutex_unlock(&p->mutex);
    return;
}
static gboolean focus_out(GtkWidget* widget,GdkEventFocus* event,gpointer data)
{
    (void)widget;(void)event;stop_input(data);return FALSE;
}
static gboolean update(gpointer data)
{
    panel* p=data;
    g_mutex_lock(&p->mutex);
    v4l2_dev_t* current=get_v4l2_device_handler();
    const char* current_path=current?v4l2core_get_videodevice(current):NULL;
    if(p->path && (!current_path || strcmp(p->path,current_path))) {
        p->disconnect=TRUE;p->connect=FALSE;p->pending=FALSE;p->turn_back_supported=FALSE;p->board_supported=FALSE;p->yaw=p->pitch=p->roll=0;
        g_free(p->path);p->path=NULL;
        g_strlcpy(p->message,"Camera changed; select Connect again",sizeof(p->message));
        g_cond_signal(&p->changed);
    }
    p->heartbeat=g_get_monotonic_time();
    p->speed=gtk_range_get_value(GTK_RANGE(p->speed_scale));
    gboolean turn_back_supported=p->turn_back_supported;
    gboolean can_start=p->board_supported && p->h264_streaming && !p->board_active;
    gboolean can_stop=p->board_supported; /* failed sessions may still need explicit cleanup */
    char board_message[320]; g_strlcpy(board_message,p->board_message,sizeof(board_message));
    char message[240]; g_strlcpy(message,p->message,sizeof(message));
    g_mutex_unlock(&p->mutex);
    gtk_label_set_text(GTK_LABEL(p->label),message);
    gtk_widget_set_sensitive(p->turn_back_button,turn_back_supported);
    gtk_widget_set_sensitive(p->board_start_button,can_start);
    gtk_widget_set_sensitive(p->board_stop_button,can_stop);
    gtk_label_set_text(GTK_LABEL(p->board_label),board_message);
    return G_SOURCE_CONTINUE;
}
static void clicked(GtkButton* button,gpointer data)
{
    panel* p=data;
    unsigned op=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button),"sv-op"));
    stop_input(p);
    g_mutex_lock(&p->mutex);
    if(op==100) {
        v4l2_dev_t* vd=get_v4l2_device_handler();
        v4l2_dev_sys_data_t* sys=vd?v4l2core_get_device_sys_data(v4l2core_get_this_device_index(vd)):NULL;
        if(sys) {
            g_free(p->path);p->path=g_strdup(v4l2core_get_videodevice(vd));p->bus=sys->busnum;p->device=sys->devnum;p->connect=TRUE;
        }
    } else if(!p->pending) { p->pending=TRUE;p->op=op; }
    g_cond_signal(&p->changed);g_mutex_unlock(&p->mutex);
    return;
}
static void pressed(GtkButton* button,gpointer data)
{
    panel* p=data;
    int direction=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),"sv-direction"));
    g_mutex_lock(&p->mutex);
    p->yaw=direction==1?-1000:direction==2?1000:0;
    p->pitch=direction==3?1000:direction==4?-1000:0;
    p->roll=direction==5?-1000:direction==6?1000:0;
    p->heartbeat=g_get_monotonic_time();p->release=FALSE;
    g_cond_signal(&p->changed);g_mutex_unlock(&p->mutex);
    return;
}
static void released(GtkButton* b,gpointer data) { (void)b;stop_input(data);return; }
static void destroy(GtkWidget* widget,gpointer data)
{
    (void)widget;panel* p=data;
    g_source_remove(p->timer);
    if(g_signal_handler_is_connected(p->window,p->focus_handler)) g_signal_handler_disconnect(p->window,p->focus_handler);
    g_mutex_lock(&p->mutex);p->closing=TRUE;g_cond_signal(&p->changed);g_mutex_unlock(&p->mutex);
    g_thread_join(p->worker);
    g_free(p->path);g_cond_clear(&p->changed);g_mutex_clear(&p->mutex);g_free(p);
    return;
}
GtkWidget* gui_sv_controls_new(GtkWidget* window)
{
    panel* p=g_new0(panel,1);p->window=window;p->speed=300;
    g_mutex_init(&p->mutex);g_cond_init(&p->changed);
    GtkWidget* box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8);
    GtkWidget* note=gtk_label_new("SV camera / SVC1 gimbal controls\nExposure: use Image Controls (Auto Exposure / Exposure Time).\nSelect Connect for the current camera. Hold direction to move; release to stop.\nStatus is the last reply, not continuous motor measurement.");
    gtk_box_pack_start(GTK_BOX(box),note,FALSE,FALSE,0);
    GtkWidget* grid=gtk_grid_new();gtk_grid_set_column_spacing(GTK_GRID(grid),8);gtk_grid_set_row_spacing(GTK_GRID(grid),8);
    gtk_box_pack_start(GTK_BOX(box),grid,FALSE,FALSE,0);
    const char* names[]={"Connect","Initialize","Release","Motors ON","Motors OFF","Recenter","STOP","Refresh","回头 / Turn Back"};
    const unsigned ops[]={100,1,2,3,4,5,6,7,SV_UVC_OP_TURN_BACK};
    for(unsigned i=0;i<G_N_ELEMENTS(names);i++) {
        GtkWidget* b=gtk_button_new_with_label(names[i]);g_object_set_data(G_OBJECT(b),"sv-op",GUINT_TO_POINTER(ops[i]));
        g_signal_connect(b,"clicked",G_CALLBACK(clicked),p);gtk_grid_attach(GTK_GRID(grid),b,i%4,i/4,1,1);
        if(ops[i]==SV_UVC_OP_TURN_BACK) {
            p->turn_back_button=b;gtk_widget_set_sensitive(b,FALSE);
            gtk_widget_set_tooltip_text(b,"Switch front/back heading; requires initialized gimbal and enabled motors. Reply confirms command, not mechanical completion.");
        }
    }
    const char* directions[]={"Yaw -","Yaw +","Pitch +","Pitch -","Roll -","Roll +"};
    for(unsigned i=0;i<G_N_ELEMENTS(directions);i++) {
        GtkWidget* b=gtk_button_new_with_label(directions[i]);g_object_set_data(G_OBJECT(b),"sv-direction",GINT_TO_POINTER(i+1));
        g_signal_connect(b,"pressed",G_CALLBACK(pressed),p);g_signal_connect(b,"released",G_CALLBACK(released),p);
        gtk_grid_attach(GTK_GRID(grid),b,i%3,3+i/3,1,1);
    }
    gtk_box_pack_start(GTK_BOX(box),gtk_label_new("Movement speed (100–1000)"),FALSE,FALSE,0);
    p->speed_scale=gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,100,1000,50);gtk_range_set_value(GTK_RANGE(p->speed_scale),300);
    gtk_box_pack_start(GTK_BOX(box),p->speed_scale,FALSE,FALSE,0);
    GtkWidget* board_box=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    p->board_start_button=gtk_button_new_with_label("板端开始录像 / Board Record");
    p->board_stop_button=gtk_button_new_with_label("板端停止录像 / Board Stop");
    g_object_set_data(G_OBJECT(p->board_start_button),"sv-op",GUINT_TO_POINTER(SV_UVC_OP_BOARD_START));
    g_object_set_data(G_OBJECT(p->board_stop_button),"sv-op",GUINT_TO_POINTER(SV_UVC_OP_BOARD_STOP));
    g_signal_connect(p->board_start_button,"clicked",G_CALLBACK(clicked),p);
    g_signal_connect(p->board_stop_button,"clicked",G_CALLBACK(clicked),p);
    gtk_widget_set_sensitive(p->board_start_button,FALSE); gtk_widget_set_sensitive(p->board_stop_button,FALSE);
    gtk_box_pack_start(GTK_BOX(board_box),p->board_start_button,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(board_box),p->board_stop_button,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),gtk_label_new("Board MP4: H.264 UVC only; stops when PC video streaming stops.\nFiles are saved on the board, separately from guvcview PC recordings."),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(box),board_box,FALSE,FALSE,0);
    p->board_label=gtk_label_new("Board recording: not connected");
    gtk_label_set_line_wrap(GTK_LABEL(p->board_label),TRUE);
    gtk_box_pack_start(GTK_BOX(box),p->board_label,FALSE,FALSE,0);
    g_strlcpy(p->board_message,"Board recording: not connected",sizeof(p->board_message));
    p->label=gtk_label_new("Not connected");gtk_label_set_line_wrap(GTK_LABEL(p->label),TRUE);gtk_box_pack_start(GTK_BOX(box),p->label,FALSE,FALSE,0);
    g_strlcpy(p->message,"Not connected",sizeof(p->message));
    p->worker=g_thread_new("sv-uvc-controls",worker,p);
    p->timer=g_timeout_add(100,update,p);
    p->focus_handler=g_signal_connect(window,"focus-out-event",G_CALLBACK(focus_out),p);
    g_signal_connect(box,"unmap",G_CALLBACK(released),p);
    g_signal_connect(box,"destroy",G_CALLBACK(destroy),p);
    gtk_widget_show_all(box);
    return box;
}
