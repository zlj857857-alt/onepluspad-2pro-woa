#include "umd.h"
#include "rotation.h"
#include "bigcore_sched.h"

void APIENTRY DestroyDevice(D3D10DDI_HDEVICE h){umd_diag("DestroyDevice");Device *d=dev(h);destroy(d);d->~Device();}
template<class T> static void device_functions(T *f) {
#define DDI(slot,name) f->slot=name;
#define DXGI(slot,name)
#include "callbacks.inc"
#undef DXGI
#undef DDI
}
void APIENTRY RelocateDeviceFuncs(D3D10DDI_HDEVICE,D3D10DDI_DEVICEFUNCS *f){device_functions(f);}
void APIENTRY RelocateDeviceFuncs(D3D10DDI_HDEVICE,D3D11_1DDI_DEVICEFUNCS *f){device_functions(f);d3d11_functions(f);}
void APIENTRY RelocateDeviceFuncs(D3D10DDI_HDEVICE,D3DWDDM1_3DDI_DEVICEFUNCS *f){device_functions(f);wddm1_3_functions(f);}
static bool sync_present_forced() {
 static int forced=-1;
 if(forced<0) {
   char v[16]{};
   forced=(GetEnvironmentVariableA("A830_SYNC_PRESENT",v,sizeof(v))>0 && v[0]=='1')?1:0;
 }
 return forced!=0;
}
static bool present_needs_sync(Device *d,Resource *src,Resource *dst) {
 (void)d;
 if(sync_present_forced())return true;
 if(!dst)return false;
 /* 若存在目标表面且不满足 KMD 硬件 CP_MEMCPY 1:1 快速通道条件，则可能回退到 CPU Blt，需等待 GPU 完成 */
 if(src==dst || src->width!=dst->width || src->height!=dst->height)return true;
 if(src->storage.map || dst->storage.map)return true;
 if(pixel_bytes(src->format)!=4 || pixel_bytes(dst->format)!=4)return true;
 if(src->format!=dst->format) {
   auto is_bgra=[](DXGI_FORMAT f){return f==DXGI_FORMAT_B8G8R8A8_UNORM || f==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f==DXGI_FORMAT_B8G8R8X8_UNORM || f==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;};
   if(!(is_bgra(src->format) && is_bgra(dst->format)))return true;
 }
 return false;
}
void process_amortized(Device *d){if(d->amortized && !d->processing){d->processing=true;d->amortized(d->core);d->processing=false;}}
BOOL APIENTRY Flush(D3D10DDI_HDEVICE h,UINT){Device *d=dev(h);ApiLock lk(d);BOOL result=flush(d,sync_present_forced());if(result)process_amortized(d);return result;}
void APIENTRY Flush(D3D10DDI_HDEVICE h){Device *d=dev(h);ApiLock lk(d);if(flush(d,sync_present_forced()))process_amortized(d);}
void APIENTRY CheckFormatSupport(D3D10DDI_HDEVICE h,DXGI_FORMAT f,UINT *caps) {
 *caps=0;VkFormat vk=format(f);if(vk==VK_FORMAT_UNDEFINED){*caps=D3D10_DDI_FORMAT_SUPPORT_NOT_SUPPORTED;return;}
 if(f==DXGI_FORMAT_P010){*caps=D3D11_1DDI_FORMAT_SUPPORT_DECODER_OUTPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT|D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;return;}
 if(f==DXGI_FORMAT_NV12){*caps=D3D11_1DDI_FORMAT_SUPPORT_DECODER_OUTPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT|D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET|D3D11_1DDI_FORMAT_SUPPORT_CAPTURE|D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;return;}
 Device *d=dev(h);VkFormatProperties properties{};d->vk.GetPhysicalDeviceFormatProperties(d->physical,vk,&properties);
 if(aspects(f)!=VK_IMAGE_ASPECT_COLOR_BIT) {
   if(f==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS || f==DXGI_FORMAT_R24_UNORM_X8_TYPELESS) {
     *caps=D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE|D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD|D3D11_1DDI_FORMAT_SUPPORT_SHADER_GATHER;
   } else if(f==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT || f==DXGI_FORMAT_X24_TYPELESS_G8_UINT) {
     *caps=D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE|D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
   } else {
     VkImageFormatProperties ip{};
     if(d->vk.GetPhysicalDeviceImageFormatProperties(d->physical,vk,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,0,&ip)==VK_SUCCESS && (ip.sampleCounts&VK_SAMPLE_COUNT_4_BIT))
       *caps|=D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
   }
   return;
 }
 if(f==DXGI_FORMAT_B8G8R8A8_UNORM || f==DXGI_FORMAT_R8G8B8A8_UNORM)*caps|=D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT|D3D11_1DDI_FORMAT_SUPPORT_CAPTURE;
 else if(f==DXGI_FORMAT_R10G10B10A2_UNORM || f==DXGI_FORMAT_R16G16B16A16_FLOAT)*caps|=D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT|D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT;
 if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)*caps|=D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET;
 if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)*caps|=D3D10_DDI_FORMAT_SUPPORT_BLENDABLE;
 if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)*caps|=D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;
 if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)*caps|=D3D11_1DDI_FORMAT_SUPPORT_SHADER_GATHER;
 if((properties.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) || (properties.bufferFeatures&VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT))*caps|=D3D11_1DDI_FORMAT_SUPPORT_UAV_WRITES;
 if(d->has_logic_op && (properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT))*caps|=D3D11_1DDI_FORMAT_SUPPORT_OUTPUT_MERGER_LOGIC_OP;
 if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) {
   VkImageFormatProperties ip{};
   if(d->vk.GetPhysicalDeviceImageFormatProperties(d->physical,vk,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,0,&ip)==VK_SUCCESS && (ip.sampleCounts&VK_SAMPLE_COUNT_4_BIT)) {
     *caps|=D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;
     if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)*caps|=D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
   }
 }
 if(properties.bufferFeatures&VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)*caps|=D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER;
 if(properties.bufferFeatures&VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT)*caps|=D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
}
void APIENTRY CheckMultisampleQualityLevels(D3D10DDI_HDEVICE h,DXGI_FORMAT f,UINT count,UINT *levels){
 *levels=0;
 if(count!=1 && count!=2 && count!=4 && count!=8)return;
 VkFormat vk=format(f);if(vk==VK_FORMAT_UNDEFINED)return;
 if(count==1){*levels=1;return;}
 if(planar(f) || f==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS || f==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT || f==DXGI_FORMAT_R24_UNORM_X8_TYPELESS || f==DXGI_FORMAT_X24_TYPELESS_G8_UINT)return;
 Device *d=dev(h);VkFormatProperties properties{};d->vk.GetPhysicalDeviceFormatProperties(d->physical,vk,&properties);
 VkImageUsageFlags usage=0;
 if(aspects(f)!=VK_IMAGE_ASPECT_COLOR_BIT) {
   if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
 } else {
   if(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
 }
 if(!usage)return;
 VkImageFormatProperties ip{};
 if(d->vk.GetPhysicalDeviceImageFormatProperties(d->physical,vk,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0,&ip)==VK_SUCCESS && (ip.sampleCounts&VK_SAMPLE_COUNT_4_BIT) && (ip.sampleCounts&(VkSampleCountFlags)count))*levels=1;
}
void APIENTRY CheckMultisampleQualityLevels(D3D10DDI_HDEVICE h,DXGI_FORMAT f,UINT count,UINT flags,UINT *levels) {
 if(flags){*levels=0;return;}
 CheckMultisampleQualityLevels(h,f,count,levels);
}
void APIENTRY SetTextFilterSize(D3D10DDI_HDEVICE,UINT,UINT){}
SIZE_T APIENTRY CalcPrivateDeviceSize(D3D10DDI_HADAPTER,const D3D10DDIARG_CALCPRIVATEDEVICESIZE *){return sizeof(Device);}
HRESULT APIENTRY CreateDevice(D3D10DDI_HADAPTER ha,D3D10DDIARG_CREATEDEVICE *p) {
 umd_diag("CreateDevice iface=0x%X ver=0x%X flags=0x%X",p->Interface,p->Version,p->Flags);
 bool is_11_1=p->Interface==D3D11_1_DDI_INTERFACE_VERSION;
 bool is_1_3=p->Interface==D3DWDDM1_3_DDI_INTERFACE_VERSION;
 if(p->Interface!=D3D10_0_DDI_INTERFACE_VERSION && p->Interface!=D3D10_0_x_DDI_INTERFACE_VERSION && p->Interface!=D3D10_0_7_DDI_INTERFACE_VERSION && !is_11_1 && !is_1_3)return E_NOINTERFACE;
 auto *a=object<Adapter>(ha);auto *d=new(p->hDrvDevice.pDrvPrivate) Device{};
 d->runtime=p->hRTDevice.handle;d->adapter=a->runtime;d->core=p->hRTCoreLayer;d->callbacks=*p->pKTCallbacks;d->errors=*p->pUMCallbacks;d->present=p->DXGIBaseDDI.pDXGIBaseCallbacks;
 if(is_11_1 || is_1_3)d->amortized=p->p11UMCallbacks->pfnPerformAmortizedProcessingCb;
 InitializeCriticalSectionAndSpinCount(&d->lock,4000);
 InitializeCriticalSectionAndSpinCount(&d->api_lock,4000);
 if(!initialize(d)){HRESULT hr=device_error(d);umd_diag("initialize failed hr=0x%08X",(unsigned)hr);destroy(d);d->~Device();return hr;}
 if(is_1_3) {
   device_functions(p->pWDDM1_3DeviceFuncs);wddm1_3_functions(p->pWDDM1_3DeviceFuncs);
   *p->ppfnRetrieveSubObject=retrieve_video;
 } else if(is_11_1) {
   device_functions(p->p11_1DeviceFuncs);d3d11_functions(p->p11_1DeviceFuncs);
   *p->ppfnRetrieveSubObject=retrieve_video;
 } else device_functions(p->pDeviceFuncs);
#define DDI(slot,name)
#define DXGI(slot,name) p->DXGIBaseDDI.pDXGIDDIBaseFunctions->slot=name;
#include "callbacks.inc"
#undef DXGI
#undef DDI
 if(p->Interface==D3D10_0_7_DDI_INTERFACE_VERSION || is_11_1 || is_1_3)p->DXGIBaseDDI.pDXGIDDIBaseFunctions2->pfnResolveSharedResource=_ResolveSharedResource;
 if(is_11_1) {
   auto *dxgi3=p->DXGIBaseDDI.pDXGIDDIBaseFunctions3;
   dxgi3->pfnBlt1=_Blt1;dxgi3->pfnOfferResources=_OfferResources;dxgi3->pfnReclaimResources=_ReclaimResources;
 } else if(is_1_3) {
   auto *dxgi4=p->DXGIBaseDDI.pDXGIDDIBaseFunctions4;
   dxgi4->pfnBlt1=_Blt1;dxgi4->pfnOfferResources=_OfferResources;dxgi4->pfnReclaimResources=_ReclaimResources;
   dxgi4->pfnGetMultiplaneOverlayCaps=_GetMultiplaneOverlayCaps;
   dxgi4->pfnGetMultiplaneOverlayGroupCaps=_GetMultiplaneOverlayGroupCaps;
   dxgi4->pfnReserved1=nullptr;
   dxgi4->pfnPresentMultiplaneOverlay=_PresentMultiplaneOverlay;
   dxgi4->pfnReserved2=nullptr;
   dxgi4->pfnPresent1=_Present1;
   dxgi4->pfnCheckPresentDurationSupport=_CheckPresentDurationSupport;
 }
 umd_diag("CreateDevice OK");
 return S_OK;
}
static HRESULT APIENTRY CloseAdapter(D3D10DDI_HADAPTER h){delete object<Adapter>(h);return S_OK;}
static HRESULT open_adapter(D3D10DDIARG_OPENADAPTER *p) {
 A830_ADAPTER_INFO info{};D3DDDICB_QUERYADAPTERINFO query{&info,sizeof(info)};
 if(!p->pAdapterCallbacks || !p->pAdapterCallbacks->pfnQueryAdapterInfoCb)return E_INVALIDARG;
 HRESULT hr=p->pAdapterCallbacks->pfnQueryAdapterInfoCb(p->hRTAdapter.handle,&query);
 if(FAILED(hr) || info.Version!=A830_ABI_VERSION || !(info.Flags&2))return DXGI_ERROR_UNSUPPORTED;
 auto *a=new(std::nothrow) Adapter{p->hRTAdapter.handle};if(!a)return E_OUTOFMEMORY;
 p->hAdapter.pDrvPrivate=a;p->pAdapterFuncs->pfnCalcPrivateDeviceSize=CalcPrivateDeviceSize;p->pAdapterFuncs->pfnCreateDevice=CreateDevice;p->pAdapterFuncs->pfnCloseAdapter=CloseAdapter;
 return S_OK;
}
extern "C" HRESULT APIENTRY OpenAdapter10(D3D10DDIARG_OPENADAPTER *p){return open_adapter(p);}
static HRESULT APIENTRY versions(D3D10DDI_HADAPTER,UINT32 *count,UINT64 *values) {
 const UINT64 supported[]={D3DWDDM1_3_DDI_SUPPORTED,D3D11_1_DDI_SUPPORTED,D3D10_0_DDI_SUPPORTED,D3D10_0_x_DDI_SUPPORTED,D3D10_0_7_DDI_SUPPORTED};
 if(values && *count<std::size(supported))return E_OUTOFMEMORY;*count=(UINT32)std::size(supported);if(values)memcpy(values,supported,sizeof(supported));return S_OK;
}
static HRESULT APIENTRY caps(D3D10DDI_HADAPTER,const D3D10_2DDIARG_GETCAPS *p) {
 if(!p->pData)return E_INVALIDARG;memset(p->pData,0,p->DataSize);
 umd_diag("GetCaps type=%u size=%u",(unsigned)p->Type,p->DataSize);
 if(p->Type==D3D11DDICAPS_3DPIPELINESUPPORT) {
   if(p->DataSize!=sizeof(D3D11DDI_3DPIPELINESUPPORT_CAPS))return E_INVALIDARG;
   ((D3D11DDI_3DPIPELINESUPPORT_CAPS *)p->pData)->Caps=
     D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_0)|
     D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_1)|
     D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_11_0)|
     D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11_1DDI_3DPIPELINELEVEL_11_1);
 } else if(p->Type==D3D11DDICAPS_SHADER) {
   if(p->DataSize!=sizeof(D3D11DDI_SHADER_CAPS))return E_INVALIDARG;
   ((D3D11DDI_SHADER_CAPS *)p->pData)->Caps=D3D11DDICAPS_SHADER_COMPUTE_PLUS_RAW_AND_STRUCTURED_BUFFERS_IN_SHADER_4_X;
 } else if(p->Type==D3D11_1DDICAPS_ARCHITECTURE_INFO) {
   if(p->DataSize!=sizeof(D3D11_1DDI_ARCHITECTURE_INFO_DATA))return E_INVALIDARG;
   ((D3D11_1DDI_ARCHITECTURE_INFO_DATA *)p->pData)->TileBasedDeferredRenderer=TRUE;
 } else if(p->Type==D3D11_1DDICAPS_D3D11_OPTIONS) {
   if(p->DataSize!=sizeof(D3D11_1DDI_D3D11_OPTIONS_DATA))return E_INVALIDARG;
   ((D3D11_1DDI_D3D11_OPTIONS_DATA *)p->pData)->OutputMergerLogicOp=TRUE;
 } else if(p->Type==D3DWDDM1_3DDICAPS_D3D11_OPTIONS1) {
   if(p->DataSize!=sizeof(D3DWDDM1_3DDI_D3D11_OPTIONS_DATA1))return E_INVALIDARG;
 }
 return S_OK;
}
extern "C" HRESULT APIENTRY OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *p){HRESULT hr=open_adapter(p);if(SUCCEEDED(hr)){p->pAdapterFuncs_2->pfnGetSupportedVersions=versions;p->pAdapterFuncs_2->pfnGetCaps=caps;}return hr;}
static void check_display_rotation(Device *d) {
 ULONGLONG now=GetTickCount64();
 ULONGLONG interval=d->cb_ring_large?4000ull:500ull;
 if(!d->last_rotation || now-d->rotation_check>=interval) {
   d->rotation_check=now;DEVMODEW mode{};mode.dmSize=sizeof(mode);
   if(EnumDisplaySettingsW(nullptr,ENUM_CURRENT_SETTINGS,&mode) && (mode.dmFields&DM_DISPLAYORIENTATION) &&
      mode.dmDisplayOrientation<=DMDO_270 && mode.dmDisplayOrientation+1!=d->last_rotation) {
     A830_DISPLAY_ROTATION rotation={A830_ABI_VERSION,mode.dmDisplayOrientation+1};D3DDDICB_ESCAPE e{};
     e.hDevice=d->runtime;e.pPrivateDriverData=&rotation;e.PrivateDriverDataSize=sizeof(rotation);
     if(SUCCEEDED(d->callbacks.pfnEscapeCb(d->adapter,&e)))d->last_rotation=rotation.Rotation;
   }
 }
}
HRESULT APIENTRY _Present(DXGI_DDI_ARG_PRESENT *p) {
 Device *d=dev(p->hDevice);ApiLock lk(d);Resource *r=res(p->hSurfaceToPresent);if(!r || !r->allocation)return E_INVALIDARG;
 Resource *dst=p->hDstResource?res(p->hDstResource):nullptr;
 if(!flush(d,present_needs_sync(d,r,dst)))return device_error(d);
 if(d->persist_desc_reset_pending && !reset_descriptor_pools_at_frame_boundary(d))return device_error(d);
 pump_desc_pool_resets(d,1);
 DXGIDDICB_PRESENT present{};present.hSrcAllocation=r->allocation;if(dst)present.hDstAllocation=dst->allocation;present.hContext=d->context;present.pDXGIContext=p->pDXGIContext;
 ULONGLONG pt0=d->prof.enabled?prof_now():0;
 EnterCriticalSection(&d->lock);HRESULT hr=d->present->pfnPresentCb(d->runtime,&present);LeaveCriticalSection(&d->lock);
 if(d->prof.enabled)d->prof.pres_cb_qpc+=prof_now()-pt0;
 prof_frame_end(d,r->width,r->height);
 if(FAILED(hr))error(d,hr);
 else { a830_sched::on_present(); check_display_rotation(d); process_amortized(d); if(d->pso_new_since_save>=256)save_pipeline_cache(d,true); if(d->spv_pending_cnt>=64 || d->spv_pending_buf.size()>=512u*1024u)spv_cache_flush(d,true); }
 return hr;
}
HRESULT APIENTRY _Present1(DXGI_DDI_ARG_PRESENT1 *p) {
 if(!p || !p->SurfacesToPresent || !p->phSurfacesToPresent)return E_INVALIDARG;
 Device *d=dev(p->hDevice);ApiLock lk(d);Resource *r=res(p->phSurfacesToPresent[0].hSurface);if(!r || !r->allocation)return E_INVALIDARG;
 Resource *dst=p->hDstResource?res(p->hDstResource):nullptr;
 if(!flush(d,present_needs_sync(d,r,dst)))return device_error(d);
 if(d->persist_desc_reset_pending && !reset_descriptor_pools_at_frame_boundary(d))return device_error(d);
 pump_desc_pool_resets(d,1);
 DXGIDDICB_PRESENT present{};present.hSrcAllocation=r->allocation;if(dst)present.hDstAllocation=dst->allocation;present.hContext=d->context;present.pDXGIContext=p->pDXGIContext;
 ULONGLONG pt0=d->prof.enabled?prof_now():0;
 EnterCriticalSection(&d->lock);HRESULT hr=d->present->pfnPresentCb(d->runtime,&present);LeaveCriticalSection(&d->lock);
 if(d->prof.enabled)d->prof.pres_cb_qpc+=prof_now()-pt0;
 prof_frame_end(d,r->width,r->height);
 if(FAILED(hr))error(d,hr);
 else { a830_sched::on_present(); check_display_rotation(d); process_amortized(d); if(d->pso_new_since_save>=256)save_pipeline_cache(d,true); if(d->spv_pending_cnt>=64 || d->spv_pending_buf.size()>=512u*1024u)spv_cache_flush(d,true); }
 return hr;
}
HRESULT APIENTRY _GetMultiplaneOverlayCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *p) {
 if(!p || p->VidPnSourceId>1)return E_INVALIDARG;
 p->MultiplaneOverlayCaps.MaxPlanes=1;
 p->MultiplaneOverlayCaps.NumCapabilityGroups=1;
 return S_OK;
}
HRESULT APIENTRY _GetMultiplaneOverlayGroupCaps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYGROUPCAPS *p) {
 if(!p || p->VidPnSourceId>1 || p->GroupIndex)return E_INVALIDARG;
 auto &g=p->MultiplaneOverlayGroupCaps;
 g.NumPlanes=1;
 g.MaxStretchFactor=1.0f;
 g.MaxShrinkFactor=1.0f;
 /* 硬件 DPU 仅支持 VSync 原子翻页，不声明 IMMEDIATE 能力 */
 g.OverlayCaps=DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_RGB|
               DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_SHARED;
 g.StereoCaps=0;
 return S_OK;
}
HRESULT APIENTRY _PresentMultiplaneOverlay(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *p) {
 if(!p || p->PresentPlaneCount>DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS || (p->PresentPlaneCount && !p->pPresentPlanes))return E_INVALIDARG;
 Device *d=dev(p->hDevice);ApiLock lk(d);
 if(!d->present || !d->present->pfnPresentMultiplaneOverlayCb)return DXGI_ERROR_UNSUPPORTED;
 if(!flush(d,sync_present_forced()))return device_error(d);
 if(d->persist_desc_reset_pending && !reset_descriptor_pools_at_frame_boundary(d))return device_error(d);
 pump_desc_pool_resets(d,1);
 DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY cb{};
 cb.pDXGIContext=p->pDXGIContext;
 cb.hContext=d->context;
 cb.AllocationInfoCount=p->PresentPlaneCount;
 for(UINT i=0;i<p->PresentPlaneCount;i++) {
   const auto &plane=p->pPresentPlanes[i];
   if(plane.Enabled && plane.hResource) {
     Resource *r=res(plane.hResource);
     if(!r || !r->allocation)return E_INVALIDARG;
     cb.AllocationInfo[i].PresentAllocation=r->allocation;
     cb.AllocationInfo[i].SubResourceIndex=plane.SubResourceIndex;
   }
 }
 EnterCriticalSection(&d->lock);
 HRESULT hr=d->present->pfnPresentMultiplaneOverlayCb(d->runtime,&cb);
 LeaveCriticalSection(&d->lock);
 if(FAILED(hr))error(d,hr);
 else { a830_sched::on_present(); check_display_rotation(d); process_amortized(d); if(d->pso_new_since_save>=256)save_pipeline_cache(d,true); if(d->spv_pending_cnt>=64 || d->spv_pending_buf.size()>=512u*1024u)spv_cache_flush(d,true); }
 return hr;
}
HRESULT APIENTRY _OfferResources(DXGI_DDI_ARG_OFFERRESOURCES *){return S_OK;}
HRESULT APIENTRY _ReclaimResources(DXGI_DDI_ARG_RECLAIMRESOURCES *p) {
 if(p && p->pDiscarded)for(UINT i=0;i<p->Resources;i++)p->pDiscarded[i]=FALSE;
 return S_OK;
}
HRESULT APIENTRY _CheckPresentDurationSupport(DXGI_DDI_ARG_CHECKPRESENTDURATIONSUPPORT *p) {
 if(!p)return E_INVALIDARG;
 p->ClosestSmallerDuration=0;p->ClosestLargerDuration=0;return S_OK;
}
HRESULT APIENTRY _ResolveSharedResource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *p){Device *d=dev(p->hDevice);ApiLock lk(d);if(!flush(d,true))return device_error(d);process_amortized(d);return S_OK;}
HRESULT APIENTRY _SetDisplayMode(DXGI_DDI_ARG_SETDISPLAYMODE *p){Device *d=dev(p->hDevice);Resource *r=res(p->hResource);if(!r || !r->allocation)return E_INVALIDARG;D3DDDICB_SETDISPLAYMODE mode{};mode.hPrimaryAllocation=r->allocation;return d->callbacks.pfnSetDisplayModeCb(d->runtime,&mode);}
HRESULT APIENTRY _SetResourcePriority(DXGI_DDI_ARG_SETRESOURCEPRIORITY *){return S_OK;}
HRESULT APIENTRY _QueryResourceResidency(DXGI_DDI_ARG_QUERYRESOURCERESIDENCY *p){for(UINT i=0;i<p->Resources;i++)p->pStatus[i]=DXGI_DDI_RESIDENCY_FULLY_RESIDENT;return S_OK;}
HRESULT APIENTRY _GetGammaCaps(DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *){return DXGI_ERROR_UNSUPPORTED;}
HRESULT APIENTRY _RotateResourceIdentities(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *p) {
 Device *d=dev(p->hDevice);ApiLock lk(d);if(p->Resources<2)return S_OK;
 if(!flush(d,sync_present_forced()))return device_error(d);
 if(d->persist_desc_reset_pending && !reset_descriptor_pools_at_frame_boundary(d))return device_error(d);
 pump_desc_pool_resets(d,1);
 EnterCriticalSection(&d->lock);
 for(UINT i=0;i<p->Resources;i++)if(!res(p->pResources[i])){LeaveCriticalSection(&d->lock);return E_INVALIDARG;}
 Resource *first=res(p->pResources[0]);
 Storage saved=std::move(first->storage);D3DKMT_HANDLE allocation=first->allocation,kmresource=first->kmresource;
 for(UINT i=0;i<p->Resources;i++) {
   Resource *dst=res(p->pResources[i]);Resource *src=i+1<p->Resources?res(p->pResources[i+1]):nullptr;
   dst->storage=src?std::move(src->storage):std::move(saved);dst->allocation=src?src->allocation:allocation;dst->kmresource=src?src->kmresource:kmresource;dst->generation++;resource_changed(d,dst);
 }
 LeaveCriticalSection(&d->lock);
 process_amortized(d);
 return S_OK;
}
HRESULT blit(Device *d,View *target,const std::array<View *,2> &inputs,Shader *pixel,const float *values,UINT size,const RECT &rect) {
 if(!d->blit_vertex.module && !shader_create(d,&d->blit_vertex,rotation_vs_code,&rotation_vs_io,0))return device_error(d);
 if(!begin(d))return device_error(d);
 UINT alignment=(UINT)std::max(d->properties.limits.minUniformBufferOffsetAlignment,d->properties.limits.nonCoherentAtomSize);
 UINT offset=(d->constants_offset+alignment-1)/alignment*alignment;
 if(!d->blit_constants.storage.buffer || offset+128>d->blit_constants.width) {
   if(d->blit_constants.storage.buffer){d->transient_bytes+=d->blit_constants.storage.size;d->temporary.push_back(std::move(d->blit_constants.storage));}d->blit_constants={};
   d->blit_constants.dimension=D3D10DDIRESOURCE_BUFFER;d->blit_constants.width=65536;
   if(!buffer_create(d,d->blit_constants.storage,65536,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT))return device_error(d);offset=0;resource_changed(d,&d->blit_constants);
 }
 d->constants_offset=offset+128;
 memcpy((char *)d->blit_constants.storage.map+offset,values,size);if(!sync_memory(d,d->blit_constants.storage,false,offset,size))return device_error(d);
 /* Reserve a distinct pipeline identity for the internal no-cull blit state. */
 Raster raster{};raster.id=UINT64_MAX;raster.desc.FillMode=D3D10_DDI_FILL_SOLID;raster.desc.CullMode=D3D10_DDI_CULL_NONE;raster.desc.DepthClipEnable=TRUE;
 auto shaders=d->shaders;
 Resource *cb[2]={d->cb[0][0],d->cb[1][0]};UINT cb_first[2]={d->cb_first[0][0],d->cb_first[1][0]},cb_count[2]={d->cb_count[0][0],d->cb_count[1][0]};
 Sampler *sampler=d->samplers[1][0];View *textures[2]={d->textures[1][0],d->textures[1][1]},*old_target=d->targets[0];
 Layout *layout=d->layout;Blend *blend=d->blend;Depth *depth=d->depth;Raster *old_raster=d->raster;View *depth_view=d->depth_view;
 UINT target_count=d->target_count,sample_mask=d->sample_mask,vertex_mask=d->vertex_mask;auto topology=d->topology;
 auto vp0=d->viewports[0];UINT vp_cnt=d->viewport_count,sc_cnt=d->scissor_count;Query *pred=d->predicate;
 end_pass(d);d->shaders={&d->blit_vertex,pixel,nullptr,nullptr,nullptr,shaders[STAGE_CS]};d->cb[0][0]=d->cb[1][0]=&d->blit_constants;d->cb_first[0][0]=d->cb_first[1][0]=offset;d->cb_count[0][0]=d->cb_count[1][0]=128;d->pipeline_dirty=true;d->descriptor_dirty.fill(true);
 d->samplers[1][0]=nullptr;d->textures[1][0]=inputs[0];d->textures[1][1]=inputs[1];d->vertex_mask=0;
 d->targets[0]=target;d->target_count=1;d->depth_view=nullptr;d->targets_dirty=true;d->layout=nullptr;d->blend=nullptr;d->depth=nullptr;d->raster=&raster;d->sample_mask=~0u;
 d->raster_dirty=true;d->depth_dirty=true;d->viewport_dirty=true;d->scissor_dirty=true;
 d->topology=D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;d->viewport_count=1;d->viewports[0]={(FLOAT)rect.left,(FLOAT)rect.top,(FLOAT)(rect.right-rect.left),(FLOAT)(rect.bottom-rect.top),0,1};d->scissor_count=0;d->predicate=nullptr;
 bool okay=draw(d,3,0,0,1,0,false);end_pass(d);
 d->shaders=shaders;for(UINT i=0;i<2;i++){d->cb[i][0]=cb[i];d->cb_first[i][0]=cb_first[i];d->cb_count[i][0]=cb_count[i];}
 d->samplers[1][0]=sampler;d->textures[1][0]=textures[0];d->textures[1][1]=textures[1];d->vertex_mask=vertex_mask;d->targets[0]=old_target;d->targets_dirty=true;
 d->layout=layout;d->blend=blend;d->depth=depth;d->raster=old_raster;d->depth_view=depth_view;d->target_count=target_count;d->sample_mask=sample_mask;d->topology=topology;d->viewports[0]=vp0;d->viewport_count=vp_cnt;d->scissor_count=sc_cnt;d->predicate=pred;d->pipeline_dirty=true;d->descriptor_dirty.fill(true);
 d->raster_dirty=true;d->depth_dirty=true;d->viewport_dirty=true;d->scissor_dirty=true;
 return okay?S_OK:device_error(d);
}
static HRESULT rotated_blt(Device *d,DXGI_DDI_ARG_BLT *p) {
 Resource *src=res(p->hSrcResource),*dst=res(p->hDstResource);
 if(!src || !dst || src==dst || p->SrcSubresource>=src->levels*src->layers || p->DstSubresource>=dst->levels*dst->layers ||
    p->DstRight<=p->DstLeft || p->DstBottom<=p->DstTop)return E_INVALIDARG;
 if(!d->rotation_pixel.module && !shader_create(d,&d->rotation_pixel,rotation_ps_code,&rotation_ps_io,1))return device_error(d);
 View *source=blit_view(d,src,p->SrcSubresource,true),*target=blit_view(d,dst,p->DstSubresource,false);
 if(!source || !target)return device_error(d);
 return blit(d,target,{source,nullptr},&d->rotation_pixel,blit_matrices[(UINT)p->Rotate-1],32,{(LONG)p->DstLeft,(LONG)p->DstTop,(LONG)p->DstRight,(LONG)p->DstBottom});
}
HRESULT APIENTRY _Blt(DXGI_DDI_ARG_BLT *p) {
 Device *d=dev(p->hDevice);ApiLock lk(d);Resource *src=res(p->hSrcResource),*dst=res(p->hDstResource);
 if(!src || !dst)return E_INVALIDARG;
 if(p->Rotate>=DXGI_DDI_MODE_ROTATION_ROTATE90 && p->Rotate<=DXGI_DDI_MODE_ROTATION_ROTATE270)return rotated_blt(d,p);
 if(p->Rotate!=DXGI_DDI_MODE_ROTATION_IDENTITY && p->Rotate!=DXGI_DDI_MODE_ROTATION_UNSPECIFIED)return DXGI_ERROR_UNSUPPORTED;
 UINT sl=p->SrcSubresource%src->levels,dl=p->DstSubresource%dst->levels;
 if(src->format==dst->format && (src==dst || (src->storage.external && src->storage.address==dst->storage.address)) && p->SrcSubresource==p->DstSubresource && !p->DstLeft && !p->DstTop && p->DstRight==std::max(1u,src->width>>sl) && p->DstBottom==std::max(1u,src->height>>sl))return S_OK;
 if(src->format==dst->format && p->DstRight-p->DstLeft==std::max(1u,src->width>>sl) && p->DstBottom-p->DstTop==std::max(1u,src->height>>sl)) {
   d->last_error=S_OK;
   ResourceCopyRegion(D3D10DDI_HDEVICE{d},D3D10DDI_HRESOURCE{dst},p->DstSubresource,p->DstLeft,p->DstTop,0,D3D10DDI_HRESOURCE{src},p->SrcSubresource,nullptr);
   return FAILED(d->failure)?d->failure:d->last_error;
 }
 if(!begin(d))return device_error(d);
 end_pass(d);
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,sl,1,p->SrcSubresource/src->levels,1);access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,dl,1,p->DstSubresource/dst->levels,1);
 VkImageBlit b{};b.srcSubresource={aspects(src->format),sl,p->SrcSubresource/src->levels,1};b.dstSubresource={aspects(dst->format),dl,p->DstSubresource/dst->levels,1};b.srcOffsets[1]={(INT)std::max(1u,src->width>>sl),(INT)std::max(1u,src->height>>sl),1};b.dstOffsets[0]={(INT)p->DstLeft,(INT)p->DstTop,0};b.dstOffsets[1]={(INT)p->DstRight,(INT)p->DstBottom,1};
 d->vk.CmdBlitImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_LINEAR);return S_OK;
}
HRESULT APIENTRY _Blt1(DXGI_DDI_ARG_BLT1 *p) {
 Device *d=dev(p->hDevice);ApiLock lk(d);Resource *src=res(p->hSrcResource),*dst=res(p->hDstResource);
 if(!src || !dst || p->SrcRight<=p->SrcLeft || p->SrcBottom<=p->SrcTop || p->DstRight<=p->DstLeft || p->DstBottom<=p->DstTop)return E_INVALIDARG;
 UINT sl=p->SrcSubresource%src->levels,dl=p->DstSubresource%dst->levels;
 UINT sw=std::max(1u,src->width>>sl),sh=std::max(1u,src->height>>sl);
 if(p->Rotate>=DXGI_DDI_MODE_ROTATION_ROTATE90 && p->Rotate<=DXGI_DDI_MODE_ROTATION_ROTATE270) {
   if(src==dst || p->SrcSubresource>=src->levels*src->layers || p->DstSubresource>=dst->levels*dst->layers)return E_INVALIDARG;
   if(!d->rotation_pixel.module && !shader_create(d,&d->rotation_pixel,rotation_ps_code,&rotation_ps_io,1))return device_error(d);
   View *source=blit_view(d,src,p->SrcSubresource,true),*target=blit_view(d,dst,p->DstSubresource,false);
   if(!source || !target)return device_error(d);
   const float *m=blit_matrices[(UINT)p->Rotate-1];
   float u0=(float)p->SrcLeft/(float)sw,v0=(float)p->SrcTop/(float)sh;
   float su=(float)(p->SrcRight-p->SrcLeft)/(float)sw,sv=(float)(p->SrcBottom-p->SrcTop)/(float)sh;
   float mat[8]={m[0]*su,m[1]*su,u0+m[2]*su,0.0f,m[4]*sv,m[5]*sv,v0+m[6]*sv,0.0f};
   return blit(d,target,{source,nullptr},&d->rotation_pixel,mat,32,{(LONG)p->DstLeft,(LONG)p->DstTop,(LONG)p->DstRight,(LONG)p->DstBottom});
 }
 if(p->Rotate!=DXGI_DDI_MODE_ROTATION_IDENTITY && p->Rotate!=DXGI_DDI_MODE_ROTATION_UNSPECIFIED)return DXGI_ERROR_UNSUPPORTED;
 UINT cw=p->SrcRight-p->SrcLeft,ch=p->SrcBottom-p->SrcTop;
 if(src->format==dst->format && (src==dst || (src->storage.external && src->storage.address==dst->storage.address)) &&
    p->SrcSubresource==p->DstSubresource && p->SrcLeft==p->DstLeft && p->SrcTop==p->DstTop && p->SrcRight==p->DstRight && p->SrcBottom==p->DstBottom)return S_OK;
 if(src->format==dst->format && p->DstRight-p->DstLeft==cw && p->DstBottom-p->DstTop==ch) {
   D3D10_DDI_BOX box{(LONG)p->SrcLeft,(LONG)p->SrcTop,0,(LONG)p->SrcRight,(LONG)p->SrcBottom,1};
   d->last_error=S_OK;
   ResourceCopyRegion(D3D10DDI_HDEVICE{d},D3D10DDI_HRESOURCE{dst},p->DstSubresource,p->DstLeft,p->DstTop,0,D3D10DDI_HRESOURCE{src},p->SrcSubresource,&box);
   return FAILED(d->failure)?d->failure:d->last_error;
 }
 if(!begin(d))return device_error(d);
 end_pass(d);
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,sl,1,p->SrcSubresource/src->levels,1);
 access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,dl,1,p->DstSubresource/dst->levels,1);
 VkImageBlit b{};
 b.srcSubresource={aspects(src->format),sl,p->SrcSubresource/src->levels,1};
 b.dstSubresource={aspects(dst->format),dl,p->DstSubresource/dst->levels,1};
 b.srcOffsets[0]={(INT)p->SrcLeft,(INT)p->SrcTop,0};b.srcOffsets[1]={(INT)p->SrcRight,(INT)p->SrcBottom,1};
 b.dstOffsets[0]={(INT)p->DstLeft,(INT)p->DstTop,0};b.dstOffsets[1]={(INT)p->DstRight,(INT)p->DstBottom,1};
 d->vk.CmdBlitImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_LINEAR);
 return S_OK;
}
