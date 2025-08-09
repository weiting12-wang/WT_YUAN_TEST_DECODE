#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include "qcap.h"
#include "qcap.windef.h"
#include "qcap.linux.h"
#include "../include/sample_util.h"
#include <pthread.h>

///////
struct rx_st22_sample_ctx {
  int idx;
  int fb_decoded;
  st22_rx_handle handle;
  bool stop;
  pthread_t decode_thread;
  pthread_cond_t wake_cond;
  pthread_mutex_t wake_mutex;
  size_t bytes_per_frame;

  uint16_t framebuff_cnt;
  uint16_t framebuff_producer_idx;
  uint16_t framebuff_consumer_idx;
  struct st_rx_frame* framebuffs;
};

///////
typedef void * PVOID;

static Window   g_window = 0;

static Display *g_pDisplay = NULL;

static void pollEvents()
{
    XEvent an_event;

    while ( XPending ( g_pDisplay ) ) {

        XNextEvent( g_pDisplay, &an_event );

        switch (an_event.type) {

        default:
            break;

        }

    }

}

static void CreateWindow()
{
    g_pDisplay = XOpenDisplay( NULL );

    if( !g_pDisplay ) {

        printf( "Failed to XOpenDisplay\n\n" );

        return;

    }

    DefaultScreen( g_pDisplay );

    int w = 3840;

    int h = 2160;

    XSetWindowAttributes x11WindowAttrib;

    x11WindowAttrib.background_pixel = BlackPixel( g_pDisplay, DefaultScreen( g_pDisplay ) );

    x11WindowAttrib.event_mask = ExposureMask;

    g_window = XCreateWindow( g_pDisplay, DefaultRootWindow( g_pDisplay )
                              , 0, 0, w, h, 0, CopyFromParent, InputOutput
                              , CopyFromParent, CWBackPixel | CWEventMask, &x11WindowAttrib );

    XMapWindow( g_pDisplay, g_window );

    XSync( g_pDisplay, FALSE );
    {

        XWindowAttributes wattr;

        XGetWindowAttributes( g_pDisplay, g_window, &wattr );

    }

    XMoveWindow( g_pDisplay, g_window, 3840 , 2160 );

    pollEvents();

}

int type_input;

void decoder_start();

void decoder_stop();

void destory_device();

//Device INFO
PVOID m_pTimer;

PVOID m_pStream;

PVOID m_pSRVideoLock;

bool m_bRecordFlag;

ULONG m_nPtrOffset;

ULONG m_nCount;

FILE * fp_H264Info_Data;

FILE * fp_H264Video_Data;

FILE * fp_DecodeRAW;

double file_h264_ts[30000];

ULONG file_isKeyFrame[30000];

ULONG file_packet_length[30000];

unsigned char *H264_buffer;

ULONG m_nH264_DataCount = 0;

static QRETURN on_decode_video_cb( UINT iRecNum /*IN*/, double dSampleTime /*IN*/, BYTE * pFrameBuffer /*IN*/, ULONG nFrameBufferLen /*IN*/, PVOID pUserData /*IN*/ )
{

    qcap_av_frame_t * pAVFrame = ( qcap_av_frame_t * )QCAP_RCBUFFER_LOCK_DATA( QCAP_BUFFER_GET_RCBUFFER( pFrameBuffer, nFrameBufferLen ) );

    printf( "ptr:%p %p %p, pitch:%d %d %d \n", pAVFrame->pData[0], pAVFrame->pData[1], pAVFrame->pData[2], pAVFrame->nPitch[0], pAVFrame->nPitch[1], pAVFrame->nPitch[2] );

    //fwrite( pAVFrame->pData[ 0 ], 1, pAVFrame->nPitch[ 0 ] * pAVFrame->nHeight, fp_DecodeRAW );

    //fwrite( pAVFrame->pData[ 1 ], 1, pAVFrame->nPitch[ 1 ] * pAVFrame->nHeight/2, fp_DecodeRAW );

    QCAP_RCBUFFER_UNLOCK_DATA( QCAP_BUFFER_GET_RCBUFFER( pFrameBuffer, nFrameBufferLen ) );

    return QCAP_RT_OK;

}

