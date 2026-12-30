#include <atomic>
#include <thread>
static uint64_t bridge_host_free(){MEMORYSTATUSEX m{};m.dwLength=sizeof(m);if(!GlobalMemoryStatusEx(&m))throw std::runtime_error("Host memory query failed");return m.ullAvailPhys;}
// cuDSS 1.0 selected host allocations only. Whole-process reserve remains external.
struct PinnedPool {
 struct Entry {size_t bytes;};
 std::mutex mutex;std::unordered_map<void*,Entry>live;
 uint64_t current=0,peak=0,total=0,reserve=6ULL<<30;double allocation_seconds=0;
 static int alloc(void*ctx,void**out,size_t bytes,cudaStream_t){
  auto&s=*(PinnedPool*)ctx;std::lock_guard<std::mutex>lock(s.mutex);*out=nullptr;
  if(!bytes)return 0;auto started=Clock::now();void*p=nullptr;
  try{
   uint64_t available=bridge_host_free();if(!capacity_host_admissible(available,s.reserve,bytes))return 1;
   p=VirtualAlloc(nullptr,bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);if(!p)return 1;
   // Commit physical pages in disjoint ranges; no OpenMP runtime is added.
   const size_t pages=(bytes+4095)/4096;const int count=bytes>=(64ULL<<20)?8:1;
   std::atomic<bool>abort{false};std::vector<std::thread>workers;
   try{for(int t=0;t<count;++t)workers.emplace_back([&,t]{
    size_t begin=pages*size_t(t)/count,end=pages*size_t(t+1)/count;
    for(size_t k=begin;k<end;++k){
     if(abort.load(std::memory_order_relaxed))break;
     if((k&1023)==0){try{if(bridge_host_free()<s.reserve){abort=true;break;}}catch(...){abort=true;break;}}
     ((volatile unsigned char*)p)[k*4096]=0;
    }
   });}catch(...){abort=true;for(auto&w:workers)if(w.joinable())w.join();throw;}
   for(auto&w:workers)w.join();
   if(abort.load()||bridge_host_free()<s.reserve){VirtualFree(p,0,MEM_RELEASE);return 1;}
   auto e=cudaHostRegister(p,bytes,cudaHostRegisterDefault);
   if(e!=cudaSuccess){cudaGetLastError();VirtualFree(p,0,MEM_RELEASE);return int(e);}
   try{s.live.emplace(p,Entry{bytes});}catch(...){cudaHostUnregister(p);VirtualFree(p,0,MEM_RELEASE);p=nullptr;throw;}
   s.current+=bytes;s.total+=bytes;s.peak=std::max(s.peak,s.current);s.allocation_seconds+=elapsed(started);*out=p;return 0;
  }catch(...){if(p)VirtualFree(p,0,MEM_RELEASE);return 1;}
 }
 static int release(void*ctx,void*p,size_t bytes,cudaStream_t){
  auto&s=*(PinnedPool*)ctx;std::lock_guard<std::mutex>lock(s.mutex);if(!p&&!bytes)return 0;
  auto i=s.live.find(p);if(i==s.live.end()||i->second.bytes!=bytes)return 1;
  auto e=cudaHostUnregister(p);if(e!=cudaSuccess)return int(e);
  if(!VirtualFree(p,0,MEM_RELEASE))return 1;s.current-=bytes;s.live.erase(i);return 0;
 }
};
