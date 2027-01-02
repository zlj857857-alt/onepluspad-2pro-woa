#include "umd.h"

static void ensure_resident(Device *d,Resource *r) {
 if(!r || !r->allocation || r->resident)return;
 if(!d->callbacks.pfnCreatePagingQueueCb || !d->callbacks.pfnMakeResidentCb) {
   umd_diag("MakeResident skipped pq=%p mr=%p",(void*)d->callbacks.pfnCreatePagingQueueCb,(void*)d->callbacks.pfnMakeResidentCb);
   return;
 }
 if(!d->paging_queue) {
   D3DDDICB_CREATEPAGINGQUEUE pq{};pq.Priority=D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
   HRESULT hr=d->callbacks.pfnCreatePagingQueueCb(d->runtime,&pq);
   if(FAILED(hr)){umd_diag("CreatePagingQueueCb fail hr=0x%08X",(unsigned)hr);return;}
   d->paging_queue=pq.hPagingQueue;d->paging_sync=pq.hSyncObject;
   d->paging_fence=(const volatile UINT64 *)pq.FenceValueCPUVirtualAddress;
 }
 D3DKMT_HANDLE alloc=r->allocation;
 D3DDDI_MAKERESIDENT mr{};mr.hPagingQueue=d->paging_queue;mr.NumAllocations=1;mr.AllocationList=&alloc;
 HRESULT hr=d->callbacks.pfnMakeResidentCb(d->runtime,&mr);
 if(SUCCEEDED(hr) || hr==E_PENDING) {
   r->resident=true;
   if(hr==E_PENDING && d->paging_sync && d->callbacks.pfnWaitForSynchronizationObjectFromCpuCb) {
     if(!d->paging_fence || *d->paging_fence<mr.PagingFenceValue) {
       D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMCPU w{};
       w.ObjectCount=1;w.ObjectHandleArray=&d->paging_sync;w.FenceValueArray=&mr.PagingFenceValue;
       d->callbacks.pfnWaitForSynchronizationObjectFromCpuCb(d->runtime,&w);
     }
   }
 } else {
   umd_diag("MakeResidentCb fail alloc=0x%X hr=0x%08X",(unsigned)alloc,(unsigned)hr);
 }
}
static void evict_allocation(Device *d,Resource *r) {
 if(!r || !r->allocation || !r->resident)return;
 r->resident=false;
 if(d->callbacks.pfnEvictCb) {
   D3DKMT_HANDLE alloc=r->allocation;
   D3DDDICB_EVICT ev{};ev.NumAllocations=1;ev.AllocationList=&alloc;
   d->callbacks.pfnEvictCb(d->runtime,&ev);
 }
}
/* External NV12 has one shared pitch. Keep the native chroma offset, including any gap. */
static bool shared_nv12_layout(const Resource *r,VkDeviceSize size,const VkSubresourceLayout &uv) {
 if(!r->width || !r->height || ((r->width|r->height)&1) || r->pitch<r->width || uv.rowPitch!=r->pitch)return false;
 const VkDeviceSize align=planar_linear_height_align(r,true),lines=(r->height+align-1)&~(align-1);
 const VkDeviceSize visible=VkDeviceSize(r->height/2-1)*r->pitch+r->width;
 return uv.offset>=lines*r->pitch && uv.size>=visible && uv.offset<=size && visible<=size-uv.offset;
}
static bool imported_image(Device *d,Resource *r) {
 A830_ALLOCATION_ADDRESS a={A830_ABI_VERSION,r->allocation,0,0,0,0,0};D3DDDICB_ESCAPE e{};e.hDevice=d->runtime;e.hContext=d->context;e.pPrivateDriverData=&a;e.PrivateDriverDataSize=sizeof(a);
 HRESULT hr=d->callbacks.pfnEscapeCb(d->adapter,&e);if(FAILED(hr)){error(d,hr);return false;}
 r->pitch=a.Pitch;if(!image_create(d,r,a.Address,a.Size))return false;
 if(r->format==DXGI_FORMAT_NV12 && r->storage.external) {
   /* image_create already checked plane 0 on this image. */
   VkImageSubresource sub{VK_IMAGE_ASPECT_PLANE_1_BIT,0,0};VkSubresourceLayout uv{};
   d->vk.GetImageSubresourceLayout(d->device,r->storage.image,&sub,&uv);
   if(!shared_nv12_layout(r,a.Size,uv)){error(d,E_INVALIDARG);return false;}
 }
 return true;
}
static UINT image_copies(Resource *r,UINT sub,UINT x,UINT y,UINT z,UINT width,UINT height,UINT depth,VkBufferImageCopy (&copies)[2]) {
 copies[0].imageSubresource={aspects(r->format),sub%r->levels,sub/r->levels,1};copies[0].imageOffset={(INT)x,(INT)y,(INT)z};copies[0].imageExtent={width,height,depth};
 if(!planar(r->format))return 1;
 copies[0].imageSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_0_BIT;copies[1]=copies[0];
 copies[1].bufferOffset=(VkDeviceSize)width*height*pixel_bytes(r->format);copies[1].imageSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;
 copies[1].imageOffset.x/=2;copies[1].imageOffset.y/=2;copies[1].imageExtent.width/=2;copies[1].imageExtent.height/=2;return 2;
}
static VkSubresourceLayout mapped_layout(Device *d,Resource *r) {
 VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT,0,0};VkSubresourceLayout layout{};
 d->vk.GetImageSubresourceLayout(d->device,r->storage.image,&sub,&layout);return layout;
}
static void image_written(Device *d,Storage &s) {
 if(sync_memory(d,s,false)){s.stages=0;s.access=0;s.sub_ro_uniform=false;s.sub_all_init=false;s.sub_any_write=true;s.sub_ro_stages=0;s.sub_ro_access=0;}
}
SIZE_T APIENTRY CalcPrivateResourceSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATERESOURCE *) {return sizeof(Resource);}
SIZE_T APIENTRY CalcPrivateOpenedResourceSize(D3D10DDI_HDEVICE,const D3D10DDIARG_OPENRESOURCE *) {return sizeof(Resource);}
void APIENTRY CreateResource(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATERESOURCE *p,D3D10DDI_HRESOURCE hr,D3D10DDI_HRTRESOURCE rt) {
 Device *d=dev(h);ApiLock lk(d);
 ULONGLONG rt0=d->prof.enabled?prof_now():0;
 struct ResProfGuard{Device *d;ULONGLONG t0;~ResProfGuard(){if(d->prof.enabled && t0){d->prof.res_n++;d->prof.res_qpc+=prof_now()-t0;}}} rpg{d,rt0};
 auto *r=new(hr.pDrvPrivate) Resource{};r->format=p->Format;r->vkformat=format(p->Format);r->dimension=p->ResourceDimension;r->bind=p->BindFlags;r->cpu_access=p->MapFlags;r->misc_flags=p->MiscFlags;r->runtime=rt.handle;
 r->levels=std::max(1u,p->MipLevels);r->layers=std::max(1u,p->ArraySize);r->width=p->pMipInfoList[0].TexelWidth;r->height=p->pMipInfoList[0].TexelHeight;r->depth=p->pMipInfoList[0].TexelDepth;
 if(p->pPrimaryDesc)p->pPrimaryDesc->DriverFlags=0;
 if(!r->width){error(d,E_INVALIDARG);return;}
 if(planar(r->format) && (((r->width|r->height)&1) || r->dimension!=D3D10DDIRESOURCE_TEXTURE2D || r->levels!=1 || r->depth>1)){error(d,E_INVALIDARG);return;}
 if(r->dimension==D3D10DDIRESOURCE_BUFFER) {
   r->height=r->depth=1;r->layers=r->levels=1;
   VkBufferUsageFlags usage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|
     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT|
     VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
     VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
   if(d->has_xfb && (p->BindFlags&D3D10_DDI_BIND_STREAM_OUTPUT))
     usage|=VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT|VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT;
   if(!buffer_create(d,r->storage,r->width,usage,!!(p->MapFlags&D3D10_DDI_CPU_ACCESS_READ)))return;
 } else {
   r->height=std::max(1u,r->height);r->depth=std::max(1u,r->depth);
   r->samples=std::max(1u,p->SampleDesc.Count);
   if(r->samples!=1 && r->samples!=2 && r->samples!=4 && r->samples!=8){umd_diag("CreateResource MSAA count=%u fmt=%u",p->SampleDesc.Count,p->Format);error(d,DXGI_ERROR_UNSUPPORTED);return;}
   if(p->BindFlags&D3D10_DDI_BIND_DEPTH_STENCIL) {
     if(p->Format==DXGI_FORMAT_R24G8_TYPELESS)r->format=DXGI_FORMAT_D24_UNORM_S8_UINT;
     if(p->Format==DXGI_FORMAT_R32G8X24_TYPELESS)r->format=DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
     if(p->Format==DXGI_FORMAT_R32_TYPELESS)r->format=DXGI_FORMAT_D32_FLOAT;
     if(p->Format==DXGI_FORMAT_R16_TYPELESS)r->format=DXGI_FORMAT_D16_UNORM;r->vkformat=format(r->format);
   }
   if(r->vkformat==VK_FORMAT_UNDEFINED){umd_diag("CreateResource unknown fmt=%u dim=%u bind=0x%X misc=0x%X %ux%u",p->Format,p->ResourceDimension,p->BindFlags,p->MiscFlags,r->width,r->height);error(d,DXGI_ERROR_UNSUPPORTED);return;}
   bool shared=(p->MiscFlags&D3D10_DDI_RESOURCE_MISC_SHARED)||(p->BindFlags&(D3D10_DDI_BIND_PRESENT|D3D11_DDI_BIND_CAPTURE));
   if(planar(r->format))umd_diag("CreatePlanar %ux%u layers=%u fmt=%u bind=0x%X misc=0x%X shared=%d",r->width,r->height,r->layers,(unsigned)r->format,p->BindFlags,p->MiscFlags,(int)shared);
   if(shared) {
     unsigned native=r->format==DXGI_FORMAT_A8_UNORM?D3DDDIFMT_A8:r->format==DXGI_FORMAT_NV12?A830_FORMAT_NV12:r->format==DXGI_FORMAT_P010?A830_FORMAT_P010:
       (r->format==DXGI_FORMAT_B8G8R8A8_UNORM || r->format==DXGI_FORMAT_B8G8R8A8_TYPELESS || r->format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || r->format==DXGI_FORMAT_B8G8R8X8_UNORM || r->format==DXGI_FORMAT_B8G8R8X8_TYPELESS || r->format==DXGI_FORMAT_B8G8R8X8_UNORM_SRGB)?D3DDDIFMT_A8R8G8B8:
       (r->format==DXGI_FORMAT_R8G8B8A8_UNORM || r->format==DXGI_FORMAT_R8G8B8A8_TYPELESS || r->format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)?D3DDDIFMT_A8B8G8R8:
       (r->format==DXGI_FORMAT_R10G10B10A2_UNORM || r->format==DXGI_FORMAT_R10G10B10A2_TYPELESS)?D3DDDIFMT_A2B10G10R10:
       (r->format==DXGI_FORMAT_R16G16B16A16_FLOAT || r->format==DXGI_FORMAT_R16G16B16A16_TYPELESS)?D3DDDIFMT_A16B16G16R16F:0;
     unsigned bytes=A830PixelBytes(native);
     if(!bytes || r->dimension!=D3D10DDIRESOURCE_TEXTURE2D || r->layers*r->levels!=1 || r->width>(UINT_MAX-255)/bytes){umd_diag("CreateResource shared unsupported fmt=%u native=%u dim=%u layers=%u levels=%u %ux%u bind=0x%X misc=0x%X",r->format,native,r->dimension,r->layers,r->levels,r->width,r->height,p->BindFlags,p->MiscFlags);error(d,DXGI_ERROR_UNSUPPORTED);return;}
     A830_RESOURCE data={A830_ABI_VERSION,0,r->width,r->height,(r->width*bytes+255)&~255u,native,A830_RESOURCE_OWNED|(p->pPrimaryDesc?A830_RESOURCE_PRIMARY:0u)};
     data.Rotation=p->pPrimaryDesc?(unsigned)p->pPrimaryDesc->ModeDesc.Rotation:(unsigned)D3DDDI_ROTATION_IDENTITY;
     UINT rows=data.Height+(planar(r->format)?data.Height/2:0);
     if(rows>0x7ffff000u/data.Pitch){error(d,E_OUTOFMEMORY);return;}data.Size=data.Pitch*rows;
     if(!image_layout(d,r,&data.Pitch,&data.Size))return;
     D3DDDI_ALLOCATIONINFO info{};info.pPrivateDriverData=&data;info.PrivateDriverDataSize=sizeof(data);info.Flags.Primary=p->pPrimaryDesc!=nullptr;
     D3DDDICB_ALLOCATE a{};a.pPrivateDriverData=&data;a.PrivateDriverDataSize=sizeof(data);a.hResource=rt.handle;a.NumAllocations=1;a.pAllocationInfo=&info;
     HRESULT result=d->callbacks.pfnAllocateCb(d->runtime,&a);
     if(FAILED(result)) {
       if(result==D3DDDIERR_OUTOFVIDEOMEMORY || result==E_OUTOFMEMORY)d->errors.pfnSetErrorCb(d->core,E_OUTOFMEMORY);
       else error(d,result);
       return;
     }
     r->allocation=info.hAllocation;r->kmresource=a.hKMResource;r->pitch=data.Pitch;
     /* 仅对传统非共享 Blt SwapChain BackBuffer 执行显式 MakeResident，
        DWM/DirectComposition/FlipEx 跨进程共享表面由系统自行管理驻留 */
     if((p->BindFlags&D3D10_DDI_BIND_PRESENT) && !(p->MiscFlags&D3D10_DDI_RESOURCE_MISC_SHARED))
       ensure_resident(d,r);
     if(!imported_image(d,r))return;
   } else if(!image_create(d,r))return;
   if(!shared && !p->pInitialDataUP && r->storage.image && !r->storage.map &&
      !(r->bind&D3D11_DDI_BIND_DECODER) && r->samples==1 &&
      !is_bc_format(r->format) && !planar(r->format) && pixel_bytes(r->format)!=12)
     r->storage.needs_init_clear=true;
 }
 if(p->pInitialDataUP) {
   UINT total_sub=r->levels*r->layers;
   bool batched=false;
   if(r->dimension!=D3D10DDIRESOURCE_BUFFER && !r->storage.map && r->storage.image && !planar(r->format) && total_sub>1 && total_sub<=256) {
     bool bc=is_bc_format(r->format);
     UINT pb=bc?block_bytes(r->format):pixel_bytes(r->format);
     VkDeviceSize align=std::max<VkDeviceSize>(16,std::max(d->properties.limits.optimalBufferCopyOffsetAlignment,d->properties.limits.nonCoherentAtomSize));
     struct SubCopyInfo { VkDeviceSize rel_off; UINT mw,mh,md,row,rows,pitch,slice; const void *src; };
     SubCopyInfo subs[256];
     VkDeviceSize total_bytes=0;
     bool ok=true;
     for(UINT i=0;i<total_sub;i++) {
       auto &data=p->pInitialDataUP[i];
       if(!data.pSysMem){ok=false;break;}
       UINT level=i%r->levels;
       UINT mw=std::max(1u,r->width>>level),mh=std::max(1u,r->height>>level),md=std::max(1u,r->depth>>level);
       UINT rows=bc?((mh+3)/4):mh;
       UINT row=bc?(((mw+3)/4)*pb):(mw*pb);
       UINT pitch=data.SysMemPitch?data.SysMemPitch:row;
       UINT slice=data.SysMemSlicePitch?data.SysMemSlicePitch:(pitch*rows);
       if(pitch<row){ok=false;break;}
       total_bytes=((total_bytes+align-1)/align)*align;
       subs[i]={total_bytes,mw,mh,md,row,rows,pitch,slice,data.pSysMem};
       total_bytes+=(VkDeviceSize)row*rows*md;
     }
     if(ok && total_bytes>0 && total_bytes<=64ull*1024*1024) {
       ULONGLONG ut0=d->prof.enabled?prof_now():0;
       VkDeviceSize base_off=0;
       Storage *staging=upload_space(d,total_bytes,base_off);
       if(staging) {
         VkBufferImageCopy copies[256];
         VkImageAspectFlags asp=aspects(r->format);
         for(UINT i=0;i<total_sub;i++) {
           const auto &sc=subs[i];
           char *dst=(char *)staging->map+base_off+sc.rel_off;
           VkDeviceSize target_slice=(VkDeviceSize)sc.row*sc.rows;
           if(sc.pitch==sc.row && (sc.md==1 || sc.slice==target_slice)) {
             memcpy(dst,sc.src,(size_t)target_slice*sc.md);
           } else {
             for(UINT iz=0;iz<sc.md;iz++)for(UINT iy=0;iy<sc.rows;iy++)
               memcpy(dst+(size_t)iz*target_slice+(size_t)iy*sc.row,(const char *)sc.src+(size_t)iz*sc.slice+(size_t)iy*sc.pitch,sc.row);
           }
           VkBufferImageCopy &c=copies[i];c={};
           c.bufferOffset=base_off+sc.rel_off;
           c.imageSubresource={asp,i%r->levels,i/r->levels,1};
           c.imageExtent={sc.mw,sc.mh,sc.md};
         }
         if(sync_memory(d,*staging,false,base_off,total_bytes)) {
           r->storage.needs_init_clear=false;
           end_pass(d);
           access(d,*staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
           VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
           b.srcAccessMask=0;b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
           b.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;b.newLayout=VK_IMAGE_LAYOUT_GENERAL;
           b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
           b.image=r->storage.image;b.subresourceRange={asp,0,r->levels,0,r->layers};
           if(d->prof.enabled)d->prof.barriers++;
           d->vk.CmdPipelineBarrier(d->cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
           r->storage.initialized=true;r->storage.stages=VK_PIPELINE_STAGE_TRANSFER_BIT;r->storage.access=VK_ACCESS_TRANSFER_WRITE_BIT;
           r->storage.used=d->next_submit;r->storage.discarded=0;r->storage.dirty_mask=~0ull;
           r->storage.sub_ro_uniform=false;r->storage.sub_all_init=true;r->storage.sub_any_write=true;
           r->storage.sub_ro_stages=0;r->storage.sub_ro_access=0;
           for(auto &sub:r->storage.subresources)sub={VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,d->next_submit,true};
           d->vk.CmdCopyBufferToImage(d->cmd,staging->buffer,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,total_sub,copies);
           if(d->transient_bytes>=134217728 && flush(d))process_amortized(d);
           if(d->prof.enabled){d->prof.upd_n+=total_sub;d->prof.upd_img+=total_sub;d->prof.upd_qpc+=prof_now()-ut0;}
           batched=true;
         }
       }
     }
   }
   if(!batched)for(UINT i=0;i<total_sub;i++) {
     auto &data=p->pInitialDataUP[i];ResourceUpdateSubResourceUP(h,hr,i,nullptr,data.pSysMem,data.SysMemPitch,data.SysMemSlicePitch);
   }
 }
}
void APIENTRY OpenResource(D3D10DDI_HDEVICE h,const D3D10DDIARG_OPENRESOURCE *p,D3D10DDI_HRESOURCE hr,D3D10DDI_HRTRESOURCE rt) {
 Device *d=dev(h);ApiLock lk(d);auto *r=new(hr.pDrvPrivate) Resource{};
 if(p->NumAllocations!=1 || p->PrivateDriverDataSize!=sizeof(A830_RESOURCE) || !p->pPrivateDriverData){error(d,E_INVALIDARG);return;}
 auto *a=(const A830_RESOURCE *)p->pPrivateDriverData;
 if(a->Version!=A830_ABI_VERSION || !a->Width || !a->Height || !(a->Flags&A830_RESOURCE_OWNED)){error(d,E_INVALIDARG);return;}
 r->format=a->Format==D3DDDIFMT_A8?DXGI_FORMAT_A8_UNORM:a->Format==A830_FORMAT_NV12?DXGI_FORMAT_NV12:a->Format==A830_FORMAT_P010?DXGI_FORMAT_P010:
   a->Format==D3DDDIFMT_A8R8G8B8?DXGI_FORMAT_B8G8R8A8_UNORM:
   a->Format==D3DDDIFMT_X8R8G8B8?DXGI_FORMAT_B8G8R8X8_UNORM:
   a->Format==D3DDDIFMT_A8B8G8R8?DXGI_FORMAT_R8G8B8A8_UNORM:
   a->Format==D3DDDIFMT_A2B10G10R10?DXGI_FORMAT_R10G10B10A2_UNORM:
   a->Format==D3DDDIFMT_A16B16G16R16F?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_UNKNOWN;
 if(r->format==DXGI_FORMAT_UNKNOWN){error(d,DXGI_ERROR_UNSUPPORTED);return;}
 r->vkformat=format(r->format);r->width=a->Width;r->height=a->Height;r->pitch=a->Pitch;r->dimension=D3D10DDIRESOURCE_TEXTURE2D;r->bind=D3D10_DDI_BIND_RENDER_TARGET|D3D10_DDI_BIND_SHADER_RESOURCE;
 r->allocation=p->pOpenAllocationInfo[0].hAllocation;r->kmresource=p->hKMResource.handle;r->runtime=rt.handle;
 if(planar(r->format))umd_diag("OpenPlanar %ux%u fmt=%u",r->width,r->height,(unsigned)r->format);
 imported_image(d,r);
}
void APIENTRY DestroyResource(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr) {
 Device *d=dev(h);ApiLock lk(d);
 ULONGLONG rt0=d->prof.enabled?prof_now():0;
 struct ResProfGuard{Device *d;ULONGLONG t0;~ResProfGuard(){if(d->prof.enabled && t0){d->prof.res_n++;d->prof.res_qpc+=prof_now()-t0;}}} rpg{d,rt0};
 Resource *r=res(hr);
 if(r->pending_vdec)vdec_flush_pending(d,r,~0u,1,true);
 cb_ring_detach(d,r,false);
 vb_ring_detach(d,r,false);
 if(r->non_dyn_cb_stage_mask) {
   for(UINT m=r->non_dyn_cb_stage_mask;m;m&=m-1) {
     UINT st=fast_ctz32(m);
     UINT dyn=st==STAGE_CS?CS_DYN_CB:GFX_DYN_CB[st];
     for(UINT slot=dyn;slot<16;slot++) {
       if(d->cb[st][slot]==r) {
         d->cb[st][slot]=nullptr;
         d->non_dyn_cb_mask[st]&=(uint16_t)~(1u<<slot);
       }
     }
     if(!d->non_dyn_cb_mask[st])d->non_dyn_cb_stages&=(uint8_t)~(1u<<st);
     r->non_dyn_cb_refs[st]=0;
   }
   r->non_dyn_cb_stage_mask=0;
 }
 for(UINT i=0;i<4;i++)if(d->so_targets[i]==r){d->so_targets[i]=nullptr;d->so_mask&=~(1u<<i);}
 if(r->so_counter.buffer){if(d->recording){d->temporary.push_back(std::move(r->so_counter));r->so_counter={};}else storage_recycle(d,r->so_counter);}
 if(r->storage.pending_clear){r->storage.pending_clear=0;clear_pending_remove(d,r);}
 if(r->allocation)flush(d,true);
 planar_mirrors_destroy(d,r);
 for(auto *views:{&r->blit_sources,&r->blit_targets})for(auto &v:*views)view_destroy(d,&v);
 if(r->storage.external)d->shared_access.erase(r->storage.address);
 if(d->recording){d->transient_bytes+=r->mapping.staging.size+r->storage.size;d->temporary.push_back(std::move(r->mapping.staging));d->temporary.push_back(std::move(r->storage));r->mapping.staging={};r->storage={};}
 else {storage_recycle(d,r->mapping.staging);storage_recycle(d,r->storage);}
 if(r->allocation){evict_allocation(d,r);D3DDDICB_DEALLOCATE a{};a.hResource=r->runtime;d->callbacks.pfnDeallocateCb(d->runtime,&a);}
 r->~Resource();
}
void APIENTRY ResourceMap(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,UINT sub,D3D10_DDI_MAP mode,UINT flags,D3D10DDI_MAPPED_SUBRESOURCE *out) {
 Device *d=dev(h);ApiLock lk(d);Resource *r=res(hr);memset(out,0,sizeof(*out));bool wait=!(flags&D3D10_DDI_MAP_FLAG_DONOTWAIT);
 ULONGLONG t0=d->prof.enabled?prof_now():0;
 struct MapProfGuard{Device *d;ULONGLONG t0;~MapProfGuard(){if(d->prof.enabled){d->prof.map_n++;d->prof.map_qpc+=prof_now()-t0;}}} mpg{d,t0};
 if(r->storage.buffer) {
   if(mode==D3D10_DDI_MAP_WRITE_DISCARD){if(!buffer_rename(d,r))return;}
   else if(mode==D3D10_DDI_MAP_WRITE_NOOVERWRITE) {
     Batch *cur=static_cast<Batch *>(d);
     if(r->cb_ring_owner && r->cb_ring_owner!=cur)cb_ring_detach(d,r,true);
     if(r->vb_ring_owner && r->vb_ring_owner!=cur)vb_ring_detach(d,r,true,true);
   } else {
     cb_ring_detach(d,r,true);
     vb_ring_detach(d,r,true);
     if(!wait_for(d,r->storage.used,wait))return;
   }
   if(r->cb_ring_map) {
     out->pData=r->cb_ring_map;out->RowPitch=out->DepthPitch=r->width;r->mapping.mode=mode;return;
   }
   if(r->vb_ring_map) {
     out->pData=r->vb_ring_map;out->RowPitch=out->DepthPitch=r->width;r->mapping.mode=mode;return;
   }
   if((mode==D3D10_DDI_MAP_READ || mode==D3D10_DDI_MAP_READWRITE) && !sync_memory(d,r->storage,true))return;
   out->pData=r->storage.map;out->RowPitch=out->DepthPitch=r->width;r->mapping.mode=mode;return;
 }
 if(sub>=r->levels*r->layers){error(d,E_INVALIDARG);return;}
 if(r->pending_vdec)vdec_flush_pending(d,r,r->levels?sub/r->levels:sub,1,false);
 if(d->prof.enabled)d->prof.map_img++;
 Mapping &m=r->mapping;
 if(m.pending) {
   if(!wait_for(d,m.pending,wait))return;
   if(m.sub==sub && m.mode==(UINT)mode && r->storage.used==m.pending) {
     if(!sync_memory(d,m.staging,true))return;m.pending=0;out->pData=m.staging.map;out->RowPitch=m.row;out->DepthPitch=m.slice;return;
   }
   m.pending=0;
 }
 bool read=mode==D3D10_DDI_MAP_READ || mode==D3D10_DDI_MAP_READWRITE;
 if(r->storage.map && (read || r->storage.used<=d->completed)) {
   if(!wait_for(d,r->storage.used,wait) || (read && !sync_memory(d,r->storage,true)))return;
   buffer_recycle(d,m.staging);auto layout=mapped_layout(d,r);m.mode=mode;
   out->pData=(char *)r->storage.map+layout.offset;out->RowPitch=(UINT)layout.rowPitch;out->DepthPitch=out->RowPitch*r->height;return;
 }
 if(read && !wait && !wait_for(d,r->storage.used,false))return;
 UINT level=sub%r->levels,width=std::max(1u,r->width>>level),height=std::max(1u,r->height>>level),depth=std::max(1u,r->depth>>level);
 buffer_recycle(d,m.staging);m.sub=sub;m.mode=mode;
 if(is_bc_format(r->format)) {
   m.row=((width+3)/4)*block_bytes(r->format);
   m.slice=m.row*((height+3)/4);
 } else {
   m.row=width*pixel_bytes(r->format);
   m.slice=m.row*(height+(planar(r->format)?height/2:0));
 }
 if(!buffer_create(d,m.staging,(VkDeviceSize)m.slice*depth,0,read))return;
 if(read) {
   access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,level,1,sub/r->levels,1);access(d,m.staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);VkBufferImageCopy copies[2]{};UINT count=image_copies(r,sub,0,0,0,width,height,depth,copies);
   d->vk.CmdCopyImageToBuffer(d->cmd,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,m.staging.buffer,count,copies);m.pending=d->next_submit;
   if(!wait_for(d,m.pending,wait) || !sync_memory(d,m.staging,true))return;m.pending=0;
 }
 out->pData=m.staging.map;out->RowPitch=m.row;out->DepthPitch=m.slice;
}
void APIENTRY ResourceUnmap(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,UINT) {
 Device *d=dev(h);ApiLock lk(d);Resource *r=res(hr);Mapping &m=r->mapping;
 if(r->storage.buffer) {
   if(r->cb_ring_owner) {
     if(m.mode!=D3D10_DDI_MAP_READ && r->cb_ring_storage && !r->cb_ring_storage->coherent)
       sync_memory(d,*r->cb_ring_storage,false,r->cb_ring_offset,r->width);
     return;
   }
   if(r->vb_ring_owner) {
     if(m.mode!=D3D10_DDI_MAP_READ && !r->vb_ring_owner->vb_ring.coherent)
       sync_memory(d,r->vb_ring_owner->vb_ring,false,r->vb_ring_offset,r->width);
     return;
   }
   if(m.mode!=D3D10_DDI_MAP_READ && sync_memory(d,r->storage,false) && r->storage.used<=d->completed){r->storage.stages=0;r->storage.access=0;}
   return;
 }
 if(!m.staging.buffer){if(r->storage.map && m.mode!=D3D10_DDI_MAP_READ)image_written(d,r->storage);return;}
 if(m.mode!=D3D10_DDI_MAP_READ) {
   if(!sync_memory(d,m.staging,false))return;
   UINT level=m.sub%r->levels;access(d,m.staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,level,1,m.sub/r->levels,1);VkBufferImageCopy copies[2]{};UINT count=image_copies(r,m.sub,0,0,0,std::max(1u,r->width>>level),std::max(1u,r->height>>level),std::max(1u,r->depth>>level),copies);
   d->vk.CmdCopyBufferToImage(d->cmd,m.staging.buffer,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,count,copies);d->temporary.push_back(std::move(m.staging));m.staging={};
 } else buffer_recycle(d,m.staging);
}
void APIENTRY ResourceUpdateSubResourceUP(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr,UINT sub,const D3D10_DDI_BOX *box,const void *data,UINT pitch,UINT slice) {
 Device *d=dev(h);ApiLock lk(d);Resource *r=res(hr);if(!data)return;
 ULONGLONG t0=d->prof.enabled?prof_now():0;
 struct UpdProfGuard{Device *d;ULONGLONG t0;~UpdProfGuard(){if(d->prof.enabled){d->prof.upd_n++;d->prof.upd_qpc+=prof_now()-t0;}}} upg{d,t0};
 if(r->storage.buffer) {
   UINT x=box?box->left:0,size=box?box->right-box->left:r->width;
   if(x>r->width || size>r->width-x){error(d,E_INVALIDARG);return;}
   if(!size)return;
   if(!x && size==r->width){
     if(!buffer_rename(d,r))return;
     if(r->cb_ring_map) {
       if(d->prof.enabled)d->prof.upd_cbr++;
       memcpy(r->cb_ring_map,data,size);
       if(r->cb_ring_storage && !r->cb_ring_storage->coherent)
         sync_memory(d,*r->cb_ring_storage,false,r->cb_ring_offset,size);
       return;
     }
     if(r->vb_ring_map) {
       if(d->prof.enabled)d->prof.upd_cbr++;
       memcpy(r->vb_ring_map,data,size);
       if(!r->vb_ring_owner->vb_ring.coherent)
         sync_memory(d,r->vb_ring_owner->vb_ring,false,r->vb_ring_offset,size);
       return;
     }
   } else {
     cb_ring_detach(d,r,true);
     vb_ring_detach(d,r,true);
     if((r->storage.used>d->completed) && !((x|size)&3) && size<=65536) {
       access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);d->vk.CmdUpdateBuffer(d->cmd,r->storage.buffer,x,size,data);return;
     } else if(r->storage.used>d->completed) {
       VkDeviceSize offset;Storage *staging=upload_space(d,size,offset);if(!staging)return;
       memcpy((char *)staging->map+offset,data,size);if(!sync_memory(d,*staging,false,offset,size))return;
       access(d,*staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
       VkBufferCopy copy{offset,x,size};d->vk.CmdCopyBuffer(d->cmd,staging->buffer,r->storage.buffer,1,&copy);return;
     }
   }
   memcpy((char *)r->storage.map+x,data,size);
   if(sync_memory(d,r->storage,false)){r->storage.stages=0;r->storage.access=0;}
   return;
 }
 if(d->prof.enabled)d->prof.upd_img++;
 image_upload(d,r,sub,box,data,pitch,slice,nullptr);
}
void image_upload(Device *d,Resource *r,UINT sub,const D3D10_DDI_BOX *box,const void *data,UINT pitch,UINT slice,const uint16_t *clear) {
 UINT level=sub%r->levels;
 UINT mip_w=std::max(1u,r->width>>level),mip_h=std::max(1u,r->height>>level),mip_d=std::max(1u,r->depth>>level);
 UINT x=box?box->left:0,y=box?box->top:0,z=box?box->front:0;
 UINT w=box?box->right-x:mip_w,height=box?box->bottom-y:mip_h,depth=box?box->back-z:mip_d;
 if(sub>=r->levels*r->layers || !w || !height || !depth || x>mip_w || y>mip_h || z>mip_d ||
    (planar(r->format) && ((x|y|w|height)&1))){error(d,E_INVALIDARG);return;}
 // BC 压缩纹理的 box 右/下边界在尾部 mip 可能按 4 对齐大于 mip_w/mip_h，按真实 mip 尺寸截断给 Vulkan
 UINT copy_w=std::min(w,mip_w-x),copy_h=std::min(height,mip_h-y),copy_d=std::min(depth,mip_d-z);
 if(!copy_w || !copy_h || !copy_d)return;
 bool bc=is_bc_format(r->format);
 UINT rows=bc?((copy_h+3)/4):(copy_h+(planar(r->format)?copy_h/2:0));
 UINT row=bc?(((copy_w+3)/4)*block_bytes(r->format)):(copy_w*pixel_bytes(r->format));
 if(!pitch)pitch=row;
 if(!slice)slice=pitch*rows;
 if(pitch<row){error(d,E_INVALIDARG);return;}
 VkDeviceSize size=(VkDeviceSize)row*rows*copy_d,offset=0;Storage *staging=nullptr;
 bool direct=!bc && r->storage.map && r->storage.used<=d->completed;
 VkDeviceSize target_pitch=row,target_slice=(VkDeviceSize)row*rows;char *mapped;
 if(direct) {
   auto layout=mapped_layout(d,r);target_pitch=layout.rowPitch;target_slice=target_pitch*r->height;
   mapped=(char *)r->storage.map+layout.offset+(VkDeviceSize)y*target_pitch+(VkDeviceSize)x*pixel_bytes(r->format);
 } else {
   staging=upload_space(d,size,offset);if(!staging)return;mapped=(char *)staging->map+offset;
 }
 if(clear) {
   UINT luma=copy_w*copy_h;
   if(r->format==DXGI_FORMAT_P010){auto *p=(uint16_t *)mapped;std::fill_n(p,luma,clear[0]);for(UINT i=0;i<luma/2;i+=2){p[luma+i]=clear[1];p[luma+i+1]=clear[2];}}
   else {auto *p=(uint8_t *)mapped;memset(p,clear[0],luma);for(UINT i=0;i<luma/2;i+=2){p[luma+i]=(uint8_t)clear[1];p[luma+i+1]=(uint8_t)clear[2];}}
 } else if(pitch==row && target_pitch==row && (copy_d==1 || slice==target_slice))memcpy(mapped,data,(size_t)size);
 else for(UINT iz=0;iz<copy_d;iz++)for(UINT iy=0;iy<rows;iy++)memcpy(mapped+(size_t)iz*target_slice+(size_t)iy*target_pitch,(const char *)data+(size_t)iz*slice+(size_t)iy*pitch,row);
 if(direct){image_written(d,r->storage);return;}
 if(!sync_memory(d,*staging,false,offset,size))return;
 if(!box && r->levels==1 && r->layers==1 && copy_w==mip_w && copy_h==mip_h && copy_d==mip_d)r->storage.needs_init_clear=false;
 access(d,*staging,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);access(d,r->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,level,1,sub/r->levels,1);
 VkBufferImageCopy copies[2]{};UINT count=image_copies(r,sub,x,y,z,copy_w,copy_h,copy_d,copies);for(UINT i=0;i<count;i++)copies[i].bufferOffset+=offset;
 d->vk.CmdCopyBufferToImage(d->cmd,staging->buffer,r->storage.image,VK_IMAGE_LAYOUT_GENERAL,count,copies);
 if(d->transient_bytes>=134217728 && flush(d))process_amortized(d);
}
void APIENTRY ResourceCopyRegion(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hd,UINT ds,UINT x,UINT y,UINT z,D3D10DDI_HRESOURCE hs,UINT ss,const D3D10_DDI_BOX *box) {
 Device *d=dev(h);ApiLock lk(d);if(d->prof.enabled)d->prof.copies++;Resource *dst=res(hd),*src=res(hs);
 if(src->pending_vdec)vdec_flush_pending(d,src,src->levels?ss/src->levels:ss,1,false);
 if(dst->pending_vdec)vdec_flush_pending(d,dst,dst->levels?ds/dst->levels:ds,1,true);
 if(capture_present_image(d,src))return;
 cb_ring_detach(d,src,true);cb_ring_detach(d,dst,true);
 vb_ring_detach(d,src,true);vb_ring_detach(d,dst,true);
 bool same=dst==src || (src->storage.external && src->storage.address==dst->storage.address);
 if(same && ds==ss && x==(box?box->left:0u) && y==(box?box->top:0u) && z==(box?box->front:0u))return;
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,ss%src->levels,1,ss/src->levels,1);access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,ds%dst->levels,1,ds/dst->levels,1);
 if(dst->storage.buffer && src->storage.buffer) {
   VkBufferCopy copy{box?(VkDeviceSize)box->left:0,x,box?(VkDeviceSize)(box->right-box->left):src->width};
   if(copy.size)d->vk.CmdCopyBuffer(d->cmd,src->storage.buffer,dst->storage.buffer,1,&copy);
 } else if(dst->storage.image && src->storage.image) {
   UINT level=ss%src->levels,sx=box?box->left:0,sy=box?box->top:0,sz=box?box->front:0;
   UINT smw=std::max(1u,src->width>>level),smh=std::max(1u,src->height>>level),smd=std::max(1u,src->depth>>level);
   UINT dlevel=ds%dst->levels,dmw=std::max(1u,dst->width>>dlevel),dmh=std::max(1u,dst->height>>dlevel),dmd=std::max(1u,dst->depth>>dlevel);
   VkImageCopy copy{};copy.srcSubresource={aspects(src->format),level,ss/src->levels,1};copy.dstSubresource={aspects(dst->format),dlevel,ds/dst->levels,1};copy.srcOffset={(INT)sx,(INT)sy,(INT)sz};copy.dstOffset={(INT)x,(INT)y,(INT)z};
   UINT ew=box?box->right-sx:smw,eh=box?box->bottom-sy:smh,ed=box?box->back-sz:smd;
   copy.extent={std::min(ew,std::min(smw-sx,dmw-x)),std::min(eh,std::min(smh-sy,dmh-y)),std::min(ed,std::min(smd-sz,dmd-z))};
   if(!copy.extent.width || !copy.extent.height || !copy.extent.depth)return;
   if(planar(src->format) || planar(dst->format)) {
     if(src->format!=dst->format || ((sx|sy|x|y|copy.extent.width|copy.extent.height)&1)){error(d,E_INVALIDARG);return;}
     copy.srcSubresource.aspectMask=copy.dstSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_0_BIT;
     d->vk.CmdCopyImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
     copy.srcSubresource.aspectMask=copy.dstSubresource.aspectMask=VK_IMAGE_ASPECT_PLANE_1_BIT;
     copy.srcOffset.x/=2;copy.srcOffset.y/=2;copy.dstOffset.x/=2;copy.dstOffset.y/=2;copy.extent.width/=2;copy.extent.height/=2;
   }
   d->vk.CmdCopyImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
 } else {error(d,DXGI_ERROR_UNSUPPORTED);return;}
}
void APIENTRY ResourceCopy(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE dst,D3D10DDI_HRESOURCE src) {
 Resource *r=res(src);for(UINT i=0;i<r->levels*r->layers;i++)ResourceCopyRegion(h,dst,i,0,0,0,src,i,nullptr);
}
BOOL APIENTRY ResourceIsStagingBusy(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr){Device *d=dev(h);ApiLock lk(d);Resource *r=res(hr);return !ready(d,std::max(r->storage.used,r->mapping.pending));}
void APIENTRY ResourceReadAfterWriteHazard(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hr) {
 Device *d=dev(h);ApiLock lk(d);Resource *r=res(hr);if(!r)return;
 VkPipelineStageFlags st=VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
 if(d->has_tessellation)st|=VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT|VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT;
 access(d,r->storage,st,r->storage.image?VK_ACCESS_SHADER_READ_BIT:VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_UNIFORM_READ_BIT|VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT);
}
void APIENTRY ShaderResourceViewReadAfterWriteHazard(D3D10DDI_HDEVICE h,D3D10DDI_HSHADERRESOURCEVIEW hv,D3D10DDI_HRESOURCE hr) {
 Device *d=dev(h);ApiLock lk(d);View *v=object<View>(hv);Resource *r=res(hr);if(!v || !r)return;
 VkPipelineStageFlags st=VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
 if(d->has_tessellation)st|=VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT|VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT;
 access(d,r->storage,st,VK_ACCESS_SHADER_READ_BIT,false,v->level,v->levels,v->layer,v->layers);
}
void APIENTRY ResourceResolveSubResource(D3D10DDI_HDEVICE h,D3D10DDI_HRESOURCE hd,UINT ds,D3D10DDI_HRESOURCE hs,UINT ss,DXGI_FORMAT) {
 Device *d=dev(h);ApiLock lk(d);Resource *dst=res(hd),*src=res(hs);
 if(!dst || !src || !dst->storage.image || !src->storage.image){error(d,E_INVALIDARG);return;}
 if(src->samples==1 && dst->samples==1){ResourceCopyRegion(h,hd,ds,0,0,0,hs,ss,nullptr);return;}
 UINT sl=ss%src->levels,dl=ds%dst->levels;
 access(d,src->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,false,sl,1,ss/src->levels,1);
 access(d,dst->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,dl,1,ds/dst->levels,1);
 VkImageResolve r{};
 r.srcSubresource={aspects(src->format),sl,ss/src->levels,1};
 r.dstSubresource={aspects(dst->format),dl,ds/dst->levels,1};
 r.extent={std::max(1u,src->width>>sl),std::max(1u,src->height>>sl),1};
 d->vk.CmdResolveImage(d->cmd,src->storage.image,VK_IMAGE_LAYOUT_GENERAL,dst->storage.image,VK_IMAGE_LAYOUT_GENERAL,1,&r);
}