static QRETURN on_send_h264( PVOID pTimer /*IN*/, double dSampleTime /*IN*/, double dDelayTime /*IN*/, PVOID pUserData /*IN*/ )
{

    if( m_bRecordFlag == TRUE ) {

        BYTE * CurrentPtr = H264_buffer + m_nPtrOffset;

        BYTE * pDstStreamBuffer;

        ULONG nDstStreamBufferLen;

        QCAP_GET_STREAM_BUFFER( m_pStream, &pDstStreamBuffer, &nDstStreamBufferLen );

        QCAP_COPY_NATIVE_STREAM_BUFFER( pDstStreamBuffer, nDstStreamBufferLen, CurrentPtr, file_packet_length[ m_nCount ], file_isKeyFrame[ m_nCount ], file_h264_ts[ m_nCount ] );

        QCAP_SET_VIDEO_SHARE_RECORD_COMPRESSION_BUFFER(0, pDstStreamBuffer, nDstStreamBufferLen, file_isKeyFrame[ m_nCount ], dSampleTime);

        if( m_nCount < m_nH264_DataCount ) {

            m_nPtrOffset += file_packet_length[ m_nCount ];

            m_nCount++;

        }

    }

    return QCAP_RT_OK;

}

void print_message()
{	
    printf( "\nTYPE COMMAND----------------------------------------------------- \n\n" );
    printf( "1: Decode Start \n" );
    printf( "2: Decode Stop \n" );
    printf( "0: Close APP\n" );
    printf( "\nCommand:");
}

///////////////////mtl rx/////////
static int rx_st22_enqueue_frame(struct rx_st22_sample_ctx* s, void* frame, size_t size) {
  uint16_t producer_idx = s->framebuff_producer_idx;
  struct st_rx_frame* framebuff = &s->framebuffs[producer_idx];

  if (framebuff->frame) {
    return -EBUSY;
  }

  dbg("%s(%d), frame idx %d\n", __func__, s->idx, producer_idx);
  framebuff->frame = frame;
  framebuff->size = size;
  /* point to next */
  producer_idx++;
  if (producer_idx >= s->framebuff_cnt) producer_idx = 0;
  s->framebuff_producer_idx = producer_idx;
  return 0;
}

static int rx_st22_frame_ready_mtl(void* priv, void* frame, struct st22_rx_frame_meta* meta) {
  struct rx_st22_sample_ctx* s = (struct rx_st22_sample_ctx*)priv;

  if (!s->handle) return -EIO;

  st_pthread_mutex_lock(&s->wake_mutex);
  int ret = rx_st22_enqueue_frame(s, frame, meta->frame_total_size);
  if (ret < 0) {
    err("%s(%d), frame %p dropped\n", __func__, s->idx, frame);
    /* free the queue */
    st22_rx_put_framebuff(s->handle, frame);
    st_pthread_mutex_unlock(&s->wake_mutex);
    return ret;
  }
  st_pthread_cond_signal(&s->wake_cond);
  st_pthread_mutex_unlock(&s->wake_mutex);

  return 0;
}

static int rx_st22_frame_ready(void* priv, void* frame, struct st22_rx_frame_meta* meta) {
  struct rx_st22_sample_ctx* s = (struct rx_st22_sample_ctx*)priv;

  if (!s->handle) return -EIO;

  st_pthread_mutex_lock(&s->wake_mutex);
  int ret = rx_st22_enqueue_frame(s, frame, meta->frame_total_size);
  if (ret < 0) {
    err("%s(%d), frame %p dropped\n", __func__, s->idx, frame);
    /* free the queue */
    st22_rx_put_framebuff(s->handle, frame);
    st_pthread_mutex_unlock(&s->wake_mutex);
    return ret;
  }
  st_pthread_cond_signal(&s->wake_cond);
  st_pthread_mutex_unlock(&s->wake_mutex);

  return 0;
}

