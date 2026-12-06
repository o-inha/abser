#include "media_jobs.h"
#include "cloud.h"
#include <shobjidl.h>
#include <thumbcache.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <unordered_map>
#include <algorithm>

namespace abser {
using Microsoft::WRL::ComPtr;
namespace {
struct DeleteBitmap {
    void operator()(HBITMAP h) const { if(h) DeleteObject(h); }
};
using Bitmap=std::unique_ptr<std::remove_pointer_t<HBITMAP>,DeleteBitmap>;

Bitmap fetchImage(IThumbnailCache* cache, const ThumbnailJob& job) {
    if (!cache) return {};
    const DWORD attributes=GetFileAttributesW(job.path.c_str());
    if (attributes==INVALID_FILE_ATTRIBUTES) return {};
    const bool remote=job.onlineOnly || recallRequired(attributes);
    ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(job.path.c_str(),nullptr,IID_PPV_ARGS(&item)))) return {};
    // The raw thumbnail cache supplies the image without Explorer's overlays.
    // Never ask for extraction, properties or a decoder on an online-only item.
    ComPtr<ISharedBitmap> shared;
    WTS_CACHEFLAGS flags{};WTS_THUMBNAILID id{};
    const auto mode=static_cast<WTS_FLAGS>(WTS_SCALETOREQUESTEDSIZE | (remote?WTS_INCACHEONLY:WTS_EXTRACT));
    HRESULT hr=cache->GetThumbnail(item.Get(),448,mode,&shared,&flags,&id);
    if (FAILED(hr) || !shared) return {};
    HBITMAP bitmap=nullptr;
    if (FAILED(shared->Detach(&bitmap))) return {};
    return Bitmap(bitmap);
}

// Hydrate the file without permanently pinning it. A sequential read also
// supports providers that implement recall-on-access without Cloud Files API.
bool hydrate(const std::wstring& path, const std::atomic<bool>& quit) {
    using Hydrate=HRESULT (WINAPI*)(HANDLE,LARGE_INTEGER,LARGE_INTEGER,DWORD,OVERLAPPED*);
    static auto fn=cloudApi()?reinterpret_cast<Hydrate>(GetProcAddress(cloudApi(),"CfHydratePlaceholder")):nullptr;
    const auto flags=GetFileAttributesW(path.c_str());
    if (flags==INVALID_FILE_ATTRIBUTES) return false;
    if (!recallRequired(flags)) return true;
    constexpr DWORD sharing=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,sharing,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    OVERLAPPED op{}; op.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if (!op.hEvent) { CloseHandle(file);return false; }
    auto finish=[&](DWORD& bytes) {
        while (!quit && WaitForSingleObject(op.hEvent,100)==WAIT_TIMEOUT) {}
        if (quit) CancelIoEx(file,&op);
        return GetOverlappedResult(file,&op,&bytes,TRUE)!=FALSE;
    };
    bool ok=false;
    if (fn && !quit) {
        LARGE_INTEGER start{},size{};size.QuadPart=-1;
        const HRESULT hr=fn(file,start,size,0,&op);
        DWORD bytes=0;
        ok=hr==HRESULT_FROM_WIN32(ERROR_IO_PENDING)?finish(bytes):SUCCEEDED(hr);
    }
    if (!ok && !quit) {
        LARGE_INTEGER length{};
        ok=GetFileSizeEx(file,&length)!=FALSE;
        std::vector<BYTE> buffer(512*1024);
        for (LONGLONG pos=0;ok && pos<length.QuadPart && !quit;) {
            ResetEvent(op.hEvent);
            op.Offset=static_cast<DWORD>(pos);op.OffsetHigh=static_cast<DWORD>(pos>>32);
            DWORD bytes=0;
            ok=ReadFile(file,buffer.data(),static_cast<DWORD>(buffer.size()),&bytes,&op)!=FALSE;
            if (!ok && GetLastError()==ERROR_IO_PENDING) ok=finish(bytes);
            if (!bytes) ok=false;
            pos+=bytes;
        }
    }
    CloseHandle(op.hEvent);CloseHandle(file);
    DWORD after=GetFileAttributesW(path.c_str());
    return ok && !quit && after!=INVALID_FILE_ATTRIBUTES && !recallRequired(after);
}
} // namespace

double videoDuration(const std::wstring& path) {
    if (recallRequired(GetFileAttributesW(path.c_str()))) return -1;
    ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(),nullptr,IID_PPV_ARGS(&item)))) return -1;
    // System.Media.Duration is expressed in 100 ns units.
    static constexpr PROPERTYKEY duration={{0x64440490,0x4c8b,0x11d1,{0x8b,0x70,0x08,0x00,0x36,0xb1,0x1a,0x03}},3};
    ULONGLONG ticks=0;
    return SUCCEEDED(item->GetUInt64(duration,&ticks)) && ticks ? ticks/1.0e7 : -1;
}

struct MediaJobs::Impl {
    struct Cached {Bitmap image; uint64_t lastUse;};
    struct Done {uint64_t version; ThumbnailJob job; Bitmap bitmap;};
    std::unordered_map<std::wstring,Cached> cache;
    std::unordered_set<std::wstring> downloading;
    std::atomic<bool> quit{false};
    std::mutex mutex;
    std::condition_variable wake;
    std::array<std::thread,2> images;
    std::thread sync;
    std::array<std::deque<ThumbnailJob>,2> queue;
    std::array<std::wstring,2> active;
    std::deque<std::wstring> transfers;
    std::vector<Done> ready;
    std::vector<DownloadResult> downloads;
    uint64_t version=0, use=0;

