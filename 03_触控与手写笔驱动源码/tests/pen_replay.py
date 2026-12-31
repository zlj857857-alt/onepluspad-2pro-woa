"""Run the actual Windows pen parser against generated SPI payloads on the host."""
from pathlib import Path
import subprocess, tempfile
src=(Path(__file__).resolve().parents[1] / 'erhai_touch.c').read_text()
release=src[src.index('static void SubmitPenRelease'):src.index('static void ReleaseTouchOnly')]
fn=src[src.index('static void ProcessPenBlock'):src.index('static void ReleaseAllInputs',src.index('static void ProcessPenBlock'))]
stub=r'''
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef unsigned char UCHAR,BOOLEAN,*PUCHAR;
typedef signed char SCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef int NTSTATUS;
#define NT_SUCCESS(x) ((x)>=0)
#define FALSE 0
#define TRUE 1
#define RtlZeroMemory(p,n) memset(p,0,n)
#define PEN_FLAG_TIP 1
#define PEN_FLAG_BARREL 2
#define PEN_FLAG_ERASER 4
#define PEN_FLAG_INVERT 8
#define PEN_FLAG_INRANGE 16
#define PEN_PRESSURE_MAX 16384
#define PEN_TILT_MAX 60
#define PEN_W 33920
#define PEN_H 24000
#define REPORT_ID_PEN 3
typedef struct {UCHAR ReportId,Flags; USHORT X,Y,Pressure; SCHAR TiltX,TiltY;USHORT ScanTime;} PEN_INPUT_REPORT;
typedef struct {PUCHAR reportBuffer;ULONG reportBufferLen;UCHAR reportId;} HID_XFER_PACKET;
typedef struct {
 ULONG PenLastActiveMs,LastInputMs,PenFrames,PenReleases,PenIdFrames,PenBadChecksums;
 BOOLEAN PalmRejection;void *VhfHandle,*BoostCb;
 struct {BOOLEAN Active; USHORT X,Y;} PenPrev;
} ERHAI_TOUCH_EXT;
static void ReleaseTouchOnly(ERHAI_TOUCH_EXT *e){(void)e;}
static void ExNotifyCallback(void*a,void*b,void*c){(void)a;(void)b;(void)c;}
static int ClampInt(int x,int a,int b){return x<a?a:x>b?b:x;}
static int NowMs(void){return 123;}
static int CurrentScanTime100us(void){return 50;}
static PEN_INPUT_REPORT last;
static int reports;
static NTSTATUS VhfReadReportSubmit(void *handle,HID_XFER_PACKET *p){
 assert(handle && p->reportId==3 && p->reportBufferLen==12);
 ++reports;memcpy(&last,p->reportBuffer,12);return 0;
}
'''
main=r'''
int main(){
 ERHAI_TOUCH_EXT e={.VhfHandle=&e};
 UCHAR p[14]={1,0x01,0x20,0x12,0x34,0x05,0x00,0,0,0,0,0,0,0};
 ProcessPenBlock(&e,p);
 assert(e.PenBadChecksums==1 && e.PenFrames==0 && reports==0);
 for(int i=0;i<13;i++)p[13]-=p[i];
 ProcessPenBlock(&e,p);
 assert(e.PenFrames==1 && reports==1 && e.PenPrev.Active);
 assert(last.X==0x1234 && last.Y==23999-0x120 && last.Pressure==0x500 && last.Flags==17);
 p[5]=p[6]=0;p[10]=10;p[13]=0;
 for(int i=0;i<13;i++)p[13]-=p[i];
 ProcessPenBlock(&e,p);
 assert(e.PenFrames==2 && reports==2 && last.Pressure==0 && last.Flags==16);
 p[0]=0xf0; ProcessPenBlock(&e,p);
 assert(e.PenIdFrames==1 && reports==2 && e.PenPrev.Active);
 p[0]=0xff; ProcessPenBlock(&e,p);
 assert(e.PenReleases==1 && reports==3 && !e.PenPrev.Active && last.Flags==0);
 ProcessPenBlock(&e,p); /* An extra release must not produce a report. */
 p[0]=0; ProcessPenBlock(&e,p);
 assert(reports==3 && !e.PenPrev.Active);
 assert(e.PenFrames==2 && e.PenReleases==1 && e.PenIdFrames==1 && e.PenBadChecksums==1);
 puts("PASS: diagnostics, checksum rejection, orientation, pressure, HID submission, ID, release, unknown format");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / 'pen-replay.c'
    binary = Path(tmp) / 'pen-replay'
    c.write_text(stub + release + fn + main)
    subprocess.run(['clang', '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined,address', c, '-o', binary], check=True)
    subprocess.run([binary], check=True)