static void st22_decode_frame(struct rx_st22_sample_ctx* s, void* codestream_addr,
                              size_t codestream_size) {
  MTL_MAY_UNUSED(codestream_addr);
  MTL_MAY_UNUSED(codestream_size);

  BYTE* data = (BYTE*)codestream_addr;
  printf("🧪 TX data head: ");
  for (int i = 0; i < 8 && i < codestream_size; i++) {
    printf("%02X ", data[i]);
  }
  printf("\n");

  // 產生時間戳（這裡暫定 1000 秒為 base）
  double timestamp = 1000.0 + (double)s->fb_decoded / 30.0;
  printf("Feeding frame, timestamp = %.6f\n", timestamp);

  // 1️⃣ 取得可用的 Stream Buffer
  BYTE* pDstStreamBuffer = NULL;
  ULONG nDstStreamBufferLen = 0;
  QCAP_GET_STREAM_BUFFER(m_pStream, &pDstStreamBuffer, &nDstStreamBufferLen);

  // 2️⃣ 將資料拷貝進 buffer 並包裝為 QCAP native 格式
  QCAP_COPY_NATIVE_STREAM_BUFFER(
      pDstStreamBuffer,
      nDstStreamBufferLen,
      (BYTE*)codestream_addr,
      (ULONG)codestream_size,
      TRUE,              // isKeyFrame：這邊你可以日後加判斷
      timestamp);

  // 3️⃣ 丟進 ShareRecord 解碼
  QRESULT ret = QCAP_SET_VIDEO_SHARE_RECORD_COMPRESSION_BUFFER(
      0,
      pDstStreamBuffer,
      nDstStreamBufferLen,
      TRUE,              // isKeyFrame
      timestamp);

  if (ret != QCAP_RT_OK) {
    printf("❌ QCAP_SET_VIDEO_SHARE_RECORD_COMPRESSION_BUFFER failed! ret=%d\n", ret);
  }

  // 更新計數
  s->fb_decoded++;
}



static void st22_decode_frame_old(struct rx_st22_sample_ctx* s, void* codestream_addr,
                              size_t codestream_size) {
  MTL_MAY_UNUSED(codestream_addr);
  MTL_MAY_UNUSED(codestream_size);

  dbg("%s(%d), frame %p\n", __func__, s->idx, frame);

BYTE* data = (BYTE*)codestream_addr;
printf("🧪 TX data head: ");
for (int i = 0; i < 8 && i < codestream_size; i++) {
    printf("%02X ", data[i]);
}
printf("\n");


  //printf("[DECODE] ctx %d: decoding frame at %p (%zu bytes)\n",
  //       s->idx, codestream_addr, codestream_size);

  double timestamp = 1000.0 + (double)s->fb_decoded / 30.0;


  printf("Feeding frame, timestamp = %.6f\n", timestamp);
  // 把編碼資料送進 QCAP 解碼器
  QRESULT ret = QCAP_SET_VIDEO_SHARE_RECORD_COMPRESSION_BUFFER(
    0, (BYTE*)codestream_addr, (ULONG)codestream_size, TRUE,  timestamp);

if (ret != QCAP_RT_OK) {
    printf("❌ QCAP_SET_VIDEO_SHARE_RECORD_COMPRESSION_BUFFER failed! ret=%d\n", ret);
}

  /* call the real decoding here, sample just sleep */
  //st_usleep(10 * 1000);
  s->fb_decoded++;
}

