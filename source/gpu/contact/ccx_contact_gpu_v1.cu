#define CCX_CONTACT_GPU_BUILD
#include "ccx_contact_gpu.h"
#include "v100_identity.h"
#include <cuda_runtime.h>
#include <cub/device/device_radix_sort.cuh>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cfenv>
#include <cstdio>
#include <new>
#include <vector>
#include <xmmintrin.h>
#include <limits>

namespace {
using Clock=std::chrono::steady_clock;
constexpr uint64_t GiB=uint64_t(1)<<30;
constexpr uint64_t HardCap=6*GiB, Reserve=GiB;
constexpr uint64_t InvalidKey=~uint64_t(0);
struct Decline {int code;};
static void cuda_check(cudaError_t e,const char* stage) {
    if(e==cudaSuccess) return;
    if(e==cudaErrorMemoryAllocation) {
        // A declined allocation is not a sticky launch failure on a later
        // independent batch. Consume only the just-returned runtime status.
        cudaError_t pending=cudaGetLastError();
        if(pending!=cudaSuccess&&pending!=cudaErrorMemoryAllocation) {
            std::fprintf(stderr,"[CCX-contactGPU] fatal pending=%d %s\n",int(pending),cudaGetErrorString(pending));
            throw Decline{CCX_CONTACT_GPU_FATAL};
        }
        throw Decline{CCX_CONTACT_GPU_ALLOCATION};
    }
    std::fprintf(stderr,"[CCX-contactGPU] fatal stage=%s cuda=%d %s\n",stage,int(e),cudaGetErrorString(e));
    throw Decline{CCX_CONTACT_GPU_FATAL};
}
static double seconds(Clock::time_point a) {return std::chrono::duration<double>(Clock::now()-a).count();}
static uint64_t add_bytes(uint64_t a,uint64_t b) {
    if(a>UINT64_MAX-b) throw Decline{CCX_CONTACT_GPU_CAPACITY}; return a+b;
}
static uint64_t mul_bytes(uint64_t a,uint64_t b) {
    if(b&&a>UINT64_MAX/b) throw Decline{CCX_CONTACT_GPU_CAPACITY}; return a*b;
}
struct DeviceResources {
    void* blocks[16]{};unsigned count=0;uint64_t bytes=0;
    cudaStream_t stream=nullptr;cudaEvent_t event[4]{};
    void* allocate(uint64_t n) {
        if(!n) return nullptr;
        if(count>=16||n>SIZE_MAX) throw Decline{CCX_CONTACT_GPU_CAPACITY};
        void* p=nullptr;cuda_check(cudaMalloc(&p,size_t(n)),"allocate");
        blocks[count++]=p;bytes+=n;return p;
    }
    bool clear() {
        bool ok=true;
        if(stream&&cudaStreamSynchronize(stream)!=cudaSuccess) ok=false;
        while(count) if(cudaFree(blocks[--count])!=cudaSuccess) ok=false;
        for(auto& e:event) if(e) {if(cudaEventDestroy(e)!=cudaSuccess)ok=false;e=nullptr;}
        if(stream){if(cudaStreamDestroy(stream)!=cudaSuccess)ok=false;stream=nullptr;}
        return ok;
    }
};
__device__ static void problem(int* error,int code) {atomicCAS(error,0,code);}
__device__ static double raw_value(const CCXContactPacketV1& p,int row,int col) {
    const int k=row/3,l=col/3,i=row%3,j=col%3;
    double weight;
    if(k<p.nm) {
        if(l<p.nm) weight=__dmul_rn(p.wm[k],p.wm[l]);
        else weight=__dmul_rn(-p.ws[l-p.nm],p.wm[k]);
    } else {
        if(l<p.nm) weight=__dmul_rn(-p.ws[k-p.nm],p.wm[l]);
        else weight=__dmul_rn(p.ws[k-p.nm],p.ws[l-p.nm]);
    }
    return __dmul_rn(weight,p.core[i+3*j]);
}
__device__ static double packet_value(const CCXContactPacketV1& p,int row,int col) {
    double v=raw_value(p,row,col);
    if((p.flags&CCX_CONTACT_PACKET_SYMMETRIZE_UPPER)&&row<col)
        v=__dmul_rn(__dadd_rn(v,raw_value(p,col,row)),0.5);
    return v;
}
__global__ static void validate_csc(const int32_t* jq,const int32_t* rows,
                                   uint32_t n,uint32_t used,int* error) {
    for(uint32_t col=blockIdx.x*blockDim.x+threadIdx.x;col<n;col+=gridDim.x*blockDim.x) {
        int a=jq[col],b=jq[col+1];
        if(a<1||b<a||uint64_t(b)>uint64_t(used)+1) {problem(error,CCX_CONTACT_GPU_STRUCTURE);continue;}
        int prev=int(col)+1;
        for(int k=a-1;k<b-1;++k) {
            int row=rows[k];
            if(row<=prev||row>int(n)) {problem(error,CCX_CONTACT_GPU_STRUCTURE);break;}
            prev=row;
        }
    }
}
__device__ static uint64_t compact_index(uint32_t slot,uint32_t neq,uint32_t diag_tiles,
                                        const int32_t* tile_map,int* error) {
    uint32_t local=slot<neq?slot:slot-neq;
    uint32_t tile=(slot<neq?0:diag_tiles)+(local>>8);
    int32_t compact=tile_map[tile];
    if(compact<0) {problem(error,CCX_CONTACT_GPU_STRUCTURE);return InvalidKey;}
    return uint64_t(compact)*CCX_CONTACT_GPU_TILE+(local&255);
}
__global__ static void generate_records(const CCXContactGpuItemV1* items,const uint32_t* offsets,
    uint32_t packets,uint32_t neq,uint32_t upper_offset,uint32_t diag_tiles,
    const int32_t* jq,const int32_t* rows,const int32_t* tile_map,
    uint64_t* keys,uint32_t* refs,int* error) {
    uint32_t p=blockIdx.x;
    if(p>=packets)return;
    const auto& item=items[p];
    int ndof=3*(item.packet.nm+item.packet.ns);
    for(int local=threadIdx.x;local<ndof*ndof;local+=blockDim.x) {
        uint32_t at=offsets[p]+local;
        keys[at]=InvalidKey;refs[at]=0;
        int jj=local/ndof,ll=local%ndof;
        int a=item.dof[jj],b=item.dof[ll];
        if(a<=0||b<=0) continue;
        uint32_t slot;
        if(a==b)slot=uint32_t(a-1);
        else {
            int row=a>b?a:b,col=a>b?b:a;
            int low=jq[col-1]-1,high=jq[col]-1;
            // nident selects the last <= row. Strict CSC validation makes
            // this unique and also guarantees every address is in bounds.
            int begin=low;
            while(low<high){int mid=low+(high-low)/2;if(rows[mid]<=row)low=mid+1;else high=mid;}
            int index=low-1;
            if(index<begin||rows[index]!=row){problem(error,CCX_CONTACT_GPU_STRUCTURE);continue;}
            slot=neq+uint32_t(index)+(a<b?upper_offset:0);
        }
        if(compact_index(slot,neq,diag_tiles,tile_map,error)==InvalidKey)continue;
        keys[at]=(uint64_t(item.worker)<<32)|slot;
        refs[at]=(p<<12)|(uint32_t(jj)<<6)|uint32_t(ll);
    }
}
__global__ static void ordered_groups(const uint64_t* keys,const uint32_t* refs,uint32_t entries,
    const CCXContactGpuItemV1* items,uint32_t neq,uint32_t diag_tiles,
    const int32_t* tile_map,uint64_t stride,double* accumulator,int* error) {
    for(uint32_t at=blockIdx.x*blockDim.x+threadIdx.x;at<entries;at+=gridDim.x*blockDim.x) {
        uint64_t key=keys[at];
        if(key==InvalidKey||(at&&keys[at-1]==key))continue;
        uint32_t worker=uint32_t(key>>32),slot=uint32_t(key);
        uint64_t compact=compact_index(slot,neq,diag_tiles,tile_map,error);
        if(compact==InvalidKey)continue;
        double sum=accumulator[uint64_t(worker)*stride+compact];
        // The previous chunk's value is the INITIAL value, not a subtotal
        // added later. Stable sort preserves the original element/jj/ll order.
        for(uint32_t k=at;k<entries&&keys[k]==key;++k) {
            uint32_t ref=refs[k];int row=(ref>>6)&63,col=ref&63;
            const auto& item=items[ref>>12];
            double value=packet_value(item.packet,row,col);
            if(item.dof[row]==item.dof[col]&&row!=col)value=__dmul_rn(2.0,value);
            sum=__dadd_rn(sum,value);
        }
        if(!isfinite(sum)){problem(error,CCX_CONTACT_GPU_NUMERIC);continue;}
        accumulator[uint64_t(worker)*stride+compact]=sum;
    }
}
static bool face_nodes(int n){return n==3||n==4||n==6||n==8;}
struct HostPlan {
    uint64_t au_count=0,stride=0,output_bytes=0,used=0,total_entries=0;
    uint32_t diag_tiles=0,workers_mask=0;
    std::vector<uint64_t> prefix;
};
static HostPlan preflight(const CCXContactGpuInputV1& a, bool host_output_allowed=false) {
    if(a.abi_version!=CCX_CONTACT_GPU_ABI_V1||a.struct_bytes!=sizeof(a)||a.output_struct_bytes!=sizeof(CCXContactGpuOutputV1)||a.reserved||a.workers<1||a.workers>32||
       a.neq>INT32_MAX||a.lower_count>INT32_MAX||a.upper_offset<a.lower_count||
       a.irow_count>INT32_MAX||a.item_count>UINT32_MAX||a.chunk_packets>(1u<<20)||
       !a.jq||(a.item_count&&!a.items)||!a.alloc||!a.release||
       std::fegetround()!=FE_TONEAREST||(_mm_getcsr()&((1u<<15)|(1u<<6)|(3u<<13))))throw Decline{CCX_CONTACT_GPU_SCOPE};
    HostPlan p;
    p.au_count=uint64_t(a.lower_count)+a.upper_offset;
    if(uint64_t(a.neq)+p.au_count>UINT32_MAX)throw Decline{CCX_CONTACT_GPU_SCOPE};
    p.diag_tiles=uint32_t((uint64_t(a.neq)+255)/256);
    uint64_t tiles=p.diag_tiles+(p.au_count+255)/256;
    if(a.tile_count!=tiles||(tiles&&!a.tile_to_compact)||a.compact_tiles>tiles)throw Decline{CCX_CONTACT_GPU_SCOPE};
    uint32_t next=0;
    for(uint64_t b=0;b<tiles;++b) {
        int32_t k=a.tile_to_compact[b];
        if(k!=-1){if(k<0||uint32_t(k)!=next++)throw Decline{CCX_CONTACT_GPU_STRUCTURE};}
    }
    if(next!=a.compact_tiles||a.jq[0]!=1||a.jq[a.neq]<1||uint64_t(a.jq[a.neq]-1)!=a.irow_count||
       a.irow_count>a.lower_count||(a.irow_count&&!a.irow))throw Decline{CCX_CONTACT_GPU_STRUCTURE};
    p.used=a.irow_count;p.stride=mul_bytes(a.compact_tiles,256);
    p.output_bytes=mul_bytes(mul_bytes(p.stride,a.workers),sizeof(double));
    if(p.output_bytes>HardCap&&!host_output_allowed)throw Decline{CCX_CONTACT_GPU_CAPACITY};
    p.prefix.resize(size_t(a.item_count)+1);p.prefix[0]=0;
    uint64_t previous[32]{};bool seen[32]{};
    for(uint64_t i=0;i<a.item_count;++i) {
        const auto& x=a.items[i];const auto& q=x.packet;
        if(q.abi_version!=CCX_CONTACT_PACKET_ABI_V1||!face_nodes(q.nm)||!face_nodes(q.ns)||
           (q.flags&~uint32_t(CCX_CONTACT_PACKET_SYMMETRIZE_UPPER))||x.reserved||x.worker>=a.workers)
            throw Decline{CCX_CONTACT_GPU_SCOPE};
        if(seen[x.worker]&&x.ordinal<=previous[x.worker])throw Decline{CCX_CONTACT_GPU_SCOPE};
        seen[x.worker]=true;previous[x.worker]=x.ordinal;p.workers_mask|=1u<<x.worker;
        for(double v:q.core)if(!std::isfinite(v))throw Decline{CCX_CONTACT_GPU_NUMERIC};
        for(int k=0;k<q.nm;++k)if(!std::isfinite(q.wm[k]))throw Decline{CCX_CONTACT_GPU_NUMERIC};
        for(int k=0;k<q.ns;++k)if(!std::isfinite(q.ws[k]))throw Decline{CCX_CONTACT_GPU_NUMERIC};
        int nd=3*(q.nm+q.ns);
        for(int k=0;k<nd;++k)if(x.dof[k]>int(a.neq)||(x.dof[k]<0&&(x.dof[k]%2)))throw Decline{CCX_CONTACT_GPU_SCOPE};
        p.prefix[size_t(i)+1]=add_bytes(p.prefix[size_t(i)],uint64_t(nd)*nd);
    }
    p.total_entries=p.prefix.back();return p;
}
static uint32_t largest_chunk(const HostPlan& p,uint64_t count,uint32_t packets) {
    uint64_t maximum=0;
    for(uint64_t begin=0;begin<count;begin+=packets) {
        uint64_t end=std::min(count,begin+packets);
        maximum=std::max(maximum,p.prefix[size_t(end)]-p.prefix[size_t(begin)]);
    }
    if(maximum>INT32_MAX)return 0;
    return uint32_t(maximum);
}
}