SIZE_T APIENTRY CalcPrivateRenderTargetViewSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATERENDERTARGETVIEW *){return sizeof(View);}
SIZE_T APIENTRY CalcPrivateDepthStencilViewSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATEDEPTHSTENCILVIEW *){return sizeof(View);}
SIZE_T APIENTRY CalcPrivateShaderResourceViewSize(D3D10DDI_HDEVICE,const D3D10DDIARG_CREATESHADERRESOURCEVIEW *){return sizeof(View);}
static inline UINT clamp_layers(UINT first,UINT count,UINT total) {
 UINT rem=(first<total)?(total-first):1u;
 if(!count || count==~0u)return rem;
 return std::min(count,rem);
}
void APIENTRY CreateRenderTargetView(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATERENDERTARGETVIEW *p,D3D10DDI_HRENDERTARGETVIEW hv,D3D10DDI_HRTRENDERTARGETVIEW) {
 ApiLock lk(dev(h));auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;v->view_dimension=p->ResourceDimension;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER){v->first=p->Buffer.FirstElement;v->count=p->Buffer.NumElements;}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE1D){v->level=p->Tex1D.MipSlice;v->layer=p->Tex1D.FirstArraySlice;v->layers=clamp_layers(v->layer,p->Tex1D.ArraySize,v->resource->layers);}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE3D){v->level=p->Tex3D.MipSlice;v->layer=p->Tex3D.FirstW;v->layers=clamp_layers(v->layer,p->Tex3D.WSize,std::max(1u,v->resource->depth>>v->level));}
 else {v->level=p->Tex2D.MipSlice;v->layer=p->Tex2D.FirstArraySlice;v->layers=clamp_layers(v->layer,p->Tex2D.ArraySize,v->resource->layers);}
 view_create(dev(h),v);
}
void APIENTRY CreateDepthStencilView(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATEDEPTHSTENCILVIEW *p,D3D10DDI_HDEPTHSTENCILVIEW hv,D3D10DDI_HRTDEPTHSTENCILVIEW) {
 ApiLock lk(dev(h));auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;v->view_dimension=p->ResourceDimension;
 if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE1D){v->level=p->Tex1D.MipSlice;v->layer=p->Tex1D.FirstArraySlice;v->layers=clamp_layers(v->layer,p->Tex1D.ArraySize,v->resource->layers);}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURECUBE){v->level=p->TexCube.MipSlice;v->layer=p->TexCube.FirstArraySlice;v->layers=clamp_layers(v->layer,p->TexCube.ArraySize,v->resource->layers);}
 else {v->level=p->Tex2D.MipSlice;v->layer=p->Tex2D.FirstArraySlice;v->layers=clamp_layers(v->layer,p->Tex2D.ArraySize,v->resource->layers);}
 view_create(dev(h),v);
}
void APIENTRY CreateShaderResourceView(D3D10DDI_HDEVICE h,const D3D10DDIARG_CREATESHADERRESOURCEVIEW *p,D3D10DDI_HSHADERRESOURCEVIEW hv,D3D10DDI_HRTSHADERRESOURCEVIEW) {
 ApiLock lk(dev(h));auto *v=new(hv.pDrvPrivate) View{};v->resource=res(p->hDrvResource);v->format=p->Format;v->view_dimension=p->ResourceDimension;
 if(p->ResourceDimension==D3D10DDIRESOURCE_BUFFER){v->first=p->Buffer.FirstElement;v->count=p->Buffer.NumElements;}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE1D){v->level=p->Tex1D.MostDetailedMip;v->levels=p->Tex1D.MipLevels;v->layer=p->Tex1D.FirstArraySlice;v->layers=clamp_layers(v->layer,p->Tex1D.ArraySize,v->resource->layers);}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURE3D){v->level=p->Tex3D.MostDetailedMip;v->levels=p->Tex3D.MipLevels;v->layer=0;v->layers=1;}
 else if(p->ResourceDimension==D3D10DDIRESOURCE_TEXTURECUBE){v->level=p->TexCube.MostDetailedMip;v->levels=p->TexCube.MipLevels;v->layer=0;v->layers=6;}
 else {v->level=p->Tex2D.MostDetailedMip;v->levels=p->Tex2D.MipLevels;v->layer=p->Tex2D.FirstArraySlice;v->layers=clamp_layers(v->layer,p->Tex2D.ArraySize,v->resource->layers);}
 if(p->ResourceDimension!=D3D10DDIRESOURCE_BUFFER && (v->levels==~0u || !v->levels))v->levels=v->resource->levels>v->level?(v->resource->levels-v->level):1u;
 view_create(dev(h),v,true);
}
void APIENTRY DestroyRenderTargetView(D3D10DDI_HDEVICE h,D3D10DDI_HRENDERTARGETVIEW hv){Device *d=dev(h);ApiLock lk(d);View *v=object<View>(hv);view_destroy(d,v);v->~View();}
void APIENTRY DestroyDepthStencilView(D3D10DDI_HDEVICE h,D3D10DDI_HDEPTHSTENCILVIEW hv){Device *d=dev(h);ApiLock lk(d);View *v=object<View>(hv);view_destroy(d,v);v->~View();}
void APIENTRY DestroyShaderResourceView(D3D10DDI_HDEVICE h,D3D10DDI_HSHADERRESOURCEVIEW hv){Device *d=dev(h);ApiLock lk(d);View *v=object<View>(hv);view_destroy(d,v);v->~View();}
bool clear_attachment(Device *d,View *v,const VkClearAttachment &value) {
 if(!d->render_pass || v->layers!=1)return false;
 VkClearAttachment clear=value;bool found=false;
 if(clear.aspectMask==VK_IMAGE_ASPECT_COLOR_BIT) {
   UINT position=0;
   for(UINT i=0;i<d->pass_targets;i++)if(d->pass_formats[i]!=VK_FORMAT_UNDEFINED) {
     if(d->pass_views[position++]==v->image){clear.colorAttachment=i;found=true;break;}
   }
 } else found=d->pass_formats[8]!=VK_FORMAT_UNDEFINED && d->pass_views.back()==v->image;
 if(!found)return false;
 VkClearRect rect{{{0,0},{std::max(1u,v->resource->width>>v->level),std::max(1u,v->resource->height>>v->level)}},0,1};
 d->vk.CmdClearAttachments(d->cmd,1,&clear,1,&rect);v->resource->storage.discarded=0;return true;
}
void APIENTRY ClearRenderTargetView(D3D10DDI_HDEVICE h,D3D10DDI_HRENDERTARGETVIEW hv,FLOAT color[4]) {
 Device *d=dev(h);ApiLock lk(d);if(predicate_skip(d))return;
 if(d->prof.enabled)d->prof.clears++;
 View *v=object<View>(hv);if(!view_create(d,v))return;
 if(v->resource->samples==1 && v->layers==1) {
   if(d->targets_dirty)end_pass(d);
   if(d->render_pass && d->pass_targets==1 && d->pass_formats[8]==VK_FORMAT_UNDEFINED && d->pass_views.size()==1 && d->pass_views[0]==v->image) {
     // 单颜色附件全屏清屏时结束旧 Pass 改走 LOAD_OP_CLEAR，触发 GMEM/UBWC 硬件 Fast-Clear
     end_pass(d);
   } else {
     VkClearAttachment ca{};ca.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;fill_clear_color(v->format,color,ca.clearValue.color);
     if(clear_attachment(d,v,ca))return;
   }
   Storage &s=v->resource->storage;
   if(s.pending_clear && (s.clear_level!=v->level || s.clear_layer!=v->layer))flush_storage_clear(d,s);
   if(v->resource->levels==1 && v->resource->layers==1)s.needs_init_clear=false;
   s.clear_level=v->level;s.clear_layer=v->layer;fill_clear_color(v->format,color,s.clear_color);
   if(!s.pending_clear)clear_pending_add(d,v->resource);
   s.pending_clear|=VK_IMAGE_ASPECT_COLOR_BIT;
   d->pass_targets_synced=false;
   return;
 }
 if(v->resource->samples>1) {
   VkClearAttachment clear{};clear.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;fill_clear_color(v->format,color,clear.clearValue.color);
   std::array<VkImageView,1> views{v->image};std::array<VkFormat,9> formats{};formats[0]=format(v->format);
   VkRenderPass pass=render_pass(d,formats,1,{},v->resource->samples);if(!pass)return;
   end_pass(d);access(d,v->resource->storage,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true,v->level,1,v->layer,v->layers);
   UINT w=std::max(1u,v->resource->width>>v->level),ht=std::max(1u,v->resource->height>>v->level),ly=v->layers?v->layers:1u;
   if(!begin_pass(d,pass,views,formats,w,ht,1,v->resource->samples,{},ly))return;
   VkClearRect rect{{{0,0},{w,ht}},0,ly};d->vk.CmdClearAttachments(d->cmd,1,&clear,1,&rect);v->resource->storage.discarded=0;end_pass(d);return;
 }
 if(v->resource->levels==1 && v->resource->layers==1)v->resource->storage.needs_init_clear=false;
 access(d,v->resource->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v->level,1,v->layer,v->layers);VkClearColorValue c{};fill_clear_color(v->format,color,c);VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,v->level,1,v->layer,v->layers};
 d->vk.CmdClearColorImage(d->cmd,v->resource->storage.image,VK_IMAGE_LAYOUT_GENERAL,&c,1,&range);
}
void APIENTRY ClearDepthStencilView(D3D10DDI_HDEVICE h,D3D10DDI_HDEPTHSTENCILVIEW hv,UINT flags,FLOAT depth,UINT8 stencil) {
 Device *d=dev(h);ApiLock lk(d);if(predicate_skip(d))return;
 if(d->prof.enabled)d->prof.clears++;
 View *v=object<View>(hv);if(!view_create(d,v))return;
 VkImageAspectFlags aspect=(flags&D3D10_DDI_CLEAR_DEPTH?VK_IMAGE_ASPECT_DEPTH_BIT:0u)|(flags&D3D10_DDI_CLEAR_STENCIL?VK_IMAGE_ASPECT_STENCIL_BIT:0u);
 if(!aspect)return;
 if(v->resource->samples==1 && v->layers==1) {
   if(d->targets_dirty)end_pass(d);
   Storage &s=v->resource->storage;
   if(d->render_pass && d->pass_formats[8]!=VK_FORMAT_UNDEFINED && !d->pass_views.empty() && d->pass_views.back()==v->image) {
     if(aspect&VK_IMAGE_ASPECT_DEPTH_BIT) {
       // 含深度清除时结束旧 Pass 改走 LOAD_OP_CLEAR，避免 vkCmdClearAttachments 禁用 Adreno 830 硬件 LRZ 与 LRZ Fast-Clear
       end_pass(d);
     } else {
       VkClearAttachment ca{};ca.aspectMask=aspect;ca.clearValue.depthStencil={depth,stencil};
       if(clear_attachment(d,v,ca))return;
     }
   }
   if(s.pending_clear && (s.clear_level!=v->level || s.clear_layer!=v->layer))flush_storage_clear(d,s);
   s.clear_level=v->level;s.clear_layer=v->layer;
   if(aspect&VK_IMAGE_ASPECT_DEPTH_BIT)s.clear_ds.depth=depth;
   if(aspect&VK_IMAGE_ASPECT_STENCIL_BIT)s.clear_ds.stencil=stencil;
   if(!s.pending_clear)clear_pending_add(d,v->resource);
   s.pending_clear|=aspect;
   d->pass_targets_synced=false;
   if(v->resource->levels==1 && v->resource->layers==1 && (s.pending_clear&s.aspects)==s.aspects)s.needs_init_clear=false;
   return;
 }
 if(v->resource->samples>1) {
   VkClearAttachment clear{};clear.aspectMask=aspect;clear.clearValue.depthStencil={depth,stencil};
   std::array<VkImageView,1> views{v->image};std::array<VkFormat,9> formats{};formats[8]=format(v->format);
   VkRenderPass pass=render_pass(d,formats,0,{},v->resource->samples);if(!pass)return;
   end_pass(d);access(d,v->resource->storage,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,true,v->level,1,v->layer,v->layers);
   UINT w=std::max(1u,v->resource->width>>v->level),ht=std::max(1u,v->resource->height>>v->level),ly=v->layers?v->layers:1u;
   if(!begin_pass(d,pass,views,formats,w,ht,0,v->resource->samples,{},ly))return;
   VkClearRect rect{{{0,0},{w,ht}},0,ly};d->vk.CmdClearAttachments(d->cmd,1,&clear,1,&rect);v->resource->storage.discarded=0;end_pass(d);return;
 }
 if(v->resource->levels==1 && v->resource->layers==1 && (aspect&v->resource->storage.aspects)==v->resource->storage.aspects)v->resource->storage.needs_init_clear=false;
 access(d,v->resource->storage,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,false,v->level,1,v->layer,v->layers);VkClearDepthStencilValue value{depth,stencil};VkImageSubresourceRange range{aspect,v->level,1,v->layer,v->layers};
 d->vk.CmdClearDepthStencilImage(d->cmd,v->resource->storage.image,VK_IMAGE_LAYOUT_GENERAL,&value,1,&range);
}