static void* st22_decode_thread(void* arg) {
  struct rx_st22_sample_ctx* s = (struct rx_st22_sample_ctx*)arg;
  int idx = s->idx;
  int consumer_idx;
  struct st_rx_frame* framebuff;

  info("%s(%d), start\n", __func__, idx);
  while (!s->stop) {
    st_pthread_mutex_lock(&s->wake_mutex);
    consumer_idx = s->framebuff_consumer_idx;
    framebuff = &s->framebuffs[consumer_idx];
    if (!framebuff->frame) {
      /* no ready frame */
      if (!s->stop) st_pthread_cond_wait(&s->wake_cond, &s->wake_mutex);
      st_pthread_mutex_unlock(&s->wake_mutex);
      continue;
    }
    st_pthread_mutex_unlock(&s->wake_mutex);

    dbg("%s(%d), frame idx %d\n", __func__, idx, consumer_idx);
    st22_decode_frame(s, framebuff->frame, framebuff->size);
    st22_rx_put_framebuff(s->handle, framebuff->frame);
    /* point to next */
    st_pthread_mutex_lock(&s->wake_mutex);
    framebuff->frame = NULL;
    consumer_idx++;
    if (consumer_idx >= s->framebuff_cnt) consumer_idx = 0;
    s->framebuff_consumer_idx = consumer_idx;
    st_pthread_mutex_unlock(&s->wake_mutex);
  }
  info("%s(%d), stop\n", __func__, idx);

  return NULL;
}




//////////////////////////////////
#define MAX_SESSION_NUM 4
static struct rx_st22_sample_ctx* app[1] = {0};

void sample_sig_handler(int sig) {
  printf("sample_sig_handler, signal %d\n", sig);
  // 要配對 while (!ctx.exit) 用
}



