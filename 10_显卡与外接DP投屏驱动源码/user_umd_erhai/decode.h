#pragma once
#include <winioctl.h>
#include <dxva.h>
#include "video-escape.h"
#include "hevc-stream.h"
#include "h264-stream.h"
#include "av1-stream.h"

namespace VideoDecode {
struct ProfileInfo {GUID guid;UINT codec;DXGI_FORMAT format;};
static const ProfileInfo Profiles[]={
 {{0x1b81be68,0xa0c7,0x11d3,{0xb9,0x84,0x00,0xc0,0x4f,0x2e,0x73,0xc5}},1,DXGI_FORMAT_NV12},
 {{0x5b11d51b,0x2f4c,0x4452,{0xbc,0xc3,0x09,0xf2,0xa1,0x16,0x0c,0xc0}},3,DXGI_FORMAT_NV12},
 {{0x107af0e0,0xef1a,0x4d19,{0xab,0xa8,0x67,0xa1,0x63,0x07,0x3d,0x13}},3,DXGI_FORMAT_P010},
 {{0x463707f8,0xa1d0,0x4585,{0x87,0x6d,0x83,0xaa,0x6d,0x60,0xb8,0x9e}},5,DXGI_FORMAT_NV12},
 {{0xa4c749ef,0x6ecf,0x48aa,{0x84,0x48,0x50,0xa7,0xa1,0x16,0x5f,0xf7}},5,DXGI_FORMAT_P010},
 {{0xb8be4ccb,0xcf53,0x46ba,{0x8d,0x59,0xd6,0xb8,0xa6,0xda,0x5d,0x2a}},7,DXGI_FORMAT_NV12}
};
static const GUID NoEncrypt={0x1b81bed0,0xa0c7,0x11d3,{0xb9,0x84,0x00,0xc0,0x4f,0x2e,0x73,0xc5}};
static bool Vp9ParseHiddenRefreshSlot(const uint8_t *data,size_t bytes,UINT &profileOut,UINT &slotOut) {
 size_t bitPos=0,totalBits=bytes*8;
 auto readBits=[&](UINT n,UINT &val)->bool {
  if(bitPos+n>totalBits)return false;
  UINT v=0;
  for(UINT i=0;i<n;i++){v=(v<<1)|((data[bitPos>>3]>>(7-(bitPos&7)))&1u);bitPos++;}
  val=v;return true;
 };
 UINT marker=0,plo=0,phi=0,showExisting=0,frameType=0,showFrame=0,errRes=0;
 if(!readBits(2,marker) || marker!=2)return false;
 if(!readBits(1,plo) || !readBits(1,phi))return false;
 UINT prof=(phi<<1)|plo;
 if(prof==3){UINT r0=0;if(!readBits(1,r0))return false;}
 if(!readBits(1,showExisting) || showExisting)return false;
 if(!readBits(1,frameType) || !readBits(1,showFrame) || !readBits(1,errRes))return false;
 if(showFrame)return false;
 UINT refresh=0;
 if(frameType==0) {
  refresh=0xFF;
 } else {
  UINT intraOnly=0;
  if(!readBits(1,intraOnly))return false;
  if(!errRes){UINT rfc=0;if(!readBits(2,rfc))return false;}
  if(intraOnly) {
   UINT s0=0,s1=0,s2=0;
   if(!readBits(8,s0) || !readBits(8,s1) || !readBits(8,s2) || s0!=0x49 || s1!=0x83 || s2!=0x42)return false;
   if(prof>0) {
    if(prof>=2){UINT b10=0;if(!readBits(1,b10))return false;}
    UINT cs=0;if(!readBits(3,cs))return false;
    if(cs!=7) {
     UINT range=0;if(!readBits(1,range))return false;
     if(prof==1 || prof==3){UINT sub=0;if(!readBits(3,sub))return false;}
    } else if(prof==1 || prof==3) {
     UINT r0=0;if(!readBits(1,r0))return false;
    }
   }
  }
  if(!readBits(8,refresh))return false;
 }
 if(!refresh)return false;
 for(UINT i=0;i<8;i++)if(refresh&(1u<<i)){profileOut=prof;slotOut=i;return true;}
 return false;
}
static UINT Codec(const GUID &guid){for(const auto &p:Profiles)if(p.guid==guid)return p.codec;return 0;}
static bool Supported(const GUID &guid,DXGI_FORMAT format){
 for(const auto &p:Profiles)if(p.guid==guid){
  if(format==p.format)return true;
  if(p.codec==3 && p.format==DXGI_FORMAT_P010 && format==DXGI_FORMAT_NV12)return true;
  if(p.codec==7 && (format==DXGI_FORMAT_NV12 || format==DXGI_FORMAT_P010))return true;
  return false;
 }
 return false;
}
static bool Supported(const D3D11_1DDI_VIDEO_DECODER_DESC &p){
 UINT c=Codec(p.Guid);if(!c)return false;
 UINT dimension=c==1?4096:8192;
 uint64_t pixels=c==1?(uint64_t)4096*2304:(uint64_t)8192*4352;
 return Supported(p.Guid,p.OutputFormat) && p.SampleWidth>=64 && p.SampleHeight>=64 && p.SampleWidth<=dimension && p.SampleHeight<=dimension && (uint64_t)p.SampleWidth*p.SampleHeight<=pixels && !((p.SampleWidth|p.SampleHeight)&1);
}
static UINT PictureSize(const GUID &guid){switch(Codec(guid)){case 1:return sizeof(DXVA_PicParams_H264);case 3:return sizeof(DXVA_PicParams_HEVC);case 5:return sizeof(DXVA_PicParams_VP9);case 7:return sizeof(DXVA_PicParams_AV1);default:return 0;}}
static UINT MatrixSize(const GUID &guid){return Codec(guid)==1?sizeof(DXVA_Qmatrix_H264):sizeof(DXVA_Qmatrix_HEVC);}
static HRESULT Io(HANDLE gpu,DWORD code,const void *data=nullptr,DWORD bytes=0,void *output=nullptr,DWORD capacity=0){DWORD used=0;return DeviceIoControl(gpu,code,const_cast<void *>(data),bytes,output,capacity,&used,nullptr)?S_OK:HRESULT_FROM_WIN32(GetLastError());}
struct Output {Resource *resource;UINT sub;GUID profile;};
struct Decoder {
 D3D11_1DDI_VIDEO_DECODER_DESC desc{};
 GPU_DECODE_CONFIG config{};
 Device *owner=nullptr;
 ULONG session=0;
 HANDLE gpu=INVALID_HANDLE_VALUE;
 Output *target=nullptr;
 union {DXVA_PicParams_HEVC picture{};DXVA_PicParams_H264 avc;DXVA_PicParams_VP9 vp9;DXVA_PicParams_AV1 av1;};
 union {DXVA_Qmatrix_HEVC matrix{};DXVA_Qmatrix_H264 avcMatrix;};
 struct Av1Pending {
  bool valid=false;
  Resource *resource=nullptr;
  UINT sub=0;
  DXVA_PicParams_AV1 pic{};
  std::vector<uint8_t> ctrl,bs;
 };
  struct Av1Inflight {
   Resource *resource=nullptr;
   UINT sub=0;
   uint64_t seq=0;
   bool updateDirty=true;
  };
  Av1Stream::State av1State{};
  Av1Pending av1Pending{},av1LastShow1{};
  std::vector<Av1Inflight> av1Inflight;
  std::vector<uint8_t> bitstream,control,input,escBuf;
  uint64_t sequence=0;
  bool opened=false,hasPicture=false,hasMatrix=false,completeWaitSupported=true,inputWaitSupported=true,queuedMode=false;
  void SyncResourceLink(Device *d,Resource *r) {
   if(!r)return;
   ApiLock lk(d);
   bool hasPending=(av1Pending.valid && av1Pending.resource==r);
   uint64_t mask=0;
   for(const auto &inf:av1Inflight) {
    if(inf.resource==r && inf.sub<64u)mask|=(1ull<<inf.sub);
   }
   r->inflight_vdec_mask=mask;
   r->pending_vdec_sub=hasPending?av1Pending.sub:~0u;
   if(hasPending || mask)r->pending_vdec=this;
   else if(r->pending_vdec==this)r->pending_vdec=nullptr;
  }
  void ClearAv1PendingLink() {
   Resource *r=av1Pending.valid?av1Pending.resource:nullptr;
   av1Pending.valid=false;
   av1Pending.resource=nullptr;
   if(r)SyncResourceLink(owner,r);
  }
  void MarkDecodedSurfaceDirty(Device *d,Resource *r,UINT subIdx) {
   if(!d || !r)return;
   ApiLock lk(d);
   Storage &storage=r->storage;
   AccessState *state=storage.subresources.empty()?nullptr:&storage.subresources[subIdx];
   if(state)*state={VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT,0,true};
   else {storage.stages=VK_PIPELINE_STAGE_HOST_BIT;storage.access=VK_ACCESS_HOST_WRITE_BIT;storage.used=0;storage.initialized=true;}
   storage.sub_ro_uniform=false;storage.sub_all_init=false;storage.sub_any_write=true;storage.sub_ro_stages=0;storage.sub_ro_access=0;
   if(subIdx<64u)storage.dirty_mask|=(1ull<<subIdx);
  }
  HRESULT DequeueOne(Device *d,bool wait,bool *gotOut=nullptr) {
   if(gotOut)*gotOut=false;
   if(av1Inflight.empty() || !queuedMode || !session || !d)return S_OK;
   GPU_DECODE_COMPLETION comp{};
   HRESULT hr=EscapeIo(d,wait?A830_VDEC_OP_DEQUEUE_WAIT:A830_VDEC_OP_DEQUEUE,nullptr,0,&comp,sizeof(comp));
   if(hr==HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))return S_OK;
   if(FAILED(hr)){umd_diag("DecodeDequeue(%d) fail hr=0x%08X inflight=%zu",(int)wait,(unsigned)hr,av1Inflight.size());return hr;}
   if(gotOut)*gotOut=true;
   size_t idx=0;
   for(size_t i=0;i<av1Inflight.size();i++) {
    if(av1Inflight[i].seq==comp.Output.Time){idx=i;break;}
   }
   Av1Inflight done=av1Inflight[idx];
   av1Inflight.erase(av1Inflight.begin()+idx);
   if(done.resource) {
    if(done.updateDirty)MarkDecodedSurfaceDirty(d,done.resource,done.sub);
    SyncResourceLink(d,done.resource);
   }
   return S_OK;
  }
  HRESULT DrainInflight(Device *d,Resource *r,UINT layer,UINT layers) {
   if(av1Inflight.empty())return S_OK;
   auto matches=[&](const Av1Inflight &inf)->bool {
    if(r && inf.resource!=r)return false;
    if(layer==~0u)return true;
    UINT lv=(inf.resource && inf.resource->levels)?inf.resource->levels:1u;
    UINT ilayer=inf.sub/lv;
    UINT cnt=layers?layers:1u;
    return ilayer>=layer && ilayer<layer+cnt;
   };
   while(!av1Inflight.empty()) {
    bool need=false;
    for(const auto &inf:av1Inflight)if(matches(inf)){need=true;break;}
    if(!need)break;
    bool got=false;
    HRESULT hr=DequeueOne(d,true,&got);
    if(FAILED(hr) || !got) {
     /* 容错：避免异常状态下死循环，清理已失效的在途记录 */
     for(auto it=av1Inflight.begin();it!=av1Inflight.end();) {
      if(matches(*it)){Resource *rr=it->resource;it=av1Inflight.erase(it);if(rr)SyncResourceLink(d,rr);}
      else ++it;
     }
     return hr;
    }
   }
   return S_OK;
  }
 HRESULT EscapeIo(Device *d,ULONG op,const void *inData=nullptr,ULONG inBytes=0,void *outData=nullptr,ULONG outCap=0,ULONG *outSession=nullptr) {
  if(!d || !d->callbacks.pfnEscapeCb)return E_NOINTERFACE;
  ULONG payloadLen=std::max(inBytes,outCap);
  escBuf.resize(sizeof(A830_VIDEO_ESCAPE)+payloadLen);
  auto *ve=(A830_VIDEO_ESCAPE *)escBuf.data();
  ve->Version=A830_ABI_VERSION;ve->Magic=A830_VIDEO_ESCAPE_MAGIC;ve->Op=op;ve->SessionId=session;
  ve->Status=0;ve->InBytes=inBytes;ve->OutBytes=0;ve->Reserved=0;
  if(inData && inBytes)memcpy(ve+1,inData,inBytes);
  D3DDDICB_ESCAPE e{};e.hDevice=d->runtime;e.pPrivateDriverData=escBuf.data();e.PrivateDriverDataSize=(UINT)escBuf.size();
  HRESULT hr=d->callbacks.pfnEscapeCb(d->adapter,&e);
  if(FAILED(hr))return hr;
  if(ve->Status==0) {
   if(outSession)*outSession=ve->SessionId;
   if(outData && outCap) {
    if(ve->OutBytes<outCap)return E_FAIL;
    memcpy(outData,ve+1,outCap);
   }
   return S_OK;
  }
  if((ULONG)ve->Status==0x8000001Au)return HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);
  if((ULONG)ve->Status==0x80000011u)return HRESULT_FROM_WIN32(ERROR_BUSY);
  return HRESULT_FROM_NT(ve->Status);
 }
 HRESULT DevIo(Device *d,DWORD ioctl,ULONG escOp,const void *inData=nullptr,DWORD inBytes=0,void *outData=nullptr,DWORD outCap=0) {
  if(session)return EscapeIo(d,escOp,inData,inBytes,outData,outCap);
  return Io(gpu,ioctl,inData,inBytes,outData,outCap);
 }
 ~Decoder(){
  ClearAv1PendingLink();
  if(owner && !av1Inflight.empty())DrainInflight(owner,nullptr,~0u,1);
  if(session && owner){if(opened)EscapeIo(owner,A830_VDEC_OP_CLOSE);EscapeIo(owner,A830_VDEC_OP_DESTROY);}
  if(gpu!=INVALID_HANDLE_VALUE){if(opened)Io(gpu,GPU_IOCTL_VIDEO_CLOSE);CloseHandle(gpu);}
 }
 HRESULT SubmitAv1One(Device *d,Resource *r,UINT subIdx,const DXVA_PicParams_AV1 &pic,
                      const uint8_t *ctrlData,size_t ctrlBytes,
                      const uint8_t *bsData,size_t bsBytes,
                      int exactRefresh,bool forceShow,bool forceHidden,
                      bool emitHiddenShow,bool updateDirty) {
  UINT bitDepth=desc.OutputFormat==DXGI_FORMAT_P010?10:8;
  UINT width=pic.width,height=pic.height;
  if(opened && (config.Width!=width || config.Height!=height || config.BitDepth!=bitDepth)){
   if(!av1Inflight.empty())DrainInflight(d,nullptr,~0u,1);
   DevIo(d,GPU_IOCTL_VIDEO_CLOSE,A830_VDEC_OP_CLOSE);
   opened=false;
   queuedMode=false;
   av1State.Reset();
  }
  input.resize(sizeof(GPU_DECODE_INPUT));
  uint8_t av1HiddenSlot=0xFF;
  if(!Av1Stream::Append(input,av1State,pic,ctrlData,ctrlBytes,bsData,bsBytes,av1HiddenSlot,exactRefresh,forceShow,forceHidden)){
   umd_diag("AV1 Append fail %ux%u tiles=%ux%u ctrl=%zu bs=%zu ft=%u show=%u exact=%d",width,height,pic.tiles.cols,pic.tiles.rows,ctrlBytes,bsBytes,pic.format.frame_type,pic.format.show_frame,exactRefresh);
   return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
  }
  if(!opened){
   config={};config.Width=width;config.Height=height;config.Codec=7;config.BitDepth=bitDepth;
   /* 固定走同步表面通道（A830_VDEC_OP_COMPLETE_WAIT）：
      内核 Escape 分发未实现 DEQUEUE/DEQUEUE_WAIT，且 QueuedSurfaces 下隐藏帧静默重入队会导致队列错位与未标 dirty_mask 绿屏 */
   config.Flags=GPU_DECODE_SURFACES;
   HRESULT hr=DevIo(d,GPU_IOCTL_DECODE_OPEN,A830_VDEC_OP_OPEN,&config,sizeof(config));
   umd_diag("Iris DECODE_OPEN codec=7 %ux%u bd=%u esc=%u queued=0 hr=0x%08X",width,height,config.BitDepth,session,(unsigned)hr);
   if(FAILED(hr))return hr;
   opened=true;
   queuedMode=false;
  }
  /* 异步流水线路径：最多 3 帧并发在途（BSD 阶段 1 与 4-VPP 阶段 2 + Adreno VPBlt 全重叠） */
  if(queuedMode) {
   /* 先非阻塞回收已完成的硬件帧，尽量让后续 VPBlt 零等待 */
   while(!av1Inflight.empty()) {
    bool got=false;
    HRESULT dhr=DequeueOne(d,false,&got);
    if(FAILED(dhr))return dhr;
    if(!got)break;
   }
   /* 若本目标 slice 仍在途，或需要极罕见的 emitHiddenShow，先排干对应在途帧 */
   UINT lv=r->levels?r->levels:1u;
   if(emitHiddenShow) {
    HRESULT dhr=DrainInflight(d,nullptr,~0u,1);
    if(FAILED(dhr))return dhr;
   } else if(subIdx<64u && (r->inflight_vdec_mask&(1ull<<subIdx))) {
    HRESULT dhr=DrainInflight(d,r,subIdx/lv,1);
    if(FAILED(dhr))return dhr;
   }
   while(av1Inflight.size()>=3u) {
    bool got=false;
    HRESULT dhr=DequeueOne(d,true,&got);
    if(FAILED(dhr))return dhr;
    if(!got)break;
   }
  }
  Storage &storage=r->storage;
  GPU_DECODE_SURFACE surface{};
  {
   ApiLock lk(d);
   if(!storage.address || !(r->bind&D3D11_DDI_BIND_DECODER)){umd_diag("Decode Frame bad target addr=%llu bind=0x%X",(unsigned long long)storage.address,r->bind);return DXGI_ERROR_UNSUPPORTED;}
   VkImageSubresource sub{VK_IMAGE_ASPECT_PLANE_0_BIT,subIdx%r->levels,subIdx/r->levels};
   VkSubresourceLayout y{},uv{};d->vk.GetImageSubresourceLayout(d->device,storage.image,&sub,&y);
   sub.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;d->vk.GetImageSubresourceLayout(d->device,storage.image,&sub,&uv);
   UINT h_align=planar_linear_height_align(r,storage.external);
   UINT lines=(r->height+h_align-1u)&~(h_align-1u);
   if(!y.rowPitch || y.rowPitch!=uv.rowPitch || uv.size<y.rowPitch*lines/2 || y.rowPitch>UINT_MAX){umd_diag("Decode Frame bad layout yoff=%llu ypitch=%llu uvoff=%llu uvpitch=%llu uvsz=%llu sub=%u",(unsigned long long)y.offset,(unsigned long long)y.rowPitch,(unsigned long long)uv.offset,(unsigned long long)uv.rowPitch,(unsigned long long)uv.size,subIdx);return DXGI_ERROR_UNSUPPORTED;}
   uint64_t size=y.rowPitch*(lines+lines/2);
   if(size>UINT_MAX)return E_OUTOFMEMORY;
   surface={storage.address,y.offset,uv.offset,(UINT)size,(UINT)y.rowPitch,lines,0};
   storage.no_sub_ro_fast=true;
   AccessState *state=storage.subresources.empty()?nullptr:&storage.subresources[subIdx];
   if(!(state?state->initialized:storage.initialized))access(d,storage,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT,false,0,1,subIdx,1);
   if(!wait_for(d,state?state->used:storage.used,true))return device_error(d);
  }
  LARGE_INTEGER qpf{},tStart{},tSurf{},tIn{},tDone{};QueryPerformanceFrequency(&qpf);
  auto *header=(GPU_DECODE_INPUT *)input.data();header->Time=++sequence;header->Bytes=(UINT)input.size()-sizeof(*header);
  if(queuedMode) {
   QueryPerformanceCounter(&tStart);
   HRESULT hr=DevIo(d,GPU_IOCTL_DECODE_SURFACE,A830_VDEC_OP_SURFACE,&surface,sizeof(surface));
   QueryPerformanceCounter(&tSurf);
   if(FAILED(hr)){umd_diag("DECODE_SURFACE fail hr=0x%08X sub=%u",(unsigned)hr,subIdx);return hr;}
   hr=DevIo(d,GPU_IOCTL_DECODE_INPUT,A830_VDEC_OP_INPUT,input.data(),(DWORD)input.size());
   QueryPerformanceCounter(&tIn);
   if(FAILED(hr)){umd_diag("DECODE_INPUT fail hr=0x%08X inBytes=%u seq=%llu",(unsigned)hr,(unsigned)(input.size()-sizeof(GPU_DECODE_INPUT)),(unsigned long long)sequence);return hr;}
   av1Inflight.push_back({r,subIdx,sequence,updateDirty && !emitHiddenShow});
   SyncResourceLink(d,r);
   if(emitHiddenShow && av1HiddenSlot<8) {
    hr=DrainInflight(d,nullptr,~0u,1);
    if(FAILED(hr))return hr;
    std::vector<uint8_t> showBuf(sizeof(GPU_DECODE_INPUT));
    Av1Stream::WriteShowExisting(showBuf,av1HiddenSlot);
    auto *sh=(GPU_DECODE_INPUT *)showBuf.data();sh->Time=++sequence;sh->Bytes=(UINT)(showBuf.size()-sizeof(*sh));sh->Reserved=0;
    hr=DevIo(d,GPU_IOCTL_DECODE_SURFACE,A830_VDEC_OP_SURFACE,&surface,sizeof(surface));
    if(FAILED(hr))return hr;
    hr=DevIo(d,GPU_IOCTL_DECODE_INPUT,A830_VDEC_OP_INPUT,showBuf.data(),(DWORD)showBuf.size());
    if(FAILED(hr))return hr;
    av1Inflight.push_back({r,subIdx,sequence,updateDirty});
    SyncResourceLink(d,r);
   }
   if(sequence<=35 || (sequence%30)==0){double inv=qpf.QuadPart?1000.0/qpf.QuadPart:0.0;umd_diag("Iris ASYNC #%llu codec=7 %ux%u sub=%u exact=%d q=%zu submit=%.2fms (surf=%.2f in=%.2f)",(unsigned long long)sequence,width,height,subIdx,exactRefresh,av1Inflight.size(),(tIn.QuadPart-tStart.QuadPart)*inv,(tSurf.QuadPart-tStart.QuadPart)*inv,(tIn.QuadPart-tSurf.QuadPart)*inv);}
   return d->failure;
  }
  auto runPass=[&](const void *pktData,DWORD pktBytes,GPU_DECODE_OUTPUT &outFrame)->HRESULT {
   QueryPerformanceCounter(&tStart);
   HRESULT hr=DevIo(d,GPU_IOCTL_DECODE_SURFACE,A830_VDEC_OP_SURFACE,&surface,sizeof(surface));
   QueryPerformanceCounter(&tSurf);
   if(FAILED(hr)){umd_diag("DECODE_SURFACE fail hr=0x%08X addr=0x%llX yoff=%llu uvoff=%llu sz=%u pitch=%u lines=%u sub=%u",(unsigned)hr,(unsigned long long)surface.Address,(unsigned long long)surface.Offset,(unsigned long long)surface.ChromaOffset,surface.Size,surface.Pitch,surface.Scanlines,subIdx);return hr;}
   if(session && inputWaitSupported) {
    hr=EscapeIo(d,A830_VDEC_OP_INPUT_WAIT,pktData,pktBytes,&outFrame,sizeof(outFrame));
    if(hr==E_INVALIDARG || hr==HRESULT_FROM_NT(0xC000000Du)) {
     inputWaitSupported=false;
    } else {
     QueryPerformanceCounter(&tDone);tIn=tDone;
     if(FAILED(hr)){umd_diag("DecodeInputWait fail hr=0x%08X seq=%llu codec=7 %ux%u",(unsigned)hr,(unsigned long long)sequence,width,height);return hr;}
     return S_OK;
    }
   }
   hr=DevIo(d,GPU_IOCTL_DECODE_INPUT,A830_VDEC_OP_INPUT,pktData,pktBytes);
   QueryPerformanceCounter(&tIn);
   if(FAILED(hr)){umd_diag("DECODE_INPUT fail hr=0x%08X inBytes=%u seq=%llu",(unsigned)hr,(unsigned)(pktBytes-sizeof(GPU_DECODE_INPUT)),(unsigned long long)sequence);return hr;}
   if(session && completeWaitSupported) {
    hr=EscapeIo(d,A830_VDEC_OP_COMPLETE_WAIT,nullptr,0,&outFrame,sizeof(outFrame));
    if(hr==E_INVALIDARG || hr==HRESULT_FROM_NT(0xC000000Du)) {
     completeWaitSupported=false;
    } else {
     QueryPerformanceCounter(&tDone);
     if(FAILED(hr)){umd_diag("DecodeCompleteWait fail hr=0x%08X seq=%llu codec=7 %ux%u",(unsigned)hr,(unsigned long long)sequence,width,height);return hr;}
     return S_OK;
    }
   }
   LARGE_INTEGER qpc{};
   ULONGLONG deadline=GetTickCount64()+10000;
   do {
    hr=DevIo(d,GPU_IOCTL_DECODE_COMPLETE,A830_VDEC_OP_COMPLETE,nullptr,0,&outFrame,sizeof(outFrame));
    if(hr!=HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))break;
    QueryPerformanceCounter(&qpc);
    if(qpf.QuadPart && (qpc.QuadPart-tIn.QuadPart)*1000<qpf.QuadPart*4)SwitchToThread();
    else Sleep(1);
   }while(GetTickCount64()<deadline);
   QueryPerformanceCounter(&tDone);
   if(hr==HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS)){umd_diag("DecodeComplete TIMEOUT seq=%llu codec=7 %ux%u inBytes=%u",(unsigned long long)sequence,width,height,(unsigned)(pktBytes-sizeof(GPU_DECODE_INPUT)));return HRESULT_FROM_WIN32(ERROR_TIMEOUT);}
   if(FAILED(hr)){umd_diag("DecodeComplete fail hr=0x%08X seq=%llu",(unsigned)hr,(unsigned long long)sequence);return hr;}
   return S_OK;
  };
  UINT bytes=width*height*3/2*(config.BitDepth==10?2:1);GPU_DECODE_OUTPUT frame{};
  HRESULT hr=runPass(input.data(),(DWORD)input.size(),frame);
  if(FAILED(hr))return hr;
  if(frame.Bytes==0 && emitHiddenShow && av1HiddenSlot<8) {
   std::vector<uint8_t> showBuf(sizeof(GPU_DECODE_INPUT));
   Av1Stream::WriteShowExisting(showBuf,av1HiddenSlot);
   auto *sh=(GPU_DECODE_INPUT *)showBuf.data();sh->Time=++sequence;sh->Bytes=(UINT)(showBuf.size()-sizeof(*sh));sh->Reserved=0;
   frame={};
   hr=runPass(showBuf.data(),(DWORD)showBuf.size(),frame);
   if(FAILED(hr))return hr;
   if(sequence<=30)umd_diag("AV1 hidden show_existing OK seq=%llu slot=%u outBytes=%u",(unsigned long long)sequence,av1HiddenSlot,frame.Bytes);
  }
  /* A DPB-only refresh has no display surface to publish. */
  if(!frame.Bytes) {
   if(!updateDirty)return S_OK;
   return HRESULT_FROM_WIN32(ERROR_NO_DATA);
  }
  if(frame.Time!=sequence || frame.Bytes!=bytes || frame.Width!=width || frame.Height!=height || frame.BitDepth!=config.BitDepth){umd_diag("DecodeComplete mismatch t=%llu/%llu b=%u/%u %ux%u/%ux%u bd=%u/%u",(unsigned long long)frame.Time,(unsigned long long)sequence,frame.Bytes,bytes,frame.Width,frame.Height,width,height,frame.BitDepth,config.BitDepth);return E_FAIL;}
  if(sequence<=35 || (sequence%30)==0){double inv=qpf.QuadPart?1000.0/qpf.QuadPart:0.0;umd_diag("Iris HW Frame #%llu codec=7 %ux%u sub=%u exact=%d OK total=%.2fms (surf=%.2f in=%.2f wait=%.2f)",(unsigned long long)sequence,width,height,subIdx,exactRefresh,(tDone.QuadPart-tStart.QuadPart)*inv,(tSurf.QuadPart-tStart.QuadPart)*inv,(tIn.QuadPart-tSurf.QuadPart)*inv,(tDone.QuadPart-tIn.QuadPart)*inv);}
  if(updateDirty) {
   MarkDecodedSurfaceDirty(d,r,subIdx);
   return d->failure;
  }
  return S_OK;
 }
 HRESULT FlushAv1Pending(Device *d,bool discard,const DXVA_PicParams_AV1 *nextPic=nullptr) {
  if(!av1Pending.valid)return S_OK;
  Av1Pending p=std::move(av1Pending);
  av1Pending.valid=false;
  av1Pending.resource=nullptr;
  if(p.resource)SyncResourceLink(d,p.resource);
  if(discard || !p.resource)return S_OK;
  if(nextPic && nextPic->width==p.pic.width && nextPic->height==p.pic.height && nextPic->bitdepth==p.pic.bitdepth) {
   int exactRefresh=(int)Av1Stream::ComputeExactRefresh(av1State,p.pic,*nextPic);
   /* 非 KEY 隐藏帧直接以 show_frame=1 单次解码同时输出线性 NV12 并更新精确 DPB 槽位，
      彻底消除 46% 隐藏帧的二次 WriteShowExisting（每帧直省 ~10ms） */
   bool forceShow=(!p.pic.format.show_frame && p.pic.format.frame_type!=0);
   bool emitHiddenShow=(!p.pic.format.show_frame && p.pic.format.frame_type==0);
   return SubmitAv1One(d,p.resource,p.sub,p.pic,p.ctrl.data(),p.ctrl.size(),p.bs.data(),p.bs.size(),exactRefresh,forceShow,false,emitHiddenShow,true);
  }
  /* 提前刷新（如 VPBlt/SRV/Map 在下一帧到达前读取本帧）：
     非 KEY 帧以 refresh=0 立即产出像素而不污染 Iris DPB，再暂存至 av1LastShow1 等下一帧补刷精确槽位 */
  bool forceShow=(p.pic.format.frame_type!=0);
  bool emitHiddenShow=(p.pic.format.frame_type==0 && !p.pic.format.show_frame);
  int refresh=(p.pic.format.frame_type==0)?-1:0;
  HRESULT hr=SubmitAv1One(d,p.resource,p.sub,p.pic,p.ctrl.data(),p.ctrl.size(),p.bs.data(),p.bs.size(),refresh,forceShow,false,emitHiddenShow,true);
  if(SUCCEEDED(hr) && refresh==0) {
   av1LastShow1=std::move(p);
   av1LastShow1.valid=true;
   av1LastShow1.resource=nullptr;
   av1LastShow1.sub=0;
  }
  return hr;
 }
 HRESULT Frame(Device *d) {
  if(!target || !hasPicture || bitstream.empty() || control.empty())return E_INVALIDARG;
  UINT codec=Codec(desc.Guid),width=desc.SampleWidth,height=desc.SampleHeight;
  if(codec==3){
   if((!hasMatrix && picture.scaling_list_enabled_flag) || (picture.bit_depth_luma_minus8==2)!=(desc.OutputFormat==DXGI_FORMAT_P010) || picture.log2_min_luma_coding_block_size_minus3>3)return E_INVALIDARG;
   width=std::min(width,(UINT)picture.PicWidthInMinCbsY<<(picture.log2_min_luma_coding_block_size_minus3+3));height=std::min(height,(UINT)picture.PicHeightInMinCbsY<<(picture.log2_min_luma_coding_block_size_minus3+3));
  }else if(codec==5){
   if(vp9.BitDepthMinus8Luma!=(desc.OutputFormat==DXGI_FORMAT_P010?2:0) || vp9.BitDepthMinus8Chroma!=vp9.BitDepthMinus8Luma || vp9.profile!=(desc.OutputFormat==DXGI_FORMAT_P010?2:0) || !vp9.subsampling_x || !vp9.subsampling_y){
    umd_diag("VP9 bad hdr bdL=%u bdC=%u prof=%u sub=%u,%u fmt=%u",vp9.BitDepthMinus8Luma,vp9.BitDepthMinus8Chroma,vp9.profile,vp9.subsampling_x,vp9.subsampling_y,(unsigned)desc.OutputFormat);return E_INVALIDARG;
   }
   if(vp9.width<64 || vp9.height<64 || vp9.width>target->resource->width || vp9.height>target->resource->height){
    umd_diag("VP9 bad dim %ux%u vs res %ux%u desc %ux%u",vp9.width,vp9.height,target->resource->width,target->resource->height,desc.SampleWidth,desc.SampleHeight);return E_INVALIDARG;
   }
   width=vp9.width;height=vp9.height;
  }else if(codec==7){
   UINT expectBd=desc.OutputFormat==DXGI_FORMAT_P010?10:8;
   if(av1.bitdepth!=expectBd || av1.seq_profile!=0 || av1.width<64 || av1.height<64 || av1.width>target->resource->width || av1.height>target->resource->height){
    umd_diag("AV1 bad hdr bd=%u/%u prof=%u dim=%ux%u res=%ux%u",av1.bitdepth,expectBd,av1.seq_profile,av1.width,av1.height,target->resource->width,target->resource->height);return E_INVALIDARG;
   }
   if(av1Pending.valid) {
    HRESULT hr=FlushAv1Pending(d,false,&av1);
    if(FAILED(hr))return hr;
   }
   if(av1LastShow1.valid) {
    Av1Pending prevShow=std::move(av1LastShow1);
    av1LastShow1.valid=false;
    if(av1.format.frame_type!=0 && av1.width==prevShow.pic.width && av1.height==prevShow.pic.height && av1.bitdepth==prevShow.pic.bitdepth) {
     uint8_t exactRefresh=Av1Stream::ComputeExactRefresh(av1State,prevShow.pic,av1);
     if(exactRefresh!=0) {
      HRESULT hr=SubmitAv1One(d,target->resource,target->sub,prevShow.pic,prevShow.ctrl.data(),prevShow.ctrl.size(),prevShow.bs.data(),prevShow.bs.size(),(int)exactRefresh,false,true,false,false);
      if(FAILED(hr))return hr;
     }
    }
   }
   bool implicitAll=(av1.format.frame_type==3) || (av1.format.frame_type==0 && av1.format.show_frame!=0);
   if(implicitAll) {
    return SubmitAv1One(d,target->resource,target->sub,av1,control.data(),control.size(),bitstream.data(),bitstream.size(),0xFF,false,false,false,true);
   }
   /* show=0 与 show=1 统一延迟 1 帧提交：下一帧到达时由 RefFrameMapTextureIndex 差分
      得到 100% 精确 refresh_frame_flags，单次硬件解码即可同时输出像素与更新 DPB，彻底杜绝槽位漂移 */
   av1Pending.valid=true;
   av1Pending.resource=target->resource;
   av1Pending.sub=target->sub;
   av1Pending.pic=av1;
   av1Pending.ctrl=control;
   av1Pending.bs=bitstream;
   SyncResourceLink(d,target->resource);
   /* 外部共享表面可能被另一 D3D11 Device 直接读取（无法命中本设备 pending_vdec），若为显示帧立即产出像素 */
   if(target->resource->storage.external && av1.format.show_frame!=0) {
    return FlushAv1Pending(d,false,nullptr);
   }
   return S_OK;
  }
  UINT bitDepth=desc.OutputFormat==DXGI_FORMAT_P010?10:8;
  if(opened && (config.Width!=width || config.Height!=height || config.BitDepth!=bitDepth)){
   DevIo(d,GPU_IOCTL_VIDEO_CLOSE,A830_VDEC_OP_CLOSE);
   opened=false;
   if(codec==7)av1State.Reset();
  }
  input.resize(sizeof(GPU_DECODE_INPUT));
  bool vp9Hidden=false;UINT vp9Prof=0,vp9Slot=0;
  uint8_t av1HiddenSlot=0xFF;
  if(codec==7){
   if(!Av1Stream::Append(input,av1State,av1,control.data(),control.size(),bitstream.data(),bitstream.size(),av1HiddenSlot)){
    umd_diag("AV1 Append fail %ux%u tiles=%ux%u ctrl=%zu bs=%zu ft=%u show=%u",width,height,av1.tiles.cols,av1.tiles.rows,control.size(),bitstream.size(),av1.format.frame_type,av1.format.show_frame);
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
   }
  }else{
   if(control.size()%sizeof(DXVA_Slice_H264_Short)){umd_diag("Bad slice ctrl size=%zu codec=%u",control.size(),codec);return E_INVALIDARG;}
   for(size_t i=0;i<control.size()/sizeof(DXVA_Slice_H264_Short);i++){
    DXVA_Slice_H264_Short slice{};memcpy(&slice,control.data()+i*sizeof(slice),sizeof(slice));
    if(slice.wBadSliceChopping || slice.BSNALunitDataLocation>bitstream.size() || !slice.SliceBytesInBuffer || slice.SliceBytesInBuffer>bitstream.size()-slice.BSNALunitDataLocation){umd_diag("Bad slice[%zu] chop=%u off=%u sz=%u bs=%zu",i,slice.wBadSliceChopping,slice.BSNALunitDataLocation,slice.SliceBytesInBuffer,bitstream.size());return E_INVALIDARG;}
    const uint8_t *data=bitstream.data()+slice.BSNALunitDataLocation;size_t bytes=slice.SliceBytesInBuffer;
    if(codec==5){input.insert(input.end(),data,data+bytes);continue;}
    if(bytes>=4 && !data[0] && !data[1] && !data[2] && data[3]==1){data+=4;bytes-=4;}
    else if(bytes>=3 && !data[0] && !data[1] && data[2]==1){data+=3;bytes-=3;}
    else return E_INVALIDARG;
    bool valid=codec==1?H264Stream::Append(input,avc,avcMatrix,data,bytes,width,height,i==0):HevcStream::Append(input,picture,matrix,data,bytes,width,height,i==0);
    if(!valid)return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
   }
   if(codec==5 && !vp9.show_frame && input.size()>sizeof(GPU_DECODE_INPUT)) {
    vp9Hidden=Vp9ParseHiddenRefreshSlot(input.data()+sizeof(GPU_DECODE_INPUT),input.size()-sizeof(GPU_DECODE_INPUT),vp9Prof,vp9Slot);
   }
  }
  if(!opened){config={};config.Width=width;config.Height=height;config.Codec=codec;config.BitDepth=desc.OutputFormat==DXGI_FORMAT_P010?10:8;config.Flags=(codec==7?0u:GPU_DECODE_ORDER)|GPU_DECODE_SURFACES;
   HRESULT hr=DevIo(d,GPU_IOCTL_DECODE_OPEN,A830_VDEC_OP_OPEN,&config,sizeof(config));umd_diag("Iris DECODE_OPEN codec=%u %ux%u bd=%u esc=%u hr=0x%08X",codec,width,height,config.BitDepth,session,(unsigned)hr);if(FAILED(hr))return hr;opened=true;
  }
  Resource *r=target->resource;Storage &storage=r->storage;
  GPU_DECODE_SURFACE surface{};
  {
   ApiLock lk(d);
   if(!storage.address || !(r->bind&D3D11_DDI_BIND_DECODER)){umd_diag("Decode Frame bad target addr=%llu bind=0x%X",(unsigned long long)storage.address,r->bind);return DXGI_ERROR_UNSUPPORTED;}
   VkImageSubresource sub{VK_IMAGE_ASPECT_PLANE_0_BIT,target->sub%r->levels,target->sub/r->levels};
   VkSubresourceLayout y{},uv{};d->vk.GetImageSubresourceLayout(d->device,storage.image,&sub,&y);
   sub.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;d->vk.GetImageSubresourceLayout(d->device,storage.image,&sub,&uv);
   UINT h_align=planar_linear_height_align(r,storage.external);
   UINT lines=(r->height+h_align-1u)&~(h_align-1u);
   if(!y.rowPitch || y.rowPitch!=uv.rowPitch || uv.size<y.rowPitch*lines/2 || y.rowPitch>UINT_MAX){umd_diag("Decode Frame bad layout yoff=%llu ypitch=%llu uvoff=%llu uvpitch=%llu uvsz=%llu sub=%u",(unsigned long long)y.offset,(unsigned long long)y.rowPitch,(unsigned long long)uv.offset,(unsigned long long)uv.rowPitch,(unsigned long long)uv.size,target->sub);return DXGI_ERROR_UNSUPPORTED;}
   uint64_t size=y.rowPitch*(lines+lines/2);
   if(size>UINT_MAX)return E_OUTOFMEMORY;
   surface={storage.address,y.offset,uv.offset,(UINT)size,(UINT)y.rowPitch,lines,0};
   storage.no_sub_ro_fast=true;
   AccessState *state=storage.subresources.empty()?nullptr:&storage.subresources[target->sub];
   if(!(state?state->initialized:storage.initialized))access(d,storage,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT,false,0,1,target->sub,1);
   if(!wait_for(d,state?state->used:storage.used,true))return device_error(d);
  }
  LARGE_INTEGER qpf{},tStart{},tSurf{},tIn{},tDone{};QueryPerformanceFrequency(&qpf);
  auto runPass=[&](const void *pktData,DWORD pktBytes,GPU_DECODE_OUTPUT &outFrame)->HRESULT {
   QueryPerformanceCounter(&tStart);
   HRESULT hr=DevIo(d,GPU_IOCTL_DECODE_SURFACE,A830_VDEC_OP_SURFACE,&surface,sizeof(surface));
   QueryPerformanceCounter(&tSurf);
   if(FAILED(hr)){umd_diag("DECODE_SURFACE fail hr=0x%08X addr=0x%llX yoff=%llu uvoff=%llu sz=%u pitch=%u lines=%u sub=%u",(unsigned)hr,(unsigned long long)surface.Address,(unsigned long long)surface.Offset,(unsigned long long)surface.ChromaOffset,surface.Size,surface.Pitch,surface.Scanlines,target->sub);return hr;}
   if(session && inputWaitSupported) {
    hr=EscapeIo(d,A830_VDEC_OP_INPUT_WAIT,pktData,pktBytes,&outFrame,sizeof(outFrame));
    if(hr==E_INVALIDARG || hr==HRESULT_FROM_NT(0xC000000Du)) {
     inputWaitSupported=false;
    } else {
     QueryPerformanceCounter(&tDone);tIn=tDone;
     if(FAILED(hr)){umd_diag("DecodeInputWait fail hr=0x%08X seq=%llu codec=%u %ux%u",(unsigned)hr,(unsigned long long)sequence,codec,width,height);return hr;}
     return S_OK;
    }
   }
   hr=DevIo(d,GPU_IOCTL_DECODE_INPUT,A830_VDEC_OP_INPUT,pktData,pktBytes);
   QueryPerformanceCounter(&tIn);
   if(FAILED(hr)){umd_diag("DECODE_INPUT fail hr=0x%08X inBytes=%u seq=%llu",(unsigned)hr,(unsigned)(pktBytes-sizeof(GPU_DECODE_INPUT)),(unsigned long long)sequence);return hr;}
   if(session && completeWaitSupported) {
    hr=EscapeIo(d,A830_VDEC_OP_COMPLETE_WAIT,nullptr,0,&outFrame,sizeof(outFrame));
    if(hr==E_INVALIDARG || hr==HRESULT_FROM_NT(0xC000000Du)) {
     completeWaitSupported=false;
    } else {
     QueryPerformanceCounter(&tDone);
     if(FAILED(hr)){umd_diag("DecodeCompleteWait fail hr=0x%08X seq=%llu codec=%u %ux%u",(unsigned)hr,(unsigned long long)sequence,codec,width,height);return hr;}
     return S_OK;
    }
   }
   LARGE_INTEGER qpc{};
   ULONGLONG deadline=GetTickCount64()+10000;
   do {
    hr=DevIo(d,GPU_IOCTL_DECODE_COMPLETE,A830_VDEC_OP_COMPLETE,nullptr,0,&outFrame,sizeof(outFrame));
    if(hr!=HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))break;
    QueryPerformanceCounter(&qpc);
    if(qpf.QuadPart && (qpc.QuadPart-tIn.QuadPart)*1000<qpf.QuadPart*4)SwitchToThread();
    else Sleep(1);
   }while(GetTickCount64()<deadline);
   QueryPerformanceCounter(&tDone);
   if(hr==HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS)){umd_diag("DecodeComplete TIMEOUT seq=%llu codec=%u %ux%u inBytes=%u",(unsigned long long)sequence,codec,width,height,(unsigned)(pktBytes-sizeof(GPU_DECODE_INPUT)));return HRESULT_FROM_WIN32(ERROR_TIMEOUT);}
   if(FAILED(hr)){umd_diag("DecodeComplete fail hr=0x%08X seq=%llu",(unsigned)hr,(unsigned long long)sequence);return hr;}
   return S_OK;
  };
  auto *header=(GPU_DECODE_INPUT *)input.data();header->Time=++sequence;header->Bytes=(UINT)input.size()-sizeof(*header);
  UINT bytes=width*height*3/2*(config.BitDepth==10?2:1);GPU_DECODE_OUTPUT frame{};
  HRESULT hr=runPass(input.data(),(DWORD)input.size(),frame);
  if(FAILED(hr))return hr;
  if(frame.Bytes==0) {
   if(codec==5 && vp9Hidden) {
    struct { GPU_DECODE_INPUT hdr; uint8_t data[2]; } showPkt{};
    size_t showLen=1;
    if(vp9Prof==0)showPkt.data[0]=(uint8_t)(0x88u|(vp9Slot&7u));
    else if(vp9Prof==1)showPkt.data[0]=(uint8_t)(0xA8u|(vp9Slot&7u));
    else if(vp9Prof==2)showPkt.data[0]=(uint8_t)(0x98u|(vp9Slot&7u));
    else {showPkt.data[0]=(uint8_t)(0xB4u|((vp9Slot>>1)&3u));showPkt.data[1]=(uint8_t)((vp9Slot&1u)<<7);showLen=2;}
    showPkt.hdr.Time=++sequence;showPkt.hdr.Bytes=(UINT)showLen;showPkt.hdr.Reserved=0;
    frame={};
    hr=runPass(&showPkt,(DWORD)(sizeof(GPU_DECODE_INPUT)+showLen),frame);
    if(FAILED(hr))return hr;
    if(sequence<=30)umd_diag("VP9 AltRef show_existing OK seq=%llu prof=%u slot=%u outBytes=%u",(unsigned long long)sequence,vp9Prof,vp9Slot,frame.Bytes);
   } else if(codec==7 && av1HiddenSlot<8) {
    std::vector<uint8_t> showBuf(sizeof(GPU_DECODE_INPUT));
    Av1Stream::WriteShowExisting(showBuf,av1HiddenSlot);
    auto *sh=(GPU_DECODE_INPUT *)showBuf.data();sh->Time=++sequence;sh->Bytes=(UINT)(showBuf.size()-sizeof(*sh));sh->Reserved=0;
    frame={};
    hr=runPass(showBuf.data(),(DWORD)showBuf.size(),frame);
    if(FAILED(hr))return hr;
    if(sequence<=30)umd_diag("AV1 hidden show_existing OK seq=%llu slot=%u outBytes=%u",(unsigned long long)sequence,av1HiddenSlot,frame.Bytes);
   } else {
    if(sequence<=30)umd_diag("Iris hidden/empty frame seq=%llu codec=%u show=%u",(unsigned long long)sequence,codec,codec==5?(unsigned)vp9.show_frame:codec==7?(unsigned)av1.format.show_frame:1u);
   }
  }
  /* A hidden VP9 frame without a show-existing request may be reference-only. */
  if(!frame.Bytes) {
   if(codec==5 && !vp9.show_frame && !vp9Hidden)return S_OK;
   return HRESULT_FROM_WIN32(ERROR_NO_DATA);
  }
  if(frame.Time!=sequence || frame.Bytes!=bytes || frame.Width!=width || frame.Height!=height || frame.BitDepth!=config.BitDepth){umd_diag("DecodeComplete mismatch t=%llu/%llu b=%u/%u %ux%u/%ux%u bd=%u/%u",(unsigned long long)frame.Time,(unsigned long long)sequence,frame.Bytes,bytes,frame.Width,frame.Height,width,height,frame.BitDepth,config.BitDepth);return E_FAIL;}
  if(sequence<=35 || (sequence%30)==0){double inv=qpf.QuadPart?1000.0/qpf.QuadPart:0.0;umd_diag("Iris HW Frame #%llu codec=%u %ux%u sub=%u OK total=%.2fms (surf=%.2f in=%.2f wait=%.2f)",(unsigned long long)sequence,codec,width,height,target->sub,(tDone.QuadPart-tStart.QuadPart)*inv,(tSurf.QuadPart-tStart.QuadPart)*inv,(tIn.QuadPart-tSurf.QuadPart)*inv,(tDone.QuadPart-tIn.QuadPart)*inv);}
  {
   ApiLock lk(d);
   AccessState *state=storage.subresources.empty()?nullptr:&storage.subresources[target->sub];
   if(state)*state={VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT,0,true};
   else {storage.stages=VK_PIPELINE_STAGE_HOST_BIT;storage.access=VK_ACCESS_HOST_WRITE_BIT;storage.used=0;storage.initialized=true;}
   storage.sub_ro_uniform=false;storage.sub_all_init=false;storage.sub_any_write=true;storage.sub_ro_stages=0;storage.sub_ro_access=0;
   if(target->sub<64)storage.dirty_mask|=(1ull<<target->sub);
   return d->failure;
  }
 }
};
static void APIENTRY ProfileCount(D3D10DDI_HDEVICE,UINT *count){*count=(UINT)std::size(Profiles);}
static void APIENTRY Profile(D3D10DDI_HDEVICE h,UINT index,GUID *guid){if(index>=std::size(Profiles)){*guid={};error(dev(h),E_INVALIDARG);return;}*guid=Profiles[index].guid;}
static void APIENTRY Format(D3D10DDI_HDEVICE,const GUID *guid,DXGI_FORMAT format,BOOL *supported){*supported=guid && Supported(*guid,format);}
static void APIENTRY ConfigCount(D3D10DDI_HDEVICE,const D3D11_1DDI_VIDEO_DECODER_DESC *p,UINT *count){*count=p && Supported(*p)?1:0;}
static void APIENTRY Config(D3D10DDI_HDEVICE h,const D3D11_1DDI_VIDEO_DECODER_DESC *p,UINT index,D3D11_1DDI_VIDEO_DECODER_CONFIG *out){*out={};if(!p || !Supported(*p) || index){error(dev(h),E_INVALIDARG);return;}out->guidConfigBitstreamEncryption=out->guidConfigMBcontrolEncryption=out->guidConfigResidDiffEncryption=NoEncrypt;UINT c=Codec(p->Guid);out->ConfigBitstreamRaw=c==1?2:1;uint64_t area=(uint64_t)p->SampleWidth*p->SampleHeight;USHORT base=(USHORT)(area<=35651584/4?16:area<=35651584/2?12:area<=35651584*3/4?8:6);out->ConfigMinRenderTargetBuffCount=((c==5 || c==7) && base<10)?10:base;}
static void APIENTRY BufferCount(D3D10DDI_HDEVICE,const D3D11_1DDI_VIDEO_DECODER_DESC *p,UINT *count){UINT c=p && Supported(*p)?Codec(p->Guid):0;*count=c?((c==5 || c==7)?3:4):0;}
static void APIENTRY BufferInfo(D3D10DDI_HDEVICE h,const D3D11_1DDI_VIDEO_DECODER_DESC *p,UINT index,D3D11_1DDI_VIDEO_DECODER_BUFFER_INFO *out){
 *out={};if(!p || !Supported(*p) || index>=4){error(dev(h),E_INVALIDARG);return;}
 static const D3D11_1DDI_VIDEO_DECODER_BUFFER_TYPE types[]={D3D11_1DDI_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS,D3D11_1DDI_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX,D3D11_1DDI_VIDEO_DECODER_BUFFER_SLICE_CONTROL,D3D11_1DDI_VIDEO_DECODER_BUFFER_BITSTREAM};
 const UINT sizes[]={PictureSize(p->Guid),MatrixSize(p->Guid),1024*1024,32*1024*1024};
 UINT c=Codec(p->Guid);
 if(c==5 || c==7){if(index==3){error(dev(h),E_INVALIDARG);return;}if(index)index++;}
 out->Type=types[index];out->Size=sizes[index];out->Usage=D3D10_DDI_USAGE_DYNAMIC;
}
static SIZE_T APIENTRY Size(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEODECODER *){return sizeof(Decoder);}
static HRESULT APIENTRY Create(D3D10DDI_HDEVICE h,const D3D11_1DDIARG_CREATEVIDEODECODER *p,D3D11_1DDI_HDECODE handle,D3D11_1DDI_HRTDECODE){
 if(!p || !Supported(p->Desc) || p->Config.ConfigBitstreamRaw!=(Codec(p->Desc.Guid)==1?2:1) || p->Config.guidConfigBitstreamEncryption!=NoEncrypt || p->Config.guidConfigMBcontrolEncryption!=NoEncrypt || p->Config.guidConfigResidDiffEncryption!=NoEncrypt){umd_diag("VideoDecode::Create REJECT codec=%u %ux%u fmt=%u raw=%u",p?Codec(p->Desc.Guid):0u,p?p->Desc.SampleWidth:0u,p?p->Desc.SampleHeight:0u,p?(unsigned)p->Desc.OutputFormat:0u,p?p->Config.ConfigBitstreamRaw:0u);return E_INVALIDARG;}
 Device *d=dev(h);
 auto *decoder=new(handle.pDrvPrivate) Decoder{};decoder->desc=p->Desc;decoder->owner=d;
 ULONG sid=0;
 HRESULT escHr=decoder->EscapeIo(d,A830_VDEC_OP_CREATE,nullptr,0,nullptr,0,&sid);
 if(SUCCEEDED(escHr) && sid) {
  decoder->session=sid;
  umd_diag("VideoDecode::Create OK (Escape sid=%u) codec=%u %ux%u fmt=%u",sid,Codec(p->Desc.Guid),p->Desc.SampleWidth,p->Desc.SampleHeight,(unsigned)p->Desc.OutputFormat);
  return S_OK;
 }
 decoder->gpu=CreateFileW(L"\\\\.\\QcomGpu",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
 if(decoder->gpu==INVALID_HANDLE_VALUE){HRESULT hr=HRESULT_FROM_WIN32(GetLastError());umd_diag("VideoDecode::Create FAIL esc=0x%08X file=0x%08X",(unsigned)escHr,(unsigned)hr);decoder->~Decoder();return hr;}
 umd_diag("VideoDecode::Create OK (File) codec=%u %ux%u fmt=%u",Codec(p->Desc.Guid),p->Desc.SampleWidth,p->Desc.SampleHeight,(unsigned)p->Desc.OutputFormat);return S_OK;
}
static void APIENTRY Destroy(D3D10DDI_HDEVICE,D3D11_1DDI_HDECODE h){auto *dec=object<Decoder>(h);umd_diag("VideoDecode::Destroy sid=%u codec=%u seq=%llu",dec->session,Codec(dec->desc.Guid),(unsigned long long)dec->sequence);dec->~Decoder();}
static SIZE_T APIENTRY ViewSize(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEODECODEROUTPUTVIEW *){return sizeof(Output);}
static HRESULT APIENTRY ViewCreate(D3D10DDI_HDEVICE,const D3D11_1DDIARG_CREATEVIDEODECODEROUTPUTVIEW *p,D3D11_1DDI_HVIDEODECODEROUTPUTVIEW handle,D3D11_1DDI_HRTVIDEODECODEROUTPUTVIEW){
 Resource *r=res(p->hDrvResource);if(!r || !Supported(p->DecodeProfile,r->format) || p->MipSlice>=r->levels || p->FirstArraySlice>=r->layers || p->ArraySize!=1){umd_diag("ViewCreate fail codec=%u fmt=%u mip=%u/%u slice=%u/%u arr=%u",Codec(p->DecodeProfile),r?(unsigned)r->format:0u,p->MipSlice,r?r->levels:0u,p->FirstArraySlice,r?r->layers:0u,p->ArraySize);return E_INVALIDARG;}
 if(p->FirstArraySlice<3 || p->FirstArraySlice+1==r->layers)umd_diag("ViewCreate OK codec=%u %ux%u fmt=%u slice=%u/%u",Codec(p->DecodeProfile),r->width,r->height,(unsigned)r->format,p->FirstArraySlice,r->layers);
 new(handle.pDrvPrivate) Output{r,p->MipSlice+p->FirstArraySlice*r->levels,p->DecodeProfile};return S_OK;
}
static void APIENTRY ViewDestroy(D3D10DDI_HDEVICE,D3D11_1DDI_HVIDEODECODEROUTPUTVIEW h){object<Output>(h)->~Output();}
void Clear(Device *d,void *handle,const FLOAT *color,const D3D10_DDI_RECT *rects,UINT count){
 ApiLock lk(d);
 auto *view=(Output *)handle;if(!view || !view->resource)return;Resource *r=view->resource;
 bool ten=r->format==DXGI_FORMAT_P010;uint16_t value[3];
 // Video view colors are unsigned integers, including NV12 and P010 (ClearView DDI).
 for(UINT i=0;i<3;i++)value[i]=(uint16_t)(color[i]>0?std::min(color[i],ten?65535.0f:255.0f):0);
 try{for(UINT i=0;i<(count?count:1);i++){
  RECT rect=count?rects[i]:RECT{0,0,(LONG)r->width,(LONG)r->height};
  LONG left=std::max(0L,rect.left),top=std::max(0L,rect.top),right=std::min((LONG)r->width,rect.right),bottom=std::min((LONG)r->height,rect.bottom);
  if(right<=left || bottom<=top)continue;
  if((left|top|right|bottom)&1){error(d,E_INVALIDARG);return;}
  D3D10_DDI_BOX box={left,top,0,right,bottom,1};
  image_upload(d,r,view->sub,&box,nullptr,0,0,value);
  if(FAILED(d->failure))return;
 }}catch(const std::bad_alloc &){error(d,E_OUTOFMEMORY);}
}
static HRESULT APIENTRY Begin(D3D10DDI_HDEVICE h,D3D11_1DDI_HDECODE dh,const D3D11_1DDIARG_VIDEODECODERBEGINFRAME *p){
 auto *decoder=object<Decoder>(dh);auto *target=p?object<Output>(p->hOutputView):nullptr;
 if(decoder->target || !target || p->ContentKeySize || target->profile!=decoder->desc.Guid || target->resource->width<decoder->desc.SampleWidth || target->resource->height<decoder->desc.SampleHeight){umd_diag("Begin fail codec=%u active=%u key=%u res=%ux%u desc=%ux%u",Codec(decoder->desc.Guid),decoder->target?1u:0u,p?p->ContentKeySize:0u,target?target->resource->width:0u,target?target->resource->height:0u,decoder->desc.SampleWidth,decoder->desc.SampleHeight);return E_INVALIDARG;}
 if(target->resource->pending_vdec && target->resource->pending_vdec!=decoder)vdec_flush_pending(dev(h),target->resource,target->resource->levels?target->sub/target->resource->levels:target->sub,1,false);
 if(decoder->sequence<12)umd_diag("Begin OK codec=%u seq=%llu sub=%u",Codec(decoder->desc.Guid),(unsigned long long)decoder->sequence,target->sub);
 decoder->target=target;decoder->hasPicture=false;if(Codec(decoder->desc.Guid)==1)memset(&decoder->avcMatrix,16,sizeof(decoder->avcMatrix));decoder->bitstream.clear();decoder->control.clear();return S_OK;
}
static HRESULT APIENTRY Submit(D3D10DDI_HDEVICE h,D3D11_1DDI_HDECODE decoderHandle,UINT count,const D3D11_1DDI_VIDEO_DECODER_BUFFER_DESC *buffers){
 Device *d=dev(h);ApiLock lk(d);auto *decoder=object<Decoder>(decoderHandle);if(!decoder->target || !count || !buffers){umd_diag("Submit bad args tgt=%u cnt=%u",decoder->target?1u:0u,count);return E_INVALIDARG;}
 try{for(UINT i=0;i<count;i++){
  const auto &p=buffers[i];Resource *r=res(p.hResource);
  if(!r || !r->storage.buffer || !r->storage.map || p.DataOffset>r->width || !p.DataSize || p.DataSize>r->width-p.DataOffset || p.IVSize || p.PartialEncryption){umd_diag("Submit bad buf[%u] type=%u off=%u sz=%u w=%u iv=%u enc=%u",i,(unsigned)p.BufferType,p.DataOffset,p.DataSize,r?r->width:0u,p.IVSize,p.PartialEncryption);return E_INVALIDARG;}
  if(!wait_for(d,r->storage.used,true) || !sync_memory(d,r->storage,true,p.DataOffset,p.DataSize))return device_error(d);
  const auto *data=(const uint8_t *)r->storage.map+p.DataOffset;
  if(p.BufferType==D3D11_1DDI_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS){UINT expect=PictureSize(decoder->desc.Guid);if(p.DataSize<expect){umd_diag("Submit bad pic sz=%u expect=%u codec=%u",p.DataSize,expect,Codec(decoder->desc.Guid));return E_INVALIDARG;}memcpy(&decoder->picture,data,expect);decoder->hasPicture=true;}
  else if(p.BufferType==D3D11_1DDI_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX){UINT expect=MatrixSize(decoder->desc.Guid);if(p.DataSize<expect){umd_diag("Submit bad qm sz=%u expect=%u",p.DataSize,expect);return E_INVALIDARG;}memcpy(&decoder->matrix,data,expect);decoder->hasMatrix=true;}
  else {auto *out=p.BufferType==D3D11_1DDI_VIDEO_DECODER_BUFFER_BITSTREAM?&decoder->bitstream:p.BufferType==D3D11_1DDI_VIDEO_DECODER_BUFFER_SLICE_CONTROL?&decoder->control:nullptr;if(!out || p.DataSize>33554432-out->size()){umd_diag("Submit bad stream type=%u sz=%u cur=%zu",(unsigned)p.BufferType,p.DataSize,out?out->size():(size_t)0);return E_INVALIDARG;}out->insert(out->end(),data,data+p.DataSize);}
 }return S_OK;}catch(const std::bad_alloc &){return E_OUTOFMEMORY;}
}
static void APIENTRY End(D3D10DDI_HDEVICE h,D3D11_1DDI_HDECODE handle){
 auto *decoder=object<Decoder>(handle);HRESULT hr=E_FAIL;try{hr=decoder->Frame(dev(h));}catch(const std::bad_alloc &){hr=E_OUTOFMEMORY;}decoder->target=nullptr;
 if(FAILED(hr)){
  umd_diag("End frame fail hr=0x%08X codec=%u %ux%u fmt=%u seq=%llu",(unsigned)hr,Codec(decoder->desc.Guid),decoder->desc.SampleWidth,decoder->desc.SampleHeight,(unsigned)decoder->desc.OutputFormat,(unsigned long long)decoder->sequence);
  ApiLock lk(dev(h));soft_error(dev(h),hr);
 }
}
static void Functions(D3D11_1DDI_VIDEODEVICEFUNCS *f){
 f->pfnGetVideoDecoderProfileCount=ProfileCount;f->pfnGetVideoDecoderProfile=Profile;f->pfnCheckVideoDecoderFormat=Format;f->pfnGetVideoDecoderConfigCount=ConfigCount;f->pfnGetVideoDecoderConfig=Config;
 f->pfnGetVideoDecoderBufferTypeCount=BufferCount;f->pfnGetVideoDecoderBufferInfo=BufferInfo;f->pfnCalcPrivateVideoDecoderSize=Size;f->pfnCreateVideoDecoder=Create;f->pfnDestroyVideoDecoder=Destroy;
 f->pfnVideoDecoderBeginFrame=Begin;f->pfnVideoDecoderSubmitBuffers=Submit;f->pfnVideoDecoderEndFrame=End;f->pfnCalcPrivateVideoDecoderOutputViewSize=ViewSize;f->pfnCreateVideoDecoderOutputView=ViewCreate;f->pfnDestroyVideoDecoderOutputView=ViewDestroy;
}
}
