#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include "qcap.h"
#include "qcap.windef.h"
#include "qcap.linux.h"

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

    int w = 1280;

    int h = 720;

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

    XMoveWindow( g_pDisplay, g_window, 1920 , 1080 );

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

    //printf( "ptr:%p %p %p, pitch:%d %d %d \n", pAVFrame->pData[0], pAVFrame->pData[1], pAVFrame->pData[2], pAVFrame->nPitch[0], pAVFrame->nPitch[1], pAVFrame->nPitch[2] );

    fwrite( pAVFrame->pData[ 0 ], 1, pAVFrame->nPitch[ 0 ] * pAVFrame->nHeight, fp_DecodeRAW );

    fwrite( pAVFrame->pData[ 1 ], 1, pAVFrame->nPitch[ 1 ] * pAVFrame->nHeight/2, fp_DecodeRAW );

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

int main(int argc, char *argv[])
{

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

}

void decoder_start()
{

    if( m_bRecordFlag == FALSE ) {

        QCAP_SET_VIDEO_SHARE_RECORD_PROPERTY( 0, QCAP_ENCODER_TYPE_ZZNVCODEC, QCAP_ENCODER_FORMAT_H264, QCAP_COLORSPACE_TYPE_NV12
                                              , 1920, 1080, 60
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