int main(int argc, char *argv[])
{
  int bpp = 3; /* 3bit per pixel */
  struct st_sample_context ctx;
  int ret;

  // QCAP decode pipeline
  decoder_start();


  /* init sample(st) dev */
  memset(&ctx, 0, sizeof(ctx));
  ret = rx_sample_parse_args(&ctx, argc, argv);
  if (ret < 0) return ret;

  ctx.param.flags |= MTL_FLAG_TASKLET_THREAD;  // 開啟 thread 模式 weiting
  ctx.param.flags |= MTL_FLAG_TASKLET_SLEEP;  // 開啟 thread 模式 weiting
  ctx.param.flags |= MTL_FLAG_TX_VIDEO_MIGRATE;  // 開啟 thread 模式 weiting

  /* enable auto start/stop */
  ctx.param.flags |= MTL_FLAG_DEV_AUTO_START_STOP;
  ctx.st = mtl_init(&ctx.param);
  if (!ctx.st) {
    err("%s: mtl_init fail\n", __func__);
    return -EIO;
  }
  /// ✅ 🔧 建議加這行：明確設定 frame buffer 數量（不要為 0）
ctx.framebuff_cnt = 8;  // 或者 2~8，看你吞吐量需求
  ///
  uint32_t session_num =1;
  st22_rx_handle rx_handle[session_num];
  ////
  for (int i = 0; i < session_num; i++) {
    app[i] = (struct rx_st22_sample_ctx*)malloc(sizeof(struct rx_st22_sample_ctx));
    if (!app[i]) {
      err("%s(%d), app context malloc fail\n", __func__, i);
      ret = -ENOMEM;
      goto error;
    }
    memset(app[i], 0, sizeof(struct rx_st22_sample_ctx));
    app[i]->idx = i;
    st_pthread_mutex_init(&app[i]->wake_mutex, NULL);
    st_pthread_cond_init(&app[i]->wake_cond, NULL);
    app[i]->framebuff_cnt = ctx.framebuff_cnt;
    app[i]->framebuffs =
        (struct st_rx_frame*)malloc(sizeof(*app[i]->framebuffs) * app[i]->framebuff_cnt);
    if (!app[i]->framebuffs) {
      err("%s(%d), framebuffs ctx malloc fail\n", __func__, i);
      ret = -ENOMEM;
      goto error;
    }
    for (uint16_t j = 0; j < app[i]->framebuff_cnt; j++)
      app[i]->framebuffs[j].frame = NULL;
    app[i]->framebuff_producer_idx = 0;
    app[i]->framebuff_consumer_idx = 0;

inet_pton(AF_INET, "192.168.0.6", ctx.param.sip_addr[MTL_PORT_P]);

    struct st22_rx_ops ops_rx;
    memset(&ops_rx, 0, sizeof(ops_rx));
    ops_rx.name = "st22_test";
    ops_rx.priv = app[i];  // app handle register to lib
    ops_rx.num_port = 1;
#if 0
    memcpy(ops_rx.ip_addr[MTL_SESSION_PORT_P], ctx.rx_ip_addr[MTL_PORT_P],
           MTL_IP_ADDR_LEN);
    snprintf(ops_rx.port[MTL_SESSION_PORT_P], MTL_PORT_MAX_LEN, "%s",
             ctx.param.port[MTL_PORT_P]);
#endif 
    // 指定 RX 綁定的 port 名稱
snprintf(ops_rx.port[MTL_SESSION_PORT_P], MTL_PORT_MAX_LEN, "%s", ctx.param.port[MTL_PORT_P]);

// ✅ 加這行才能綁定 IP（Unicast 用）
memcpy(ops_rx.sip_addr[MTL_SESSION_PORT_P], ctx.param.sip_addr[MTL_PORT_P], MTL_IP_ADDR_LEN);

    // user could config the udp port in this interface.
    ops_rx.udp_port[MTL_SESSION_PORT_P] = ctx.udp_port + i * 2;
    ops_rx.width = ctx.width;
    ops_rx.height = ctx.height;
    ops_rx.fps = ctx.fps;
    ops_rx.payload_type = ctx.payload_type;
    ops_rx.type = ST22_TYPE_FRAME_LEVEL;
    ops_rx.pack_type = ST22_PACK_CODESTREAM;

    app[i]->bytes_per_frame = ops_rx.width * ops_rx.height * bpp / 8;
    ops_rx.framebuff_cnt = app[i]->framebuff_cnt;
    /* set to the max size per frame if not CBR model */
    ops_rx.framebuff_max_size = app[i]->bytes_per_frame;
    ops_rx.notify_frame_ready = rx_st22_frame_ready;

    rx_handle[i] = st22_rx_create(ctx.st, &ops_rx);
    if (!rx_handle[i]) {
      err("%s(%d), st22_rx_create fail\n", __func__, i);
      ret = -EIO;
      goto error;
    }
    app[i]->handle = rx_handle[i];

    app[i]->stop = false;
    ret = pthread_create(&app[i]->decode_thread, NULL, st22_decode_thread, app[i]);
    if (ret < 0) {
      err("%s(%d), app_thread create fail %d\n", __func__, ret, i);
      ret = -EIO;
      goto error;
    }
  }
  // QCAP decode pipeline
  //decoder_start();

  signal(SIGINT, sample_sig_handler);



  while (!ctx.exit) {
    sleep(1);
  }
#if 0
  // stop app thread
  for (int i = 0; i < session_num; i++) {
    app[i]->stop = true;
    st_pthread_mutex_lock(&app[i]->wake_mutex);
    st_pthread_cond_signal(&app[i]->wake_cond);
    st_pthread_mutex_unlock(&app[i]->wake_mutex);
    pthread_join(app[i]->decode_thread, NULL);
    info("%s(%d), decoded frames %d\n", __func__, i, app[i]->fb_decoded);
  }
#endif
  // check result
  for (int i = 0; i < session_num; i++) {
    if (app[i]->fb_decoded <= 0) {
      err("%s(%d), error, no decoded frames %d\n", __func__, i, app[i]->fb_decoded);
      ret = -EIO;
    }
  }

error:
  // release session
  for (int i = 0; i < session_num; i++) {
    if (!app[i]) continue;
    if (app[i]->handle) st22_rx_free(app[i]->handle);
    st_pthread_mutex_destroy(&app[i]->wake_mutex);
    st_pthread_cond_destroy(&app[i]->wake_cond);
    if (app[i]->framebuffs) free(app[i]->framebuffs);
    free(app[i]);
  }

  /* release sample(st) dev */
  if (ctx.st) {
    mtl_uninit(ctx.st);
    ctx.st = NULL;
  }
  return ret;


/////
#if 0
    CreateWindow();

    m_pTimer = nullptr;

    m_pStream = nullptr;

    m_pSRVideoLock = nullptr;

    m_bRecordFlag = FALSE;

    m_nH264_DataCount = 0;

    m_nPtrOffset = 0 ;

    m_nCount = 0 ;

    QCAP_CREATE_BLOCK_LOCK( &m_pSRVideoLock );

    QCAP_GRANT_BLOCK_LOCK( m_pSRVideoLock, FALSE );

    QCAP_CREATE_STREAM_BUFFER_POOL( 4, &m_pStream );

    fp_DecodeRAW = fopen( "decode.raw", "wb" );

    fp_H264Info_Data =fopen( "./h264file/packet_ts.txt", "r" );

    char line[ 255 ];

    const char *delimiter = " ";

    while( fgets( line, sizeof( line ), fp_H264Info_Data ) != NULL ) {

        line[ strcspn( line, "\n" ) ] = '\0';

        char * token = strtok( line, delimiter );

        uint m_line_count = 0;

        while( token != NULL ) {

            if( m_line_count == 0 ) file_packet_length[ m_nH264_DataCount ] = atoi( token );

            if( m_line_count == 1 ) file_h264_ts[ m_nH264_DataCount ] = atof( token );

            if( m_line_count == 2 ) file_isKeyFrame[ m_nH264_DataCount ] = atoi( token );

            token = strtok( NULL, delimiter );

            m_line_count++;

        }

        // printf("-----%d,  %f, %d-----\n", file_packet_length[m_nH264_DataCount], file_h264_ts[m_nH264_DataCount], file_isKeyFrame[m_nH264_DataCount]);

        m_nH264_DataCount++;

    }

    fp_H264Video_Data = fopen( "./h264file/video.h264", "rb" );

    fseek( fp_H264Video_Data, 0, SEEK_END );

    long fileSize = ftell( fp_H264Video_Data );

    rewind( fp_H264Video_Data );

    H264_buffer = ( unsigned char * )malloc( fileSize );

    fread( H264_buffer, 1, fileSize, fp_H264Video_Data );

    while( true ) {

        print_message();

        scanf( "%d", &type_input );

        if( type_input == 0 ) break;

        switch( type_input ) {

        case 1:
            decoder_start();
            break;

        case 2:
            decoder_stop();
            break;

        default: printf( "\nerror command-----------------------------------------------------\n");;

        }

    }

    destory_device();

    if( g_window ) {

        printf( "Destroying Window\n\n" );

        XDestroyWindow( g_pDisplay, g_window );

        g_window = 0;

        pollEvents();

        XCloseDisplay( g_pDisplay );

    }
#endif
}