    ~Impl(){
        {std::lock_guard<std::mutex> lock(mutex);quit=true;}
        wake.notify_all();
        if(sync.joinable())sync.join();
        for(auto& thread:images)if(thread.joinable())thread.join();
    }
    void thumbnails(size_t lane) {
        SetThreadPriority(GetCurrentThread(),lane==0?THREAD_PRIORITY_NORMAL:THREAD_PRIORITY_BELOW_NORMAL);
        const HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        ComPtr<IThumbnailCache> provider;
        CoCreateInstance(__uuidof(LocalThumbnailCache),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&provider));
        for (;;) {
            ThumbnailJob job;uint64_t token;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock,[&]{return quit || !queue[lane].empty();});
                if (quit) break;
                job=std::move(queue[lane].front());queue[lane].pop_front();
                active[lane]=job.path;token=version;
            }
            auto bitmap=fetchImage(provider.Get(),job);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if(token==version && active[lane]==job.path)ready.push_back({token,std::move(job),std::move(bitmap)});
                active[lane].clear();
            }
        }
        provider.Reset();
        if(SUCCEEDED(init))CoUninitialize();
    }
    void syncFiles() {
        for (;;) {
            std::wstring path;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock,[&]{return quit || !transfers.empty();});
                if(quit)break;
                path=std::move(transfers.front());transfers.pop_front();
            }
            bool ok=hydrate(path,quit);
            std::lock_guard<std::mutex> lock(mutex);
            downloads.push_back({std::move(path),ok});
        }
    }
};
MediaJobs::MediaJobs():impl_(std::make_unique<Impl>()){}
MediaJobs::~MediaJobs()=default;
void MediaJobs::clearImages(){
    auto& p=*impl_;p.cache.clear();
    std::lock_guard<std::mutex> lock(p.mutex);
    ++p.version;p.ready.clear();
    for(auto& path:p.active)path.clear();
    for(auto& lane:p.queue)lane.clear();
}
void MediaJobs::prioritize(const std::vector<ThumbnailJob>& viewport,const std::wstring& selected) {
    auto& p=*impl_;
    // Replace the queue instead of appending. Fast scrolling only pays for
    // the single request already inside the shell. Selection has its own lane.
    std::lock_guard<std::mutex> lock(p.mutex);
    for(auto& lane:p.queue)lane.clear();
    for(const auto& job:viewport){
        if(p.cache.count(job.path) || p.active[0]==job.path || p.active[1]==job.path)continue;
        if(std::any_of(p.ready.begin(),p.ready.end(),[&](const auto& r){return r.job.path==job.path;}))continue;
        size_t lane=job.path==selected?0:1;
        p.queue[lane].push_back(job);
        if(!p.images[lane].joinable())p.images[lane]=std::thread([&p,lane]{p.thumbnails(lane);});
    }
    p.wake.notify_all();
}
HBITMAP MediaJobs::image(const std::wstring& path){
    auto& p=*impl_;
    auto it=p.cache.find(path);if(it==p.cache.end())return nullptr;
    it->second.lastUse=++p.use;
    return it->second.image.get();
}
void MediaJobs::retryImage(const std::wstring& path){
    // Discard old cache-only misses, including one still inside the shell
    // when the provider finished making this file locally available.
    auto& p=*impl_;p.cache.erase(path);
    std::lock_guard<std::mutex> lock(p.mutex);
    for(auto& active:p.active)if(active==path)active.clear();
    p.ready.erase(std::remove_if(p.ready.begin(),p.ready.end(),[&](const auto& done){
        return done.job.path==path;
    }),p.ready.end());
}
bool MediaJobs::collect(std::vector<DownloadResult>& results){
    auto& p=*impl_;std::vector<Impl::Done> ready;
    {std::lock_guard<std::mutex> lock(p.mutex);p.downloads.swap(results);ready.swap(p.ready);}
    for (auto& done:ready) {
        if (done.version!=p.version)continue;
        p.cache[done.job.path]={std::move(done.bitmap),++p.use};
    }
    while(p.cache.size()>96){
        auto oldest=std::min_element(p.cache.begin(),p.cache.end(),[](auto& l,auto& r){return l.second.lastUse<r.second.lastUse;});
        p.cache.erase(oldest);
    }
    for (auto& result:results)p.downloading.erase(result.path);
    return !ready.empty();
}
void MediaJobs::download(const std::wstring& path) {
    auto& p=*impl_;
    if(!p.downloading.insert(path).second)return;
    {std::lock_guard<std::mutex> lock(p.mutex);p.transfers.push_back(path);}
    if(!p.sync.joinable())p.sync=std::thread([&p]{p.syncFiles();});
    p.wake.notify_all();
}
bool MediaJobs::busy() const{return !impl_->downloading.empty();}
bool MediaJobs::downloading(const std::wstring& path)const{return impl_->downloading.count(path)!=0;}
} // namespace abser