extern "C" __declspec(dllexport) uint32_t CCX_CONTACT_CALL ccx_contact_gpu_abi_version(void) {
    return CCX_CONTACT_GPU_ABI_V1;
}
extern "C" __declspec(dllexport) int CCX_CONTACT_CALL ccx_contact_gpu_accumulate(
    const CCXContactGpuInputV1* input,CCXContactGpuOutputV1* output) {
    if(!input||!output)return CCX_CONTACT_GPU_SCOPE;
    DeviceResources device;
    double* hidden=nullptr;
    CCXContactGpuOutputV1 result{};
    int status=CCX_CONTACT_GPU_OK;
    const auto start=Clock::now();
    try {
        const auto& a=*input;
        HostPlan p=preflight(a);
        result.stats.cpu_preflight_seconds=seconds(start);
        result.values_per_worker=p.stride;
        auto& stats=result.stats;
        stats.entries=p.total_entries;stats.output_bytes=p.output_bytes;stats.packet_workers_mask=p.workers_mask;
        if(!a.item_count) {
            if(p.output_bytes){hidden=static_cast<double*>(a.alloc(a.allocator_context,size_t(p.output_bytes)));
                if(!hidden)throw Decline{CCX_CONTACT_GPU_ALLOCATION};std::memset(hidden,0,size_t(p.output_bytes));}
        } else {
            int count=0;cudaError_t availability=cudaGetDeviceCount(&count);
            if(availability==cudaErrorNoDevice||availability==cudaErrorInsufficientDriver)
                throw Decline{CCX_CONTACT_GPU_UNAVAILABLE};
            cuda_check(availability,"device_count");
            // The launcher exposes exactly the selected V100. Never select an
            // unrelated device as a fallback, and do not reset the CUDA context.
            if(count!=1)throw Decline{CCX_CONTACT_GPU_UNAVAILABLE};
            cuda_check(cudaSetDevice(0),"set_device");
            cudaDeviceProp prop{};cuda_check(cudaGetDeviceProperties(&prop,0),"device_properties");
            if(!ppm_v100::supported(prop.name,prop.major,prop.minor))throw Decline{CCX_CONTACT_GPU_UNAVAILABLE};
            cuda_check(cudaStreamCreateWithFlags(&device.stream,cudaStreamNonBlocking),"stream");
            for(auto& e:device.event)cuda_check(cudaEventCreate(&e),"event");
            size_t free_bytes=0,total_bytes=0;cuda_check(cudaMemGetInfo(&free_bytes,&total_bytes),"memory_info");
            if(free_bytes<=Reserve)throw Decline{CCX_CONTACT_GPU_CAPACITY};
            uint64_t cap=std::min(HardCap,a.max_device_bytes?a.max_device_bytes:HardCap);
            cap=std::min(cap,uint64_t(free_bytes)-Reserve);
            uint64_t persistent=add_bytes(p.output_bytes,mul_bytes(uint64_t(a.neq)+1,4));
            persistent=add_bytes(persistent,mul_bytes(p.used,4));
            persistent=add_bytes(persistent,mul_bytes(a.tile_count,4));persistent=add_bytes(persistent,4);
            uint32_t chunk=uint32_t(std::min(a.item_count,uint64_t(a.chunk_packets?a.chunk_packets:4096)));
            uint32_t max_entries=0;size_t temp_bytes=0;uint64_t peak=0;
            int sort_bits=32;for(uint32_t w=a.workers-1;w;w>>=1)++sort_bits;
            // Unused high worker bits are zero for every valid key. The
            // all-ones sentinel still sorts last because no valid global slot
            // is UINT32_MAX; both the size query and execution use this range.
            for(;;) {
                max_entries=largest_chunk(p,a.item_count,chunk);
                if(max_entries) {
                    cub::DoubleBuffer<uint64_t> keys(nullptr,nullptr);cub::DoubleBuffer<uint32_t> refs(nullptr,nullptr);
                    temp_bytes=0;
                    cuda_check(cub::DeviceRadixSort::SortPairs(nullptr,temp_bytes,keys,refs,int(max_entries),0,sort_bits,device.stream),"sort_size");
                    peak=add_bytes(persistent,mul_bytes(chunk,sizeof(CCXContactGpuItemV1)));
                    peak=add_bytes(peak,mul_bytes(uint64_t(chunk)+1,4));
                    peak=add_bytes(peak,mul_bytes(max_entries,24));peak=add_bytes(peak,temp_bytes);
                    if(peak<=cap)break;
                }
                if(chunk<=1)throw Decline{CCX_CONTACT_GPU_CAPACITY};
                chunk=(chunk+1)/2;
            }
            stats.selected_chunk_packets=chunk;
            auto d_jq=static_cast<int32_t*>(device.allocate((uint64_t(a.neq)+1)*4));
            auto d_rows=static_cast<int32_t*>(device.allocate(p.used*4));
            auto d_tiles=static_cast<int32_t*>(device.allocate(a.tile_count*4));
            auto d_acc=static_cast<double*>(device.allocate(p.output_bytes));
            auto d_error=static_cast<int*>(device.allocate(4));
            auto d_items=static_cast<CCXContactGpuItemV1*>(device.allocate(uint64_t(chunk)*sizeof(CCXContactGpuItemV1)));
            auto d_offsets=static_cast<uint32_t*>(device.allocate((uint64_t(chunk)+1)*4));
            auto key0=static_cast<uint64_t*>(device.allocate(uint64_t(max_entries)*8));
            auto key1=static_cast<uint64_t*>(device.allocate(uint64_t(max_entries)*8));
            auto ref0=static_cast<uint32_t*>(device.allocate(uint64_t(max_entries)*4));
            auto ref1=static_cast<uint32_t*>(device.allocate(uint64_t(max_entries)*4));
            void* temporary=device.allocate(temp_bytes);
            stats.device_peak_bytes=device.bytes;
            if(device.bytes!=peak)throw Decline{CCX_CONTACT_GPU_FATAL};
            auto upload=Clock::now();
            cuda_check(cudaMemcpyAsync(d_jq,a.jq,(size_t(a.neq)+1)*4,cudaMemcpyHostToDevice,device.stream),"upload_jq");
            if(p.used)cuda_check(cudaMemcpyAsync(d_rows,a.irow,size_t(p.used)*4,cudaMemcpyHostToDevice,device.stream),"upload_rows");
            if(a.tile_count)cuda_check(cudaMemcpyAsync(d_tiles,a.tile_to_compact,size_t(a.tile_count)*4,cudaMemcpyHostToDevice,device.stream),"upload_tiles");
            if(p.output_bytes)cuda_check(cudaMemsetAsync(d_acc,0,size_t(p.output_bytes),device.stream),"zero_private");
            cuda_check(cudaMemsetAsync(d_error,0,4,device.stream),"zero_error");
            if(a.neq)validate_csc<<<std::min(uint32_t(4096),(a.neq+127)/128),128,0,device.stream>>>(d_jq,d_rows,a.neq,uint32_t(p.used),d_error);
            cuda_check(cudaPeekAtLastError(),"validate_csc");
            int error=0;cuda_check(cudaMemcpyAsync(&error,d_error,4,cudaMemcpyDeviceToHost,device.stream),"validate_status");
            cuda_check(cudaStreamSynchronize(device.stream),"validate_sync");
            stats.upload_seconds+=seconds(upload);
            if(error)throw Decline{error};
            std::vector<uint32_t> offsets(size_t(chunk)+1);
            for(uint64_t begin=0;begin<a.item_count;begin+=chunk) {
                uint32_t packets=uint32_t(std::min(uint64_t(chunk),a.item_count-begin));
                for(uint32_t i=0;i<=packets;++i)offsets[i]=uint32_t(p.prefix[size_t(begin+i)]-p.prefix[size_t(begin)]);
                uint32_t entries=offsets[packets];
                upload=Clock::now();
                cuda_check(cudaMemcpyAsync(d_items,a.items+begin,size_t(packets)*sizeof(CCXContactGpuItemV1),cudaMemcpyHostToDevice,device.stream),"upload_items");
                cuda_check(cudaMemcpyAsync(d_offsets,offsets.data(),(size_t(packets)+1)*4,cudaMemcpyHostToDevice,device.stream),"upload_offsets");
                cuda_check(cudaEventRecord(device.event[0],device.stream),"event_generate_begin");
                stats.upload_seconds+=seconds(upload);
                generate_records<<<packets,128,0,device.stream>>>(d_items,d_offsets,packets,a.neq,a.upper_offset,p.diag_tiles,d_jq,d_rows,d_tiles,key0,ref0,d_error);
                cuda_check(cudaPeekAtLastError(),"generate_records");
                cuda_check(cudaEventRecord(device.event[1],device.stream),"event_generate_end");
                cub::DoubleBuffer<uint64_t> keys(key0,key1);cub::DoubleBuffer<uint32_t> refs(ref0,ref1);
                size_t available=temp_bytes;
                cuda_check(cub::DeviceRadixSort::SortPairs(temporary,available,keys,refs,int(entries),0,sort_bits,device.stream),"stable_sort");
                cuda_check(cudaEventRecord(device.event[2],device.stream),"event_sort_end");
                ordered_groups<<<std::min(uint32_t(65535),(entries+127)/128),128,0,device.stream>>>(keys.Current(),refs.Current(),entries,d_items,a.neq,p.diag_tiles,d_tiles,p.stride,d_acc,d_error);
                cuda_check(cudaPeekAtLastError(),"ordered_groups");
                cuda_check(cudaEventRecord(device.event[3],device.stream),"event_accumulate_end");
                cuda_check(cudaMemcpyAsync(&error,d_error,4,cudaMemcpyDeviceToHost,device.stream),"chunk_status");
                cuda_check(cudaStreamSynchronize(device.stream),"chunk_sync");
                if(error)throw Decline{error};
                float ms=0;
                cuda_check(cudaEventElapsedTime(&ms,device.event[0],device.event[1]),"generate_time");stats.generate_gpu_ms+=ms;
                cuda_check(cudaEventElapsedTime(&ms,device.event[1],device.event[2]),"sort_time");stats.sort_gpu_ms+=ms;
                cuda_check(cudaEventElapsedTime(&ms,device.event[2],device.event[3]),"accumulate_time");stats.accumulate_gpu_ms+=ms;
                ++stats.chunks;
            }
            if(p.output_bytes) {
                hidden=static_cast<double*>(a.alloc(a.allocator_context,size_t(p.output_bytes)));
                if(!hidden)throw Decline{CCX_CONTACT_GPU_ALLOCATION};
                auto download=Clock::now();
                cuda_check(cudaMemcpyAsync(hidden,d_acc,size_t(p.output_bytes),cudaMemcpyDeviceToHost,device.stream),"download_private");
                cuda_check(cudaStreamSynchronize(device.stream),"download_sync");
                stats.download_seconds=seconds(download);
            }
        }
    } catch(const Decline& e) {status=e.code;}
      catch(const std::bad_alloc&) {status=CCX_CONTACT_GPU_ALLOCATION;}
      catch(...) {status=CCX_CONTACT_GPU_FATAL;}
    // A release/runtime failure is fatal even when the computational path had
    // declined safely. Nothing from the private staging buffer is published.
    if(!device.clear())status=CCX_CONTACT_GPU_FATAL;
    if(status) {
        if(hidden)input->release(input->allocator_context,hidden);
        return status;
    }
    result.values=hidden;result.stats.host_total_seconds=seconds(start);
    *output=result;
    return CCX_CONTACT_GPU_OK;
}