void decoder_start() {
  // 1️⃣ 建立 X11 視窗 (如果要顯示)
  CreateWindow();

    QCAP_CREATE_BLOCK_LOCK( &m_pSRVideoLock );

    QCAP_GRANT_BLOCK_LOCK( m_pSRVideoLock, FALSE );

    //QCAP_CREATE_STREAM_BUFFER_POOL( 4, &m_pStream );

  // 2️⃣ 建立 QCAP Stream Buffer Pool
  QCAP_CREATE_STREAM_BUFFER_POOL(4, &m_pStream);

  QCAP_SET_VIDEO_SHARE_RECORD_PROPERTY( 0, QCAP_ENCODER_TYPE_ZZNVCODEC, QCAP_ENCODER_FORMAT_H264, QCAP_COLORSPACE_TYPE_NV12
                                              , 3840, 2160, 30
                                              , QCAP_RECORD_MODE_CBR, 8000, 10* 1024 * 1024, 30, 0, 0, ( HWND )g_window, TRUE );


  // 4️⃣ 註冊 decode 完後的 callback
  QCAP_REGISTER_VIDEO_DECODER_SHARE_RECORD_CALLBACK(
    0, on_decode_video_cb, nullptr);

  // 5️⃣ 啟動 ShareRecord pipeline
  QRESULT ret = QCAP_START_SHARE_RECORD(
    0, (CHAR*)"",                    // 檔名可留空，因為不錄檔只 decode
    QCAP_RECORD_FLAG_DECODE |
    QCAP_RECORD_FLAG_DISPLAY |
    QCAP_RECORD_FLAG_VIDEO_ONLY);
if (ret != QCAP_RT_OK) {
    printf("❌ QCAP_START_SHARE_RECORD failed: %d\n", ret);
}

usleep(500 * 1000);  // 可視情況調整
usleep(500 * 1000);  // 可視情況調整
usleep(500 * 1000);  // 可視情況調整
  // ✅ 這是你要的可選: Dump raw YUV
  //fp_DecodeRAW = fopen("decode.raw", "wb");
        QCAP_GRANT_BLOCK_LOCK( m_pSRVideoLock, TRUE );

       // m_bRecordFlag = TRUE;
  // ❌ 不需要:
  // QCAP_CREATE_BLOCK_LOCK(...)
  // QCAP_GRANT_BLOCK_LOCK(...)
  // QCAP_CREATE_MEDIA_TIMER(...)
  // QCAP_REGISTER_MEDIA_TIMER_CALLBACK(...)
  // QCAP_START_MEDIA_TIMER(...)

  printf("[QCAP] decoder_start: ShareRecord pipeline started.\n");
}



void decoder_start_file()
{
    CreateWindow();
    
    if( m_bRecordFlag == FALSE ) {

        QCAP_SET_VIDEO_SHARE_RECORD_PROPERTY( 0, QCAP_ENCODER_TYPE_ZZNVCODEC, QCAP_ENCODER_FORMAT_H264, QCAP_COLORSPACE_TYPE_NV12
                                              , 3840, 2160, 30
                                              , QCAP_RECORD_MODE_CBR, 8000, 10* 1024 * 1024, 30, 0, 0, ( HWND )g_window, TRUE );

        QCAP_REGISTER_VIDEO_DECODER_SHARE_RECORD_CALLBACK( 0, on_decode_video_cb, ( PVOID )0 );

        QCAP_START_SHARE_RECORD( 0, "", QCAP_RECORD_FLAG_DECODE| QCAP_RECORD_FLAG_DISPLAY | QCAP_RECORD_FLAG_VIDEO_ONLY );

        QCAP_GRANT_BLOCK_LOCK( m_pSRVideoLock, TRUE );

        m_bRecordFlag = TRUE;

    }

    if( m_pTimer == nullptr ) {

        QCAP_CREATE_MEDIA_TIMER( 1, 60, &m_pTimer );

        QCAP_REGISTER_MEDIA_TIMER_CALLBACK( m_pTimer, on_send_h264, ( PVOID )0 );

        QCAP_START_MEDIA_TIMER( m_pTimer );

    }

}

void decoder_stop()
{

    if( m_bRecordFlag == TRUE ) {

        QCAP_GRANT_BLOCK_LOCK( m_pSRVideoLock, FALSE );

        QCAP_STOP_SHARE_RECORD( 0 );

        m_bRecordFlag = FALSE;

        m_nPtrOffset = 0 ;

        m_nCount = 0 ;

    }

}

void destory_device()
{

    if( m_bRecordFlag == TRUE ) decoder_stop();

    if( m_pTimer != nullptr ) {

        QCAP_STOP_MEDIA_TIMER( m_pTimer );

        QCAP_DESTROY_MEDIA_TIMER( m_pTimer );

        m_pTimer = nullptr;

    }

    if( m_pStream != nullptr ) {

        QCAP_DESTROY_STREAM_BUFFER_POOL( m_pStream );

        m_pStream = nullptr;

    }

    if( m_pSRVideoLock != nullptr ) {

        QCAP_GRANT_BLOCK_LOCK( m_pSRVideoLock, FALSE );

        QCAP_DESTROY_BLOCK_LOCK( m_pSRVideoLock );

        m_pSRVideoLock = nullptr;

    }

    fclose( fp_H264Info_Data );

    fclose( fp_H264Video_Data );

    fclose( fp_DecodeRAW );

}

